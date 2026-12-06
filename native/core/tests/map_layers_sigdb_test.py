#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Static proofs of kiln.map v4's map layers (sigdb/symbols/client.d/map-layers.json, kiln#184 lane b) on explicit
read-only client exes; nothing is run and no file is changed.

    python3 -I native/core/tests/map_layers_sigdb_test.py [client.exe ...]

Without arguments it takes KILN_CLIENT_EXE and the measured clients under /mnt/Dongus/kiln-wave/sfi/out/binaries
when they exist (a missing exe is skipped). Always (no exe needed): every sigdb name ui_map_layers.cpp reads is gated by
map.layers; map-layers.json declares neither kiln-ui's ui/GetUiDrawList nor ui/ctx.draw_list (it only captures the
latter) nor map.view's ui/scope.node; map.layers is qualified on the 4 clients with the same measured values. Per exe
(only map-view.json and map-layers.json are resolved, so it takes seconds):
  1. map.layers resolves; each pattern of map-layers.json matches exactly once (the scoped probe inside its scope); the
     build is in the qualification and its measured constants are this exe's;
  2. the pins' call targets: MapCanvasDrawReturn calls ui/MapCanvasDraw then ui/SubLayerPush, MapFogLayer calls
     ui/SubLayerPop; terrain < below_fog < fog < icons are 0x80, 0x81, 0x82, 0x83; ui/scope.node is 8;
  3. MapCanvasDraw has one caller (MapCanvas) and MapCanvas one caller (the map menu): the link Kiln draws from is the
     map's only draw, and the return pin is inside that caller;
  4. SubLayerPush, SubLayerPop and DrawImageSubUv are function starts; DrawImageSubUv's prologue is the draw gate
     (widget + 8 -> + 0x50 -> + 0x18 = the UI context; kind at + 8 == 4; the draw list at + 0x6ce0 handed on unchecked);
     SubLayerPop's body is the tail jump on the global UI's context that never reads its argument.
