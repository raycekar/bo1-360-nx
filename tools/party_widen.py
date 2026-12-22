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
With bo1zm_party_slots = 4 (default) the table is not moved and BO1_PW() returns the address unchanged.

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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True)
    ap.add_argument('--fix', action='store_true')
    a = ap.parse_args()
    total = files = 0
    for f in sorted(pathlib.Path(a.gen).glob('*.cpp')):
        text = f.read_text(encoding='utf-8')
        new, n = process(text)
        if n:
            total += n; files += 1
            if a.fix: f.write_text(new, encoding='utf-8', newline='')
    print(f'party_widen: {total} sites in {files} files' + ('' if a.fix else ' (dry run)'))


if __name__ == '__main__':
    sys.exit(main())
