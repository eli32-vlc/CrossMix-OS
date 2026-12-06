#!/usr/bin/env python3
"""Flat screens for the default CrossMix theme, in the launcher's style:
black background, Inter text, launcher-style button hints, Lucide glyphs
(loader-circle for the loading animation, power for shutdown).

Usage: make_default_flat.py  (run from the repository root)
"""
import io
import os

import cairosvg
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = "System/resources/launcher"
SKIN = "Themes/CrossMix - OS/skin"
SCREENS = "trimui/res/crossmix-os"
W, H = 1280, 720
BG = (0, 0, 0, 255)
LABEL = (255, 255, 255, 255)
SECOND = (235, 235, 245, 153)
KEY = (58, 58, 60, 255)


def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), size)


def glyph(name, size, alpha=255):
    svg = open(os.path.join(HERE, f"{name}.svg")).read().replace('stroke="currentColor"', 'stroke="#ffffff"')
    im = Image.open(io.BytesIO(cairosvg.svg2png(bytestring=svg.encode(), output_width=size, output_height=size)))
    im = im.convert("RGBA")
    if alpha < 255:
        im.putalpha(im.getchannel("A").point(lambda a: a * alpha // 255))
    return im


def blend(base, over):
    layer = Image.new("RGBA", base.size)
    layer.alpha_composite(over)
    base.alpha_composite(layer)


def hint(im, btn, label):
    """Bottom-right hint, laid out like the launcher's draw_hint."""
    small = font("Inter-Regular.ttf", 20)
    layer = Image.new("RGBA", im.size)
    d = ImageDraw.Draw(layer)
    x = W - 48 - d.textlength(label, font=small)
    asc, desc = small.getmetrics()
    y = 676
    d.text((x, y), label, font=small, fill=SECOND)
    bw = max(28, d.textlength(btn, font=small) + 14)
    x -= bw + 8
    cy = y + (asc + desc) / 2
    d.rounded_rectangle((x, cy - 14, x + bw, cy + 14), radius=14, fill=KEY)
    d.text((x + bw / 2, y), btn, font=small, fill=LABEL, anchor="ma")
    im.alpha_composite(layer)


def screen():
    return Image.new("RGBA", (W, H), BG)


def status(name, text):
    im = screen()
    im.alpha_composite(glyph(name, 72), ((W - 72) // 2, (H - 72) // 2 - 32))
    ImageDraw.Draw(im).text((W / 2, H / 2 + 40), text, font=font("Inter-SemiBold.ttf", 26), fill=SECOND, anchor="mt")
    return im


def save(im, path, mode="RGB"):
    im.convert(mode).save(path, optimize=True)


def main():
    plain = screen()
    for name in ("bg-plain.png", "bg-info.png"):
        save(plain, os.path.join(SCREENS, name))
    for name, btn, label in (("bg-exit.png", "A", "Exit"), ("bg-stop-exit.png", "B", "Stop & Exit")):
        im = screen()
        hint(im, btn, label)
        save(im, os.path.join(SCREENS, name))

    save(screen(), os.path.join(SKIN, "bg.png"))

    sd = status("power", "Shutting down")
    save(sd, os.path.join(SKIN, "shutdown.png"))
    # Shared by every theme that ships no shutdown screen of its own.
    save(sd, os.path.join(SCREENS, "shutdown.png"))
    save(status("rotate-ccw", "Restarting"), os.path.join(SCREENS, "reboot.png"))

    # MainUI's loading animation: four frames, glyph in the bottom 50x50 square.
    spin = glyph("loader-circle", 40)
    for i in range(4):
        frame = Image.new("RGBA", (50, 150), (0, 0, 0, 0))
        frame.alpha_composite(spin.rotate(-90 * i, resample=Image.BICUBIC), (5, 105))
        frame.save(os.path.join(SKIN, f"progress-dot{i + 1}.png"), optimize=True)


if __name__ == "__main__":
    main()
