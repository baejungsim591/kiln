#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Static proofs of kiln.ui.native_image's game sites (sigdb/symbols/client.d/native-images.json, feature
ui.native_images, kiln#184) on explicit read-only client exes; nothing is run and no file is changed.

    python3 -I native/services/ui/tests/native_images_sigdb_test.py [client.exe ...]

Without arguments it takes KILN_CLIENT_EXE and the measured clients under /mnt/Dongus/kiln-wave/sfi/out/binaries
(26430625, 27054636, 27063612, 27093864) when they exist; a missing exe is skipped, and with none the test only checks
the file's own shape. Per exe:
  1. the composed client set resolves ui.native_images; each pattern of native-images.json matches exactly once; the
     build is in the feature's qualification and its measured constants are this exe's;
  2. the values the design read: the registry's pool +0x35360, bind count +0x35304, bind base +0x35300, its owner +0x10;
     the UI context's draw list +0x6ce0, kind +8 = 4, node -> ui +0x50, ui -> ctx +0x18; the upload heap +0x5d8
     (+0x5d0 on 26430625) and its limit +0x10;
  3. every function Kiln calls or links starts where its pattern does (the exception directory's function starts, or a
     leaf with no unwind entry right after padding or a ret):
     ImageUpload, UploadHeapAlloc, UiImageRegister, BindImage, UiImageUnregister, UiRegistryDestroy (whose first
     instruction is the 5-byte `mov [rsp+8], rbx` the entry link moves), DrawImageSubUv;
  4. the UiImageBind pin lies in UiImageRegister and its call targets ui/BindImage;
  5. ImageUpload's call at +0xaf targets render/UploadHeapAlloc;
  6. the usage translation (bit 0x02 -> VK_IMAGE_USAGE_TRANSFER_DST, 0x04 -> SAMPLED) has one site inside
     preview/VulkanCreateTexture, so usage ui/image.usage_tile (0x46) makes an image Upload can write.
"""
import copy
import hashlib
import json
import os
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sides import compose  # noqa: E402
from sigdb_check import Resolver, parse  # noqa: E402

BIN = Path('/mnt/Dongus/kiln-wave/sfi/out/binaries')
KNOWN = {'5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77': 26430625,
         '9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c': 27054636,
         '20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d': 27063612,
         '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': 27093864}
EXPECT = {'ui/registry.pool': 0x35360, 'ui/registry.bind_count': 0x35304, 'ui/registry.bind_base': 0x35300,
          'ui/registry.owner': 0x10, 'ui/ctx.draw_list': 0x6ce0, 'ui/ctx.kind': 8, 'ui/ctx.kind_draw': 4,
          'ui/node.ui': 0x50, 'ui/ui.ctx': 0x18, 'ui/scope.node': 8, 'render/heap.limit': 0x10,
          'ui/image.format_rgba8': 0x25, 'ui/image.usage_tile': 0x46}
USAGE_PIN = '8B D1 83 CA 02 41 F6 C0 02 0F 44 D1 8B CA 83 C9 04 41 F6 C0 04 0F 44 CA'
checks = 0


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def pdata(img_bytes, image):
    """the exception directory's functions (begin, end, unwind), sorted"""
    pe = struct.unpack_from('<I', img_bytes, 0x3C)[0]
    rva, size = struct.unpack_from('<II', img_bytes, pe + 24 + 112 + 3 * 8)
    out = []
    for i in range(0, size, 12):
        b, e, u = struct.unpack_from('<III', image.img, rva + i)
        if b and e > b:
            out.append((b, e, u))
    return sorted(out)


def root_of(funcs, img, rva):
    """the function a code address belongs to, through chained unwind info to its primary entry"""
    f = next((f for f in funcs if f[0] <= rva < f[1]), None)
    for _ in range(20):
        if not f or not (img[f[2]] >> 3) & 4:
            return f
        cnt = img[f[2] + 2]
        beg = struct.unpack_from('<I', img, f[2] + 4 + ((cnt + 1) & ~1) * 2)[0]
        f = next((g for g in funcs if g[0] <= beg < g[1]), None)
    return f


def matches(image, pattern):
    rx, _, _ = parse(pattern)
    out, i, hi = [], image.text_va, image.text_va + len(image.text)
    while True:
        m = rx.search(image.img, i, hi)
        if not m:
            return out
        out.append(m.start())
        i = m.start() + 1


def call_target(img, at):
    return at + 5 + struct.unpack_from('<i', img, at + 1)[0] if img[at] == 0xE8 else None


def shape(ni):
    feat = ni['features']['ui.native_images']
    q = feat['qualification']
    check(q['side'] == 'client' and q['level'] == 'static' and {b['steam_build'] for b in q['builds']} == set(KNOWN.values()),
          'ui.native_images is qualified static on the 4 measured clients')
    check(all(set(b['constants']) <= set(feat['constants']) for b in q['builds']),
          'the qualification measures only the feature\'s own constants')
    names = set(ni['symbols']) | set(ni['constants'])
    check(all(n in names or n.startswith(('preview/', 'ui/scope.', 'render/renderer.')) for n in feat['symbols'] + feat['constants']),
          'every feature name is native-images.json\'s or an existing preview/, ui/scope. or render/renderer. name')
    for b in q['builds']:
        heap = 0x5d0 if b['steam_build'] == 26430625 else 0x5d8
        check(b['constants']['render/device.upload_heap'] == heap and
              all(b['constants'][n] == v for n, v in EXPECT.items() if n in b['constants']),
              f'{b["steam_build"]}: the qualified values are the design\'s')


