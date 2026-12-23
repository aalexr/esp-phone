// Sound device backends:
//  - PC bridge (QEMU): raw 16 kHz s16le mono over TCP to tools/audio_bridge.py on the host,
//    microphone samples in, speaker samples out.
//  - USB headset (board): components/usb_audio; its microphone times the call.
//  - none: silence, paced by the clock, so calls still send and receive RTP.
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"
#include "audio_io.h"

static int64_t s_next_tick;

static void pace(void)
{
    int64_t now = esp_timer_get_time();
    if (s_next_tick == 0 || now - s_next_tick > 200000) {
        s_next_tick = now;  // (re)start, or fell far behind: do not try to catch up
    }
    s_next_tick += 20000;
    int64_t wait = s_next_tick - now;
    if (wait > 1000) {
        vTaskDelay(pdMS_TO_TICKS(wait / 1000) ? pdMS_TO_TICKS(wait / 1000) : 1);
    }
}

#if CONFIG_PHONE_AUDIO_BRIDGE

static const char *TAG = "audio";
static int s_fd = -1;

void audio_io_open(void)
{
    s_next_tick = 0;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(CONFIG_PHONE_AUDIO_BRIDGE_PORT)};
    inet_aton(CONFIG_PHONE_AUDIO_BRIDGE_HOST, &a.sin_addr);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        ESP_LOGW(TAG, "no PC audio bridge at %s:%d (start tools/audio_bridge.py), using silence",
                 CONFIG_PHONE_AUDIO_BRIDGE_HOST, CONFIG_PHONE_AUDIO_BRIDGE_PORT);
        if (fd >= 0) {
            close(fd);
        }
        return;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    s_fd = fd;
    ESP_LOGI(TAG, "PC audio bridge connected");
}

void audio_io_close(void)
{
    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }
}

bool audio_io_read(int16_t *pcm)
{
    if (s_fd < 0) {
        memset(pcm, 0, AUDIO_FRAME * 2);
        pace();
        return false;
    }
    // Keep latency low: if the PC got ahead of us (emulation slower than real time), drop the
    // backlog beyond 3 frames.
    int avail = 0;
    if (ioctl(s_fd, FIONREAD, &avail) == 0 && avail > AUDIO_FRAME * 2 * 4) {
        static uint8_t junk[AUDIO_FRAME * 2];
        int drop = avail - AUDIO_FRAME * 2 * 3;
        while (drop > 0) {
            int n = recv(s_fd, junk, drop > (int)sizeof junk ? (int)sizeof junk : drop, 0);
            if (n <= 0) {
                break;
            }
            drop -= n;
        }
    }
    uint8_t *p = (uint8_t *)pcm;
    int got = 0;
    while (got < AUDIO_FRAME * 2) {
        int n = recv(s_fd, p + got, AUDIO_FRAME * 2 - got, 0);
        if (n <= 0) {
            ESP_LOGW(TAG, "PC audio bridge gone, using silence");
            audio_io_close();
            memset(pcm, 0, AUDIO_FRAME * 2);
            pace();
            return false;
        }
        got += n;
    }
    return true;
}

void audio_io_write(const int16_t *pcm)
{
    if (s_fd >= 0) {
        send(s_fd, pcm, AUDIO_FRAME * 2, MSG_DONTWAIT);
    }
}

#elif CONFIG_PHONE_USB_AUDIO
#include "usb_audio.h"

static const char *TAG = "audio";
static bool s_usb_mic;

void audio_io_open(void)
{
    s_next_tick = 0;
    s_usb_mic = usb_audio_call_start();
    if (!s_usb_mic) {
        ESP_LOGW(TAG, "no USB microphone: sending silence");
    }
}

void audio_io_close(void)
{
    usb_audio_call_stop();
}

bool audio_io_read(int16_t *pcm)
{
    if (s_usb_mic && usb_audio_read(pcm, AUDIO_FRAME)) {
        s_next_tick = 0;  // the microphone times the call; the clock takes over if it stops
        return true;
    }
    memset(pcm, 0, AUDIO_FRAME * 2);
    pace();
    return false;
}

void audio_io_write(const int16_t *pcm)
{
    usb_audio_write(pcm, AUDIO_FRAME);
}

#else  // no sound device yet

void audio_io_open(void) { s_next_tick = 0; }
void audio_io_close(void) {}

bool audio_io_read(int16_t *pcm)
{
    memset(pcm, 0, AUDIO_FRAME * 2);
    pace();
    return false;
}

void audio_io_write(const int16_t *pcm) { (void)pcm; }

#endif
