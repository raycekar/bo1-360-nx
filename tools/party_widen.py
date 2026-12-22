#!/usr/bin/env python3
"""Post-codegen pass for more than 4 System Link lobby members (Zombies).

The lobby ("party") struct keeps its members in a fixed table of 4 x 232 bytes at +4736, with other fields right
after it, so it cannot grow in place. This pass routes every access that can reach that table through BO1_PW()
(zm/src/bo1zm_party_widen.cpp), which sends addresses inside the table of one of the two party objects to a bigger
table in guest memory, and leaves every other address alone:
  - loads / stores whose constant displacement is inside the table (4736..5663): member fields reached from the
    party pointer, or from party + index * 232;
  - addi with such an immediate: member (or member field) pointers, which then point into the new table, so the
    accesses through them need no change.
With bo1zm_max_clients = 4 (default) the table is not moved and BO1_PW() returns the address unchanged.

Usage: party_widen.py --gen zm/generated/default [--fix]   (idempotent; without --fix it only counts)
"""
import argparse, pathlib, re, sys

LO, HI = 4736, 4736 + 4 * 232
MARK = '// party_widen'
PRELUDE = f'''{MARK}: lobby member table moved (tools/party_widen.py, zm/src/bo1zm_party_widen.cpp)
extern "C" uint32_t bo1zm_party_window[5];  // old table 0, old table 1, new table 0, new table 1, size
static inline uint32_t BO1_PW(uint32_t a) {{
  uint32_t o = a - bo1zm_party_window[0];
  if (o < bo1zm_party_window[4]) [[unlikely]] return bo1zm_party_window[2] + o;
  o = a - bo1zm_party_window[1];
  if (o < bo1zm_party_window[4]) [[unlikely]] return bo1zm_party_window[3] + o;
  return a;
}}
static inline int64_t BO1_PWD(uint32_t a) {{ return int64_t(int32_t(BO1_PW(a) - a)); }}
'''
REG = r'(?:ctx\.)?[rf]\d+'
mem_re = re.compile(r'(?<!BO1_PW\()\b(' + REG + r')\.u32 \+ (\d+)\b')
addi_re = re.compile(r'^(\s*)(' + REG + r')\.s64 = (' + REG + r')\.s64 \+ (\d+);\s*$')
include_re = re.compile(r'^#include "\w+_funcs\.\d+\.h"\s*$')


def in_window(d):
    return LO <= int(d) < HI


def process(text):
    if MARK in text:
        return text, 0
    out, n = [], 0
    for line in text.splitlines(keepends=True):
        s = line.lstrip()
        if not s.startswith('//') and ('REX_LOAD' in s or 'REX_STORE' in s or 'REX_MM_' in s):
            def mem_sub(m):
                nonlocal n
                if not in_window(m.group(2)): return m.group(0)
                n += 1
                return f'BO1_PW({m.group(1)}.u32 + {m.group(2)})'
            line = mem_re.sub(mem_sub, line)
        else:
            m = addi_re.match(line)
            if m and in_window(m.group(4)):
                ind, dst, src, d = m.groups()
                eol = line[len(line.rstrip('\r\n')):]
                line = f'{ind}{dst}.s64 = {src}.s64 + {d} + BO1_PWD({src}.u32 + {d});{eol}'
                n += 1
        out.append(line)
    if n == 0:
        return text, 0
    for i, line in enumerate(out):
        if include_re.match(line):
            out.insert(i + 1, PRELUDE)
            break
    else:
        raise SystemExit('party_widen: no funcs include to anchor the prelude')
    return ''.join(out), n


# ---- limits of 4 (tools/party_sites.txt), stack arrays and unrolled loops ----
SITE_MARK = '// party_sites'
SITE_PRELUDE = f'''{SITE_MARK}: lobby limits follow the slot count (tools/party_widen.py, zm/src/bo1zm_party_widen.cpp)
extern "C" int32_t bo1zm_party_slot_count;    // 4 = the game's own
extern "C" int32_t bo1zm_party_session_shift; // session slot table: distance moved inside the session object
extern "C" int32_t bo1zm_party_sort_disp;     // lobby order array, relative to 0x83650000
extern "C" uint32_t bo1zm_party_fold(uint8_t* base, uint32_t party, uint32_t off, int min_status, int mode, uint32_t acc);
extern "C" void bo1zm_party_clear(uint8_t* base, uint32_t party, uint32_t off, int min_status, uint32_t mask);
'''
TABLE_MARK = '// party_tables'
TABLE_PRELUDE = f'''{TABLE_MARK}: per-player tables moved (tools/party_widen.py, zm/src/bo1zm_party_widen.cpp)
extern "C" int32_t bo1zm_party_shift[];  // new address - old address of each table, 0 = not moved
static inline int32_t bo1zm_party_ci(uint32_t a) {{ return bo1zm_party_shift[a - 0x82DAA268u < 0x8000u ? 1 : 0]; }}
'''
VALUE = {'S': 'bo1zm_party_slot_count', 'S-1': '(bo1zm_party_slot_count - 1)', 'S+4': '(bo1zm_party_slot_count + 4)',
         'SCAN': '(bo1zm_party_slot_count > 4 ? 19 : 30)'}
