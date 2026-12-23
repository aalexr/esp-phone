# ESP phone firmware

ESP-IDF v6.1 (C) firmware for the ESP32-S3 Wi-Fi handset. It registers to the VoWiFi gateway's
local SIP access. There is no audio yet: calls are set up and torn down, and RTP is only counted.

## Layout

| Path | What |
|---|---|
| `components/sip/` | SIP user agent: TCP/UDP transport, REGISTER with digest auth, INVITE/ACK/CANCEL/BYE, re-INVITE, DTMF via INFO, MESSAGE (SMS), OPTIONS; SDP offer/answer |
| `components/media/` | Call audio: RTP, AMR-WB / AMR (Espressif `esp_audio_codec`, RFC 4867 payloads) and G.711, jitter buffer, sound device (PC bridge in QEMU) |
| `components/usb_audio` | USB host on the board's USB port: reports a plugged-in headset or sound card and plays call audio through it (16 kHz, USB Audio Class 1.0) |
| `tools/audio_bridge.py` | PC microphone and speakers for calls in QEMU |
| `main/settings.c` | SIP account and Wi-Fi settings: built-in values (sdkconfig), overridden by what was set on the phone (flash) |
| `main/textedit.c` | Multi-tap text entry on the 12-key pad |
| `main/inbox.c` | Text message inbox (50 messages, own flash partition, long SMS joined from their parts) |
| `main/ui.c` | Phone UI state machine (idle, dial, calling, incoming, in call, message) |
| `main/display.c` | Display drivers: 2.4" 240x320 ILI9341 LCD over SPI, or 128x64 SSD1306/SSD1315 OLED over I2C; every screen is also printed on the serial console |
| `main/render.c`, `font5x7.c` | Draws the screens for either display (plain C, also runs on a PC) |
| `main/keypad.c` | 19 buttons on GPIOs (pin map in the file), plus keys from the serial console |
| `main/net.c` | Wi-Fi station, or the emulated Ethernet in QEMU |
| `test/sip_qemu_test.py` | Runs the firmware in QEMU against a scripted fake SIP server |
| `test/render_screens.py` | Writes typical screens as images, without hardware |

## Setup

ESP-IDF is installed at `~/esp/esp-idf`. Copy `sdkconfig.local.example` to `sdkconfig.local`
and fill in Wi-Fi and the gateway's SIP account. That file is git-ignored.

```bash
./phone.sh build            # real board
./phone.sh flash            # build, flash, serial monitor
./phone.sh qemu             # run in QEMU, keys from the terminal
./phone.sh bridge           # second terminal: PC mic/speakers for calls in QEMU
./phone.sh stop             # stop QEMU when the terminal swallows Ctrl+]
./phone.sh test             # automated SIP test in QEMU
./phone.sh build wokwi      # then start the simulator from VS Code (wokwi.toml)
```

Settings: Down on the idle screen opens the list, with the selected item highlighted: five at a
time on the LCD, three on the OLED (SIP server, port, transport, user name, auth name,
password, domain, on the board also Wi-Fi name and password, with the LCD its colours, and
Factory reset). Up/Down choose, Call edits, End goes back; leaving the menu saves the changes
in flash and applies them at once (registers again, joins the new Wi-Fi). They win over
`sdkconfig.local`; Factory reset returns to the built-in values. Typing is multi-tap as on old
mobiles: 2 = a, 22 = b, 222 = c, 2222 = 2; wait a second for the same letter twice. `*`
switches abc / ABC / 123, `#` types symbols (first `.`), 1 = `. @ - _ 1`, 0 = space 0 +, End
deletes, Call is OK. Passwords are never shown, apart from the character just typed. In QEMU
the settings last until QEMU stops (its flash image is rebuilt on every start).

Texts: Up on the idle screen opens the inbox (newest first). Up/Down choose, Call
opens, # deletes, End goes back; in an open message Up/Down scroll and Call rings the sender.
Parts of a long SMS are joined when the gateway passes on its `SMS_CONCAT` value as a header.

Navigation keys: OK and Right open what is selected, Left goes back; on the idle screen OK
opens the settings; while dialling OK calls and Left deletes a digit. In text entry Left and
Right move the cursor, and Right straight after a letter ends it, so the same key can follow
without waiting. OK never answers or ends a call: that stays with Call and End.

On the serial console, keys work too: digits `*` `#`, Enter or `c` = Call, `x` = End, the
arrow keys or `u`/`d`/`l`/`r` = Up/Down/Left/Right, `o` or Space = OK.

## Display

Chosen in menuconfig under *ESP Phone → Display*:

- **ILI9341 LCD** (default): the Waveshare 2.4" module, upright, with an old mobile phone's look:
  two colours and big pixels (120x160, each a block of 2x2). The colours are dark on grey-green;
  black on white, amber on black and green on black can be chosen in menuconfig or on the phone
  (Settings, Colours). Text that does not fit ends in `..`.
- **SSD1306 OLED**: 0.96", 128x64.
- **None**: the serial console only (the QEMU profile).

The pins, the mirroring and the SPI clock are options there too; the wiring is in
[wiring.md](../wiring.md). If the LCD's picture is

- upside down: turn on both *Mirror* options,
- mirror-inverted: turn on *Mirror the LCD left to right*,
- a negative: turn on *Invert the LCD's colours*,
- full of wrong pixels: lower the SPI clock.

The LCD is set up with the register values of Waveshare's own driver. Another ILI9341 module may
need *Set the LCD up with Waveshare's register values* off and *Mirror the LCD left to right* on;
the Wokwi profile does that for the simulator's display.

`python3 test/render_screens.py` shows the screens on the PC: it compiles the real UI code with
gcc and writes images to `build-screens/`.

## Codecs

The phone offers AMR-WB, AMR, PCMU and PCMA, in that order, and answers with the first of those
the gateway offers. AMR-WB and AMR pass through the gateway to the carrier untranscoded. EVS
comes next, once it is benchmarked on the chip. AMR-WB is sent at 12.65 kbit/s (or the closest
mode the far end's `mode-set` allows); both bandwidth-efficient and octet-aligned payloads work.
telephone-event is not offered yet, so the gateway takes DTMF as SIP INFO.

## Sound in QEMU

QEMU has no sound hardware. In the QEMU profile the phone connects, during a call, to
`tools/audio_bridge.py` on this computer (TCP 7000, raw 16 kHz mono) for microphone and speaker
audio. The firmware does the real work: AMR-WB encode/decode and RTP with the gateway. QEMU
forwards UDP 4000 (RTP) from this computer to the phone, and the phone puts the address the
gateway sees (this computer's LAN IP) into its SDP. Without the bridge, calls run with silence.
QEMU's speed is not the chip's, so the codec times it logs say nothing about the real board.

## Notes

- The QEMU profile turns off the secondary USB-JTAG console: at boot it waits for a PLL
  calibration that QEMU does not emulate, and the app never starts.
- From inside QEMU this computer is `10.0.2.2`. Use TCP for SIP: QEMU's user-mode network only
  forwards UDP that `phone.sh qemu` sets up (port 4000, for RTP).
