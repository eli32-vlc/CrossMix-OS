#!/usr/bin/env python3
"""Give every theme in Themes/ the skin assets it lacks, in that theme's own style.

MainUI and the in-game menu (libtmenu.so) load <theme>/skin/<file> and fall back to
the stock /usr/trimui/res/skin/<file> when the theme does not ship it. Each fallback
puts a piece of the stock TrimUI look into the theme. This script writes the missing
files into Themes/<name>/skin so no fallback happens.

Every generated file keeps the stock file's pixel size. Its content comes from, in order:
  1. the same asset under the name an older firmware used (Chilltro, see LEGACY_NAMES),
  2. an asset of the same kind that the theme already ships (ANALOG), resized with
     a 9-slice so borders and corners keep their thickness,
  3. the stock asset recoloured with the theme palette: stock accent green becomes the
     theme accent, stock white becomes the theme text colour, stock dark panels become
     the theme panel colour. Alpha is kept as is, so the shape and layout stay identical.

The palette is read from the theme: accent and fills from its own focus/selection
assets, text colours from config.json.

A theme file that is a byte-identical copy of the stock asset also shows the stock look.
Those copies are replaced the same way, except in the themes listed in KEEP_STOCK_COPIES.

Every written file carries a PNG text chunk (GENERATED_TAG). On the next run those files
are not treated as theme art: they are written again from the same sources, so running
the script again gives the same output. Files are then optimised losslessly with optipng.

Usage: fill_theme_skins.py <stock skin dir> <Themes dir> [theme ...]
Files the theme author drew are never touched.
"""
import colorsys
import copy
import json
import os
import subprocess
import sys
from collections import Counter

import numpy as np
from PIL import Image, PngImagePlugin

# Files MainUI/libtmenu reference by name (strings in the v1.1.1 binaries) that are
# theme-neutral or never drawn, so they are not generated:
#  - lang_*.png, best-*-icon.png, bg-menu-01.png, ic-folder-530.png, ic-setting-wifi-04/05,
#    ic-wifi-04/05, joypad-bg-menu-02.png, list-item-2line-bg-f/n.png, save-default.png:
#    not referenced by MainUI or libtmenu.so at all.
#  - background-mask.png, float-win-mask.png, best-mask-*.png: plain black masks.
SKIP = {
    "background-mask.png", "float-win-mask.png", "best-mask-selected.png",
    "best-mask-unselected.png", "best-selected-icon.png",
    "best-unselected-icon.png", "bg-menu-01.png", "ic-folder-530.png",
    "ic-setting-wifi-04.png", "ic-setting-wifi-05.png", "ic-wifi-04.png", "ic-wifi-05.png",
    "joypad-bg-menu-02.png", "list-item-2line-bg-f.png", "list-item-2line-bg-n.png",
    "save-default.png",
}
SKIP_PREFIX = ("lang_",)

# Themes whose stock copies are kept. Each of these is one of TrimUI's own official looks:
# it reuses stock pieces on purpose, so the copies are the intended look, not a fallback.
# Every other theme has its own visual identity, and its stock copies are replaced.
KEEP_STOCK_COPIES = {
    "TRIMUI Blue": "official TrimUI theme; stock icons and list bars are its design",
    "TRIMUI Energy": "official TrimUI theme; stock unfocused nav icons are its design",
    "TRIMUI HeyDW White": "official TrimUI theme built on the stock icon set",
    "TRIMUI Retro": "official TrimUI theme built on the stock icon set",
    "TRIMUI YaHei": "official TrimUI theme; stock buttons and list bars are its design",
}

GENERATED_TAG = ("Software", "CrossMix fill_theme_skins.py")

# Stock assets whose accent is not the stock mint green: (name prefix, hue range in degrees).
ACCENT_HUES = [("loading-", (25, 60)), ("progress-Full", (-20, 20)), ("icon-star", (25, 60))]

