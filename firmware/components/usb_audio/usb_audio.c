#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/uac_host.h"
#include "usb/usb_host.h"
#include "uac_desc.h"
#include "usb_audio.h"

static const char *TAG = "usb";

#define RATE 16000  // the phone's audio rate (media component)

#define FRAME_MS 20
#define MIC_BUF (RATE / 1000 * 2 * 2 * 100)   // 100 ms of 16-bit stereo
#define SPK_BUF (RATE / 1000 * 2 * 2 * 120)
#define SPK_PREFILL_MS 40                     // silence queued first: room for the 20 ms write rhythm
#define VOLUME 70                             // speaker volume set at call start, 0-100

// One stream of the headset (microphone or speaker), opened while the device is plugged in and
// started only during calls.
typedef struct {
    uac_host_device_handle_t h;
    uint8_t channels;
    bool running;
} stream_t;

static stream_t s_mic, s_spk;

// Call statistics, logged every 5 s by the media task's reads.
static struct {
    unsigned mic_ok, mic_fail, spk_ok, spk_fail;
    int mic_peak;
    esp_err_t mic_err, spk_err;
} s_st;

static void stats(void)
{
    if (s_st.mic_ok + s_st.mic_fail < 5000 / FRAME_MS) {
        return;
    }
    ESP_LOGI(TAG, "headset: microphone %u frames (peak level %d of 32767), %u missing%s%s; speaker %u frames, %u dropped%s%s",
             s_st.mic_ok, s_st.mic_peak, s_st.mic_fail, s_st.mic_fail ? " " : "",
             s_st.mic_fail ? esp_err_to_name(s_st.mic_err) : "", s_st.spk_ok, s_st.spk_fail,
             s_st.spk_fail ? " " : "", s_st.spk_fail ? esp_err_to_name(s_st.spk_err) : "");
    memset(&s_st, 0, sizeof s_st);
}
static SemaphoreHandle_t s_lock;  // s_mic / s_spk: the USB event task and the media task
static QueueHandle_t s_uac_q;

typedef struct {
    bool device;        // false: driver event (connected); true: device event
    uint8_t addr, iface;
    uac_host_driver_event_t drv;
    uac_host_device_handle_t h;
    uac_host_device_event_t dev;
} uac_msg_t;

static usb_host_client_handle_t s_client;
static usb_device_handle_t s_dev;
static volatile uint8_t s_new_addr;      // set by the event callback, handled in the client task
static volatile bool s_gone;

// USB string descriptor (UTF-16LE) to ASCII; other characters become '?'.
static void ascii(const usb_str_desc_t *d, char *out, size_t n)
{
    size_t k = 0;
    if (d) {
        for (int i = 0; i < (d->bLength - 2) / 2 && k + 1 < n; i++) {
            uint16_t c = d->wData[i];
            out[k++] = c >= 32 && c < 127 ? (char)c : '?';
        }
    }
    out[k] = 0;
}

static const char *speed_name(usb_speed_t s)
{
    return s == USB_SPEED_LOW ? "low speed (1.5 Mbit/s)" : s == USB_SPEED_FULL ? "full speed (12 Mbit/s)"
                                                                               : "high speed (480 Mbit/s)";
}

static void log_stream(const uac_stream_t *s)
{
    char rates[96];
    size_t k = 0;
    rates[0] = 0;
    if (s->continuous) {
        snprintf(rates, sizeof rates, "%lu-%lu", (unsigned long)s->rates[0], (unsigned long)s->rates[1]);
    }
    for (int i = 0; !s->continuous && i < s->n_rates && k < sizeof rates; i++) {
        k += snprintf(rates + k, sizeof rates - k, "%s%lu", i ? " " : "", (unsigned long)s->rates[i]);
    }
    ESP_LOGI(TAG, "  %-10s interface %u alt %u, endpoint 0x%02x, %u channel%s, %u-bit, max %u bytes/ms, rates %s Hz",
             s->in ? "microphone" : "speaker", s->iface, s->alt, s->ep, s->channels, s->channels == 1 ? "" : "s",
             s->bits, s->mps, rates);
}

