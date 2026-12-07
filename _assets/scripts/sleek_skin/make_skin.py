#!/usr/bin/env python3
"""Render the flat Sleek firmware skin: theme pop-ups, the in-game OSD, progress, loading and info backgrounds.

Usage: make_skin.py [repo root]
Lucide glyphs come from @iconify-json/lucide's icons.json (LUCIDE_JSON env var).
"""
import io, json, os, shutil, sys

import cairosvg
from PIL import Image, ImageDraw, ImageFont

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', '..', '..')
THEME = os.path.join(ROOT, 'Themes', 'CrossMix - OS')
SKIN = os.path.join(THEME, 'skin')
ICONS = os.path.join(ROOT, 'System', 'resources', 'launcher', 'icons')
RES = os.path.join(ROOT, 'trimui', 'res', 'crossmix-os')
SS = 4
PANEL = (28, 28, 30, 240)
TRACK = (255, 255, 255, 46)
WHITE = (242, 242, 247, 255)
GREY = (142, 142, 147, 255)
CARD = (28, 28, 30, 235)
CARD_F = (58, 58, 60, 245)
SECOND = (235, 235, 245, 153)
ACCENT = (10, 132, 255, 255)
GREEN = (48, 209, 88, 255)
RED = (255, 69, 58, 255)
YELLOW = (255, 214, 10, 255)
OSD = os.path.join(ROOT, 'System', 'usr', 'trimui', 'osd')
FONTS = os.path.join(ROOT, 'System', 'resources', 'launcher')
LUCIDE = None


def canvas(w, h):
    return Image.new('RGBA', (w * SS, h * SS), (0, 0, 0, 0))


def down(im, w, h):
    return im.resize((w, h), Image.LANCZOS)


def pill(w, h, bar_h, color, x0=0, x1=None):
    im = canvas(w, h)
    d = ImageDraw.Draw(im)
    x1 = w if x1 is None else x1
    y = (h - bar_h) / 2
    d.rounded_rectangle([x0 * SS, y * SS, x1 * SS - 1, (y + bar_h) * SS - 1], radius=bar_h * SS / 2, fill=color)
    return down(im, w, h)