# Same element, other size: take the theme's own version of it.
ANALOG = {
    "grid2-item-bg-f.png": ["grid-item-bg-f.png"],
    "grid2-item-bg-n.png": ["grid-item-bg-n.png"],
    "nav-item-bg-f.png": ["grid-item-bg-f.png"],
    "nav-item-bg-n.png": ["grid-item-bg-n.png"],
    "list-item-1line-num-bg.png": ["grid2-item-bg-n.png", "grid-item-bg-n.png"],
    "menu-bg.png": ["bg-menu-08.png", "pop-bg.png"],
    "menu-list-sel.png": ["bg-menu-item.png", "list-item-1line-sort-bg-f.png"],
    "bg-list-long-n.png": ["list-item-2line-long-bg-n.png"],
    "bg-list-long-a.png": ["list-item-2line-long-bg-f.png"],
    "list-item-1line-sort-bg-n.png": ["bg-list-long-n.png"],
    "list-item-1line-sort-bg-f.png": ["bg-list-long-a.png"],
    "list-item-2line-long-bg-n.png": ["bg-list-long-n.png"],
    "list-item-2line-long-bg-f.png": ["bg-list-long-a.png"],
    "list-item-2line-short-bg-n.png": ["list-item-2line-long-bg-n.png", "bg-list-long-n.png"],
    "list-item-2line-short-bg-f.png": ["list-item-2line-long-bg-f.png", "bg-list-long-a.png"],
    "bg-wifi-button-01-unselect.png": ["bg-button-01-unselect.png"],
    "bg-wifi-button-01-selected.png": ["bg-button-01-selected.png"],
    "bg-wifi-button-02-unselect.png": ["bg-button-02-unselect.png"],
    "bg-wifi-button-02-selected.png": ["bg-button-02-selected.png"],
    "bg-setting-textfield.png": ["bg-search-input.png"],
    "input-wifi-assword.png": ["bg-search-input.png"],
}
for _n in range(2, 10):
    ANALOG[f"bg-menu-0{_n}.png"] = ["menu-bg.png", "pop-bg.png"]

# Loading bar caps/middle of the in-game menu are cut from the theme's full progress bar.
PROGRESS_PARTS = {"loading-progress-left.png": "left", "loading-progress-mid.png": "mid",
                  "loading-progress-right.png": "right"}

