#!/usr/bin/env python3
"""Makes the Steam Workshop preview image from the README screenshot.

Usage: tools/workshop-preview.py OUT.png
A 16:9 image (Workshop tiles and the item page are 16:9-ish) with the title above
docs/img/two-players.png, kept under Steam's 1 MB preview limit.
"""
import io
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
W, H, MARGIN = 1600, 900, 20
BG, TITLE, TEXT = (28, 24, 20), (240, 160, 48), (230, 225, 215)
LIMIT = 1_000_000


def font(size, bold):
    pattern = 'DejaVu Sans:bold' if bold else 'DejaVu Sans'
    try:
        path = subprocess.run(['fc-match', '-f', '%{file}', pattern], capture_output=True,
                              text=True, check=True).stdout.strip()
        return ImageFont.truetype(path, size)
    except (OSError, subprocess.CalledProcessError):
        return ImageFont.load_default(size)


def main(out):
    shot = Image.open(ROOT / 'docs/img/two-players.png').convert('RGB')
    w = W - 2 * MARGIN
    shot = shot.resize((w, round(shot.height * w / shot.width)), Image.LANCZOS)

    img = Image.new('RGB', (W, H), BG)
    img.paste(shot, (MARGIN, H - MARGIN - shot.height))
    d = ImageDraw.Draw(img)
    top = H - MARGIN - shot.height
    title_font, sub_font = font(120, True), font(44, False)
    lines = [(d, 'dfplex', title_font, TITLE),
             (d, 'co-op multiplayer fortress mode', sub_font, TEXT),
             (d, "every player gets DF's own menus, camera and zoom", sub_font, TEXT)]
    heights = [d.textbbox((0, 0), t, font=f)[3] for _, t, f, _ in lines]
    gap = 18
    y = (top - sum(heights) - gap * (len(lines) - 1)) // 2
    for (dr, text, f, colour), h in zip(lines, heights):
        x = (W - dr.textlength(text, font=f)) // 2
        dr.text((x, y), text, font=f, fill=colour)
        y += h + gap

    for colours in (None, 256, 128):
        im = img if colours is None else img.quantize(colours, method=Image.Quantize.MEDIANCUT)
        buf = io.BytesIO()
        im.save(buf, 'PNG', optimize=True)
        if buf.tell() < LIMIT:
            Path(out).write_bytes(buf.getvalue())
            return
    sys.exit(f'preview stays over {LIMIT} bytes')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
