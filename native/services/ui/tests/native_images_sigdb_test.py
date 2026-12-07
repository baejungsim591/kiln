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
  7. ImageUpload's result: its largest store through its first argument (the result block the caller gives it) ends at
     or below Kiln's room for it, parsed from seh_upload in native_images.cpp (kiln#184: the first tile upload wrote 0x39
     bytes into a 24-byte buffer and smashed Kiln's stack); the recorded ui/upload.result_bytes is that extent rounded up
     to a qword; and Upload stores the three qwords Kiln reads (+0, +8, +0x10);
  8. ImageAllocate's result and the reference ImageRelease clears are 16 bytes (an ImageRef): no store goes further.
Before any exe, the store analysis of checks 7 and 8 runs on small hand-assembled functions (analyzer_cases).
"""
import bisect
import copy
import hashlib
import json
import os
import re
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from capstone import CS_AC_READ, CS_ARCH_X86, CS_MODE_64, CS_OP_MEM, CS_OP_REG, Cs  # noqa: E402
from capstone.x86_const import (X86_REG_R12, X86_REG_R13, X86_REG_R14, X86_REG_R15, X86_REG_RAX, X86_REG_RBP,  # noqa: E402
                                X86_REG_RBX, X86_REG_RCX, X86_REG_RDI, X86_REG_RDX, X86_REG_RSI)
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
          'ui/image.format_rgba8': 0x25, 'ui/image.usage_tile': 0x46, 'ui/upload.result_bytes': 0x40}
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


NATIVE_IMAGES_CPP = ROOT / 'native/services/ui/native_images.cpp'
ELEMENT = {'uint8_t': 1, 'uint16_t': 2, 'uint32_t': 4, 'uint64_t': 8}
CALLEE_SAVED = (X86_REG_RBX, X86_REG_RBP, X86_REG_RSI, X86_REG_RDI, X86_REG_R12, X86_REG_R13, X86_REG_R14, X86_REG_R15)
FAMILY = {'rcx': ('rcx', 'ecx', 'cx', 'cl', 'ch'), 'rdx': ('rdx', 'edx', 'dx', 'dl', 'dh'), 'rbx': ('rbx', 'ebx', 'bx', 'bl', 'bh'), 'rbp': ('rbp', 'ebp', 'bp', 'bpl'),
          'rsi': ('rsi', 'esi', 'si', 'sil'), 'rdi': ('rdi', 'edi', 'di', 'dil'),
          'rax': ('rax', 'eax', 'ax', 'al', 'ah'),
          **{f'r{n}': (f'r{n}', f'r{n}d', f'r{n}w', f'r{n}b') for n in (12, 13, 14, 15)}}
ARG = {'rcx': X86_REG_RCX, 'rdx': X86_REG_RDX}
FRAME_BASES = ('rsp', 'rbp', 'r11')  # the registers a prologue or epilogue spills to and restores from
NOT_STORES = ('cmp', 'test', 'call', 'jmp', 'push', 'nop', 'prefetcht0', 'prefetchw')


def kiln_upload_room(src=None):
    """the bytes of the result block seh_upload (native_images.cpp) gives ui/ImageUpload: its `alignas(N) <type>
    result[<count>]`, the count a number or a constexpr of the file, passed as the call's first argument"""
    text = src if src is not None else NATIVE_IMAGES_CPP.read_text()
    fn = re.search(r'\bbool seh_upload\(.*?\n}\n', text, re.S)
    check(fn is not None, 'native_images.cpp has seh_upload')
    body = fn.group(0)
    buf = re.search(r'alignas\(\d+\)\s+(u?int\d+_t)\s+result\[\s*(\w+)\s*\]', body)
    check(buf is not None and buf.group(1) in ELEMENT, 'seh_upload\'s result is `alignas(N) <uintN_t> result[<count>]`')
    check(re.search(r'UploadFn>\(fn\)\(\s*result\s*,', body) is not None, 'seh_upload passes `result` as Upload\'s first argument')
    count = buf.group(2)
    if not re.fullmatch(r'0[xX][0-9a-fA-F]+|\d+', count):
        const = re.search(r'\bconstexpr\s+\w+\s+' + count + r'\s*=\s*(0[xX][0-9a-fA-F]+|\d+)\s*;', text)
        check(const is not None, f'seh_upload\'s result count {count} is a constexpr of native_images.cpp')
        count = const.group(1)
    return int(count, 0) * ELEMENT[buf.group(1)]


