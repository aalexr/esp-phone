#pragma once
// USB Audio Class descriptor parsing: plain C over the raw configuration descriptor, no ESP-IDF
// headers, so it also builds and runs on the PC (test/uac_desc_test.c).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UAC_MAX_STREAMS 8
#define UAC_MAX_RATES 8

typedef struct {
    uint8_t iface, alt;     // interface number and the alternate setting that streams
    bool in;                // true: device to host (microphone); false: host to device (speaker)
    uint8_t ep;             // isochronous endpoint address
    uint16_t mps;           // its wMaxPacketSize (bytes per 1 ms frame at full speed)
    uint8_t channels, bytes, bits;  // bNrChannels, bSubframeSize, bBitResolution
    bool continuous;        // rates[0]..rates[1] is a range rather than a list
    int n_rates;
    uint32_t rates[UAC_MAX_RATES];
} uac_stream_t;

typedef struct {
    uint16_t adc;           // audio class version, 0x0100 = UAC 1.0, 0x0200 = UAC 2.0, 0 = no audio
    int ctrl_iface;         // audio control interface number, -1 = none
    bool hid;               // has a HID interface (headset buttons)
    int n;
    uac_stream_t s[UAC_MAX_STREAMS];
} uac_info_t;

// Parses a configuration descriptor (with everything that follows it, wTotalLength bytes).
void uac_parse(const uint8_t *cfg, size_t len, uac_info_t *out);

bool uac_has_rate(const uac_stream_t *s, uint32_t rate);

// The stream of a direction that can carry 16-bit PCM at rate, preferring mono for the
// microphone; NULL if there is none.
const uac_stream_t *uac_pick(const uac_info_t *u, bool in, uint32_t rate);

// Bytes per 1 ms USB frame for a stream at rate (one extra sample for clock drift).
unsigned uac_frame_bytes(const uac_stream_t *s, uint32_t rate);