def run(exe, ni):
    raw = Path(exe).read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    build = KNOWN.get(sha)
    if not build:
        print(f'native images sigdb: {exe} is not a measured client ({sha[:8]}): skipped')
        return
    print(f'---- client {build} ({sha[:8]})')
    image = Image(exe)
    img = image.img
    funcs = pdata(raw, image)
    parts = {name: doc for name, doc, _ in compose('client')}
    doc = {'symbols': {}, 'constants': {}, 'features': {}}
    for d in parts.values():
        for k in ('symbols', 'constants', 'features'):
            doc[k].update(copy.deepcopy(d.get(k, {})))
    found, consts, feats = Resolver(image, copy.deepcopy(doc)).run()
    check(bool(feats.get('ui.native_images')), f'{build}: ui.native_images resolves')

    # 1. uniqueness, qualification
    for name, sym in ni['symbols'].items():
        for st in sym['find']:
            hits = matches(image, st['pattern'])
            check(len(hits) == 1, f'{build}: {name}\'s pattern matches exactly once ({len(hits)})')
    feat = ni['features']['ui.native_images']
    row = next((b for b in feat['qualification']['builds'] if b['exe_sha256'] == sha), None)
    check(row is not None and row['steam_build'] == build, f'{build}: ui.native_images is qualified for this build')
    c = {n: consts[n]['value'] for n in feat['constants']}
    check(all(c[n] == v for n, v in row['constants'].items()), f'{build}: the measured constants are this exe\'s')

    # 2. the design's values
    heap = 0x5d0 if build == 26430625 else 0x5d8
    check(c['render/device.upload_heap'] == heap, f'{build}: the device\'s upload heap is at +{heap:#x}')
    for n, v in EXPECT.items():
        check(c[n] == v, f'{build}: {n} = {v:#x}')

    # 3. function starts
    rva = {n: found[n]['rva'] for n in ('ui/ImageUpload', 'render/UploadHeapAlloc', 'ui/UiImageRegister', 'ui/BindImage',
                                       'ui/UiImageUnregister', 'ui/UiRegistryDestroy', 'preview/VulkanCreateTexture')}
    for n in ('@ui/DrawImageSubUv.path', '@ui/UiImageBind'):  # a pin's place is its (one) match
        rva[n] = matches(image, ni['symbols'][n]['find'][0]['pattern'])[0]
    for n in ('ui/ImageUpload', 'render/UploadHeapAlloc', 'ui/UiImageRegister', 'ui/BindImage', 'ui/UiImageUnregister',
              'ui/UiRegistryDestroy', '@ui/DrawImageSubUv.path'):
        f = root_of(funcs, img, rva[n])
        # a leaf with no unwind info (no pdata entry) starts right after padding or a ret
        leaf = f is None and img[rva[n] - 1] in (0xCC, 0xC3, 0x90)
        check((f is not None and f[0] == rva[n]) or leaf,
              f'{build}: {n} ({rva[n]:#x}) is a function\'s start{" (a leaf: no unwind entry)" if leaf else ""}')
    d = rva['ui/UiRegistryDestroy']
    check(bytes(img[d:d + 5]) == bytes.fromhex('48895C2408'),
          f'{build}: ui/UiRegistryDestroy starts with the whole 5-byte mov [rsp+8], rbx (the entry link\'s jump)')

    # 4. the bind pin
    pin = rva['@ui/UiImageBind']
    check(root_of(funcs, img, pin)[0] == rva['ui/UiImageRegister'], f'{build}: @ui/UiImageBind ({pin:#x}) is in UiImageRegister')
    check(call_target(img, pin + 0x1e) == rva['ui/BindImage'], f'{build}: UiImageRegister\'s bind calls ui/BindImage')

    # 5. Upload's staging memory
    up = rva['ui/ImageUpload']
    check(call_target(img, up + 0xaf) == rva['render/UploadHeapAlloc'],
          f'{build}: ui/ImageUpload+0xaf calls render/UploadHeapAlloc')

    # 6. the usage byte's translation inside VulkanCreateTexture
    vct = rva['preview/VulkanCreateTexture']  # its chunks: the unwind chain leads each back to the function's start
    inside = [a for a in matches(image, USAGE_PIN) if (root_of(funcs, img, a) or (0,))[0] == vct]
    check(len(inside) == 1, f'{build}: preview/VulkanCreateTexture translates usage bit 0x02 to TRANSFER_DST ({len(inside)} site)')


def main():
    ni = json.loads((ROOT / 'sigdb/symbols/client.d/native-images.json').read_text())
    shape(ni)
    exes = sys.argv[1:]
    if not exes:
        env = os.environ.get('KILN_CLIENT_EXE')
        exes = [env] if env else []
        for build in sorted(KNOWN.values()):
            p = BIN / f'client-{build}' / 'enshrouded.exe'
            if p.exists() and str(p) not in exes:
                exes.append(str(p))
    if not exes:
        print(f'native images sigdb: {checks} checks passed (no client exe here: the shape only)')
        return
    for exe in exes:
        run(exe, ni)
    print(f'native images sigdb: {checks} checks passed')


if __name__ == '__main__':
    main()
