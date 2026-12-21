#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "keypad.h"
#include "textedit.h"

#define TAP_MS 1000

static const char *const LETTERS[10] = {
    " 0+", ".@-_1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9",
};
static const char SYMBOLS[] = ".-_@:/+#*!?$%&=,;()'\"<>[]{}|\\^~`";

void te_begin(textedit_t *t, const char *initial, size_t max, te_mode_t mode, bool digits_only)
{
    memset(t, 0, sizeof *t);
    t->max = max < TE_MAX ? max : TE_MAX;
    t->mode = digits_only ? TE_NUM : mode;
    t->digits_only = digits_only;
    snprintf(t->buf, t->max + 1, "%s", initial ? initial : "");
    t->cur = strlen(t->buf);
}

bool te_just_typed(const textedit_t *t, int64_t now)
{
    return t->last_ms && now - t->last_ms < TAP_MS;
}

const char *te_mode_name(const textedit_t *t)
{
    return t->mode == TE_ABC ? "abc" : t->mode == TE_UPPER ? "ABC" : "123";
}

static void insert(textedit_t *t, char c)
{
    size_t len = strlen(t->buf);
    memmove(t->buf + t->cur + 1, t->buf + t->cur, len - t->cur + 1);
    t->buf[t->cur++] = c;
}

// Types one character of a key's set: the next one in place of the one just typed if the same
// key is tapped again in time, else a new character.
static void tap(textedit_t *t, char key, const char *set, int64_t now)
{
    size_t n = strlen(set);
    bool again = key == t->last_key && now - t->last_ms < TAP_MS && t->cur > 0;
    if (!again && strlen(t->buf) >= t->max) {
        return;
    }
    t->tap = again ? (t->tap + 1) % (int)n : 0;
    char c = set[t->tap];
    c = t->mode == TE_UPPER ? (char)toupper((unsigned char)c) : c;
    if (again) {
        t->buf[t->cur - 1] = c;
    } else {
        insert(t, c);
    }
    t->last_key = key;
    t->last_ms = now;
}

te_result_t te_key(textedit_t *t, char key, int64_t now)
{
    size_t len = strlen(t->buf);
    if (key == KEY_CALL || key == KEY_OK) {
        return TE_DONE;
    }
    if (key == KEY_END) {
        if (len == 0) {
            return TE_CANCEL;
        }
        if (t->cur > 0) {
            memmove(t->buf + t->cur - 1, t->buf + t->cur, len - t->cur + 1);
            t->cur--;
        }
        t->last_key = 0;
        t->last_ms = 0;
    } else if (key == KEY_LEFT || key == KEY_RIGHT) {
        // Moving ends the character being tapped; Right during a tap does only that, so the
        // same key can follow at once.
        bool tapping = t->last_key && now - t->last_ms < TAP_MS;
        if (key == KEY_LEFT && t->cur > 0) {
            t->cur--;
        } else if (key == KEY_RIGHT && t->cur < len && !tapping) {
            t->cur++;
        }
        t->last_key = 0;
        t->last_ms = 0;
    } else if (key >= '0' && key <= '9') {
        if (t->mode == TE_NUM) {
            if (len < t->max) {
                insert(t, key);
                t->last_ms = now;
            }
            t->last_key = 0;
        } else {
            tap(t, key, LETTERS[key - '0'], now);
        }
    } else if (t->digits_only) {
        // * and # mean nothing in a number field
    } else if (key == '*') {
        t->mode = (te_mode_t)((t->mode + 1) % 3);
        t->last_key = 0;
    } else if (key == '#') {
        te_mode_t m = t->mode;
        t->mode = TE_ABC;  // symbols have no upper case
        tap(t, key, SYMBOLS, now);
        t->mode = m;
    }
    return TE_EDITING;
}
