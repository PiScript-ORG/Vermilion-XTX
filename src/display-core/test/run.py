#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# run.py <build directory> [number of random set-ups]: phxdisplay on the simulated card, behind the boot kext's own door.
#   1. fixed set-ups with what has to come out   2. things that go wrong   3. random monitors on random sockets, the card as some
#   other set-up left it. Nothing may be refused, every monitor has to be lit, the boot picture has to stay as it was.
import concurrent.futures as cf, os, random, re, subprocess, sys, tempfile
B = os.path.abspath(sys.argv[1]); N = int(sys.argv[2]) if len(sys.argv) > 2 else 300
T = tempfile.mkdtemp(prefix='phxdisplay.'); passed = failed = 0
VB, FW = T + '/vbios', T + '/fw'
subprocess.run([B + '/phxdisplay_sim', '--files', VB, FW], check=True)
os.environ['SIM_VBIOS'] = VB
def ok(name, cond, text=''):
    global passed, failed
    if cond: passed += 1
    else: failed += 1; print('FAIL ', name, '\n   ', text.strip().replace('\n', '\n    ')[-900:])
def case(name, lines):
    p = '%s/%s.txt' % (T, name); open(p, 'w').write('card xtx\n' + '\n'.join('display name=m%d %s' % (i, l) for i, l in enumerate(lines)) + '\n'); return p
