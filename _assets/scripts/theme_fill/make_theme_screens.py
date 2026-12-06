#!/usr/bin/env python3
"""Build the CrossMix screen backgrounds (infoscreen, app launch, exit prompts) for each theme.

infoscreen.sh / infoscreen2.sh look up their background images in
trimui/res/crossmix-os/theme_<current theme>/ first, then style_<CROSSMIX STYLE>/,
then the default set. This script writes theme_<name>/ for every theme in Themes/
except those in HANDMADE,
composed only from that theme: its skin/bg.png, its popup panel (pop-bg.png), its
logo (nav-logo.png), its button glyphs (tips-A/B.png), its font and text colour.

Next to the images it writes two small files for the scripts on the device:
  text-color          the theme's text colour as "R,G,B", used by infoscreen.sh for the message.
  presenter-readable  written only when the panel behind the message is dark enough for the
                      light text of the presenter binary (infoscreen2.sh), which has no
                      text colour option: white on the measured panel must reach CONTRAST_MIN.
                      Without it, infoscreen2.sh keeps its usual screen for that theme.

Run fill_theme_skins.py first so every theme has the skin files used here.
Usage: make_theme_screens.py <Themes dir> <trimui/res/crossmix-os dir> [theme ...]
"""
import json
import os
import subprocess
import sys

import numpy as np

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fill_theme_skins import Palette, load, nine_slice  # noqa: E402

SIZE = (1280, 720)
PANEL_BOX = (20, 64, 1260, 664)
LOGO_BOX = (20, 12, 400, 52)
HINT_Y = 692
DIM = (0, 0, 0, 96)
MESSAGE_BOX = (340, 260, 940, 460)   # where the message is drawn, centred on the screen
CONTRAST_MIN = 4.5                   # WCAG AA for normal text
# Themes whose CrossMix screens were drawn by hand: Cozy has style_Cozy, and the
# default set in crossmix-os/ is the CrossMix - OS design.
HANDMADE = {"Cozy", "CrossMix - OS"}


def theme_font(tdir, size):
    cfg = json.load(open(os.path.join(tdir, "config.json"), encoding="utf-8-sig"))
    for key in ("fontascii", "font"):
        f = cfg.get(key)
        if f and os.path.isfile(os.path.join(tdir, f)):
            return ImageFont.truetype(os.path.join(tdir, f), size)
    return ImageFont.truetype("DejaVuSans.ttf", size)


def base(skin):
    bg = load(os.path.join(skin, "bg.png")).resize(SIZE, Image.LANCZOS)
    bg.alpha_composite(Image.new("RGBA", SIZE, DIM))
    return bg


def with_panel(skin, img):
    pop = load(os.path.join(skin, "pop-bg.png"))
    w, h = PANEL_BOX[2] - PANEL_BOX[0], PANEL_BOX[3] - PANEL_BOX[1]
    img.alpha_composite(nine_slice(pop, (w, h), corner=min(32, pop.size[0] // 4, pop.size[1] // 4)),
                        PANEL_BOX[:2])
    logo = load(os.path.join(skin, "nav-logo.png"))
    lb = logo.getchannel("A").getbbox()
    if lb:
        logo = logo.crop(lb)
        k = min((LOGO_BOX[2] - LOGO_BOX[0]) / logo.size[0], (LOGO_BOX[3] - LOGO_BOX[1]) / logo.size[1], 1.0)
        logo = logo.resize((max(1, round(logo.size[0] * k)), max(1, round(logo.size[1] * k))), Image.LANCZOS)
        img.alpha_composite(logo, (LOGO_BOX[0], LOGO_BOX[1] + (LOGO_BOX[3] - LOGO_BOX[1] - logo.size[1]) // 2))
    return img


def with_hint(skin, img, glyph, label, font, colour):
    icon = load(os.path.join(skin, glyph))
    ib = icon.getchannel("A").getbbox() or (0, 0) + icon.size
    icon = icon.crop(ib)
    k = 28 / icon.size[1]
    icon = icon.resize((max(1, round(icon.size[0] * k)), 28), Image.LANCZOS)
    d = ImageDraw.Draw(img)
    tw = d.textlength(label, font=font)
    x = PANEL_BOX[2] - 12 - tw
    d.text((x, HINT_Y), label, font=font, fill=colour, anchor="lm")
    img.alpha_composite(icon, (int(x - 8 - icon.size[0]), HINT_Y - 14))
    return img


def luminance(rgb):
    """WCAG relative luminance of an (..., 3) uint8 array."""
    c = rgb.astype(np.float64) / 255
    c = np.where(c <= 0.03928, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    return c @ np.array([0.2126, 0.7152, 0.0722])


def white_text_contrast(img):
    """Contrast of white text against the median luminance of the message area."""
    area = np.asarray(img.convert("RGB").crop(MESSAGE_BOX))
    lum = float(np.median(luminance(area)))
    return 1.05 / (lum + 0.05)


def save(img, path):
    img.convert("RGB").save(path)
    subprocess.run(["optipng", "-quiet", "-o2", path], check=True)


def build(tdir, out_dir):
    skin = os.path.join(tdir, "skin")
    pal = Palette(tdir)
    font = theme_font(tdir, 24)
    os.makedirs(out_dir, exist_ok=True)
    plain = base(skin)
    info = with_panel(skin, base(skin))
    exit_ = with_hint(skin, info.copy(), "tips-A.png", "Exit", font, pal.fg)
    stop = with_hint(skin, info.copy(), "tips-B.png", "Stop & Exit", font, pal.fg)
    for name, img in (("bg-plain.png", plain), ("bg-info.png", info),
                      ("bg-exit.png", exit_), ("bg-stop-exit.png", stop)):
        save(img, os.path.join(out_dir, name))
    with open(os.path.join(out_dir, "text-color"), "w") as f:
        f.write("%d,%d,%d\n" % pal.fg)
    contrast = white_text_contrast(info)
    marker = os.path.join(out_dir, "presenter-readable")
    if contrast >= CONTRAST_MIN:
        open(marker, "w").close()
    elif os.path.exists(marker):
        os.remove(marker)
    return contrast


def main():
    themes_dir, res_dir = sys.argv[1], sys.argv[2]
    only = set(sys.argv[3:])
    for theme in sorted(os.listdir(themes_dir)):
        tdir = os.path.join(themes_dir, theme)
        if not os.path.isfile(os.path.join(tdir, "config.json")) or (only and theme not in only):
            continue
        if theme in HANDMADE:
            continue
        contrast = build(tdir, os.path.join(res_dir, f"theme_{theme}"))
        print(f"{theme}: white text contrast {contrast:.1f}:1"
              f"{'' if contrast >= CONTRAST_MIN else ', infoscreen2 keeps its usual screen'}")


if __name__ == "__main__":
    main()
