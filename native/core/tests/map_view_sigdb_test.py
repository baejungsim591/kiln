#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks of kiln.map's sigdb definitions (sigdb/symbols/client.d/map-view.json, GitHub issue 154); no game process.

1. Every sigdb name ui_map.cpp reads is gated by feature map.view (or map.view.clip for the clip mid).
2. With the client exe (KILN_CLIENT_EXE, else the read-only copy of client 26430625 under
   /mnt/Dongus/kiln-wave/sfi/out/binaries; read as a file, never run; never the installed game): both features
   resolve; on 26430625 (5d9ef2f1) the symbols and offsets are the qualified ones, and the static anchors the capture
   relies on hold:
   - MapCanvasDraw (0xd7c690) has one caller, MapCanvas (0xc36070), which calls it with the scope it opened as
     "mapScaled" (UiScopeOpen with that name and its FNV-1a 64 hash) and the view block (r13);
   - before the call mapScaled is placed at minus the view's pan and sized zoom * size (x) and zoom * size + 4 (z);
   - UiScopeOpen keeps the new node at scope + 8; UiNodeRect is lea rax,[rcx+0x114]; ret;
   - the game's world point under its cursor is x = cursor * 2^32, z = (cursor + 4 - size + 4) * -1 * 2^32 (MapCanvas);
   - MapCanvas runs inside "MapCenteringFrame", opened at rsp + map/centering.scope right before the mid;
   - the map menu (0xc2e190) is the only caller of MapCanvas, and the in-game menu (0xbe87d0) the only caller of it;
   - the map's own context menu ("ContextMenuWindow" through 0xb7bab0) is built from input actions (0xd1dc50).
   A changed byte in a pattern turns the feature off, except in MapCanvasDraw's own: map.layers' patterns (0.2.0-dev.32.26)
   name that function and the scope node too, so the feature stays on there and goes off only with its witnesses lost.
