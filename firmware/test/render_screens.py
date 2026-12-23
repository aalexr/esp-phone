#!/usr/bin/env python3
"""Usage: render_screens.py [output dir]      (default: build-screens)

Shows what the phone's screens look like, without hardware: compiles the real UI and drawing
code for this computer, walks it through typical screens and writes them as PNG files, one set
for the LCD and one for the OLED, plus an overview of each. Needs gcc and Pillow."""
import os, subprocess, sys, tempfile
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(FW, "build-screens")
# Headers of ESP-IDF that the sources include: empty, render_screens.c has what is needed.
EMPTY = ["freertos/FreeRTOS.h", "freertos/queue.h", "freertos/task.h", "esp_log.h", "esp_timer.h", "esp_err.h", "sdkconfig.h"]


def overview(paths, dst, zoom, per_row):
    images = [Image.open(p) for p in paths]
    w, h = images[0].width * zoom, images[0].height * zoom
    rows = -(-len(images) // per_row)
    sheet = Image.new("RGB", (per_row * (w + 12) + 12, rows * (h + 26) + 12), "#777777")
    d = ImageDraw.Draw(sheet)
    for i, im in enumerate(images):
        x, y = 12 + i % per_row * (w + 12), 20 + i // per_row * (h + 26)
        d.text((x, y - 13), os.path.basename(paths[i])[:-4], fill="white")
        sheet.paste(im.resize((w, h), Image.NEAREST), (x, y))
    sheet.save(dst)


with tempfile.TemporaryDirectory() as tmp:
    for name in EMPTY:
        os.makedirs(os.path.dirname(os.path.join(tmp, name)), exist_ok=True)
        open(os.path.join(tmp, name), "w").close()
    for display, zoom, per_row in (("lcd", 1, 7), ("oled", 2, 5)):
        exe, out = os.path.join(tmp, display), os.path.join(OUT, display)
        os.makedirs(out, exist_ok=True)
        subprocess.run(["gcc", "-std=gnu2x", "-g", "-Wall", "-Wno-format-truncation", "-Wno-unused", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover", f"-DCONFIG_PHONE_DISPLAY_{display.upper()}=1", "-DCONFIG_PHONE_NET_WIFI=1",
                        "-I", tmp, "-I", f"{FW}/main", "-I", f"{FW}/components/sip/include", "-o", exe,
                        f"{HERE}/render_screens.c"] + [f"{FW}/main/{f}" for f in ("render.c", "font5x7.c", "textedit.c")],
                       check=True)
        subprocess.run([exe, out], check=True)
        pngs = []
        for f in sorted(os.listdir(out)):
            if f.endswith(".ppm"):
                pngs.append(os.path.join(out, f[:-4] + ".png"))
                Image.open(os.path.join(out, f)).save(pngs[-1])
                os.remove(os.path.join(out, f))
        overview(pngs, os.path.join(OUT, display + ".png"), zoom, per_row)
        print(f"{len(pngs)} {display} screens in {out}, overview {OUT}/{display}.png")