"""
import copy
import hashlib
import importlib.util
import os
import re
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sides import compose  # noqa: E402
from sigdb_check import Resolver, parse  # noqa: E402

spec = importlib.util.spec_from_file_location('mct', Path(__file__).with_name('map_control_sigdb_test.py'))
BIN = Path('/mnt/Dongus/kiln-wave/sfi/out/binaries')
KNOWN = {'5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77': 26430625,
         '9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c': 27054636,
         '20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d': 27063612,
         '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': 27093864}
MEASURED = {'map/layer.terrain': 0x80, 'map/layer.below_fog': 0x81, 'map/layer.fog': 0x82, 'map/layer.icons': 0x83,
            'ui/scope.node': 8, 'ui/node.owner': 0x50, 'ui/owner.ctx': 0x18, 'ui/ctx.kind': 8, 'ui/ctx.kind_draw': 4,
            'ui/ctx.draw_list': 0x6ce0}
checks = 0


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def helpers():
    """pdata, root_of, chunks and calls_to of map_control_sigdb_test.py (its module runs on import only with exes)"""
    src = Path(spec.origin).read_text()
    ns = {'struct': struct}
    for name in ('pdata', 'root_of', 'chunks', 'calls_to'):
        m = re.search(rf'^def {name}\(.*?(?=^def |^exes = )', src, re.S | re.M)
        exec(m.group(0), ns)  # noqa: S102 - the repo's own test helpers
    return ns


parts = {name: doc for name, doc, _ in compose('client')}
lay = parts['map-layers.json']
view = parts['map-view.json']
feat = lay['features']['map.layers']
code = (ROOT / 'native/core/src/services/ui_map_layers.cpp').read_text()
used = set(re.findall(r'"((?:map|ui)/[A-Za-z0-9_.]+)"', code))
gated = set(feat['symbols']) | set(feat['constants'])
check(used and used <= gated, f'ui_map_layers.cpp reads only names map.layers gates ({sorted(used)})')
declared = set(lay['symbols']) | set(lay.get('constants', {}))
check(not declared & {'ui/GetUiDrawList', 'ui/ctx.draw_list', 'ui/scope.node', 'ui/MapCanvasDraw'},
      'map-layers.json declares none of kiln-ui\'s or map.view\'s names (it only captures them)')
others = {n: d for n, d in parts.items() if n != 'map-layers.json'}
twice = sorted(n for n in declared for d in others.values() if n in d.get('symbols', {}) or n in d.get('constants', {}))
check(not twice, f'no name of map-layers.json is declared by another file ({twice})')
q = feat['qualification']
check(q['level'] == 'static' and sorted(b['steam_build'] for b in q['builds']) == sorted(KNOWN.values()) and
      all(b['exe_sha256'] in KNOWN and b['constants'] == MEASURED for b in q['builds']),
      'map.layers is qualified (static) on the 4 clients with the measured values')


def hits_of(image, pattern, lo=None, hi=None):
    rx, _, _ = parse(pattern)
    lo = image.text_va if lo is None else lo
    hi = image.text_va + len(image.text) if hi is None else hi
    out, i = [], lo
    while True:
        m = rx.search(image.img, i, hi)
        if not m:
            return out
        out.append(m.start())
        i = m.start() + 1


def call_target(img, at):
    return at + 5 + struct.unpack_from('<i', img, at + 1)[0] if img[at] == 0xE8 else None


def run(exe, h):
    raw = Path(exe).read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    build = KNOWN.get(sha)
    if not build:
        print(f'map layers sigdb: {exe} is not a measured client ({sha[:8]}): skipped')
        return
    print(f'---- client {build} ({sha[:8]})')
    image = Image(exe)
    img = image.img
    funcs = h['pdata'](raw, image)
    doc = {'symbols': {}, 'constants': {}, 'features': {}}
    for d in (view, lay):
        for k in ('symbols', 'constants'):
            doc[k].update(copy.deepcopy(d.get(k, {})))
    doc['features']['map.layers'] = copy.deepcopy({k: v for k, v in feat.items() if k != 'qualification'})
    found, consts, feats = Resolver(image, copy.deepcopy(doc)).run()
    check(feats.get('map.layers'), f'{build}: map.layers resolves')

    # 1. each pattern once; the qualification's values are this exe's
    for name, sym in lay['symbols'].items():
        for st in sym['find']:
            lo = hi = None
            if 'scope' in st:
                lo = found[st['scope']['symbol']]['rva']
                hi = lo + st['scope']['size'] + 64
            n = len(hits_of(image, st['pattern'], lo, hi))
            check(n == 1, f'{build}: {name}\'s pattern matches exactly once{" in its scope" if lo else ""} ({n})')
    b = next((b for b in q['builds'] if b['exe_sha256'] == sha), None)
    check(b is not None and b['steam_build'] == build, f'{build}: map.layers is qualified for this build')
    for n, v in b['constants'].items():
        check(consts[n]['ok'] if 'ok' in consts[n] else True, f'{build}: {n} resolves')
        check(consts[n]['value'] == v, f'{build}: the measured {n} = {v:#x} is this exe\'s')

    # 2. the call targets and the order of the sub-layers
    ret = hits_of(image, lay['symbols']['ui/MapCanvasDrawReturn']['find'][0]['pattern'])[0]
    draw, push, pop = (found[n]['rva'] for n in ('ui/MapCanvasDraw', 'ui/SubLayerPush', 'ui/SubLayerPop'))
    check(call_target(img, ret + 10) == draw, f'{build}: the return pin calls ui/MapCanvasDraw {draw:#x}')
    check(img[ret + 15] == 0xB2 and img[ret + 16] == consts['map/layer.below_fog']['value'] and
          call_target(img, ret + 24) == push,
          f'{build}: then mov dl, below_fog and the call of ui/SubLayerPush {push:#x}')
    fog = hits_of(image, lay['symbols']['ui/MapFogLayer']['find'][0]['pattern'])[0]
    check(call_target(img, fog + 7) == pop, f'{build}: the fog pin pops with ui/SubLayerPop {pop:#x}')
    c = {n: consts[n]['value'] for n in MEASURED}
    check(c['map/layer.terrain'] < c['map/layer.below_fog'] < c['map/layer.fog'] < c['map/layer.icons'] and
          (c['map/layer.terrain'], c['map/layer.below_fog'], c['map/layer.fog'], c['map/layer.icons']) ==
          (0x80, 0x81, 0x82, 0x83),
          f'{build}: terrain < below_fog < fog < icons (0x80, 0x81, 0x82, 0x83)')
    check(c['ui/scope.node'] == 8, f'{build}: ui/scope.node is 8 (the widget\'s node, as map.view reads it)')
    terrain = hits_of(image, lay['symbols']['ui/MapTerrainLayer']['find'][0]['pattern'])[0]
    draw_end = next((f[1] for f in funcs if f[0] == draw), None)
    chunks = h['chunks'](funcs, img, draw)
    check(any(b0 <= terrain < e0 for b0, e0, _ in chunks) and any(b0 <= fog < e0 for b0, e0, _ in chunks),
          f'{build}: the terrain and fog pins lie inside MapCanvasDraw ({draw:#x}..{draw_end:#x} and its chunks)')

    # 3. one draw of the map, from one place
    callers = h['calls_to'](image, draw)
    check(callers == [ret + 10], f'{build}: MapCanvasDraw has one caller, the return pin\'s call {[hex(x) for x in callers]}')
    canvas = h['root_of'](funcs, img, ret)[0]
    canvas_callers = h['calls_to'](image, canvas)
    check(len(canvas_callers) == 1, f'{build}: MapCanvas {canvas:#x} has one caller (the map menu) '
                                    f'{[hex(x) for x in canvas_callers]}')

    # 4. the three game functions Kiln calls
    for n in ('ui/SubLayerPush', 'ui/DrawImageSubUv'):
        rva = found[n]['rva']
        check(any(f[0] == rva for f in funcs), f'{build}: {n} {rva:#x} is a function start (its unwind entry)')
    # SubLayerPop is a leaf (a tail jump, no stack, so no unwind entry): a 16-byte aligned start after padding or a return
    check(pop % 16 == 0 and img[pop - 1] in (0xCC, 0xC3, 0x90) and not any(f[0] < pop < f[1] for f in funcs),
          f'{build}: ui/SubLayerPop {pop:#x} is a function start (aligned, after padding, inside no other function)')
    di = found['ui/DrawImageSubUv']['rva']
    want = bytes.fromhex('4883ec48 488b4108 488b4850 488b4918 4885c9 7436 83790804 7530 488b442478 0f57c0 488b89e06c0000')
    check(img[di:di + len(want)] == want, f'{build}: DrawImageSubUv\'s prologue is the draw gate '
                                          '([[[w+8]+0x50]+0x18], kind 4 at +8, the draw list at +0x6ce0 unchecked)')
    check(img[pop:pop + 3] == b'\x48\x8b\x0d' and img[pop + 7:pop + 11] == b'\x48\x8b\x49\x18' and img[pop + 11] == 0xE9,
          f'{build}: SubLayerPop is mov rcx, [UiGlobal]; mov rcx, [rcx + 0x18]; jmp (its argument never read)')
    check(img[push + 22:push + 28] == b'\x48\x8b\xf1\x0f\xb6\xfa', f'{build}: SubLayerPush keeps rcx and takes dl')


exes = sys.argv[1:] or [p for p in [os.environ.get('KILN_CLIENT_EXE')] +
                        [str(BIN / f'client-{b}/enshrouded.exe') for b in (26430625, 27054636, 27063612, 27093864)]
                        if p and Path(p).is_file()]
if not exes:
    print(f'map layers sigdb: {checks} passed; no client exe, the per-build checks skipped')
    sys.exit(0)
hs = helpers()
seen = set()
for exe in exes:
    if exe in seen:
        continue
    seen.add(exe)
    run(exe, hs)
print(f'map layers sigdb: {checks} passed, 0 failed')