"""
import copy
import hashlib
import os
import re
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sides import compose  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

checks = 0


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def fnv64(s):
    h = 0xcbf29ce484222325
    for b in s.encode():
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


parts = {name: doc for name, doc, _ in compose('client')}
doc = parts['map-view.json']
view = doc['features']['map.view']
clip = doc['features']['map.view.clip']
code = (root / 'native/core/src/services/ui_map.cpp').read_text()
used = set(re.findall(r'"((?:ui|map)/[A-Za-z0-9_.]+)"', code)) - {'ui.map/MapCanvasDraw', 'ui.map/MapCenteringOpen',
                                                                     'ui.map/GameUiFrame'}
used = {u for u in used if not u.startswith('ui.map/')}
gated = set(view['symbols']) | set(view['constants'])
clip_gated = set(clip['symbols']) | set(clip['constants'])
# kiln.map v2's control (map-control.json, GitHub issue 178; centre and zoom: map-178-center) reads the names its own
# features gate
ctl_doc = parts['map-control.json']
ctl_gated = set()
for f in ('map.close', 'map.tabs', 'map.open', 'map.center', 'map.zoom'):
    ctl_gated |= set(ctl_doc['features'][f]['symbols']) | set(ctl_doc['features'][f]['constants'])
# the hover read (map-hover.json, ge-map-bits, 0.2.0-dev.32.12) reads the names map.hover gates
hover = parts['map-hover.json']['features']['map.hover']
ctl_gated |= set(hover['symbols']) | set(hover['constants'])
# the one name no feature gates: the node's parent pointer, read when sigdb has it (review-map-layers-draw; no build has it yet,
# so the layers clip to the window), absent today
optional = {'ui/node.parent'}
check(used and used - optional <= gated | clip_gated | ctl_gated, f'ui_map.cpp reads only gated names ({sorted(used)})')
check(optional <= used and not (optional & (gated | clip_gated | ctl_gated)),
      'ui/node.parent is read as an optional constant, gated by no feature')
check({'ui/MapCenteringOpen', 'map/centering.scope'} <= clip_gated and not ({'ui/MapCenteringOpen', 'map/centering.scope'} & gated),
      'the clip mid and its stack offset are gated by map.view.clip alone')
check('map.view' in (root / 'native/core/src/services/ui_values.cpp').read_text(), 'map.view is the row of kListMap')

# the read-only measured copy, never the installed game (whose folder belongs to the player and may be another build)
exe = Path(os.environ.get('KILN_CLIENT_EXE') or
           '/mnt/Dongus/kiln-wave/sfi/out/binaries/client-26430625/enshrouded.exe')
if not exe.is_file():
    print(f'map view sigdb: {checks} passed; no client exe ({exe}; set KILN_CLIENT_EXE), resolve checks skipped')
    sys.exit(0)
raw = exe.read_bytes()
if hashlib.sha256(raw).hexdigest() != '5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77':
    print(f'map view sigdb: {checks} passed; the installed client is not 26430625, anchor checks skipped')
    sys.exit(0)
image = Image(exe)
img = image.img

# the definitions as the core resolves them: the whole composed client set (map-view.json takes ui.json's GameUiFrame
# and sys constants and ui-popups.json's UiNodeRect and node rect)
test_doc = {'symbols': {}, 'constants': {}, 'features': {}}
for d in parts.values():
    for k in ('symbols', 'constants', 'features'):
        test_doc[k].update(copy.deepcopy(d.get(k, {})))
found, consts, feats = Resolver(image, copy.deepcopy(test_doc)).run()
check(feats['map.view'] and feats['map.view.clip'], 'features map.view and map.view.clip resolve on 26430625')
rva = {n: found[n]['rva'] for n in ('ui/UiScopeOpen', 'ui/MapCanvasDraw', 'ui/MapCenteringOpen', 'ui/UiNodeRect')}
check(rva['ui/UiScopeOpen'] == 0xa3cb10, 'ui/UiScopeOpen = 0xa3cb10 (EMF 0.6.9 names the same RVA for 1287369)')
check(rva['ui/MapCanvasDraw'] == 0xd7c690, 'ui/MapCanvasDraw = 0xd7c690')
check(rva['ui/MapCenteringOpen'] == 0xc2ecad, 'ui/MapCenteringOpen = 0xc2ecad (right after the call that opens it)')
vals = {n: consts[n]['value'] for n in ('ui/scope.node', 'map/view.zoom', 'map/view.size', 'map/view.pan',
                                        'map/view.cursor', 'map/centering.scope', 'ui/node.rect')}
check(vals == {'ui/scope.node': 8, 'map/view.zoom': 0x10, 'map/view.size': 0x38, 'map/view.pan': 0x1f8,
               'map/view.cursor': 0x28, 'map/centering.scope': 0x58, 'ui/node.rect': 0x114},
      'scope node 8, zoom 0x10, size 0x38, pan 0x1f8, cursor 0x28, MapCenteringFrame at rsp+0x58, node rect 0x114')


def rel(at):
    return at + 5 + struct.unpack_from('<i', img, at + 1)[0]


def calls_to(target):
    out, i = [], image.text_va
    hi = image.text_va + len(image.text)
    while True:
        i = img.find(b'\xe8', i, hi)
        if i < 0:
            return out
        if rel(i) == target:
            out.append(i)
        i += 1


def name_at(lea):  # lea rax,[rip+d32] of a scope name
    return img[lea + 7 + struct.unpack_from('<i', img, lea + 3)[0]:].split(b'\0')[0].decode()


# UiScopeOpen: scope[1] = the node 0x11c4c60 returns (mov [rdi+8],rax with rdi = the scope)
check(img[0xa3cb21:0xa3cb24] == bytes.fromhex('488BF9') and rel(0xa3cb45) == 0x11c4c60 and
      img[0xa3cb4d:0xa3cb51] == bytes.fromhex('48894708'), 'UiScopeOpen keeps the scope\'s node at +8')
check(img[rva['ui/UiNodeRect']:rva['ui/UiNodeRect'] + 8] == bytes.fromhex('488D8114010000C3'), 'UiNodeRect is lea rax,[rcx+0x114]; ret')
# MapCanvasDraw: one caller, in MapCanvas, with mapScaled's scope and the view block
callers = calls_to(0xd7c690)
check(callers == [0xc36410], 'MapCanvasDraw has one caller (0xc36410)')
check(img[0xc36406:0xc36410] == bytes.fromhex('498BD5488D8D50010000'), 'it passes rdx = r13 (the view) and rcx = rbp+0x150')
check(img[0xc3639e:0xc363a8] == b'\x48\xb8' + struct.pack('<Q', fnv64('mapScaled')) and name_at(0xc36384) == 'mapScaled' and
      img[0xc363a8:0xc363af] == bytes.fromhex('488D8D50010000') and rel(0xc363b4) == 0xa3cb10,
      'the scope at rbp+0x150 is opened as "mapScaled" (UiScopeOpen with its FNV-1a 64 hash)')
check(img[0xc363b9:0xc363c2] == bytes.fromhex('F3410F1085F8010000') and img[0xc363c2:0xc363cb] == bytes.fromhex('F3410F108DFC010000') and
      img[0xc363cb:0xc363ce] == bytes.fromhex('0F5705') and rel(0xc363e8) == 0x11cf200,
      'mapScaled is placed at minus the view\'s pan (+0x1f8, +0x1fc) through 0x11cf200')
check(img[0xc36300:0xc36306] == bytes.fromhex('F3450F105D10') and img[0xc36316:0xc3631c] == bytes.fromhex('F3450F596D38') and
      img[0xc3632b:0xc36331] == bytes.fromhex('F3450F595D3C') and img[0xc363f4:0xc363fc] == bytes.fromhex('410F28C5410F14C3') and
      rel(0xc36401) == 0x11cee50, 'and sized zoom * size x (xmm13), zoom * size z (xmm11) through 0x11cee50')
pivot = [a for a in range(0xc362c0, 0xc36320) if img[a:a + 3] == bytes.fromhex('488D05') and name_at(a) == 'mouseZoomPivot']
check(len(pivot) == 1 and img[0xc3631c:0xc36326] == b'\x48\xb8' + struct.pack('<Q', fnv64('mouseZoomPivot')) and
      rel(0xc3633a) == 0xa3cb10, 'mapScaled\'s parent is "mouseZoomPivot", opened just before')
# the game's world point under the cursor: x = cursor.x * 2^32, z = (cursor.y - size.y) * -1 * 2^32
c4f800000 = struct.unpack('<f', bytes.fromhex('0000804F'))[0]
check(img[0xc36441:0xc3644d] == bytes.fromhex('F3410F107528F3410F107D2C') and
      img[0xc36497:0xc3649d] == bytes.fromhex('F3410F5C453C'), 'the mouse cursor is view+0x28/+0x2c, z from size+4 - y')
m1 = 0xc364a5 + 8 + struct.unpack_from('<i', img, 0xc364a5 + 4)[0]
mneg = 0xc3649d + 8 + struct.unpack_from('<i', img, 0xc3649d + 4)[0]
check(struct.unpack_from('<f', img, m1)[0] == c4f800000 and struct.unpack_from('<f', img, mneg)[0] == -1.0,
      'the game stores z = (y - depth) * -1 * 2^32 (32.32 metres) and x = cursor.x * 2^32')
# MapCanvas inside MapCenteringFrame, opened at rsp+0x58
check(img[0xc2ec94:0xc2ec9e] == b'\x48\xb8' + struct.pack('<Q', fnv64('MapCenteringFrame')) and
      name_at(0xc2ec7a) == 'MapCenteringFrame' and img[0xc2ec9e:0xc2eca3] == bytes.fromhex('488D4C2458') and
      rel(0xc2eca8) == 0xa3cb10, 'MapCenteringFrame is opened at rsp+0x58 right before the mid')
check(rel(0xc2ece9) == 0xc36070 and img[0xc2ecee:0xc2ecf3] == bytes.fromhex('488D4C2458') and rel(0xc2ecf3) == 0xa40080,
      'MapCanvas runs inside it, and it is closed (0xa40080) right after')
check(calls_to(0xc36070) == [0xc2ece9] and calls_to(0xc2e190) == [0xbe93d5],
      'the map menu (0xc2e190) is the only caller of MapCanvas; the in-game menu calls the map menu once')
# the map's own context menu: input actions (0xd1dc50) drawn by the shared item-menu window 0xb7bab0
check(rel(0xb7bb09) == 0xb1c880, '0xb7bab0 draws through PopupWindowBegin ("ContextMenuWindow")')
cm = [c for c in calls_to(0xb7bab0) if 0xc2fb40 <= c < 0xc2fb40 + 0x1000]
check(len(cm) == 1 and calls_to(0xd1dc50) and any(0xc2fb40 <= c < cm[0] for c in calls_to(0xd1dc50)),
      'the map\'s input handler (0xc2fb40) builds its context actions (0xd1dc50) and draws them through 0xb7bab0')


def resolve_with_flipped(*at, put=None):
    altered = copy.copy(image)
    b = bytearray(img)
    for a in at:
        b[a] ^= 0x01
    for a, v in (put or {}).items():
        b[a:a + len(v)] = v
    altered.img = bytes(b)
    return Resolver(altered, copy.deepcopy(test_doc)).run()


scope_votes = int(consts['ui/scope.node']['source'].split()[0])


# MapCanvasDraw's own pattern (0xd7c690) is not the only witness of the function or of the scope node since map.layers
# (8d51bfa3): the one call of it in MapCanvas (0xc36410) is matched by ui/MapCanvasDrawReturn and by the two probes above,
# which vote its address, and ui/DrawImageSubUv votes ui/scope.node. A changed byte in that pattern alone is therefore
# not a reason to turn map.view off (the resolver, like the core's promote_symbol_votes, names the same address and
# value): the feature stays on, with the same function and offset.
syms, consts, feats = resolve_with_flipped(0xd7c690 + 1)
check(feats['map.view'] and syms['ui/MapCanvasDraw']['rva'] == 0xd7c690 and syms['ui/MapCanvasDraw']['source'].startswith('captured by ') and
      consts['ui/scope.node']['value'] == 8 and consts['ui/scope.node']['source'] == f'{scope_votes - 1} captures agree',
      'a changed byte at 0xd7c691 leaves map.view on: the call sites name ui/MapCanvasDraw (0xd7c690) and DrawImageSubUv votes '
      'the scope node (its own vote gone)')
# with the function's pattern and its one call both changed nothing names ui/MapCanvasDraw: the feature goes off
syms, consts, feats = resolve_with_flipped(0xd7c690 + 1, 0xc36410)
check(not syms['ui/MapCanvasDraw']['ok'] and not feats['map.view'], 'changed bytes at 0xd7c691 and at its call (0xc36410) turn map.view off')
# the witnesses agree with MapCanvasDraw's pattern or the feature goes off: a game whose code moved under one of them is
# not taken on the other's word (sigdb.cpp promote_symbol_votes / finalize_constants, sigdb_check.py Resolver.run)
d = found['ui/DrawImageSubUv']['rva']
check(img[d:d + 8] == bytes.fromhex('4883ec48488b4108'), 'DrawImageSubUv reads the scope node at [rcx+8] (0x%x + 7)' % d)
syms, consts, feats = resolve_with_flipped(put={d + 7: b'\x10'})
check(syms['ui/MapCanvasDraw']['ok'] and not consts['ui/scope.node']['ok'] and
      consts['ui/scope.node']['error'].startswith('captures disagree') and not feats['map.view'] and not feats['map.view.clip'],
      'DrawImageSubUv reading the scope node at another offset (0x10) turns map.view and map.view.clip off')
check(img[0xc36410] == 0xe8 and 0xc36415 + struct.unpack_from('<i', img, 0xc36411)[0] == 0xd7c690,
      'MapCanvas calls MapCanvasDraw at 0xc36410')
syms, consts, feats = resolve_with_flipped(put={0xc36411: struct.pack('<i', 0xd7c691 - 0xc36415)})
check(not syms['ui/MapCanvasDraw']['ok'] and 'vs captured 0xd7c691' in syms['ui/MapCanvasDraw']['error'] and
      not feats['map.view'] and not feats['map.view.clip'],
      'a call at 0xc36410 that names another function (0xd7c691) turns map.view and map.view.clip off')

# a changed byte in each other pattern turns its feature off
for at, feature in ((0xc363b9 + 4, 'map.view'), (0xc36316 + 1, 'map.view'), (0xc2ec9e + 1, 'map.view.clip')):
    check(not resolve_with_flipped(at)[2][feature], f'a changed byte at {at:#x} turns {feature} off')
print(f'map view sigdb: {checks} passed, 0 failed')
