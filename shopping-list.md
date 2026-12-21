# ESP32 IP phone: shopping list for stage 1 (no soldering)

Shop: BerryBase (berrybase.de). Prices and stock checked on 2026-12-20.
Each link opens a BerryBase search for that article number.

## 1. Brain and breadboards

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Espressif ESP32-S3-DevKitC-1, **choose 16 MB Flash / 8 MB RAM** | [ESP32-S3-N16R8](https://www.berrybase.de/search?search=ESP-DEVKIT-C1) | €22.90 | €22.90 |
| 1 | Breadboard 408 contacts, made for ESP32 dev boards | [BB-408P](https://www.berrybase.de/search?search=BB-408P) | €5.50 | €5.50 |
| 7 | Mini breadboard 170 contacts (for the button keypad) | [BB-170P](https://www.berrybase.de/search?search=BB-170P) | from €0.99 | €6.93 |
| 1 | Breadboard jumper wire kit, 65 wires | [JUMPER-WIRE-65](https://www.berrybase.de/search?search=JUMPER-WIRE-65) | €1.40 | €1.40 |
| 1 | Dupont jumper set F-F / M-M / F-M | [DUPK-SET-10](https://www.berrybase.de/search?search=DUPK-SET-10) | €4.40 | €4.40 |

## 2. Clicky keypad (12 digits + Call / End + Up / Down / Left / Right / OK)

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 24 | Tactile switch 12×12 mm (5 spares) | [KHT1212PV73](https://www.berrybase.de/search?search=KHT1212PV73) | €0.35 | €8.40 |
| 19 | Round button cap Ø13 mm (e.g. 12 black, 1 green, 1 red, 5 of another colour for navigation) | [TKR1212](https://www.berrybase.de/search?search=TKR1212) | from €0.25 | ~€4.75 |

## 3. Display

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Seeed Grove 0.96" OLED, I2C | [SE-104020208](https://www.berrybase.de/search?search=SE-104020208) | €6.80 | €6.80 |
| 1 | Grove to 4-pin Dupont female cable, 5 pack | [SE-110990028](https://www.berrybase.de/search?search=SE-110990028) | €3.90 | €3.90 |

## 4. Audio over USB (no soldering)

| Qty | Item | Art. no. | Each | Total |
|---|---|---|---|---|
| 1 | Waveshare USB sound card (mic, speaker output, 8–48 kHz) | [WS-18833](https://www.berrybase.de/search?search=WS-18833) | €9.90 | €9.90 |
| 1 | USB-C plug to USB-A socket OTG adapter | [13-30009](https://www.berrybase.de/search?search=13-30009) | €2.80 | €2.80 |

**Total: about €77.70** plus shipping (free from €200).

## Buy only if needed

| Item | Art. no. | Price | When |
|---|---|---|---|
| LogiLink powered USB hub, 4 ports | [UA0170](https://www.berrybase.de/search?search=UA0170) | €27.90 | Only if the DevKitC's native USB port doesn't power the sound card. Test this first. Only 1 in stock. |
| LogiLink USB sound card with 3.5 mm jacks | [4260113566183](https://www.berrybase.de/search?search=4260113566183) | €6.90 | Alternative or backup to the Waveshare card, for a normal wired headset. |

## Things you probably already have

- A **USB data cable** for the DevKitC. Charge-only cables don't work. BerryBase's text says Micro-USB, but the photos show USB-C (rev 1.1), so check the board when it arrives.
- **Wired headphones or a headset** (3.5 mm).
- A computer to run ESP-IDF on.
- A **SIP server**: a FritzBox with an IP phone set up, or a Raspberry Pi running Asterisk. You could also use a SIP provider account.

## Later stages (don't buy now)

- **Built-in audio:** INMP441 mic, PCM5102 DAC, PAM8302 amp and a 20 mm speaker. These need their header pins soldered.
- **Battery:** an 18650 cell with protection.
- **Power measurement:** Nordic PPK2 (Mouser, DigiKey or Reichelt; BerryBase doesn't sell it).
- **Final handset:** a custom PCB, factory-assembled (JLCPCB or PCBWay), and a 3D-printed case.