static void report(usb_device_handle_t dev)
{
    usb_device_info_t info;
    const usb_device_desc_t *dd;
    const usb_config_desc_t *cd;
    if (usb_host_device_info(dev, &info) != ESP_OK || usb_host_get_device_descriptor(dev, &dd) != ESP_OK ||
        usb_host_get_active_config_descriptor(dev, &cd) != ESP_OK) {
        ESP_LOGW(TAG, "device connected, but its descriptors could not be read");
        return;
    }
    char maker[48], product[48];
    ascii(info.str_desc_manufacturer, maker, sizeof maker);
    ascii(info.str_desc_product, product, sizeof product);
    ESP_LOGI(TAG, "device connected: %04x:%04x %s %s, %s, %u mA", dd->idVendor, dd->idProduct, maker, product,
             speed_name(info.speed), cd->bMaxPower * 2);

    uac_info_t u;
    uac_parse((const uint8_t *)cd, cd->wTotalLength, &u);
    if (!u.adc) {
        ESP_LOGI(TAG, "  not an audio device");
        return;
    }
    ESP_LOGI(TAG, "  USB Audio Class %u.%u%s", u.adc >> 8, (u.adc >> 4) & 0xf, u.hid ? ", with buttons (HID)" : "");
    for (int i = 0; i < u.n; i++) {
        log_stream(&u.s[i]);
    }
    const uac_stream_t *mic = uac_pick(&u, true, RATE), *spk = uac_pick(&u, false, RATE);
    if (u.adc != 0x0100) {
        ESP_LOGW(TAG, "  not usable yet: only USB Audio Class 1.0 is planned");
    } else if (info.speed != USB_SPEED_FULL) {
        ESP_LOGW(TAG, "  not usable: the ESP32-S3 USB port is full speed only");
    } else if (!mic || !spk) {
        ESP_LOGW(TAG, "  not usable as is: no 16-bit %s at 16 kHz (would need resampling)", !mic ? "microphone" : "speaker");
    } else {
        ESP_LOGI(TAG, "  usable for calls: microphone %u ch, speaker %u ch at 16 kHz, %u + %u bytes per ms",
                 mic->channels, spk->channels, uac_frame_bytes(mic, RATE), uac_frame_bytes(spk, RATE));
    }
}

static void client_event(const usb_host_client_event_msg_t *msg, void *arg)
{
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        s_new_addr = msg->new_dev.address;
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        s_gone = true;
    }
}

static void client_task(void *arg)
{
    usb_host_client_config_t cfg = {
        .max_num_event_msg = 5,
        .async = {.client_event_callback = client_event},
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cfg, &s_client));
    for (;;) {
        usb_host_client_handle_events(s_client, portMAX_DELAY);
        if (s_new_addr) {
            uint8_t addr = s_new_addr;
            s_new_addr = 0;
            if (s_dev) {
                ESP_LOGW(TAG, "a second device (address %u) is ignored: one at a time", addr);
            } else if (usb_host_device_open(s_client, addr, &s_dev) == ESP_OK) {
                report(s_dev);  // kept open, so that unplugging it is reported
            } else {
                ESP_LOGW(TAG, "cannot open the new device");
            }
        }
        if (s_gone && s_dev) {
            s_gone = false;
            usb_host_device_close(s_client, s_dev);
            s_dev = NULL;
            ESP_LOGI(TAG, "device removed");
        }
    }
}

// ---------------------------------------------------------------- streams (UAC driver)

static void uac_driver_cb(uint8_t addr, uint8_t iface, const uac_host_driver_event_t event, void *arg)
{
    uac_msg_t m = {.addr = addr, .iface = iface, .drv = event};
    xQueueSend(s_uac_q, &m, 0);
}

static void uac_device_cb(uac_host_device_handle_t h, const uac_host_device_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED || event == UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR) {
        uac_msg_t m = {.device = true, .h = h, .dev = event};
        xQueueSend(s_uac_q, &m, 0);
    }
}