def chunks_of(funcs, img, start):
    """the code ranges of the function at `start`: its own pdata entry first, then the chunks chained to it"""
    starts = [f[0] for f in funcs]

    def root(rva):
        i = bisect.bisect_right(starts, rva) - 1
        f = funcs[i] if i >= 0 and rva < funcs[i][1] else None
        for _ in range(20):
            if not f or not (img[f[2]] >> 3) & 4:
                return f
            cnt = img[f[2] + 2]
            beg = struct.unpack_from('<I', img, f[2] + 4 + ((cnt + 1) & ~1) * 2)[0]
            i = bisect.bisect_right(starts, beg) - 1
            f = funcs[i] if i >= 0 and beg < funcs[i][1] else None
        return f
    own = [(b, e) for b, e, u in funcs if (root(b) or (0,))[0] == start]
    return sorted(own, key=lambda c: (c[0] != start, c[0]))


def arg_stores(funcs, img, start, reg='rcx'):
    """every store through an argument register (rcx: the first argument, rdx: the second) of the function at `start`,
    over all its chunks. The argument is copied into a callee-saved register in the first instructions. That copy holds
    it from then on; the argument register itself (before and after the copy) and rax after a `mov rax, <it>` (the
    pointer returned) hold it until they are written or a call ends them. Each instruction with one of those registers
    as the base of its destination operand counts as a store (movups through capstone's access flags would miss some, so
    the destination operand rule is used: over-counting is the safe side). Returns (stores [(rva, disp, size)],
    problems): a problem is a use that could write more than the stores show (the pointer passed on or spilled, a
    pointer derived from it, the copy overwritten, an indexed store, a string store that moves its base); the caller
    refuses a function with any. Not followed: a callee reached while an argument register still holds the pointer."""
    cs = Cs(CS_ARCH_X86, CS_MODE_64)
    cs.detail = True
    code = []
    for b, e in chunks_of(funcs, img, start):
        code += list(cs.disasm(bytes(img[b:e]), b))
    alias = copy_at = None
    for n, i in enumerate(code[:24]):
        o = i.operands
        if i.mnemonic == 'mov' and len(o) == 2 and o[1].type == CS_OP_REG and o[1].reg == ARG[reg] and o[0].type == CS_OP_REG \
                and o[0].reg in CALLEE_SAVED:
            alias, copy_at = o[0].reg, n
            break
    stores, problems = [], []
    if alias is None:
        return stores, [f'{reg} is not copied into a callee-saved register at the entry']

    def touches(i, r, regs_ids):
        return bool({i.reg_name(x) for x in regs_ids} & set(FAMILY[cs.reg_name(r)]))

    def as_value(i, r):  # r read as a register operand (its value), not only as an address's base
        return any(x.type == CS_OP_REG and i.reg_name(x.reg) in FAMILY[cs.reg_name(r)] and x.access & CS_AC_READ
                   for x in i.operands)
    volatile = {ARG[reg]}  # the argument in volatile registers: until written or a call
    for n, i in enumerate(code):
        o = i.operands
        where = f'{i.address:#x}: {i.mnemonic} {i.op_str}'
        if n == copy_at:
            if ARG[reg] not in volatile:
                problems.append(f'{where}: {reg} was written before its copy')
            continue
        held = ([alias] if n > copy_at else []) + sorted(volatile)
        read, written = i.regs_access()
        mine = [r for r in held if touches(i, r, read) or touches(i, r, written)]
        if mine:
            dest = o[0] if o and o[0].type == CS_OP_MEM and o[0].mem.base in mine and i.mnemonic not in NOT_STORES else None
            moved = [r for r in mine if touches(i, r, written)]
            valued = [r for r in mine if as_value(i, r)]
            zeroing = len(o) == 2 and o[0].type == o[1].type == CS_OP_REG and o[0].reg == o[1].reg and \
                i.mnemonic in ('xor', 'sub', 'pxor', 'xorps')
            if dest is not None:
                if dest.mem.index:
                    problems.append(f'{where}: an indexed store')
                elif moved:
                    problems.append(f'{where}: a string store that moves its base')
                else:
                    stores.append((i.address, dest.mem.disp, dest.size))
                if valued:
                    problems.append(f'{where}: the argument itself is stored')
            elif i.mnemonic in ('cmp', 'test'):
                pass  # compared (a null check): neither stores nor passes it on
            elif i.mnemonic == 'mov' and len(o) == 2 and o[0].type == CS_OP_REG and o[0].reg == X86_REG_RAX and valued:
                volatile.add(X86_REG_RAX)  # the pointer returned: stores through rax count too
            else:
                derived = i.mnemonic == 'lea' and any(o[1].mem.base == r or o[1].mem.index == r for r in mine)
                for r in moved:
                    if r == alias:
                        restore = (i.mnemonic == 'pop' or (i.mnemonic == 'mov' and len(o) == 2 and o[1].type == CS_OP_MEM and
                                                             i.reg_name(o[1].mem.base) in FRAME_BASES))
                        if not restore:
                            problems.append(f'{where}: the copy is overwritten')
                    elif zeroing or not (derived or valued):
                        volatile.discard(r)  # a new value: it no longer holds the argument
                if derived or (valued and not zeroing):
                    problems.append(f'{where}: the argument is used in a way that may pass it on (spilled, copied or derived)')
        if i.mnemonic == 'call':
            volatile.clear()
    return stores, problems