# Old (320x240 firmware) skin names -> current names, for themes such as Chilltro.
# Values: (old file, kind). kind "glyph" = icon fitted into the stock icon box,
# "panel" = 9-sliced to the full size, "cover" = full-screen image.
LEGACY_NAMES = {
    "bg.png": ("background.png", "cover"),
    "nav-logo.png": ("TRIMUI-mini-logo.png", "glyph"),
    "bg-search-input.png": ("Input-box.png", "panel"),
    "bg-setting-textfield.png": ("Input-box.png", "panel"),
    "input-wifi-assword.png": ("Input-box.png", "panel"),
    "bg-button-01-selected.png": ("btn-letter-bg-f.png", "panel"),
    "bg-button-01-unselect.png": ("btn-letter-bg-n.png", "panel"),
    "bg-button-02-selected.png": ("btn-save-bg-f.png", "panel"),
    "bg-button-02-unselect.png": ("btn-save-bg-n.png", "panel"),
    "bg-wifi-button-01-selected.png": ("btn-letter-bg-f.png", "panel"),
    "bg-wifi-button-01-unselect.png": ("btn-letter-bg-n.png", "panel"),
    "bg-wifi-button-02-selected.png": ("btn-save-bg-f.png", "panel"),
    "bg-wifi-button-02-unselect.png": ("btn-save-bg-n.png", "panel"),
    "ic-delete.png": ("btn-delete.png", "glyph"),
    "ic-shift.png": ("btn-shift.png", "glyph"),
    "ic-space.png": ("btn-space.png", "glyph"),
    "ic-left-arrow-n.png": ("left.png", "glyph"),
    "ic-left-arrow-a.png": ("left_focus.png", "glyph"),
    "ic-right-arrow-n.png": ("right.png", "glyph"),
    "ic-right-arrow-a.png": ("right_focus.png", "glyph"),
    "ic-right-arrow-f.png": ("list-arrow-right.png", "glyph"),
    "sw-on.png": ("setting-on.png", "glyph"),
    "sw-off.png": ("setting-off.png", "glyph"),
    "tips-A.png": ("icon-A.png", "glyph"),
    "tips-B.png": ("icon-B.png", "glyph"),
    "tips-MENU.png": ("icon-menu.png", "glyph"),
    "tips-START.png": ("start-icon.png", "glyph"),
    "ic-batery-0%.png": ("icon-power-01.png", "glyph"),
    "ic-batery-25%.png": ("icon-power-02.png", "glyph"),
    "ic-batery-50%.png": ("icon-power-03.png", "glyph"),
    "ic-batery-75%.png": ("icon-power-04.png", "glyph"),
    "ic-batery-100%.png": ("icon-power-05.png", "glyph"),
    "ic-wifi-01.png": ("wifi-01-icon.png", "glyph"),
    "ic-wifi-02.png": ("wifi-02-icon.png", "glyph"),
    "ic-wifi-03.png": ("wifi-03-icon.png", "glyph"),
    "ic-sound-n.png": ("sound-icon.png", "glyph"),
    "ic-sound-mute.png": ("sound-mute-icon.png", "glyph"),
    "icon-bluetooth-headphone.png": ("headphone-icon.png", "glyph"),
    "ic-folder.png": ("icon-folder.png", "glyph"),
    "ic-game.png": ("icon-game.png", "glyph"),
    "ic-file.png": ("icon-files.png", "glyph"),
    "ic-bluetooth.png": ("icon-setting-bluetooth.png", "glyph"),
    "ic-display.png": ("icon-setting-brightness.png", "glyph"),
    "ic-hotspot.png": ("icon-setting-hotspot.png", "glyph"),
    "ic-keymap.png": ("icon-setting-keyconfig.png", "glyph"),
    "ic-theme.png": ("icon-setting-theme.png", "glyph"),
    "ic-volume.png": ("icon-setting-voice.png", "glyph"),
    "ic-wifi.png": ("icon-setting-wifi.png", "glyph"),
    "ic-system.png": ("icon-setting-info.png", "glyph"),
    "ic-homepage.png": ("icon-setting-personal.png", "glyph"),
    "nav-icon-games-f.png": ("icon-games.png", "glyph"),
    "nav-icon-recent-f.png": ("icon-recent.png", "glyph"),
    "nav-icon-favorites-f.png": ("icon-favorite.png", "glyph"),
    "nav-icon-app-f.png": ("icon-application.png", "glyph"),
    "nav-icon-settings-f.png": ("icon-setting.png", "glyph"),
    "nav-search-f.png": ("list2-selected.png", "panel"),
    "grid-item-bg-f.png": ("mian-nav-bg-f.png", "panel"),
    "list-item-1line-sort-bg-f.png": ("list2-selected.png", "panel"),
    "list-item-2line-long-bg-f.png": ("list2-selected.png", "panel"),
    "list-item-2line-short-bg-f.png": ("list2-selected.png", "panel"),
    "bg-list-long-a.png": ("list2-selected.png", "panel"),
    "pop-bg.png": ("menu-bg.png", "panel"),
    "main-nav-sel-left.png": ("menu-bg-f.png", "nav-left"),
    "main-nav-sel-mid.png": ("menu-bg-f.png", "nav-mid"),
    "main-nav-sel-right.png": ("menu-bg-f.png", "nav-right"),
}
# "-n" (unfocused) icons that only exist once in the old naming: dim the focused one.
LEGACY_DIM = {
    "ic-bluetooth-n.png": "ic-bluetooth.png", "ic-display-n.png": "ic-display.png",
    "ic-hotspot-n.png": "ic-hotspot.png", "ic-keymap-n.png": "ic-keymap.png",
    "ic-theme-n.png": "ic-theme.png", "ic-volume-n.png": "ic-volume.png",
    "ic-wifi-n.png": "ic-wifi.png", "ic-system-n.png": "ic-system.png",
    "ic-homepage-n.png": "ic-homepage.png",
    "nav-icon-games-n.png": "nav-icon-games-f.png", "nav-icon-recent-n.png": "nav-icon-recent-f.png",
    "nav-icon-favorites-n.png": "nav-icon-favorites-f.png", "nav-icon-app-n.png": "nav-icon-app-f.png",
    "nav-icon-settings-n.png": "nav-icon-settings-f.png",
}