// The alternate setting's channel count for 16-bit audio at RATE, or 0 if it has none.
static uint8_t channels_at_rate(uac_host_device_handle_t h)
{
    uac_host_dev_info_t info;
    if (uac_host_get_device_info(h, &info) != ESP_OK) {
        return 0;
    }
    uint8_t best = 0;
    for (int alt = 1; alt <= info.iface_alt_num; alt++) {
        uac_host_dev_alt_param_t p;
        if (uac_host_get_device_alt_param(h, alt, &p) != ESP_OK || p.bit_resolution != 16) {
            continue;
        }
        bool ok = false;
        if (p.sample_freq_type == 0) {
            ok = RATE >= p.sample_freq_lower && RATE <= p.sample_freq_upper;
        }
        for (int i = 0; i < p.sample_freq_type && i < CONFIG_UAC_FREQ_NUM_MAX; i++) {
            ok |= p.sample_freq[i] == RATE;
        }
        if (ok && p.channels >= 1 && p.channels <= 2 && (!best || p.channels < best)) {
            best = p.channels;
        }
    }
    return best;
}

static void stream_open(stream_t *st, const uac_msg_t *m, bool mic)
{
    const char *what = mic ? "microphone" : "speaker";
    uac_host_device_config_t cfg = {
        .addr = m->addr,
        .iface_num = m->iface,
        .buffer_size = mic ? MIC_BUF : SPK_BUF,
        .callback = uac_device_cb,
        .buffer_heap_caps = MALLOC_CAP_INTERNAL,
    };
    uac_host_device_handle_t h;
    if (uac_host_device_open(&cfg, &h) != ESP_OK) {
        ESP_LOGW(TAG, "cannot open the %s stream", what);
        return;
    }
    uint8_t ch = channels_at_rate(h);
    if (!ch) {
        ESP_LOGW(TAG, "%s has no 16-bit 16 kHz mode: not used", what);
        uac_host_device_close(h);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *st = (stream_t){.h = h, .channels = ch};
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s ready for calls (%u channel%s, 16 kHz)", what, ch, ch == 1 ? "" : "s");
}

static void stream_close(stream_t *st)
{
    if (st->running) {
        uac_host_device_stop(st->h);
    }
    uac_host_device_close(st->h);
    *st = (stream_t){0};
}

static void uac_task(void *arg)
{
    uac_host_driver_config_t cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = uac_driver_cb,
    };
    esp_err_t err = uac_host_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB audio driver start failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
    }
    for (;;) {
        uac_msg_t m;
        xQueueReceive(s_uac_q, &m, portMAX_DELAY);
        if (!m.device) {
            if (m.drv == UAC_HOST_DRIVER_EVENT_RX_CONNECTED && !s_mic.h) {
                stream_open(&s_mic, &m, true);
            } else if (m.drv == UAC_HOST_DRIVER_EVENT_TX_CONNECTED && !s_spk.h) {
                stream_open(&s_spk, &m, false);
            }
            continue;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        stream_t *st = m.h == s_mic.h ? &s_mic : m.h == s_spk.h ? &s_spk : NULL;
        if (st && st->h) {
            if (m.dev == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
                ESP_LOGI(TAG, "%s gone", st == &s_mic ? "microphone" : "speaker");
                stream_close(st);
            } else {
                ESP_LOGW(TAG, "%s transfer error", st == &s_mic ? "microphone" : "speaker");
            }
        }
        xSemaphoreGive(s_lock);
    }
}

static bool stream_start(stream_t *st)
{
    uac_host_stream_config_t sc = {.channels = st->channels, .bit_resolution = 16, .sample_freq = RATE};
    esp_err_t err = uac_host_device_start(st->h, &sc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot start the %s: %s", st == &s_mic ? "microphone" : "speaker", esp_err_to_name(err));
        return false;
    }
    st->running = true;
    err = uac_host_device_set_mute(st->h, false);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "%s: no mute control (%s)", st == &s_mic ? "microphone" : "speaker", esp_err_to_name(err));
    }
    return true;
}