def analyzer_cases():
    """arg_stores on small hand-assembled functions (no exe needed): what it must count, and what it must refuse because
    a store could escape it (a null check, the argument register after its copy, the returned rax, a string store, a
    spill and a derived pointer were each misjudged before kiln#184's review)"""
    def run_on(code_hex, reg='rcx'):
        code = bytes.fromhex(code_hex.replace(' ', ''))
        img = bytearray(code) + bytearray(16)
        img[len(code) + 8] = 1  # the unwind info: version 1, no chained-chunk flag
        return arg_stores([(0, len(code), len(code) + 8)], img, 0, reg)

    def ends(code_hex, reg='rcx'):
        stores, problems = run_on(code_hex, reg)
        return sorted((d, size) for _, d, size in stores), problems
    # mov rsi, rcx ; mov [rsi+0x38], rax ; ret
    check(ends('4889CE 48894638 C3') == ([(0x38, 8)], []), 'analyzer: a store through the copy of the argument counts')
    # mov rsi, rcx ; test rsi, rsi ; je +3 ; mov [rsi], rax ; ret
    check(ends('4889CE 4885F6 7403 488906 C3') == ([(0, 8)], []), 'analyzer: a null check of the argument is no problem')
    # mov rsi, rcx ; mov [rcx+0x40], rax ; mov [rsi], rax ; ret
    check(ends('4889CE 48894140 488906 C3')[0] == [(0, 8), (0x40, 8)],
          'analyzer: a store through the argument register itself, after its copy and before it is overwritten, counts')
    # mov rbp, rdx ; mov qword [rdx+8], 0 ; mov [rbp], rax ; ret
    check(ends('4889D5 48C7420800000000 48894500 C3', 'rdx')[0] == [(0, 8), (8, 8)],
          'analyzer: the same for the second argument')
    # mov rsi, rcx ; mov [rsi], rax ; mov rax, rsi ; mov [rax+0x48], rdx ; ret
    check(ends('4889CE 488906 4889F0 48895048 C3')[0] == [(0, 8), (0x48, 8)],
          'analyzer: a store through rax after `mov rax, <argument>` (the pointer returned) counts')
    # mov rsi, rcx ; mov [rsi], rax ; call +0 ; mov [rcx], rax ; ret
    check(ends('4889CE 488906 E800000000 488901 C3') == ([(0, 8)], []),
          'analyzer: after a call the volatile argument register no longer holds the argument')
    # mov rdi, rcx ; mov ecx, 0x80 ; rep stosb ; ret
    check(ends('4889CF B980000000 F3AA C3')[1] != [], 'analyzer: a string store through the argument (rep stosb) is refused')
    # mov rsi, rcx ; mov [rsi], rdx ; mov [rsp+0x20], rsi ; mov rax, [rsp+0x20] ; mov [rax+0x40], rdx ; ret
    check(ends('4889CE 488916 4889742420 488B442420 48895040 C3')[1] != [],
          'analyzer: the argument spilled to the stack (a reload could store through it unseen) is refused')
    # mov rsi, rcx ; mov [rsi], rax ; lea rcx, [rcx+0x40] ; mov [rcx], rdx ; ret
    check(ends('4889CE 488906 488D4940 488911 C3')[1] != [], 'analyzer: a pointer derived from the argument register is refused')


