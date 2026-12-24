# Wiring the stage 1 prototype (no soldering)

Parts are the ones in [shopping-list.md](shopping-list.md). The pin numbers match the firmware
(`firmware/main/keypad.c`, `firmware/main/Kconfig.projbuild`) and the Wokwi diagram.

**Always unplug the USB cable before you move a wire.**

## The board

The ESP32-S3-DevKitC-1 has two USB ports at the bottom edge. Which is which is printed next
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

The Waveshare 2.4" LCD comes with a cable; the names are printed next to its connector. All eight
wires go to the board's **left** pin row. From the antenna end down, they follow the connector
from its BL end to its VCC end, so the cable stays flat; only VCC steps out of line:

| Board pin (left row) | Display pin | Wire colour |
|---|---|---|
| **3V3** (first) | BL (backlight, always on) | grey |
| **3V3** (second) | VCC (not 5V: the signals must be 3.3 V) | purple |
| **RST** | RST (the display restarts together with the board) | brown |
| **4** | DC | blue |
| **5** | CS | yellow |
| **6** | CLK | orange |
| **7** | DIN | green |
| **GND** (last pin of the row) | GND | white |

The colours are those of one cable; if yours differ, go by the names. If the wires arrive at the
board in the opposite order, give the whole cable half a twist instead of crossing them one by one.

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
| white | SDA | **4** |
| yellow | SCL | **5** |

If the picture is upside down, change *ESP Phone → Rotate the OLED by 180 degrees* (on by
default).

## 2. Buttons (19 buttons on 7 mini breadboards)

No resistors, no diodes and **no GND**: all 19 buttons form one matrix of 3 columns and 7 rows, laid
out like the phone's face. Each button joins its column to its row; the firmware pulls one column
low at a time and sees which row goes low. That takes 10 wires, all to the board's **right** pin row.

```
              col 1    col 2    col 3
              pin 1    pin 2    pin 42
row 1  pin 41  Call     Up       End
row 2  pin 40  Left     OK       Right
row 3  pin 39           Down
row 4  pin 38    1        2        3
row 5  pin 48    4        5        6
row 6  pin 47    7        8        9
row 7  pin 21    *        0        #
```

The board's right pin row from the antenna end, with what each pin gets:

| Pin | Gets | | Pin | Gets |
|---|---|---|---|---|
| GND | | | 36 | **skip** (memory) |
| TX (43) | **skip** (console) | | 35 | **skip** (memory) |
| RX (44) | **skip** (console) | | 0 | **skip** (strapping pin) |
| 1 | column 1 (Call Left 1 4 7 *) | | 45 | **skip** (strapping pin) |
| 2 | column 2 (Up OK Down 2 5 8 0) | | 48 | row 5 (4 5 6) |
| 42 | column 3 (End Right 3 6 9 #) | | 47 | row 6 (7 8 9) |
| 41 | row 1 (Call Up End) | | 21 | row 7 (* 0 #) |
| 40 | row 2 (Left OK Right) | | 20 | **skip** (USB) |
| 39 | row 3 (Down) | | 19 | **skip** (USB) |
| 38 | row 4 (1 2 3) | | GND | |
| 37 | **skip** (memory) | | GND | |

One of 38 and 48 also drives the board's RGB LED (which one depends on the board revision). As
matrix rows both work, and the LED stays as it is.

### One 12×12 button on a mini breadboard

The mini breadboard (170 holes) has holes **a–e**, a gap, then **f–j**, in rows **1–17**. The five
holes of one row on one side (say a–e of row 4) are connected: that is a *strip*. Stand the board
upright, rows running from top to bottom.

A 12×12 button has its legs 12.5 mm apart one way and 5 mm the other. Push it in so that:

- the 12.5 mm pair **straddles the gap**: legs in columns **d** and **g**;
- the 5 mm pair sits **two rows apart**, for example rows 2 and 4.

The legs facing each other across the gap are always connected, so the button joins the left
and right strip of row 2 into one contact, and the same for row 4. **Pressing connects row 2 to
row 4.** This is the only way round that works: turned by 90°, the switched legs land in one
strip and the button reads as pressed all the time.

Three buttons fit on one board, 6 rows apart, so the 13 mm caps don't rub:

| Button | Upper legs | Lower legs |
|---|---|---|
| top | rows 2 (d, g) | rows 4 (d, g) |
| middle | rows 8 | rows 10 |
| bottom | rows 14 | rows 16 |

A strip is only 10 mm long, too short to reach the next button, so links between buttons are
always jumpers. The pre-cut, flat jumpers from a breadboard jumper kit (lengths in 0.1" steps)
keep this tidy; the lengths below are in holes.

### The layout: 7 boards

```
 [Call ]  [ Up  ]  [ End ]      top: 3 boards (Call + Left, Up + OK + Down, End + Right)
 [Left ]  [ OK  ]  [Right]
          [Down ]
 [  1  ]  [  2  ]  [  3  ]      middle: 3 column boards, one keypad column each
 [  4  ]  [  5  ]  [  6  ]
 [  7  ]  [  8  ]  [  9  ]
 [  *  ]  [  0  ]  [  #  ]      bottom: 1 board on its side
```

The boards have dovetails on their edges: snap them together into one block.

### The three column boards (1 4 7, 2 5 8, 3 6 9)

Buttons in rows 2/4, 8/10 and 14/16 as in the table above. On every column board:

1. **Column line:** jumpers **a2–a8** and **a8–a14** (6 holes each) join the upper legs of the
   three buttons. The column gets its pin from
   the top board above it (see below).
2. **Row lines:** the lower legs (rows 4, 10, 16) are the rows of the matrix. Each button already
   joins its row's left and right strip, so a row line only needs a jumper where two boards meet:
   **j4 → a4** of the board to the right, and the same for **j10 → a10** and **j16 → a16**.
3. On the left board (1 4 7), the wires to the row pins start at **b4** (1 2 3, pin 38), **b10**
   (4 5 6, pin 48) and **b16** (7 8 9, pin 47).

The column chain uses rows 2, 8, 14 and the row hops rows 4, 10, 16, so they never share a strip.

### The bottom board (* 0 #)

Lay it on its side under the column boards, holes **j** facing up towards them, with the buttons
in rows 2/4 (*), 8/10 (0) and 14/16 (#), legs in d and g as always.

1. **Row line:** jumpers **a4–a10** and **a10–a16** join the lower legs. The wire to pin **21** starts
   at **b4**.
2. **Columns:** each upper leg goes up to its column board's chain: **j2 (\*) → c14** of the
   1 4 7 board, **j8 (0) → c14** of the 2 5 8 board, **j14 (#) → c14** of the 3 6 9 board.

### The top boards (Call, End, navigation)

Same placement (d/g). Up, OK and Down sit in rows 2/4, 8/10 and 14/16; Call and Left, and End and
Right, in rows 2/4 and 8/10. They are the upper end of the same three columns:

1. **Column line:** jumper **a2–a8** on each board, and **a8–a14** on the Up/OK/Down board. The wires
   to the column pins start at **b2**: Call board to pin **1**, Up board to **2**, End board to **42**.
2. **Down to the digits:** one jumper per column to **j2** of the column board below it: from **j8**
   on the Call and End boards, from **j14** on the Up/OK/Down board.
3. **Row lines:** **j4 → a4** and **j10 → a10** of the board to the right, as on the column boards.
4. The wires to the row pins start at **b4** (Call Up End, pin 41) and **b10** (Left OK Right, pin 40)
   of the Call board, and at **b16** of the Up/OK/Down board (Down, pin 39).

### Wire count

| | |
|---|---|
| Wires to the board | 10 (3 columns, 7 rows), no GND |
| Column jumpers | 16 (10 inside the boards, 6 between them) |
| Row jumpers | 12 (4 on the top boards, 6 on the column boards, 2 on the bottom board) |

### Check it before closing anything up

Flash the board, open the console (`./phone.sh flash` then the monitor it starts) and press each
button: the LCD changes with every press.

- **One digit does nothing:** its column or row jumper is loose, or the button is turned 90°.
- **A whole column or row does nothing** (say Up OK Down 2 5 8 0, or 4 5 6): the wire from that line to its
  pin, or the chain/hop next to it.
- **A key reads as always pressed:** the button is turned 90°.
- **The top of a column works but its digits don't:** the jumper from the top board down to **j2**.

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

Plug it in before or after power-up: the console reports the device, and during calls the
headset's microphone and speaker carry the call.

## Pins still free

Left row: 15, 16, 17, 18, 8, 9, 10, 11, 12, 13 and 14, plus 3 and 46 with care (strapping pins).
Right row: none. With the OLED instead of the LCD, 6 and 7 are free too. The built-in microphone,
amplifier and DAC of a later stage need four pins for I2S: 15, 16, 17 and 18 on the left row.