bool usb_audio_call_start(void)
{
    if (!s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_spk.h && !s_spk.running && stream_start(&s_spk)) {
        esp_err_t err = uac_host_device_set_volume(s_spk.h, VOLUME);
        if (err != ESP_OK) {
            ESP_LOGI(TAG, "speaker: no volume control (%s)", esp_err_to_name(err));
        }
        memset(&s_st, 0, sizeof s_st);
        static int16_t silence[RATE / 1000 * SPK_PREFILL_MS * 2];
        uac_host_device_write(s_spk.h, (uint8_t *)silence, RATE / 1000 * SPK_PREFILL_MS * 2 * s_spk.channels, 0);
    }
    if (s_mic.h && !s_mic.running) {
        stream_start(&s_mic);
    }
    bool mic = s_mic.running;
    ESP_LOGI(TAG, "call audio on the USB headset: microphone %s, speaker %s", mic ? "on" : "none",
             s_spk.running ? "on" : "none");
    xSemaphoreGive(s_lock);
    return mic;
}

void usb_audio_call_stop(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (stream_t *st = &s_mic; st; st = st == &s_mic ? &s_spk : NULL) {
        if (st->running) {
            uac_host_device_stop(st->h);
            st->running = false;
        }
    }
    xSemaphoreGive(s_lock);
}

bool usb_audio_read(int16_t *pcm, int n)
{
    static int16_t buf[RATE / 1000 * FRAME_MS * 2];
    if (!s_lock || n > RATE / 1000 * FRAME_MS) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uac_host_device_handle_t h = s_mic.running ? s_mic.h : NULL;
    int ch = s_mic.channels;
    xSemaphoreGive(s_lock);
    if (!h) {
        return false;
    }
    uint32_t want = n * ch * 2, got = 0;
    // Waits for the 20 ms to arrive: this is what times the call.
    esp_err_t err = uac_host_device_read(h, (uint8_t *)buf, want, &got, pdMS_TO_TICKS(3 * FRAME_MS));
    if (err != ESP_OK || got == 0) {
        s_st.mic_fail++;
        s_st.mic_err = err != ESP_OK ? err : ESP_ERR_TIMEOUT;
        stats();
        return false;
    }
    int frames = got / (ch * 2);
    for (int i = 0; i < n; i++) {
        pcm[i] = i >= frames ? 0 : ch == 2 ? (int16_t)((buf[2 * i] + buf[2 * i + 1]) / 2) : buf[i];
        int a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        s_st.mic_peak = a > s_st.mic_peak ? a : s_st.mic_peak;
    }
    s_st.mic_ok++;
    stats();
    return true;
}

void usb_audio_write(const int16_t *pcm, int n)
{
    static int16_t buf[RATE / 1000 * FRAME_MS * 2];
    if (!s_lock || n > RATE / 1000 * FRAME_MS) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uac_host_device_handle_t h = s_spk.running ? s_spk.h : NULL;
    int ch = s_spk.channels;
    xSemaphoreGive(s_lock);
    if (!h) {
        return;
    }
    const int16_t *out = pcm;
    if (ch == 2) {
        for (int i = 0; i < n; i++) {
            buf[2 * i] = buf[2 * i + 1] = pcm[i];
        }
        out = buf;
    }
    esp_err_t err = uac_host_device_write(h, (uint8_t *)out, n * ch * 2, 0);  // full: drop, don't hold up the call
    if (err == ESP_OK) {
        s_st.spk_ok++;
    } else {
        s_st.spk_fail++;
        s_st.spk_err = err;
    }
}

// ---------------------------------------------------------------- USB host

static void host_task(void *arg)
{
    usb_host_config_t cfg = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
    esp_err_t err = usb_host_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB host start failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "USB host ready: plug a headset or sound card into the USB port (needs 5 V from a Y-cable)");
    xTaskCreatePinnedToCore(client_task, "usb_client", 4096, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(uac_task, "usb_audio", 4096, NULL, 5, NULL, 0);
    for (;;) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

void usb_audio_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_uac_q = xQueueCreate(8, sizeof(uac_msg_t));
    xTaskCreatePinnedToCore(host_task, "usb_host", 4096, NULL, 6, NULL, 0);
}