def written_extent(funcs, img, start, what, reg='rcx'):
    """the end of the largest store through an argument, rounded up to 8 (its qwords are 8-aligned)"""
    stores, problems = arg_stores(funcs, img, start, reg)
    check(not problems and stores, f'{what}: its stores through {reg} (its {"first" if reg == "rcx" else "second"} argument) can be bounded '
                                   f'({"; ".join(problems[:3])})')
    end = max(d + size for _, d, size in stores)
    return end, -(-end // 8) * 8, stores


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

    # 7. Upload's result block (kiln#184): the game writes through its first argument as far as its largest store; Kiln's
    # buffer for it (seh_upload) must be at least that big, or the stores land on Kiln's own stack frame. The recorded
    # ui/upload.result_bytes is that extent (ready() refuses a build whose value does not fit the buffer), and the three
    # qwords Kiln reads (+0, +8, +0x10: mapped, bytes, pitch) are each stored by Upload.
    end, need, stores = written_extent(funcs, img, up, f'{build}: ui/ImageUpload')
    room = kiln_upload_room()
    check(room >= need, f'{build}: seh_upload\'s result buffer ({room:#x} bytes) holds what ui/ImageUpload writes '
                        f'(stores through +{end - 1:#x}: {need:#x} bytes)')
    check(c['ui/upload.result_bytes'] == need, f'{build}: ui/upload.result_bytes ({c["ui/upload.result_bytes"]:#x}) is the extent of '
                                              f'Upload\'s stores ({need:#x})')
    check(all(any(d <= at and at + 8 <= d + size for _, d, size in stores) for at in (0, 8, 0x10)),
          f'{build}: Upload stores the mapped pointer (+0), the bytes (+8) and the pitch (+0x10) Kiln reads')

    # 8. the 16-byte ImageRef buffers Kiln gives the other calls that write through an argument (seh_allocate's scratch in
    # native_images.cpp and character_preview.cpp; the reference ImageRelease clears): neither stores past 16 bytes
    for n, reg in (('preview/ImageAllocate', 'rcx'), ('preview/ImageRelease', 'rdx')):
        end, need, _ = written_extent(funcs, img, found[n]['rva'], f'{build}: {n}', reg)
        check(need <= 16, f'{build}: {n} stores through its {"first" if reg == "rcx" else "second"} argument only to +{end - 1:#x} '
                          f'(an ImageRef is 16 bytes)')


def main():
    ni = json.loads((ROOT / 'sigdb/symbols/client.d/native-images.json').read_text())
    analyzer_cases()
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
