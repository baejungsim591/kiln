#!/usr/bin/env python3
"""File-type icons for .kiln (Kiln mod) and .kilnpack (Crucible modpack).

    python3 -I branding/filetypes/gen.py

Writes the sources here (kiln-mod.svg, kiln-pack.svg and their -small variants, drawn for 16 to 32 px) and the shipped
icons in launcher/src-tauri/icons/filetypes/: <name>-{16..512}.png (Linux hicolor mimetypes; 16 to 32 px from the
-small SVG), <name>.svg (the scalable mimetype icon) and <name>.ico (Windows DefaultIcon: 16 to 256 px, every entry
PNG-compressed, like icons/icon.ico). The launcher and the installers read these files by name only. Needs
rsvg-convert.
"""
import os, struct, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'launcher/src-tauri/icons/filetypes')
PNG_SIZES = (16, 24, 32, 48, 64, 128, 256, 512)
ICO_SIZES = (16, 24, 32, 48, 64, 128, 256)
SMALL_MAX = 32

INK='#1e1612'; EDGE='#5e4a3e'; EMBER='#ff7a1a'; GOLD='#ffc44d'; PIN='#f29a3f'
BACK1='#2a201a'; BACK2='#352a22'
def page(x0,y0,x1,y1,fold,r,fill,sw,fold_fill=EMBER):
    # page body with a cut top-right corner, rounded other corners
    body=(f'<path d="M{x0+r} {y0}H{x1-fold}L{x1} {y0+fold}V{y1-r}Q{x1} {y1} {x1-r} {y1}H{x0+r}Q{x0} {y1} {x0} {y1-r}V{y0+r}Q{x0} {y0} {x0+r} {y0}Z" '
          f'fill="{fill}" stroke="{EDGE}" stroke-width="{sw}" stroke-linejoin="round"/>')
    fr=fold*0.22
    flap=(f'<path d="M{x1-fold} {y0}L{x1} {y0+fold}H{x1-fold+fr}Q{x1-fold} {y0+fold} {x1-fold} {y0+fold-fr}Z" '
          f'fill="{fold_fill}" stroke="{EDGE}" stroke-width="{sw*0.5}" stroke-linejoin="round"/>')
    return body+flap
def connector(cx,top,w,h,n,r):
    x0=cx-w/2; gap=w*0.09; tab=(w-gap*(n-1))/n; s=''
    s+=f'<path d="M{x0} {top}H{x0+w}V{top+h-r}Q{x0+w} {top+h} {x0+w-r} {top+h}H{x0+r}Q{x0} {top+h} {x0} {top+h-r}Z" fill="{INK}"/>'
    for i in range(n):
        tx=x0+i*(tab+gap); rr=r if i in (0,n-1) else 0
        if i==0: d=f'M{tx} {top}H{tx+tab}V{top+h}H{tx+rr}Q{tx} {top+h} {tx} {top+h-rr}Z'
        elif i==n-1: d=f'M{tx} {top}H{tx+tab}V{top+h-rr}Q{tx+tab} {top+h} {tx+tab-rr} {top+h}H{tx}Z'
        else: d=f'M{tx} {top}H{tx+tab}V{top+h}H{tx}Z'
        s+=f'<path d="{d}" fill="{PIN}"/>'
    return s
def blocks(cx,cy,sz,gap,lift,shift,rad):
    # 2x2 grid; top-right square lifted out in gold
    gx=cx-(2*sz+gap)/2; gy=cy-(2*sz+gap)/2; s=''
    for (i,j,c,dx,dy) in ((0,0,EMBER,0,0),(0,1,EMBER,0,0),(1,1,EMBER,0,0),(1,0,GOLD,shift,-lift)):
        x=gx+i*(sz+gap)+dx; y=gy+j*(sz+gap)+dy
        s+=f'<rect x="{x:.1f}" y="{y:.1f}" width="{sz}" height="{sz}" rx="{rad}" fill="{c}"/>'
    return s
