#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# heads_engines.py <src/vermilion-boot>: every function of the older display engines that starts one (the calls below write
# display registers, DMUB commands, or the AUX / I2C engines) asks p2Up() or displayCoreOwns() first. Prints what does not.
import re, sys
FILES = 'phx_pipe2 phx_gamma phx_pipe0 phx_dplink phx_dpstream phx_dpwatch phx_dpcd phx_classes phx_hpd'.split()
START = re.compile(r'\b(phxp2::(run|modeSwitch|phaseAlign|detTwoPipe|scdcFix|undo|rebasePipe0|planDump|dmubRestart|dmubRegTest|dmubC3)|phxp0::(run|macSet|pairSwitch|planDump)|phxdp[rsf]::run|'
                   r'phxdpcd::run|phxdmub::(restart|submit\w*|put|ringRead|traceRead)|phxddc::(readEdid|scdcReadStatus)|gamRun|p2SwOne|p0PairSwitch|phxgamma::apply)\(')
ASK = re.compile(r'\b(p2Up|displayCoreOwns)\(\)')
# reached only through a function that asked
INNER = {'p2SwOne', 'p0PairSwitch', 'gamRun', 'p0Rebase', 'p0MacRun'}
bad, seen = [], 0
for f in FILES:
    s = re.sub(r'//[^\n]*', '', open(f'{sys.argv[1]}/{f}.cpp').read())
    s = re.sub(r'^static [^{=]*\);$', '', s, flags=re.M)   # declarations
    heads = [(m.start(), m.group(1)) for m in re.finditer(r'^(?:    )?(?:static |IOReturn |bool |int )[^;=\n]*?(\w+)(?:\([^;\n]*\)|\s+SYSCTL_HANDLER_ARGS)[^;\n]*\{', s, re.M)]
    for i, (at, name) in enumerate(heads):
        body = s[at:heads[i + 1][0] if i + 1 < len(heads) else len(s)]
        first = START.search(body, body.index('{'))
        if not first or name in INNER: continue
        seen += 1
        if not ASK.search(body[:first.start()]): bad.append(f'{f}.cpp {name}: {first.group(0)}')
print(f'{seen} functions'); print('\n'.join(bad)); sys.exit(bool(bad) or seen < 15)
