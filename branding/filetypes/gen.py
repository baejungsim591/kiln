#!/usr/bin/env python3
"""File-type icons for .kiln (Kiln mod) and .kilnpack (Crucible modpack).

    python3 branding/filetypes/gen.py

Writes the sources here (kiln-mod.svg, kiln-pack.svg and their -small variants for 16 to 32 px; the label is
Alegreya Sans SC Bold turned into paths, so the SVGs need no font) and the shipped icons in
launcher/src-tauri/icons/filetypes/: PNGs 16 to 512 px (Linux hicolor mimetypes), the scalable SVG, and one .ico per
type (Windows DefaultIcon; every entry PNG-compressed, like icons/icon.ico). Needs fontTools (+ brotli for the woff2),
rsvg-convert and Pillow.
"""
import io, os, struct, subprocess, sys
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
FONT = os.path.join(REPO, 'launcher/src/assets/fonts/AlegreyaSansSC-Bold.woff2')
OUT = os.path.join(REPO, 'launcher/src-tauri/icons/filetypes')
PNG_SIZES = (16, 24, 32, 48, 64, 128, 256, 512)
ICO_SIZES = (16, 24, 32, 48, 64, 256)
SMALL_MAX = 32  # the band's label is unreadable below 48 px: the small variant has none

font = TTFont(FONT)
gs = font.getGlyphSet(); cmap = font.getBestCmap(); upm = font['head'].unitsPerEm


def text_path(s, cx, baseline, size, track=0.04):
    scale = size / upm; x = 0; parts = []
    for ch in s:
        g = cmap[ord(ch)]; pen = SVGPathPen(gs); gs[g].draw(pen)
        parts.append((x, pen.getCommands())); x += gs[g].width + track * upm
    x -= track * upm; x0 = cx - x * scale / 2
    return ''.join(f'<path transform="translate({x0 + px * scale:.2f} {baseline}) scale({scale:.5f} {-scale:.5f})" d="{d}"/>' for px, d in parts)


# the Kiln mark (branding/logo/mark.svg): the arch and the gold ember
MARK = ('<path fill="#ff6a1a" d="M8 56V30C8 16.745 18.745 6 32 6S56 16.745 56 30V56H44V30C44 23.373 38.627 18 32 18S20 23.373 20 30V56Z"/>'
        '<path fill="#f9c74f" d="M32 34L40 44L32 52L24 44Z"/>')


def page(x0, y0, x1, y1, fold, r, fill, stroke, sw):
    return (f'<path d="M{x0 + r} {y0}H{x1 - fold}L{x1} {y0 + fold}V{y1 - r}Q{x1} {y1} {x1 - r} {y1}H{x0 + r}Q{x0} {y1} {x0} {y1 - r}V{y0 + r}Q{x0} {y0} {x0 + r} {y0}Z" '
            f'fill="{fill}" stroke="{stroke}" stroke-width="{sw}" stroke-linejoin="round"/>'
            f'<path d="M{x1 - fold} {y0}V{y0 + fold - r * 0.6}Q{x1 - fold} {y0 + fold} {x1 - fold + r * 0.6} {y0 + fold}H{x1}Z" fill="#ff8f45"/>')


def big(label, stacked):
    s = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">'
    x0, y0, x1, y1 = 176, 56, 848, 968
    if stacked:
        s += page(x0 + 64, y0 - 8, x1 + 56, y1 - 72, 170, 44, '#251a14', '#4a3c33', 14)
        x0, x1, y0, y1 = x0 - 40, x1 - 40, y0 + 40, y1
    s += page(x0, y0, x1, y1, 170, 44, '#1a120e', '#4a3c33', 14)
    cx = (x0 + x1) / 2
    s += f'<g transform="translate({cx - 32 * 7.6:.1f} {y0 + 120}) scale(7.6)">{MARK}</g>'
    s += f'<rect x="{x0 + 7}" y="{y1 - 262}" width="{x1 - x0 - 14}" height="190" fill="#ff6a1a"/>'
    s += f'<g fill="#170803">{text_path(label, cx, y1 - 112, 170)}</g>'
    return s + '</svg>'


def small(stacked):
    s = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">'
    x0, y0, x1, y1 = 128, 32, 896, 992
    if stacked:
        s += page(x0 + 96, y0 - 16, x1 + 64, y1 - 96, 240, 64, '#251a14', '#5a4a3f', 40)
        x0, x1, y0, y1 = x0 - 48, x1 - 48, y0 + 64, y1
    s += page(x0, y0, x1, y1, 240, 64, '#1a120e', '#5a4a3f', 40)
    cx = (x0 + x1) / 2
    s += f'<g transform="translate({cx - 32 * 10.5:.1f} {y0 + 250}) scale(10.5)">{MARK}</g>'
    return s + '</svg>'


def render(svg_path, size):
    png = subprocess.run(['rsvg-convert', '-w', str(size), '-h', str(size), svg_path], check=True, capture_output=True).stdout
    from PIL import Image
    im = Image.open(io.BytesIO(png)).convert('RGBA')
    buf = io.BytesIO()
    im.save(buf, 'PNG', optimize=True)
    return buf.getvalue()


def ico(entries):
    """An .ico whose every entry is a PNG (Windows Vista and later read them at any size)."""
    head = struct.pack('<HHH', 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    dirs, data = b'', b''
    for size, png in entries:
        dirs += struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(png), offset + len(data))
        data += png
    return head + dirs + data


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, label, stacked in (('kiln-mod', 'MOD', False), ('kiln-pack', 'PACK', True)):
        srcs = {}
        for kind, text in (('', big(label, stacked)), ('-small', small(stacked))):
            p = os.path.join(HERE, f'{name}{kind}.svg')
            with open(p, 'w') as f:
                f.write(text)
            srcs[kind] = p
        pngs = {}
        for s in sorted(set(PNG_SIZES) | set(ICO_SIZES)):
            pngs[s] = render(srcs['-small' if s <= SMALL_MAX else ''], s)
        for s in PNG_SIZES:
            with open(os.path.join(OUT, f'{name}-{s}.png'), 'wb') as f:
                f.write(pngs[s])
        with open(os.path.join(OUT, f'{name}.svg'), 'w') as f:
            f.write(open(srcs['']).read())
        with open(os.path.join(OUT, f'{name}.ico'), 'wb') as f:
            f.write(ico([(s, pngs[s]) for s in ICO_SIZES]))
    print('->', OUT)


if __name__ == '__main__':
    sys.exit(main())