# Theme assets that show the focused/selected state, in order of preference.
FOCUS_SOURCES = ["grid-item-bg-f.png", "nav-item-bg-f.png", "list-item-1line-sort-bg-f.png",
                 "list-item-2line-long-bg-f.png", "bg-list-long-a.png", "menu-list-sel.png",
                 "mian-nav-bg-f.png", "list2-selected.png"]
NORMAL_SOURCES = ["grid-item-bg-n.png", "nav-item-bg-n.png", "list-item-1line-sort-bg-n.png",
                  "list-item-2line-long-bg-n.png", "bg-list-long-n.png"]
PANEL_SOURCES = ["pop-bg.png", "menu-bg.png", "bg-menu-08.png", "bg-menu-09.png"]

# Old config.json colour keys -> current MainUI keys.
LEGACY_COLOURS = {
    "nav_color1": "title", "nav_color2": "title", "nav_color3": "title",
    "content_color1": "list", "content_color2": "list", "content_color3": "listsel",
    "content_color4": "listsel", "stat_color1": "statbar", "stat_color2": "statbar",
    "menu_color1": "list", "menu_color2": "listsel", "popup_color1": "popupsel",
    "popup_color2": "popup", "popup_color3": "popup", "highlight_color1": "listsel",
    "shadow_color1": "shadow",
}

STOCK_FILL_N = 26   # alpha of stock white unfocused fills
STOCK_FILL_F = 77   # alpha of stock accent focused fills