# Arrays of 4 on the stack: 64 bytes of room after each (enough for 18 slots). Function -> end of each array.
FRAMES = {'823E0C30': (96, 112), '823E1038': (112,), '823F4A50': (96,), '823C9E38': (88,)}
FRAME_MARK = ' //party_frame'  # at the end of the function's first line: its stack is already bigger
# Loops over the 4 members that the compiler unrolled: carry on from member 4 at the label after the last one.
FOLD = '{dst}.u64 = bo1zm_party_fold(base, {party}.u32, {off}, {st}, {mode}, {dst}.u32);'
CLEAR = 'bo1zm_party_clear(base, r31.u32, {off}, {st}, {mask});'
INJECT = {
    ('823E1FC0', '823E2028'): [FOLD.format(dst='ctx.r3', party='r31', off=4880, st=3, mode=2)],
    ('823E22A8', '823E2300'): [FOLD.format(dst='ctx.r11', party='ctx.r3', off=0, st=3, mode=0)],
    ('823E3660', '823E36D8'): [FOLD.format(dst='ctx.r10', party='ctx.r11', off=0, st=3, mode=0)],
    ('823E67B8', '823E6820'): [FOLD.format(dst='ctx.r4', party='r31', off=4880, st=3, mode=1)],
    ('823E6898', '823E68FC'): [FOLD.format(dst='ctx.r4', party='ctx.r3', off=4880, st=3, mode=1)],
    ('823E6958', '823E69BC'): [FOLD.format(dst='ctx.r4', party='ctx.r3', off=4880, st=3, mode=1)],
    ('823EF6C0', '823EF83C'): [FOLD.format(dst='ctx.r11', party='r31', off=0, st=3, mode=3)],
    ('823E5DB8', '823E5EF8'): [CLEAR.format(off=o, st=3, mask='~0u') for o in (4840, 4884, 4920)],
    ('823ED5E8', '823ED688'): [CLEAR.format(off=4836, st=4, mask='~0u')],
    ('823F01B8', '823F0430'): [CLEAR.format(off=4884, st=2, mask='ctx.r11.u32')],
}
func_re = re.compile(r'^DEFINE_REX_FUNC\(sub_([0-9A-F]+)\)')
asm_re = re.compile(r'^// (\w+\.?(?:\s.*)?)$')
label_re = re.compile(r'^loc_([0-9A-F]+):')
r1_re = re.compile(r'(ctx\.r1\.(?:u32|s64) \+ )(\d+)\b')


def load_sites(path):
    sites = {}
    for line in open(path, encoding='utf-8'):
        if line.startswith('#') or not line.strip(): continue
        f, i, kind, asm = line.rstrip('\n').split(' ', 3)
        sites[(f, int(i))] = (kind, asm)
    return sites


def patch_site(code, kind, asm):
    old = asm.split(',')[-1]
    if kind in VALUE or kind.startswith('S*'):
        val = VALUE.get(kind) or f'(bo1zm_party_slot_count * {kind[2:]})'
        for a, b in ((f', {old}, xer)', f', {val}, xer)'), (f'.s64 = {old};', f'.s64 = {val};'), (f' + {old};', f' + {val};')):
            if a in code: return code.replace(a, b, 1)
    elif kind[0] == 'T' and kind[1:].isdigit():  # address of a moved table: add its shift to the constant
        n = re.search(r'-?\d+(?=\(r\d+\)$|$)', asm).group()
        add = f'bo1zm_party_shift[{kind[1:]}]'
        if asm.startswith('ori '):
            new, k = re.subn(rf' = (\S+ \| {n});', rf' = (\1) + {add};', code, count=1)
        else:
            new, k = re.subn(rf' \+ {n}(?=[;),])', f' + {n} + {add}', code, count=1)
        if k: return new
    elif kind == 'CI':  # client info through the bgs pointer: client or server copy
        n = re.search(r'\d+(?=\(r\d+\)$|$)', asm).group()
        new, k = re.subn(rf'((?:ctx\.)?r\d+)\.(u32|s64) \+ {n}(?=[;),])', rf'\1.\2 + {n} + bo1zm_party_ci(\1.u32)', code, count=1)
        if k: return new
    elif kind[0] == 'R' and kind[1:].isdigit():  # the result is an address part of a moved table: add its shift to it
        d = re.match(r'\w+ (r\d+),', asm).group(1)
        new, k = re.subn(rf'((?:ctx\.)?{d})(\.u64 = [^;]*;)', rf'\1\2 \1.u64 = uint32_t(\1.u32 + bo1zm_party_shift[{kind[1:]}]);', code, count=1)
        if k: return new
    elif kind == 'BITS':  # width of a player number in network messages: 2 bits hold 4 players, Multiplayer sends 5
        new, k = re.subn(r' = 2;', ' = bo1zm_party_slot_count > 4 ? 5 : 2;', code, count=1)
        if k: return new
    elif kind == 'L4':  # rlwinm rD,rS,2,0,29: local player x 4 (players) + player number
        d, src = re.match(r'rlwinm (r\d+),(r\d+),2,0,29$', asm).groups()
        new, k = re.subn(rf'((?:ctx\.)?{d}\.u64) = .*?((?:ctx\.)?{src})\.u32.*;', r'\1 = uint64_t(\2.u32) * bo1zm_party_slot_count;', code, count=1)
        if k: return new
    elif kind == 'SORT':
        if '-11128' in code: return code.replace('-11128', 'bo1zm_party_sort_disp', 1)
    elif kind in ('SESS', 'SESSIDX'):
        d = re.search(r'\d+', asm.split(',')[-1]).group()
        extra = 'bo1zm_party_session_shift' + (' / 16' if kind == 'SESSIDX' else '')
        new, n = re.subn(rf' \+ {d}\b', f' + {d} + {extra}', code, count=1)
        if n: return new
    raise SystemExit(f'party_widen: cannot patch {asm!r} ({kind}): {code!r}')


