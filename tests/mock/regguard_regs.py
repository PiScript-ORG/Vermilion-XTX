#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# regguard_regs.py <repository>: every register the tools write, read out of their source (one hex number per line). Used
# by regguard_test.sh: the card guard must let each of them through. mesboot.c: the first argument of every wr(). Shell
# scripts: every number of a code line that can be a register of the card and is not in NOT_WRITTEN below, plus the
# computed ones. A new number in a script that is neither in an open block nor in NOT_WRITTEN fails the test: look at it.
import re, sys
repo = sys.argv[1]
T = repo + '/tools/phxctl/'
out = set()

# --- mesboot.c
src = open(T + 'mesboot.c').read()
src = re.sub(r'//[^\n]*', '', re.sub(r'/\*.*?\*/', '', src, flags=re.S))
exprs = set()
for m in re.finditer(r'\bwr\(', src):
    i, depth, e = m.end(), 0, ''
    while True:
        c = src[i]
        if c == '(': depth += 1
        elif c == ')':
            if depth == 0: break
            depth -= 1
        elif c == ',' and depth == 0: break
        e += c; i += 1
    exprs.add(e.strip())
exprs -= {'uint32_t reg', 'remap >> 2'}   # the definition; the HDP flush (a rule of its own in the guard)
if len(exprs) < 80: sys.exit('regguard_regs.py: only %d register expressions found in mesboot.c' % len(exprs))
for e in exprs:
    if not re.fullmatch(r'(SEG[01]|seg2|0[xX][0-9a-fA-F]+|[0-9]+|[ecV()+*\s])+', e): sys.exit('regguard_regs.py: cannot read wr(%s, ...)' % e)
    names = {'SEG0': lambda o: 0x1260 + o, 'SEG1': lambda o: 0xA000 + o, 'seg2': 0x34C0}
    used = [v for v in ('e', 'c', 'V') if re.search(r'\b%s\b' % v, e)]   # loops: 18 invalidation engines, 16 VMIDs
    if len(used) > 1: sys.exit('regguard_regs.py: two loop variables in wr(%s, ...)' % e)
    for i in range(18 if used == ['e'] else 16 if used else 1):
        out.add(eval(e, {'__builtins__': {}}, dict(names, **{v: i for v in used})))

# --- scripts: numbers that look like a register but are a value, a mask or a register that is only read
NOT_WRITTEN = {
    'bringup_navi31.sh': {0xFFF: 'mask', 0x1234: 'test value', 0x1235: 'test value', 0x4000: 'offset', 0xE068: 'read', 0xEE82: 'read', 0x1607A: 'read', 0x16080: 'read', 0x16091: 'read',
                          0x16063: 'bootloader, own rule', 0x16064: 'bootloader, own rule'},
    'gfx_cg.sh': {0xEE6B: 'read'},
    'sdma_idle.sh': {0x8000: 'offset', 0xEEF5: 'read'},
    'vcn_up.sh': {0xE4D: 'read', 0x16080: 'read', 0x16083: 'read', 0x1629A: 'read'},
    'b15_boot.sh': {0x1000: 'value', 0x1002: 'value'},
    'det.sh': {0x1000: 'value', 0x1002: 'value'},
    'hubp_dlg.sh': {0x1002: 'value'},
    'm7_boot.sh': {0x10009: 'SMU message'},
    'm7_phase.sh': {0x1000: 'value', 0x7FFF: 'mask'},
    'p0prefetch.sh': {0x1002: 'value', 0x7FFF: 'mask'},
    'wm144.sh': {0x1002: 'value', 0x34C0: 'segment base', 0x4EE8: 'value', 0x4FE8: 'value'},
}
for name, skip in NOT_WRITTEN.items():
    n = 0
    for line in open(T + name):
        code = re.sub(r'(^|\s)#.*', '', line)
        for m in re.finditer(r'\b0[xX]([0-9a-fA-F]{3,5})\b', code):
            v = int(m.group(1), 16)
            if 0xD00 <= v < 0x20000 and v not in skip: out.add(v); n += 1
    if not n and name not in ('vcn_up.sh',): sys.exit('regguard_regs.py: no register found in ' + name)
# computed: det.sh for every pipe, the two pipes of b15_boot.sh, the watermark sets (base + 0..8), SDMA1 = SDMA0 + 0x600
for n in range(4):
    out |= {0x397B + n, 0x504A + 0x80 * n, 0x3AB3 + 0xDC * n, 0x4F8A + 0x10 * n}
for base in (0x39BE, 0x39C7, 0x39D0, 0x39D9):
    out |= {base + i for i in range(9)}
src = open(T + 'sdma_idle.sh').read()
sdma = {int(m, 16) for m in re.findall(r'\$\(a 0x([0-9a-fA-F]+)\)', src)}
if len(sdma) < 15: sys.exit('regguard_regs.py: sdma_idle.sh reads differently now')
out |= sdma | {r + 0x600 for r in sdma} | {0xF89A, 0xF8BA}
# the video script's register names come from vcn/vcn0_layout.sh; it writes these (`wr $R_...`)
lay = dict(re.findall(r'^(R_\w+)=(0x[0-9a-f]+)$', open(T + 'vcn/vcn0_layout.sh').read(), re.M))
used = set(re.findall(r'^\s*(?:hdp; )?wr \$(R_\w+) ', open(T + 'vcn_up.sh').read(), re.M))
if len(used) < 8: sys.exit('regguard_regs.py: vcn_up.sh reads differently now')
out |= {int(lay[u], 16) for u in used}

for r in sorted(out): print('%x' % r)