def sheet(x0,y0,x1,y1,r,fill,sw):
    return f'<rect x="{x0}" y="{y0}" width="{x1-x0}" height="{y1-y0}" rx="{r}" fill="{fill}" stroke="{EDGE}" stroke-width="{sw}"/>'
# the owner's pick (2026-12-06): plain back sheets for the modpack; PLAIN=0 draws them as folded pages
PLAIN=os.environ.get('PLAIN','1')=='1'
def back(x0,y0,x1,y1,fold,r,fill,sw,ff):
    return sheet(x0,y0,x1,y1,r,fill,sw) if PLAIN else page(x0,y0,x1,y1,fold,r,fill,sw,fold_fill=ff)
def mod_icon(small):
    if small:  # 16-32 px: thick edges, bigger blocks, 3 pins
        x0,y0,x1,y1=150,40,874,850; sw=56; fold=230; r=80
        s=connector(512,y1-20,430,150,3,40)+page(x0,y0,x1,y1,fold,r,INK,sw)
        s+=blocks(492,520,170,44,96,40,10)
    else:
        x0,y0,x1,y1=196,64,828,872; sw=18; fold=172; r=52
        s=connector(512,y1-8,372,84,4,18)+page(x0,y0,x1,y1,fold,r,INK,sw)
        s+=blocks(494,516,140,30,84,34,6)
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">{s}</svg>'
def pack_icon(small):
    if small:  # 2 sheets: one behind, offset up-right
        dx,dy=120,-100; x0,y0,x1,y1=90,150,790,880; sw=52; fold=210; r=76
        s=back(x0+dx,y0+dy,x1+dx,y1+dy,fold,r,BACK2,sw,'#c85f16')
        s+=connector((x0+x1)/2,y1-20,400,130,3,36)+page(x0,y0,x1,y1,fold,r,INK,sw)
        s+=blocks((x0+x1)/2-12,(y0+y1)/2+22,158,40,90,36,10)
    else:  # 3 sheets fanned up-right, back ones darker-toned with muted folds
        dx,dy=78,-62; x0,y0,x1,y1=130,190,690,900; sw=18; fold=150; r=48
        s=back(x0+2*dx,y0+2*dy,x1+2*dx,y1+2*dy,fold,r,BACK2,sw,'#b4561a')
        s+=back(x0+dx,y0+dy,x1+dx,y1+dy,fold,r,BACK1,sw,'#d8661a')
        s+=connector((x0+x1)/2,y1-8,330,76,4,16)+page(x0,y0,x1,y1,fold,r,INK,sw)
        s+=blocks((x0+x1)/2-12,(y0+y1)/2+26,124,26,74,30,6)
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">{s}</svg>'


def render(svg_path, size):
    return subprocess.run(['rsvg-convert', '-w', str(size), '-h', str(size), svg_path], check=True, capture_output=True).stdout


def ico(pngs):
    """An .ico whose every entry is a PNG (Windows Vista and later read them at any size)."""
    head = struct.pack('<HHH', 0, 1, len(pngs))
    off = 6 + 16 * len(pngs)
    ents = b''
    for b in pngs:
        w, h = struct.unpack('>II', b[16:24])
        ents += struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(b), off)
        off += len(b)
    return head + ents + b''.join(pngs)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, fn in (('kiln-mod', mod_icon), ('kiln-pack', pack_icon)):
        src = {}
        for small in (False, True):
            p = os.path.join(HERE, f'{name}{"-small" if small else ""}.svg')
            with open(p, 'w') as f:
                f.write(fn(small))
            src[small] = p
        pngs = {s: render(src[s <= SMALL_MAX], s) for s in sorted(set(PNG_SIZES) | set(ICO_SIZES))}
        for s in PNG_SIZES:
            with open(os.path.join(OUT, f'{name}-{s}.png'), 'wb') as f:
                f.write(pngs[s])
        with open(os.path.join(OUT, f'{name}.svg'), 'w') as f:
            f.write(fn(False))
        with open(os.path.join(OUT, f'{name}.ico'), 'wb') as f:
            f.write(ico([pngs[s] for s in ICO_SIZES]))
    print('->', OUT)


if __name__ == '__main__':
    main()
