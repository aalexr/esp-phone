#pragma once
// Call audio over a USB headset or sound card on the ESP32-S3's USB port (USB host).
//
// First step: detection only. A device plugged in is reported on the console: its name and
// IDs, its speed and, for an audio device, its microphone and speaker streams and whether they
// can carry the phone's 16 kHz audio. Streaming comes next.
//
// The board does not power the USB port (tested): use an OTG Y-cable with a power input.

void usb_audio_start(void);