def snapshot(name, line):   # the card with one monitor lit the way the firmware does it: pipe 0, picture at the start of VRAM
    w, h = re.search(r'(\d+)x(\d+)@', line).groups() if '@' in line else re.search(r'mode=\d+:(\d+):\d+:\d+:\d+:(\d+)', line).groups()
    pitch = (int(w) + 63) // 64 * 256
    d = '%s/%s.dump' % (T, name)
    r = subprocess.run([B + '/dcoracle', '-q', '-o', '/dev/null', '-D', d, case(name, [line + ' surface=0x8000000000:%d:%sx%s:xrgb8888' % (pitch, w, h)])], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return d if r.returncode == 0 else None
def run(c, snap, *more, exe='phxdisplay_sim'):
    a = [] if exe.endswith('mac_sim') else ['--vbios', VB]
    r = subprocess.run([B + '/' + exe, c, snap, '--firmware', FW, *a, *more], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    return r.returncode, r.stdout.decode(errors='replace')
lit = lambda out: {m[0]: (m[1], int(m[2]), m[3], float(m[4])) for m in re.findall(r'^lit: output (\w), (\w+), pipe (\d): (\d+x\d+) at ([\d.]+) Hz', out, re.M)}

HDMI, DVI, DP = 'phy=D signal=hdmi mode=cea-1920x1080@60', 'phy=A signal=dvi mode=106500:1440:1520:1672:1904:900:903:909:934:-h:+v', 'phy=B signal=dp rate=hbr3 lanes=4 mode=cvt-rb:2560x1440@144'
snap = snapshot('boot', HDMI)
for exe in ('phxdisplay_sim', 'phxdisplay_mac_sim'):
    rc, out = run(case('two', [HDMI, DVI]), snap, exe=exe); l = lit(out)
    ok('HDMI and DVI over DisplayPort, ' + exe, rc == 0 and l == {'D': ('HDMI', 0, '1920x1080', 60.0), 'A': ('DVI', 1, '1440x900', 59.88)} and 'refused' not in out and 'may slow down' in out, out)
rc, out = run(case('one', [HDMI]), snap); ok('one monitor', rc == 0 and list(lit(out)) == ['D'] and 'refused' not in out, out)
rc, out = run(case('two', [HDMI, DVI]), snap, '--only-boot-monitor'); ok('only the boot monitor', rc == 0 and list(lit(out)) == ['D'], out)
four = [HDMI, DP, 'phy=E signal=dvi mode=cvt-rb:1680x1050@60', 'phy=A signal=dp rate=hbr3 lanes=4 mode=cvt-rb:3840x2160@60']
rc, out = run(case('four', four), snap); l = lit(out)
ok('four monitors', rc == 0 and {k: v[2] for k, v in l.items()} == {'D': '1920x1080', 'B': '2560x1440', 'E': '1680x1050', 'A': '3840x2160'} and sorted(v[1] for v in l.values()) == [0, 1, 2, 3] and l['D'][1] == 0, out)
s2 = snapshot('bootdvi', DVI); rc, out = run(case('two', [HDMI, DVI]), s2); l = lit(out)
ok('the firmware lit the other one', rc == 0 and l['A'][1] == 0 and l['D'][1] == 1 and 'pipe 0: 1440x900 at 59.88 Hz, boot picture' in out, out)
# DisplayPort too slow for the mode: a smaller one, not nothing
rc, out = run(case('slow', [HDMI, 'phy=B signal=dp rate=rbr lanes=1 mode=cvt-rb:2560x1440@144']), snap); ok('a cable too slow', rc == 0 and 'D' in lit(out) and lit(out).get('B', ('', 0, '', 0))[2] != '2560x1440', out)

for name, code, text in [('open', 3, 'nothing was changed'), ('gone', 3, 'does not answer'), ('firmware', 1, 'did not take the display firmware'), ('memory', 1, 'did not start'),
                         ('write', 1, 'did not take everything'), ('smu', 1, 'did not take everything'), ('otg', 1, 'does not do what it was told')]:
    rc, out = run(case('two', [HDMI, DVI]), snap, '--fail', name); ok('failure: ' + name, rc == code and text in out and 'monitors lit' not in out and (code == 1 or ' 0 writes' in out), 'rc %d\n%s' % (rc, out))
empty = T + '/empty.dump'; open(empty, 'w').close()
rc, out = run(case('two', [HDMI, DVI]), empty); ok('no boot picture', rc == 3 and ' 0 writes' in out, out)
rc, out = run(case('two', [HDMI, DVI]), snap, '--vbios', FW); ok('not a video BIOS', rc == 3 and ' 0 writes' in out, out)
bad = bytearray(open(VB, 'rb').read()); bad[5000] ^= 1; open(T + '/bad', 'wb').write(bad)
rc, out = run(case('two', [HDMI, DVI]), snap, '--vbios', T + '/bad'); ok('a damaged video BIOS', rc == 3 and ' 0 writes' in out, out)
del os.environ['SIM_VBIOS']; rc, out = run(case('two', [HDMI, DVI]), snap, exe='phxdisplay_mac_sim'); ok('no copy of it on this PC', rc == 3 and 'VFCT' in out and ' 0 writes' in out, out)

R = random.Random(5)
modes = {'hdmi': ['cea-1280x720@60', 'cea-1920x1080@60', 'cea-1920x1080@120', 'cvt-rb:2560x1440@60', 'cea-3840x2160@30'], 'dvi': ['cea-1920x1080@60', 'cvt-rb:1680x1050@60', '108000:1280:1328:1440:1688:1024:1025:1028:1066:+h:+v', DVI.split('mode=')[1]],
         'dp': ['cea-1920x1080@60', 'cvt-rb:1920x1080@144', 'cvt-rb:2560x1440@60', 'cvt-rb:2560x1440@144', 'cvt-rb:3440x1440@100', 'cvt-rb:3840x2160@60']}
def monitor(p): s = 'hdmi' if p == 'D' else R.choice(['dp', 'dp', 'dvi', 'hdmi']); return 'phy=%s signal=%s%s mode=%s' % (p, s, ' rate=hbr3 lanes=4' if s == 'dp' else '', R.choice(modes[s]))
jobs = []
for i in range(N):
    ph = R.sample('ABDE', R.choice([1, 2, 2, 3, 4])); jobs.append((i, [monitor(p) for p in ph]))
def one(j):
    i, ms = j; s = snapshot('s%d' % i, ms[0])
    if not s: return i, ms, None, 'no snapshot'
    rc, out = run(case('r%d' % i, ms), s); os.remove(s); return i, ms, rc, out
with cf.ThreadPoolExecutor(max(2, os.cpu_count() or 2)) as ex:
    for i, ms, rc, out in ex.map(one, jobs):
        l = lit(out); first = re.search(r'phy=(\w)', ms[0]).group(1)
        want = {}
        for m in ms: x = re.search(r'phy=(\w).*?(?:(\d+x\d+)@|mode=\d+:(\d+):\d+:\d+:\d+:(\d+))', m); want[x.group(1)] = x.group(2) or x.group(3) + 'x' + x.group(4)
        # when all of them do not fit together, one may have stepped down; none may be missing
        same = {k: v[2] for k, v in l.items()} == want or ('like this' in out or 'no room' in out) and set(l) == set(want) and l[first][2] == want[first]
        ok('random %d: %s' % (i, '; '.join(ms)), rc == 0 and same and l[first][1] == 0 and 'refused' not in out and 'timeout' not in out, 'rc %s\n%s' % (rc, out))
subprocess.run(['rm', '-rf', T])
print('RESULT: %d passed, %d failed' % (passed, failed)); sys.exit(failed != 0)
