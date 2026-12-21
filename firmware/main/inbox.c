// Inbox storage: one NVS blob per message ("s00".."s49") in the "inbox" partition, plus a RAM
// copy of all of them. Parts of long SMS being assembled are kept in RAM only.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "inbox.h"

static const char *TAG = "inbox";
#define PART "inbox"

typedef struct {
    bool used;
    inbox_msg_t m;
} slot_t;

#define PEND_MAX 4
#define PEND_PARTS 8
#define PART_TEXT 320  // one SMS part as UTF-8 (70 UCS-2 characters can take 280 bytes)

typedef struct {
    bool used;
    char from[32];
    unsigned ref, total;
    uint32_t seq;  // the inbox message being filled in
    bool have[PEND_PARTS];
    char part[PEND_PARTS][PART_TEXT];
} pending_t;

static slot_t *s_slot;      // INBOX_MAX entries, unordered
static int s_order[INBOX_MAX];  // slot indices, newest first
static int s_n;
static uint32_t s_next_seq = 1;
static pending_t *s_pend;
static nvs_handle_t s_nvs;
static bool s_nvs_ok;

static void sort(void)
{
    s_n = 0;
    for (int i = 0; i < INBOX_MAX; i++) {
        if (s_slot[i].used) {
            s_order[s_n++] = i;
        }
    }
    for (int i = 1; i < s_n; i++) {  // insertion sort by seq, descending
        int v = s_order[i], j = i;
        while (j > 0 && s_slot[s_order[j - 1]].m.seq < s_slot[v].m.seq) {
            s_order[j] = s_order[j - 1];
            j--;
        }
        s_order[j] = v;
    }
}

static void key(int slot, char *k)
{
    snprintf(k, 4, "s%02d", slot);
}

static void save(int slot)
{
    if (!s_nvs_ok) {
        return;
    }
    char k[4];
    key(slot, k);
    const inbox_msg_t *m = &s_slot[slot].m;
    size_t len = offsetof(inbox_msg_t, text) + strlen(m->text) + 1;
    if (nvs_set_blob(s_nvs, k, m, len) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "cannot save message %s", k);
    }
}

static void erase(int slot)
{
    if (!s_nvs_ok) {
        return;
    }
    char k[4];
    key(slot, k);
    nvs_erase_key(s_nvs, k);
    nvs_commit(s_nvs);
}

void inbox_init(void)
{
    s_slot = heap_caps_calloc(INBOX_MAX, sizeof(slot_t), MALLOC_CAP_SPIRAM);
    if (!s_slot) {
        s_slot = calloc(INBOX_MAX, sizeof(slot_t));
    }
    s_pend = calloc(PEND_MAX, sizeof(pending_t));
    esp_err_t err = nvs_flash_init_partition(PART);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase_partition(PART);
        err = nvs_flash_init_partition(PART);
    }
    s_nvs_ok = err == ESP_OK && nvs_open_from_partition(PART, "inbox", NVS_READWRITE, &s_nvs) == ESP_OK;
    if (!s_nvs_ok) {
        ESP_LOGW(TAG, "no inbox partition (%s): messages are kept until power-off only", esp_err_to_name(err));
    }
    for (int i = 0; s_nvs_ok && i < INBOX_MAX; i++) {
        char k[4];
        key(i, k);
        size_t len = sizeof(inbox_msg_t);
        if (nvs_get_blob(s_nvs, k, &s_slot[i].m, &len) == ESP_OK && len > offsetof(inbox_msg_t, text)) {
            s_slot[i].m.text[INBOX_TEXT] = 0;
            ((char *)&s_slot[i].m)[len - 1] = 0;
            s_slot[i].used = true;
            if (s_slot[i].m.seq >= s_next_seq) {
                s_next_seq = s_slot[i].m.seq + 1;
            }
        }
    }
    sort();
    ESP_LOGI(TAG, "%d messages, %d unread", s_n, inbox_unread());
}

