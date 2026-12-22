# ESP32 IP phone: shopping list for stage 1 (no soldering)

Shop: BerryBase (berrybase.de). Prices checked on 2026-12-20; boards, USB parts and
audio parts checked again on 2026-12-22. Stock figures are for the online shop, not the store.
Each link opens a BerryBase search for that article number.

**Check in the store before paying:**

1. The board is marked **N16R8**. Other versions are sold under the same product name.
2. Its pin headers are already soldered on (they are in the product photos).
3. Its two USB sockets: the photos and the text both show **Micro-USB**. If yours has USB-C, swap
   the cable and the OTG adapter as noted below.

## 1. Brain and breadboards

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Espressif ESP32-S3-DevKitC-1, **choose 16 MB Flash / 8 MB RAM** | [ESP32-S3-N16R8](https://www.berrybase.de/search?search=ESP-DEVKIT-C1) | €22.90 | €22.90 |
| 1 | Breadboard 408 contacts, made for ESP32 dev boards | [BB-408P](https://www.berrybase.de/search?search=BB-408P) | €5.50 | €5.50 |
| 7 | Mini breadboard 170 contacts (for the button keypad) | [BB-170P](https://www.berrybase.de/search?search=BB-170P) | from €0.99 | €6.93 |
| 1 | Breadboard jumper wire kit, 65 wires | [JUMPER-WIRE-65](https://www.berrybase.de/search?search=JUMPER-WIRE-65) | €1.40 | €1.40 |
| 1 | Dupont jumper set F-F / M-M / F-M | [DUPK-SET-10](https://www.berrybase.de/search?search=DUPK-SET-10) | €4.40 | €4.40 |
| 1 | USB-A to **Micro-USB** data cable: powers and programs the board (for a computer with only USB-C ports: [USBCMC](https://www.berrybase.de/search?search=USBCMC), from €3.10) | [MicroUSBblk](https://www.berrybase.de/search?search=MicroUSBblk) | from €0.90 | €0.90 |

Don't replace the board with an **Arduino Nano ESP32**: it has only one USB port, too few pins
to spare, and lacks five of the pins the buttons use.

## 2. Clicky keypad (12 digits + Call / End + Up / Down / Left / Right / OK)

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 24 | Tactile switch 12×12 mm (5 spares) | [KHT1212PV73](https://www.berrybase.de/search?search=KHT1212PV73) | €0.35 | €8.40 |
| 19 | Round button cap Ø13 mm (e.g. 12 black, 1 green, 1 red, 5 of another colour for navigation) | [TKR1212](https://www.berrybase.de/search?search=TKR1212) | from €0.25 | ~€4.75 |

## 3. Display

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Waveshare 2.4" colour LCD, 240×320, ILI9341, SPI, with 8-pin cable | [WS-18366](https://www.berrybase.de/search?search=WS-18366) | €11.90 | €11.90 |

About the size of a FRITZ!Fon screen. The firmware will use it in two colours for an old-phone
look. Check in the store that the loose end of its cable has **Dupont plugs**.

The firmware support for this display is still being written. The 0.96" OLED planned before
([SE-104020208](https://www.berrybase.de/search?search=SE-104020208), €6.80, plus its Grove cable
[SE-110990028](https://www.berrybase.de/search?search=SE-110990028), €3.90) works with the
current firmware, if you want a screen on day one.

## 4. Audio over USB (no soldering)

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Waveshare USB sound card: built-in mic, speaker connector, no speaker included. Only 4 in stock. | [WS-18833](https://www.berrybase.de/search?search=WS-18833) | €9.90 | €9.90 |
| 1 | OTG adapter, **Micro-USB** plug to USB-A socket (board with USB-C: [13-30009](https://www.berrybase.de/search?search=13-30009), €2.80) | [125519](https://www.berrybase.de/search?search=125519) | €1.90 | €1.90 |

**Total: about €78.90** plus shipping (free from €200).

## Buy only if needed

| Item | Art. no. | Price | When |
|---|---|---|---|
| OTG Y-cable with power input, Micro-USB | [125399](https://www.berrybase.de/search?search=125399) | €2.30 | If the board's USB port doesn't power the sound card. Try it before the hub; not confirmed to work with this board. |
| LogiLink powered USB hub, 4 ports | [UA0170](https://www.berrybase.de/search?search=UA0170) | €27.90 | Only if the DevKitC's native USB port doesn't power the sound card and the Y-cable doesn't help. Only 1 in stock. |
| LogiLink USB sound card with 3.5 mm jacks | [4260113566183](https://www.berrybase.de/search?search=4260113566183) | €6.90 | Alternative or backup to the Waveshare card, for a normal wired headset. |

## Optional: built-in audio (needs soldering)

Mic and speaker wired straight to the board instead of the USB sound card. Not needed for stage 1,
but buying them now saves a second trip.

| Qty | Item | Art. no. | Price |
|---|---|---|---|
| 1 | Microphone: Adafruit ICS43434, I2S (the INMP441 planned before is out of stock) | [ADA6049](https://www.berrybase.de/search?search=ADA6049) | €8.90 |
| 1 | Sound output (DAC): GY-PCM5102, I2S, with headphone jack | [157126](https://www.berrybase.de/search?search=157126) | €3.90 |
| 1 | Amplifier: Adafruit PAM8302 | [ADA2130](https://www.berrybase.de/search?search=ADA2130) | €3.90 |
| 1 | Speaker, 20 mm, 8 Ω | [LD-SP-UM20](https://www.berrybase.de/search?search=LD-SP-UM20) | €3.50 |
| 1 | Pin strip, 40 pins (for the mic) | [PINH-1X40P](https://www.berrybase.de/search?search=PINH-1X40P) | €0.60 |

**Total: about €20.80.** You also need a soldering iron and solder: header pins for the mic, DAC
and amp, two wires for the speaker.

The firmware supports neither this nor the USB sound card yet, so calls on the board are silent
either way for now.

## Power

- One USB cable in the board's **UART** port powers the board, display and buttons. Use a computer,
  a phone charger or a power bank (some switch off when a device draws very little).
- The sound card goes in the other port, **USB**, and has to get its power there.
- Use only one power source at a time: nothing on the 5V pin while USB is plugged in.

## Things you probably already have

- A **5 V USB phone charger** (1 A or more), to run the phone without a computer.
- **Wired headphones or a headset** (3.5 mm).
- A computer to run ESP-IDF on.
- A **SIP server**: a FritzBox with an IP phone set up, or a Raspberry Pi running Asterisk. You could also use a SIP provider account.

## Later stages (don't buy now)

- **Battery:** an 18650 cell with protection, plus a charging circuit and a converter to a steady
  voltage. Never wire a lithium cell straight to 3V3: a full one is 4.2 V.
- **Power measurement:** Nordic PPK2 (Mouser, DigiKey or Reichelt; BerryBase doesn't sell it).
- **Final handset:** a custom PCB, factory-assembled (JLCPCB or PCBWay), and a 3D-printed case.
