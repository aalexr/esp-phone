#pragma once
// Call audio over a USB headset or sound card on the ESP32-S3's USB port (USB host, USB Audio
// Class 1.0 through Espressif's usb_host_uac driver).
//
// A device plugged in is reported on the console (name, IDs, streams, whether they fit 16 kHz).
// During a call the media component reads the microphone and writes the speaker through the
// functions below, always 16 kHz mono 16-bit; stereo devices are converted here.
//
// The board does not power the USB port (tested): use an OTG Y-cable with a power input.

#include <stdbool.h>
#include <stdint.h>

void usb_audio_start(void);

// Starts the headset's streams for a call. Returns true if a microphone is streaming (then
// usb_audio_read() paces the call); the speaker may run without it.
bool usb_audio_call_start(void);
void usb_audio_call_stop(void);

// Reads n microphone samples, blocking until they have arrived (n / 16 ms). Returns false if
// there is no microphone stream or it delivered nothing in time.
bool usb_audio_read(int16_t *pcm, int n);

// Queues n speaker samples; dropped if no speaker is streaming or its buffer is full.
void usb_audio_write(const int16_t *pcm, int n);