int inbox_count(void)
{
    return s_n;
}

int inbox_unread(void)
{
    int n = 0;
    for (int i = 0; i < s_n; i++) {
        n += s_slot[s_order[i]].m.unread;
    }
    return n;
}

const inbox_msg_t *inbox_get(int i)
{
    return i >= 0 && i < s_n ? &s_slot[s_order[i]].m : NULL;
}

void inbox_mark_read(int i)
{
    if (i >= 0 && i < s_n && s_slot[s_order[i]].m.unread) {
        s_slot[s_order[i]].m.unread = false;
        save(s_order[i]);
    }
}

void inbox_delete(int i)
{
    if (i < 0 || i >= s_n) {
        return;
    }
    int slot = s_order[i];
    s_slot[slot].used = false;
    erase(slot);
    sort();
}

static int slot_of_seq(uint32_t seq)
{
    for (int i = 0; i < INBOX_MAX; i++) {
        if (s_slot[i].used && s_slot[i].m.seq == seq) {
            return i;
        }
    }
    return -1;
}

// A free slot, or the oldest message's.
static int take_slot(void)
{
    for (int i = 0; i < INBOX_MAX; i++) {
        if (!s_slot[i].used) {
            return i;
        }
    }
    return s_order[s_n - 1];
}

static void join(const pending_t *p, char *out, size_t n)
{
    size_t len = 0;
    out[0] = 0;
    for (unsigned i = 0; i < p->total && len + 1 < n; i++) {
        len += snprintf(out + len, n - len, "%s", p->have[i] ? p->part[i] : "[...]");
        len = len < n ? len : n - 1;
    }
}

int inbox_add(const char *from, const char *text, const char *concat)
{
    unsigned ref = 0, total = 0, seq = 0;
    bool part = concat && sscanf(concat, "%u:%u:%u", &ref, &total, &seq) == 3 && total > 1 &&
                total <= PEND_PARTS && seq >= 1 && seq <= total;
    pending_t *p = NULL;
    int slot = -1;
    if (part) {
        for (int i = 0; i < PEND_MAX; i++) {
            if (s_pend[i].used && s_pend[i].ref == ref && s_pend[i].total == total &&
                !strcmp(s_pend[i].from, from)) {
                p = &s_pend[i];
                slot = slot_of_seq(p->seq);
                break;
            }
        }
        if (!p) {  // first part seen: start assembling (reuse the oldest assembly if all busy)
            p = &s_pend[0];
            for (int i = 0; i < PEND_MAX; i++) {
                if (!s_pend[i].used || s_pend[i].seq < p->seq) {
                    p = &s_pend[i];
                    if (!s_pend[i].used) {
                        break;
                    }
                }
            }
            memset(p, 0, sizeof *p);
            p->used = true;
            snprintf(p->from, sizeof p->from, "%s", from);
            p->ref = ref;
            p->total = total;
        }
        p->have[seq - 1] = true;
        snprintf(p->part[seq - 1], PART_TEXT, "%s", text);
    }
    bool is_new = slot < 0;
    if (is_new) {
        slot = take_slot();
        memset(&s_slot[slot], 0, sizeof s_slot[slot]);
        s_slot[slot].used = true;
        s_slot[slot].m.seq = s_next_seq++;
        snprintf(s_slot[slot].m.from, sizeof s_slot[slot].m.from, "%s", from);
    }
    inbox_msg_t *m = &s_slot[slot].m;
    m->unread = true;
    if (p) {
        p->seq = m->seq;
        join(p, m->text, sizeof m->text);
        bool complete = true;
        for (unsigned i = 0; i < p->total; i++) {
            complete &= p->have[i];
        }
        if (complete) {
            p->used = false;
        }
    } else {
        snprintf(m->text, sizeof m->text, "%s", text);
    }
    save(slot);
    sort();
    for (int i = 0; i < s_n; i++) {
        if (s_order[i] == slot) {
            return i;
        }
    }
    return 0;
}
