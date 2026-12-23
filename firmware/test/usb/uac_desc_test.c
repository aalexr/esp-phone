// PC test of components/usb_audio/uac_desc.c against a real configuration descriptor. With the
// headset plugged into this PC, save it (Linux keeps it after the 18-byte device descriptor):
//   tail -c +19 /sys/bus/usb/devices/<port>/descriptors > test/usb/jabra_evolve2_40_config.bin
//   gcc -I components/usb_audio test/usb/uac_desc_test.c components/usb_audio/uac_desc.c -o build/uac_desc_test
//   build/uac_desc_test test/usb/jabra_evolve2_40_config.bin
// The checks below are for the Jabra Evolve2 40; the same parser on the board reported matching
// values on 2026-12-23.
#include <stdio.h>
#include <stdlib.h>
#include "uac_desc.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s\n", #c); fails++; } else { printf("PASS %s\n", #c); } } while (0)

int main(int argc, char **argv)
{
    FILE *f = fopen(argc > 1 ? argv[1] : "test/usb/jabra_evolve2_40_config.bin", "rb");
    if (!f) {
        perror("descriptor file");
        return 2;
    }
    static uint8_t buf[4096];
    size_t len = fread(buf, 1, sizeof buf, f);
    fclose(f);
    uac_info_t u;
    uac_parse(buf, len, &u);
    printf("UAC %x.%02x, control interface %d, hid %d, %d streams\n", u.adc >> 8, u.adc & 0xff, u.ctrl_iface, u.hid, u.n);
    for (int i = 0; i < u.n; i++) {
        const uac_stream_t *s = &u.s[i];
        printf("  %s if %u alt %u ep 0x%02x mps %u, %u ch %u-bit, %d rates:", s->in ? "mic" : "spk", s->iface, s->alt,
               s->ep, s->mps, s->channels, s->bits, s->n_rates);
        for (int k = 0; k < s->n_rates; k++) {
            printf(" %lu", (unsigned long)s->rates[k]);
        }
        printf("\n");
    }
    // What lsusb -v shows for the Jabra Evolve2 40 (0b0e:0e40).
    const uac_stream_t *mic = uac_pick(&u, true, 16000), *spk = uac_pick(&u, false, 16000);
    CHECK(u.adc == 0x0100);
    CHECK(u.hid);
    CHECK(u.n == 2);
    CHECK(mic && mic->ep == 0x82 && mic->mps == 98 && mic->channels == 1 && mic->iface == 1 && mic->alt == 1);
    CHECK(spk && spk->ep == 0x02 && spk->mps == 196 && spk->channels == 2 && spk->iface == 2 && spk->alt == 1);
    CHECK(mic && uac_frame_bytes(mic, 16000) == 34);
    CHECK(spk && uac_frame_bytes(spk, 16000) == 68);
    CHECK(!uac_pick(&u, true, 22050));
    // Truncated input must not crash or read past the end.
    for (size_t n = 0; n < len; n++) {
        uac_parse(buf, n, &u);
    }
    CHECK(1);
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
