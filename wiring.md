# Wiring the stage 1 prototype (no soldering)

Parts are the ones in [shopping-list.md](shopping-list.md). The pin numbers match the firmware
(`firmware/main/keypad.c`, `firmware/main/Kconfig.projbuild`) and the Wokwi diagram.

**Always unplug the USB cable before you move a wire.**

## The board

The ESP32-S3-DevKitC-1 has two USB-C ports at the bottom edge. Which is which is printed next
to them on the board:

| Port label | Use it for |
|---|---|
| **UART** (sometimes "COM") | power, flashing and the serial console: the cable to your computer |
| **USB** | the USB sound card, through the OTG adapter |

The pin labels are printed next to the header pins (`4`, `5`, `GND`, `3V3` …). The numbers in
this guide are those labels, the GPIO numbers.

Push the board into the 408-contact breadboard so that the gap down the middle runs between
its two pin rows. Each pin then has its own short row of free holes next to it: a jumper
plugged into that row is connected to that pin.

If the board is too wide to leave free holes on both sides, leave it out of the breadboard
and use the female-to-male Dupont wires: the female end goes straight onto the board's pin,
the male end into the button breadboards.

## 1. Display (8 wires)

The Waveshare 2.4" LCD comes with a cable; the names are printed next to its connector. Go by
the names, not by the wire colours.

| Display pin | Goes to board pin |
|---|---|
| VCC | **3V3** (not 5V: the signals must be 3.3 V) |
| GND | **GND** (any of them) |
| DIN | **8** |
| CLK | **9** |
| CS | **47** |
| DC | **42** |
| RST | **RST** (the board's reset pin, third from the antenna end on the left row, right under the two 3V3 pins: the display restarts together with the board) |
| BL | **3V3** (backlight, always on) |

VCC and BL both need 3V3. The breadboard row of the board's 3V3 pin has room for both, or use the
board's second 3V3 pin.

If the cable's ends are female, plug a male-to-male jumper into each one and the other end into
the breadboard row of the board pin. Keep the wires short: the display runs at 20 MHz. If it
shows wrong pixels, lower *ESP Phone → LCD SPI clock* in menuconfig.

**A plain white screen** means the backlight has power but no picture arrives. Check RST first:
on another pin, or loose, it keeps the display in reset. Then DIN/CLK and DC/CS for swaps.

If the picture is upside down, turn on both *Mirror the LCD* options in menuconfig. If it is
mirror-inverted, turn on only *left to right*.

### The small OLED instead

The firmware still supports the 0.96" Grove OLED: choose *ESP Phone → Display → SSD1306* in
menuconfig. Use the Grove-to-Dupont cable; its colours are standard:

| Grove wire | Display pin | Goes to board pin |
|---|---|---|
| black | GND | **GND** (any of them) |
| red | VCC | **3V3** (not 5V) |
| white | SDA | **8** |
| yellow | SCL | **9** |

If the picture is upside down, change *ESP Phone → Rotate the OLED by 180 degrees* (on by
default).

## 2. Buttons (19 buttons, 2 wires each)

Every button works the same way: **one leg to its board pin, the opposite leg to GND.** No
resistors: the firmware turns on the chip's internal pull-ups, and a pressed button pulls the
pin to GND.

| Button | Board pin | | Button | Board pin |
|---|---|---|---|---|
| 1 | 4 | | Call | 14 |
| 2 | 5 | | End | 21 |
| 3 | 6 | | Up | 1 |
| 4 | 7 | | Down | 2 |
| 5 | 15 | | Left | 41 |
| 6 | 16 | | Right | 39 |
| 7 | 17 | | OK | 40 |
| 8 | 18 | | | |
| 9 | 10 | | | |
| * | 11 | | | |
| 0 | 12 | | | |
| # | 13 | | | |

### Putting a 12×12 button on a mini breadboard

The switch has four legs. Push it in so that it **straddles the gap** in the middle of the mini
breadboard. It then sits on two rows, with legs on both sides of the gap.

The legs that are always connected to each other are the pairs facing each other across the
gap. Pressing the button connects one row to the other. To be safe whichever way round the
button sits, use **diagonally opposite legs**: diagonal legs are only connected while the
button is pressed.

- The **pin wire** goes into a free hole in the row of one leg.
- The **GND wire** goes into a free hole in the row of the diagonally opposite leg.

Leave a free row between buttons so the caps (13 mm) don't rub. That gives about three buttons
per mini breadboard: one keypad row per board (1 2 3, 4 5 6, 7 8 9, * 0 #), plus three boards
for Call/End and the navigation cross.

### Ground for 19 buttons

The mini breadboards have no power rails. Chain the ground instead:

1. On each mini breadboard, link the GND rows of its buttons to each other with short jumpers.
2. Link each mini breadboard's GND to the next one.
3. Link one of them to a **GND** pin of the board. Using two (from different ends of the chain)
   is fine too.

### Check it before closing anything up

Flash the board, open the console (`./phone.sh flash` then the monitor it starts) and press each
button. The screen changes with every press. A button that does nothing is usually on the
wrong pair of legs: turn it by 90°.

## 3. Sound (USB headset or sound card)

**The board does not power USB devices:** tested, its USB port has no 5 V when the board acts as
host. Feed the power in with an OTG Y-cable that has a power input ("OTG Y-Adapterkabel mit
Stromeinspeisung": Micro-B plug, USB-A socket, Micro-B power socket):

1. Y-cable's **Micro-B plug** into the board's port labelled **USB** (not UART).
2. The headset or sound card into the Y-cable's **USB-A socket** (a USB-C headset needs a small
   C-to-A adapter).
3. A 5 V USB charger, or a spare USB port of the computer, into the Y-cable's **Micro-B power
   socket**.
4. Power the board through the **UART** port as usual (flashing and console).

The board feeds each USB port into its 5 V supply through a diode, so the two supplies don't push
current into each other. The powered USB hub from "Buy only if needed" works too, instead of the
Y-cable.

Good devices: USB Audio Class 1.0, full speed, 16 kHz. The **Jabra Evolve2 40** (0b0e:0e40)
fits: 16 kHz mono microphone, 16 kHz stereo speaker, 16-bit, 100 mA, small packets.

**The firmware does not drive USB audio yet:** calls on the board connect but are silent until
the USB audio work (the next milestone) is done. Plugging it in now is harmless.

## Pins still free

GPIO 38 and 48 (one of them carries the RGB LED, depending on the board revision), plus 3 and
45/46 with care (strapping pins). With the OLED instead of the LCD, 42 and 47 are free too. The
built-in microphone, amplifier and DAC of a later stage need four pins for I2S; by then the
buttons move to a matrix (7 wires for up to 12 keys) to free pins.
