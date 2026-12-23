#include <stdio.h>
#include <string.h>
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "uac_desc.h"
#include "usb_audio.h"

static const char *TAG = "usb";

#define RATE 16000  // the phone's audio rate (media component)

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
    xTaskCreatePinnedToCore(host_task, "usb_host", 4096, NULL, 6, NULL, 0);
}