def icon(name, size, color, box):
    src = os.path.join(ICONS, f'{name}-72.png')
    ic = Image.open(src).convert('RGBA').resize((size, size), Image.LANCZOS)
    tint = Image.new('RGBA', ic.size, color)
    tint.putalpha(ic.getchannel('A'))
    out = Image.new('RGBA', (box, box), (0, 0, 0, 0))
    out.paste(tint, ((box - size) // 2, (box - size) // 2), tint)
    return out


def arc_frame(w, h, start):
    im = canvas(w, h)
    d = ImageDraw.Draw(im)
    r, cx, cy, t = 17, w / 2, h / 2, 4
    box = [(cx - r) * SS, (cy - r) * SS, (cx + r) * SS, (cy + r) * SS]
    d.ellipse(box, outline=TRACK, width=t * SS)
    d.arc(box, start, start + 100, fill=WHITE, width=t * SS)
    return down(im, w, h)


def save(im, name, folder=SKIN):
    im.save(os.path.join(folder, name), optimize=True)


def main():
    pop = canvas(904, 544)
    ImageDraw.Draw(pop).rounded_rectangle([0, 0, 904 * SS - 1, 544 * SS - 1], radius=36 * SS, fill=PANEL)
    save(down(pop, 904, 544), 'pop-bg.png')
    save(Image.new('RGBA', (1280, 720), (0, 0, 0, 150)), 'float-win-mask.png')
    save(icon('volume-2', 64, WHITE, 100), 'ic-volume.png')
    save(icon('volume-2', 64, GREY, 100), 'ic-volume-n.png')
    save(icon('sun', 64, WHITE, 100), 'ic-display.png')
    mute = Image.new('RGBA', (40, 40), (0, 0, 0, 0))
    place(mute, glyph('volume-x', 28, WHITE), 20, 20)
    save(mute, 'ic-sound-mute.png')
    save(pill(180, 30, 8, TRACK), 'bg-progress.png')
    save(pill(180, 30, 8, WHITE), 'progress-Full.png')
    for i in range(4):
        save(arc_frame(50, 150, -90 + i * 90), f'progress-dot{i + 1}.png')
    save(pill(260, 40, 8, TRACK), 'loading-bg.png')
    full = pill(30, 20, 8, WHITE)
    save(full.crop((0, 0, 10, 20)), 'loading-progress-left.png')
    save(full.crop((12, 0, 17, 20)), 'loading-progress-mid.png')
    save(full.crop((20, 0, 30, 20)), 'loading-progress-right.png')
    for n in ('bg-info.png', 'bg-plain.png', 'bg-exit.png', 'bg-stop-exit.png'):
        save(Image.new('RGB', (1280, 720), (0, 0, 0)), n, RES)
    font = os.path.join(ROOT, 'System', 'resources', 'launcher', 'Inter-SemiBold.ttf')
    shutil.copy(font, os.path.join(THEME, 'Inter-SemiBold.ttf'))



def glyph(name, size, color):
    global LUCIDE
    if LUCIDE is None:
        LUCIDE = json.load(open(os.environ['LUCIDE_JSON']))['icons']
    body = LUCIDE[name]['body'].replace('currentColor', '#ffffff')
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24">{body}</svg>'
    png = cairosvg.svg2png(bytestring=svg.encode(), output_width=size, output_height=size)
    m = Image.open(io.BytesIO(png)).convert('RGBA')
    out = Image.new('RGBA', m.size, color)
    out.putalpha(Image.eval(m.getchannel('A'), lambda a: a * color[3] // 255))
    return out


def font(size, bold=True):
    return ImageFont.truetype(os.path.join(FONTS, 'Inter-SemiBold.ttf' if bold else 'Inter-Regular.ttf'), size)


def rrect(w, h, r, fill, ring=None, ring_w=0):
    im = canvas(w, h)
    d = ImageDraw.Draw(im)
    if ring:
        d.rounded_rectangle([0, 0, w * SS - 1, h * SS - 1], radius=r * SS, fill=ring)
        i = ring_w * SS
        d.rounded_rectangle([i, i, w * SS - 1 - i, h * SS - 1 - i], radius=(r - ring_w) * SS, fill=fill)
    else:
        d.rounded_rectangle([0, 0, w * SS - 1, h * SS - 1], radius=r * SS, fill=fill)
    return down(im, w, h)


def place(base, im, cx, cy):
    base.alpha_composite(im, (int(cx - im.width / 2), int(cy - im.height / 2)))


def text(base, s, cx, cy, size, color, bold=True):
    d = ImageDraw.Draw(base)
    d.text((cx, cy), s, font=font(size, bold), fill=color, anchor='mm')


def switch(on):
    im = canvas(52, 32)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([0, 0, 52 * SS - 1, 32 * SS - 1], radius=16 * SS, fill=GREEN if on else (120, 120, 128, 110))
    x = 36 if on else 16
    d.ellipse([(x - 13) * SS, 3 * SS, (x + 13) * SS, 29 * SS], fill=(255, 255, 255, 255))
    return down(im, 52, 32)


def label_row(path, label):
    """A widget background: its label, at the same height as the stock one."""
    old = Image.open(path).convert('RGBA')
    box = old.getbbox()
    cy = (box[1] + box[3]) / 2 if box else 18
    im = Image.new('RGBA', old.size, (0, 0, 0, 0))
    text(im, label, old.width / 2, cy, 18, SECOND)
    im.save(path, optimize=True)


def osd_icon(path, name, size=None, color=WHITE):
    old = Image.open(path)
    w, h = old.size
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    g = size or int(min(w, h) * 0.6)
    place(im, glyph(name, g, color), w / 2, h / 2)
    im.save(path, optimize=True)


def osd():
    W = os.path.join(OSD, 'widgets')
    Image.new('RGBA', (1280, 720), (0, 0, 0, 170)).save(os.path.join(OSD, 'bg.png'), optimize=True)
    for i, w in enumerate((300, 400, 600, 1000), 1):
        rrect(w, 80, 24, CARD).save(os.path.join(OSD, f'bg_msg_w{i}.png'), optimize=True)
    for gw in range(1, 5):
        for gh in range(1, 3):
            n = f'block{gw}x{gh}'
            w, h = Image.open(os.path.join(OSD, n + '.png')).size
            rrect(w, h, 24, CARD).save(os.path.join(OSD, n + '.png'), optimize=True)
            rrect(w + 4, h + 4, 26, CARD_F, WHITE, 3).save(os.path.join(OSD, n + '_sel.png'), optimize=True)
    icons = {'icon_alert': ('circle-alert', YELLOW), 'icon_backlight': ('sun', WHITE),
             'icon_battery_low': ('battery-low', RED), 'icon_charger_off': ('zap-off', GREY),
             'icon_charger_on': ('zap', GREEN), 'icon_fail': ('circle-x', RED), 'icon_info': ('info', ACCENT),
             'icon_success': ('circle-check', GREEN), 'icon_volume': ('volume-2', WHITE)}
    for n, (g, c) in icons.items():
        osd_icon(os.path.join(OSD, n + '.png'), g, 28, c)
    for n, c in (('progress_bg', (255, 255, 255, 46)), ('progress_bg_sel', (255, 255, 255, 70)),
                 ('progress_fg', WHITE), ('progress_fg_sel', ACCENT)):
        pill(400, 30, 8, c).save(os.path.join(OSD, n + '.png'), optimize=True)
    shutil.copy(os.path.join(FONTS, 'Inter-SemiBold.ttf'), os.path.join(OSD, 'regular.ttf'))
    for d, g in (('slider_backlight', 'sun-dim'), ('slider_brightness', 'sun'), ('slider_color_temperature', 'thermometer'),
                 ('slider_contrast', 'contrast'), ('slider_saturation', 'droplet')):
        osd_icon(os.path.join(W, d, 'icon.png'), g, 36)
    labels = {'slider_backlight/background.png': 'Backlight', 'slider_brightness/icon2.png': 'Brightness',
              'slider_color_temperature/background.png': 'Color temperature', 'slider_contrast/background.png': 'Contrast',
              'slider_saturation/background.png': 'Saturation', 'slider_cpu_active/background.png': 'Active cores',
              'slider_cpu_governor/background.png': 'Governor', 'slider_cpu_max_freq/background.png': 'Max frequency',
              'slider_cpu_min_freq/background.png': 'Min frequency', 'slider_cpu_preset/background.png': 'CPU preset'}
    for p, l in labels.items():
        label_row(os.path.join(W, p), l)
    im = Image.new('RGBA', (100, 100), (0, 0, 0, 0))
    place(im, glyph('corner-down-left', 40, WHITE), 50, 40)
    text(im, 'Main OSD', 50, 80, 16, SECOND)
    im.save(os.path.join(W, 'static_main_osd', 'icon.png'), optimize=True)
    im = Image.new('RGBA', (80, 94), (0, 0, 0, 0))
    text(im, 'Reset', 40, 18, 18, SECOND)
    place(im, glyph('rotate-ccw', 40, WHITE), 40, 58)
    im.save(os.path.join(W, 'static_reset', 'icon.png'), optimize=True)
    for n, g, on in (('icon-off', 'sun', False), ('icon-on', 'moon', True)):
        im = Image.new('RGBA', (80, 160), (0, 0, 0, 0))
        place(im, glyph(g, 40, WHITE), 40, 52)
        place(im, switch(on), 40, 116)
        im.save(os.path.join(W, 'toggle_nightmode', n + '.png'), optimize=True)
    im = Image.new('RGBA', (80, 80), (0, 0, 0, 0))
    place(im, rrect(64, 64, 32, CARD_F), 40, 40)
    place(im, glyph('power', 32, WHITE), 40, 40)
    im.save(os.path.join(W, 'toggle_nightmode', 'icon-power-off.png'), optimize=True)
    im = rrect(404, 264, 24, CARD)
    place(im, glyph('moon', 72, WHITE), 202, 116)
    im.save(os.path.join(W, 'static_pic_1', 'screenshot.png'), optimize=True)
    im = Image.new('RGBA', (404, 264), (0, 0, 0, 0))
    text(im, 'Night mode', 202, 206, 22, SECOND)
    im.save(os.path.join(W, 'static_pic_1', 'overlay.png'), optimize=True)
    for n in ('default.png', 'input_image.png'):
        im = rrect(260, 260, 24, CARD)
        if n == 'default.png':
            place(im, glyph('cpu', 72, WHITE), 130, 130)
        im.save(os.path.join(W, 'app_cpu_info', n), optimize=True)


if __name__ == '__main__':
    main()
    osd()