def process_sites(text, sites, done):
    marked = SITE_MARK in text  # already patched once: only sites added since then are new
    out, n, cur, idx, pending, framed = [], 0, None, -1, None, False
    for line in text.splitlines(keepends=True):
        s = line.strip()
        m = func_re.match(line)
        if m:
            cur, idx, pending, framed = m.group(1), -1, None, FRAME_MARK in line
            if framed: done.add((cur, 'frame'))
            elif cur in FRAMES: line = line.rstrip('\r\n') + FRAME_MARK + '\n'
        elif cur:
            a = asm_re.match(s)
            if a:
                if pending: raise SystemExit(f'party_widen: no code after {cur} {pending}')
                idx += 1
                pending = sites.get((cur, idx))
                if pending:
                    if a.group(1) != pending[1]: raise SystemExit(f'party_widen: {cur} {idx} is {a.group(1)!r}, not {pending[1]!r}')
                    done.add((cur, idx))
            else:
                if pending and not s.startswith('temp.f32 ='):  # stfs: converted first, stored in the next statement
                    if 'bo1zm_party_' not in line and not (pending[1].startswith('addic.') and 'xer.ca' in line):
                        line = patch_site(line, *pending); n += 1
                    # addic. comes as carry, then sum: the constant to change is in the second statement
                    pending = None if 'bo1zm_party_' in line else pending
                if cur in FRAMES and not framed:
                    cuts = FRAMES[cur]
                    grow = lambda x: int(x) + 64 * sum(int(x) >= c for c in cuts)
                    line = r1_re.sub(lambda k: k.group(1) + str(grow(k.group(2))), line)
                    k = re.match(r'^(\s*ea = )-(\d+)( \+ ctx\.r1\.u32;\s*)$', line)
                    if k: line = f'{k.group(1)}-{grow(k.group(2))}{k.group(3)}'; done.add((cur, 'frame'))
        out.append(line)
        m = label_re.match(s)
        if m and cur and (cur, m.group(1)) in INJECT:
            done.add((cur, m.group(1)))
            if not marked: out += ['\t' + c + '\n' for c in INJECT[(cur, m.group(1))]]; n += 1
    if n == 0: return text, 0
    if TABLE_MARK not in text and any('bo1zm_party_shift[' in x or 'bo1zm_party_ci(' in x for x in out):
        i = next(i for i, line in enumerate(out) if include_re.match(line))
        out.insert(i + 1, TABLE_PRELUDE)
    if marked: return ''.join(out), n
    for i, line in enumerate(out):
        if include_re.match(line):
            out.insert(i + 1, SITE_PRELUDE); break
    return ''.join(out), n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True)
    ap.add_argument('--fix', action='store_true')
    a = ap.parse_args()
    total = files = nsites = 0
    sites = load_sites(pathlib.Path(__file__).with_name('party_sites.txt'))
    done = set()
    results = []
    for f in sorted(pathlib.Path(a.gen).glob('*.cpp')):
        text = f.read_text(encoding='utf-8')
        new, n = process(text)
        new, k = process_sites(new, sites, done)
        if n: total += n; files += 1
        nsites += k
        if new != text: results.append((f, new))
    want = set(sites) | set(INJECT) | {(f, 'frame') for f in FRAMES}
    if done != want: raise SystemExit(f'party_widen: not found: {sorted(map(str, want - done))}')
    if a.fix:
        for f, new in results: f.write_text(new, encoding='utf-8', newline='')
    print(f'party_widen: {nsites} limit sites')
    print(f'party_widen: {total} sites in {files} files' + ('' if a.fix else ' (dry run)'))


if __name__ == '__main__':
    sys.exit(main())
