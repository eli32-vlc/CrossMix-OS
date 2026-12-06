#!/usr/bin/env python3
"""Render the launcher's Lucide icons (src/icons.h ICON_LIST) to white PNG masks.

Each icon is rasterised from the Lucide SVG at the exact sizes the launcher draws
(ICON_SM, ICON_LG in icons.h; both whole multiples of Lucide's 24-unit grid, so
the 2-unit round-capped strokes stay pixel-aligned). The launcher tints them at
draw time. Output files are optimised losslessly with optipng.

Usage: make_icons.py <lucide-static icons dir> <output dir>
"""
import os
import re
import subprocess
import sys

import cairosvg

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    src, out = sys.argv[1], sys.argv[2]
    header = open(os.path.join(HERE, "src", "icons.h")).read()
    names = re.findall(r'X\(\w+, "([a-z0-9-]+)"\)', header)
    sizes = [int(re.search(rf"#define {k} (\d+)", header).group(1)) for k in ("ICON_SM", "ICON_LG")]
    os.makedirs(out, exist_ok=True)
    for name in names:
        svg = open(os.path.join(src, f"{name}.svg")).read()
        assert 'stroke-width="2"' in svg and 'stroke-linecap="round"' in svg, name
        svg = svg.replace('stroke="currentColor"', 'stroke="#ffffff"')
        for s in sizes:
            path = os.path.join(out, f"{name}-{s}.png")
            cairosvg.svg2png(bytestring=svg.encode(), write_to=path, output_width=s, output_height=s)
            subprocess.run(["optipng", "-quiet", "-o2", "-strip", "all", path], check=True)
    print(f"{len(names)} icons x {len(sizes)} sizes")


if __name__ == "__main__":
    main()
