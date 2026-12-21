#pragma once
// The phone's sound device: 16 kHz, mono, 16-bit, 20 ms frames (320 samples).
// audio_io_read() paces the call: it returns once per 20 ms of real time.

#include <stdbool.h>
#include <stdint.h>

#define AUDIO_RATE 16000
#define AUDIO_FRAME 320  // samples per 20 ms

void audio_io_open(void);
void audio_io_close(void);
// Fills one frame of microphone samples. Returns false when the frame is silence because no
// device is connected.
bool audio_io_read(int16_t *pcm);
void audio_io_write(const int16_t *pcm);