def parse_colour(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    a, r, g, b = (int(s[i:i + 2], 16) for i in (0, 2, 4, 6))
    return (r, g, b, a)


def load(path):
    return Image.open(path).convert("RGBA")


def dominant(img, min_a, max_a=255, saturated_first=False):
    """Most common colour among pixels with alpha in [min_a, max_a] (RGB quantised to 4 bits)."""
    a = np.asarray(img)
    m = (a[..., 3] >= min_a) & (a[..., 3] <= max_a)
    px = a[m]
    if len(px) == 0:
        return None
    q = (px[:, :3] // 16).astype(np.int32)
    keys = q[:, 0] * 256 + q[:, 1] * 16 + q[:, 2]
    counts = Counter(keys.tolist())
    order = [k for k, _ in counts.most_common()]
    if saturated_first:
        def sat(k):
            r, g, b = (k // 256) / 15, (k // 16 % 16) / 15, (k % 16) / 15
            return colorsys.rgb_to_hsv(r, g, b)[1]
        sat_keys = [k for k in order[:12] if sat(k) > 0.35 and counts[k] >= counts[order[0]] * 0.05]
        if sat_keys:
            order = sat_keys
    k = order[0]
    sel = px[keys == k]
    rgb = tuple(int(v) for v in np.median(sel[:, :3], axis=0))
    alpha = int(np.median(sel[:, 3]))
    return rgb + (alpha,)


def is_neutral(rgb):
    return colorsys.rgb_to_hsv(*(c / 255 for c in rgb))[1] < 0.2


class Palette:
    def __init__(self, theme_dir, own=None):
        self.skin = os.path.join(theme_dir, "skin")
        self.own = own
        cfg = json.load(open(os.path.join(theme_dir, "config.json"), encoding="utf-8-sig"))
        fc = cfg.get("fontcolor", {})
        get = lambda k: fc.get(k) or fc.get(LEGACY_COLOURS.get(k, ""), None)
        self.fg = parse_colour(get("content_color1") or "#FFFFFFFF")[:3]
        self.fg_nav_n = parse_colour(get("nav_color1") or "#80FFFFFF")[:3]
        self.fg_nav_f = parse_colour(get("nav_color2") or "#FFFFFFFF")[:3]
        highlight = parse_colour(get("highlight_color1") or "#FFFFFFFF")

        focus = self._first(FOCUS_SOURCES)
        self.accent = None
        self.accent_fill = None
        if focus is not None:
            self.accent = dominant(focus, 200, saturated_first=True)
            self.accent_fill = dominant(focus, 8, 199, saturated_first=True)
        if self.accent is None:
            self.accent = highlight[:3] + (255,)
        if self.accent_fill is None:
            self.accent_fill = self.accent[:3] + (STOCK_FILL_F,)
        # A focus asset drawn as a plain white/grey outline gives no hue; use the
        # configured highlight colour when it has one.
        if is_neutral(self.accent[:3]) and not is_neutral(highlight[:3]):
            self.accent = highlight[:3] + (255,)
            self.accent_fill = highlight[:3] + (self.accent_fill[3],)

        normal = self._first(NORMAL_SOURCES)
        self.fill = dominant(normal, 1) if normal is not None else None
        if self.fill is None:
            self.fill = self.fg + (STOCK_FILL_N,)
        panel = self._first(PANEL_SOURCES)
        self.panel = dominant(panel, 1) if panel is not None else None
        if self.panel is None:
            self.panel = (0, 0, 0, 179)

    def _first(self, names):
        for n in names:
            p = os.path.join(self.skin, n)
            if os.path.exists(p) and (self.own is None or n in self.own):
                return load(p)
        return None

    def __repr__(self):
        return (f"accent={self.accent} accent_fill={self.accent_fill} fill={self.fill} "
                f"panel={self.panel} fg={self.fg} nav_n={self.fg_nav_n} nav_f={self.fg_nav_f}")


def rel_lum(rgb):
    c = [v / 255 for v in rgb[:3]]
    c = [v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4 for v in c]
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def contrast(a, b):
    la, lb = sorted((rel_lum(a), rel_lum(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


PROGRESS_CONTRAST_MIN = 3.0   # WCAG minimum for graphical objects


def progress_palette(pal, track):
    """Palette whose accent stands out on the progress track (the theme's own bg-progress)."""
    if contrast(pal.accent, track) >= PROGRESS_CONTRAST_MIN:
        return pal
    best = max((pal.accent[:3], pal.fg, pal.panel[:3]), key=lambda c: contrast(c, track))
    p = copy.copy(pal)
    p.accent = tuple(best) + (255,)
    return p


def text_colour_for(name, pal):
    if name.startswith("nav-icon-"):
        return pal.fg_nav_n if name.endswith("-n.png") else pal.fg_nav_f
    return pal.fg


def recolour(stock, name, pal):
    """Map the stock palette roles onto the theme palette, keeping alpha."""
    a = np.asarray(stock).astype(np.float32)
    rgb, alpha = a[..., :3] / 255.0, a[..., 3]
    mx, mn = rgb.max(-1), rgb.min(-1)
    sat = np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-6), 0)
    lum = rgb @ np.array([0.299, 0.587, 0.114], np.float32)
    hue = np.zeros_like(mx)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    d = np.maximum(mx - mn, 1e-6)
    hue = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60

    out_rgb = a[..., :3].copy()
    out_a = alpha.copy()

    # Stock accent: the mint green (hue ~150-165), plus the per-asset hues in ACCENT_HUES.
    accent_mask = (sat > 0.35) & (hue > 120) & (hue < 190)
    shue = np.where(hue > 180, hue - 360, hue)
    for prefix, (h0, h1) in ACCENT_HUES:
        if name.startswith(prefix):
            accent_mask |= (sat > 0.35) & (shue > h0) & (shue < h1)
    if accent_mask.any():
        ref = lum[accent_mask].max()
        shade = np.clip(lum / max(ref, 1e-6), 0, 1)[..., None]
        acc = np.array(pal.accent[:3], np.float32)
        out_rgb = np.where(accent_mask[..., None], acc * shade, out_rgb)
        fillm = accent_mask & (alpha < 160)
        out_a = np.where(fillm, alpha * pal.accent_fill[3] / STOCK_FILL_F,
                         np.where(accent_mask, alpha * pal.accent[3] / 255, out_a))

    neutral = sat < 0.2
    fg = np.array(text_colour_for(name, pal), np.float32)
    panel = np.array(pal.panel[:3], np.float32)
    light = neutral & (lum >= 0.75)
    dark = neutral & (lum <= 0.2)
    mid = neutral & ~light & ~dark
    t = np.clip((lum - 0.2) / 0.55, 0, 1)[..., None]
    out_rgb = np.where(light[..., None], fg, out_rgb)
    out_rgb = np.where(dark[..., None], panel, out_rgb)
    out_rgb = np.where(mid[..., None], panel * (1 - t) + fg * t, out_rgb)
    # Translucent white fills of unfocused items take the theme's own fill.
    fill_rgb = np.array(pal.fill[:3], np.float32)
    lfill = light & (alpha <= 60)
    out_rgb = np.where(lfill[..., None], fill_rgb, out_rgb)
    out_a = np.where(lfill, alpha * pal.fill[3] / STOCK_FILL_N, out_a)
    # Translucent black panels take the theme's panel alpha.
    dfill = dark & (alpha > 60) & (alpha < 250)
    out_a = np.where(dfill, alpha * pal.panel[3] / 179, out_a)

    if name == "icon-app-default.png":
        # Placeholder app icon: a dark tile with a lighter cube. Tile in the panel colour at
        # the panel's opacity, cube in the text colour, like the theme's other icons.
        t = np.clip((lum - 0.14) / 0.11, 0, 1)[..., None]
        out_rgb = panel * (1 - t) + fg * t
        out_a = alpha * (pal.panel[3] / 255 * (1 - t[..., 0]) + t[..., 0])

    out = np.dstack([np.clip(out_rgb, 0, 255), np.clip(out_a, 0, 255)]).astype(np.uint8)
    return Image.fromarray(out, "RGBA")


def nine_slice(src, size, resample=Image.LANCZOS, corner=None):
    """Resize src to size keeping a border of `corner` px unscaled."""
    W, H = size
    w, h = src.size
    c = corner if corner is not None else min(24, w // 4, h // 4)
    c = max(0, min(c, W // 2, H // 2, w // 2, h // 2))
    if c == 0:
        return src.resize(size, resample)
    out = Image.new("RGBA", size, (0, 0, 0, 0))
    xs = [(0, c, 0, c), (c, w - c, c, W - c), (w - c, w, W - c, W)]
    ys = [(0, c, 0, c), (c, h - c, c, H - c), (h - c, h, H - c, H)]
    for sx0, sx1, dx0, dx1 in xs:
        for sy0, sy1, dy0, dy1 in ys:
            if sx1 <= sx0 or sy1 <= sy0 or dx1 <= dx0 or dy1 <= dy0:
                continue
            piece = src.crop((sx0, sy0, sx1, sy1)).resize((dx1 - dx0, dy1 - dy0), resample)
            out.paste(piece, (dx0, dy0))
    return out


def integer_upscale(src, target):
    """Nearest-neighbour upscale by the largest whole factor that fits target (pixel-art themes)."""
    k = max(1, min(target[0] // src.size[0], target[1] // src.size[1]))
    return src.resize((src.size[0] * k, src.size[1] * k), Image.NEAREST), k


def fit_glyph(src, stock):
    """Place src's visible part inside the stock asset's visible box, centred."""
    box = stock.getchannel("A").getbbox() or (0, 0) + stock.size
    sb = src.getchannel("A").getbbox() or (0, 0) + src.size
    glyph = src.crop(sb)
    bw, bh = box[2] - box[0], box[3] - box[1]
    k = min(bw / glyph.size[0], bh / glyph.size[1])
    # Whole factors keep pixel art crisp; smooth scaling only when shrinking.
    if k >= 1:
        k = int(k)
        glyph = glyph.resize((glyph.size[0] * k, glyph.size[1] * k), Image.NEAREST)
    else:
        glyph = glyph.resize((max(1, round(glyph.size[0] * k)), max(1, round(glyph.size[1] * k))), Image.LANCZOS)
    out = Image.new("RGBA", stock.size, (0, 0, 0, 0))
    x = box[0] + (bw - glyph.size[0]) // 2
    y = box[1] + (bh - glyph.size[1]) // 2
    out.paste(glyph, (x, y))
    return out


def cover(src, size):
    up, _ = integer_upscale(src, (size[0], 1 << 30))
    if up.size[1] < size[1]:
        k = size[1] / up.size[1]
        up = up.resize((round(up.size[0] * k), size[1]), Image.NEAREST)
    x = (up.size[0] - size[0]) // 2
    y = (up.size[1] - size[1]) // 2
    return up.crop((x, y, x + size[0], y + size[1]))


def scale_alpha(img, f):
    a = np.asarray(img).copy()
    a[..., 3] = (a[..., 3].astype(np.float32) * f).astype(np.uint8)
    return Image.fromarray(a, "RGBA")


def mean_alpha(img):
    a = np.asarray(img)[..., 3].astype(np.float32)
    return a[a > 0].mean() if (a > 0).any() else 255.0


def nav_part(src, stock_name, stock_dir):
    """Cut the left cap, middle or right cap of a tab selection pill."""
    left = load(os.path.join(stock_dir, "main-nav-sel-left.png"))
    mid = load(os.path.join(stock_dir, "main-nav-sel-mid.png"))
    H, cw, mw = left.size[1], left.size[0], mid.size[0]
    up, _ = integer_upscale(src, (1 << 30, H))
    pill = nine_slice(up, (cw * 2 + mw, H), Image.NEAREST, corner=min(cw, up.size[1] // 2))
    part = stock_name.rsplit("-", 1)[1].split(".")[0]
    x0 = {"left": 0, "mid": cw, "right": cw + mw}[part]
    return pill.crop((x0, 0, x0 + (mw if part == "mid" else cw), H))


def progress_part(full, part, stock):
    W, H = stock.size
    k = H / full.size[1]
    bar = full.resize((max(3 * W, round(full.size[0] * k)), H), Image.LANCZOS)
    if part == "left":
        return bar.crop((0, 0, W, H))
    if part == "right":
        return bar.crop((bar.size[0] - W, 0, bar.size[0], H))
    m = bar.size[0] // 2
    return bar.crop((m, 0, m + W, H))


def same_as_stock(path, stock_dir):
    """True when a theme file is just a copy of the stock asset (not themed)."""
    stock = os.path.join(stock_dir, os.path.basename(path))
    if not os.path.exists(stock):
        return False
    a, b = load(path), load(stock)
    return a.size == b.size and np.array_equal(np.asarray(a), np.asarray(b))


def is_generated(path):
    with Image.open(path) as im:
        return im.text.get(GENERATED_TAG[0]) == GENERATED_TAG[1] if hasattr(im, "text") else False


def themed_files(skin, stock_dir):
    """Theme skin files that are the theme author's own art: no stock copies, nothing we wrote."""
    return {f for f in os.listdir(skin)
            if f.endswith(".png") and not is_generated(os.path.join(skin, f))
            and not same_as_stock(os.path.join(skin, f), stock_dir)}


def save_png(img, path):
    info = PngImagePlugin.PngInfo()
    info.add_text(*GENERATED_TAG)
    img.save(path, pnginfo=info)
    subprocess.run(["optipng", "-quiet", "-o2", path], check=True)


def generate(name, theme_skin, stock_dir, pal, have):
    stock = load(os.path.join(stock_dir, name))
    size = stock.size

    def theme_file(n):
        return os.path.join(theme_skin, n) if n in have else None

    if name in LEGACY_NAMES and theme_file(LEGACY_NAMES[name][0]):
        src = load(theme_file(LEGACY_NAMES[name][0]))
        kind = LEGACY_NAMES[name][1]
        if kind == "cover":
            return cover(src, size).convert(stock.mode), "legacy"
        if kind == "glyph":
            return fit_glyph(src, stock), "legacy"
        if kind.startswith("nav-"):
            return nav_part(src, name, stock_dir), "legacy"
        up, k = integer_upscale(src, size)
        return nine_slice(up, size, Image.NEAREST, corner=min(4 * k, up.size[0] // 3, up.size[1] // 3)), "legacy"

    if name in LEGACY_DIM:
        base = LEGACY_DIM[name]
        base_src = LEGACY_NAMES.get(base, (None,))[0]
        if base_src and theme_file(base_src):
            f_img, _ = generate(base, theme_skin, stock_dir, pal, have)
            ratio = mean_alpha(stock) / mean_alpha(load(os.path.join(stock_dir, base)))
            return scale_alpha(f_img, min(1.0, ratio)), "legacy"

    if name in PROGRESS_PARTS and theme_file("progress-Full.png"):
        return progress_part(load(theme_file("progress-Full.png")), PROGRESS_PARTS[name], stock), "analog"

    for src_name in ANALOG.get(name, []):
        if theme_file(src_name):
            src = load(theme_file(src_name))
            if src.size == size:
                return src, "analog"
            return nine_slice(src, size), "analog"

    if name == "progress-Full.png" and theme_file("bg-progress.png"):
        track = dominant(load(theme_file("bg-progress.png")), 1)
        if track is not None:
            pal = progress_palette(pal, track)
    return recolour(stock, name, pal), "recolour"


def needed(name):
    return name.endswith(".png") and name not in SKIP and not name.startswith(SKIP_PREFIX)


def main():
    stock_dir, themes_dir = sys.argv[1], sys.argv[2]
    only = set(sys.argv[3:])
    stock_files = sorted(f for f in os.listdir(stock_dir) if needed(f))
    for theme in sorted(os.listdir(themes_dir)):
        tdir = os.path.join(themes_dir, theme)
        if not os.path.isfile(os.path.join(tdir, "config.json")) or (only and theme not in only):
            continue
        skin = os.path.join(tdir, "skin")
        own = themed_files(skin, stock_dir)
        keep = theme in KEEP_STOCK_COPIES
        pal = Palette(tdir, own)
        print(f"{theme}: {pal}")
        made = Counter()
        kept = 0
        for name in stock_files:
            path = os.path.join(skin, name)
            if name in own:
                continue
            if keep and os.path.exists(path) and not is_generated(path):
                kept += 1
                continue
            img, how = generate(name, skin, stock_dir, pal, own)
            stock = Image.open(os.path.join(stock_dir, name))
            assert img.size == stock.size, (theme, name, img.size, stock.size)
            save_png(img.convert(stock.mode), path)
            made[how] += 1
        note = f"; kept {kept} stock copies ({KEEP_STOCK_COPIES[theme]})" if keep else ""
        print(f"  wrote {sum(made.values())} files {dict(made)}{note}")


if __name__ == "__main__":
    main()
