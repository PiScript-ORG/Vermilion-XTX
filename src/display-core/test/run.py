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
def run(c, snap, *more, exe='phxdisplay_sim', events=''):
    a = [] if exe.endswith('mac_sim') else ['--vbios', VB]
    r = subprocess.run([B + '/' + exe, c, snap, '--firmware', FW, *a, *more], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120, env={**os.environ, 'SIM_EVENTS': events} if events else None)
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

# monitors that come and go while it stays. Never may anything but macOS set the picture of a pipe macOS has, or stop one.
def stay(c, events, exe='phxdisplay_sim', sn=None):
    return run(c, sn or snap, '--stay', exe=exe, events=events)
os.environ['SIM_VBIOS'] = VB
quiet = lambda out: 'touches' not in out and 'refused' not in out and 'phxdisplay: ends' in out
again = lambda out, o: out.count('output %s: has its picture again' % o)
two = case('two', [HDMI, DVI]); hdp = case('hdp', [HDMI, 'phy=A signal=dp rate=hbr3 lanes=4 mode=cvt-rb:2560x1440@144'])
for exe in ('phxdisplay_sim', 'phxdisplay_mac_sim'):
    rc, out = stay(two, '3:gone:A,6:back:A,9:gone:D,12:back:D,30:end', exe); ok('both unplugged, one after the other, ' + exe, rc == 0 and quiet(out) and again(out, 'A') == again(out, 'D') == 1 and 'NO signal' not in out, out)
    rc, out = stay(two, '0:gone:A,5:back:A,12:gone:A,15:back:A,40:end', exe); l = lit(out)
    ok('a monitor that comes later, ' + exe, rc == 0 and quiet(out) and l.get('A', ('', 9))[1] == 1 and again(out, 'A') == 1 and 'NO signal' not in out and 'table taken 2 times' in out and (exe == 'phxdisplay_sim' or 'macOS has 2 screens' in out), out)
rc, out = stay(two, '5:end'); ok('nothing happens', rc == 0 and quiet(out) and 'again' not in out and 'plugged' not in out, out)
rc, out = stay(two, '3:gone:A,3:gone:D,9:back:D,9:back:A,30:end'); ok('both at once', rc == 0 and quiet(out) and again(out, 'A') == again(out, 'D') == 1 and 'NO signal' not in out, out)
rc, out = stay(two, '3:gone:A,20:end'); ok('unplugged for good', rc == 0 and quiet(out) and 'again' not in out and 'monitor D has a signal' in out, out)
rc, out = stay(hdp, '3:loss:A,30:end'); ok('a lost DisplayPort link', rc == 0 and quiet(out) and again(out, 'A') == 1 and 'NO signal' not in out, out)
rc, out = stay(hdp, '3:gone:A,6:twin:A,30:end'); ok('another one of the same kind', rc == 0 and quiet(out) and again(out, 'A') == 1 and 'NO signal' not in out, out)
rc, out = stay(hdp, '3:gone:A,6:small:A,30:end'); ok('one that cannot show the mode', rc == 0 and quiet(out) and 'cannot show 2560x1440' in out and 'again' not in out and 'monitor D has a signal' in out, out)
rc, out = stay(hdp, '3:gone:A,6:small:A,15:gone:A,18:twin:A,40:end'); ok('and then a fitting one', rc == 0 and quiet(out) and (again(out, 'A') == 0 or 'NO signal' not in out), out)
rc, out = stay(hdp, '3:deaf:A,300:end'); ok('one that takes no signal: six tries, then one a minute', rc == 0 and quiet(out) and 8 <= out.count('enabling link 0 failed') <= 10 and out.count('once a minute') == 1 and 'monitor D has a signal' in out, out)
rc, out = stay(hdp, '3:deaf:A,250:deaf:A,400:end'); ok('it wakes up minutes later', rc == 0 and quiet(out) and again(out, 'A') == 1 and 'NO signal' not in out, out)
rc, out = stay(hdp, '3:gone:A,4:mute:A,5:back:A,12:mute:A,40:end'); ok('one that answers late', rc == 0 and quiet(out) and again(out, 'A') == 1 and 'NO signal' not in out, out)
rc, out = run(two, snap, '--stay', '--only-boot-monitor', events='0:gone:A,5:back:A,20:end')
ok('only the boot monitor, also later', rc == 0 and quiet(out) and list(lit(out)) == ['D'], out)
ff = case('four', four)
for o in 'ABE':
    rc, out = stay(ff, '0:gone:%s,5:back:%s,25:end' % (o, o)); l = lit(out); ok('the fourth monitor later: ' + o, rc == 0 and quiet(out) and len(l) == 4 and l[o][1] == 3 and 'NO signal' not in out, out)
rc, out = stay(ff, '0:gone:A,0:gone:B,0:gone:E,5:back:E,12:back:A,20:back:B,45:end'); ok('one after the other', rc == 0 and quiet(out) and len(lit(out)) == 4 and 'table taken 4 times' in out and 'NO signal' not in out, out)

R = random.Random(5)
modes = {'hdmi': ['cea-1280x720@60', 'cea-1920x1080@60', 'cea-1920x1080@120', 'cvt-rb:2560x1440@60', 'cea-3840x2160@30'], 'dvi': ['cea-1920x1080@60', 'cvt-rb:1680x1050@60', '108000:1280:1328:1440:1688:1024:1025:1028:1066:+h:+v', DVI.split('mode=')[1]],
         'dp': ['cea-1920x1080@60', 'cvt-rb:1920x1080@144', 'cvt-rb:2560x1440@60', 'cvt-rb:2560x1440@144', 'cvt-rb:3440x1440@100', 'cvt-rb:3840x2160@60']}
def monitor(p): s = 'hdmi' if p == 'D' else R.choice(['dp', 'dp', 'dvi', 'hdmi']); return 'phy=%s signal=%s%s mode=%s' % (p, s, ' rate=hbr3 lanes=4' if s == 'dp' else '', R.choice(modes[s]))
jobs = []
for i in range(N):
    ph = R.sample('ABDE', R.choice([1, 2, 2, 3, 4])); ms = [monitor(p) for p in ph]
    ev = []
    for p in ph:      # one to three times: away and back; some monitors are not there at the start
        at = 0 if p != ph[0] and R.random() < .3 else R.randint(2, 30)
        for _ in range(R.randint(1, 3)): ev += ['%d:gone:%s' % (at, p), '%d:back:%s' % (at + R.randint(2, 9), p)]; at += R.randint(12, 30)
    jobs.append((i, ms, ','.join(ev + ['130:end']) if i % 2 else ''))
def one(j):
    i, ms, ev = j; s = snapshot('s%d' % i, ms[0])
    if not s: return i, ms, ev, None, 'no snapshot'
    rc, out = run(case('r%d' % i, ms), s, *(['--stay'] if ev else []), events=ev); os.remove(s); return i, ms, ev, rc, out
with cf.ThreadPoolExecutor(max(2, os.cpu_count() or 2)) as ex:
    for i, ms, ev, rc, out in ex.map(one, jobs):
        l = lit(out); first = re.search(r'phy=(\w)', ms[0]).group(1)
        want = {}
        for m in ms: x = re.search(r'phy=(\w).*?(?:(\d+x\d+)@|mode=\d+:(\d+):\d+:\d+:\d+:(\d+))', m); want[x.group(1)] = x.group(2) or x.group(3) + 'x' + x.group(4)
        if ev:      # who comes last takes what is left, or stays dark; whoever is lit has a signal in the end
            dark = set(re.findall(r'^output (\w): left dark', out, re.M)); nosig = set(re.findall(r'^sim: monitor (\w) has NO', out, re.M))
            ok('random %d: %s; %s' % (i, '; '.join(ms), ev), rc == 0 and quiet(out) and set(l) | dark == set(want) and nosig <= dark - set(l) and l[first][1] == 0 and l[first][2] == want[first] and 'timeout' not in out, 'rc %s\n%s' % (rc, out))
            continue
        # when all of them do not fit together, one may have stepped down; none may be missing
        dark = set(re.findall(r'^output (\w): left dark', out, re.M))   # these monitors have one mode: three times 4K has no room
        same = {k: v[2] for k, v in l.items()} == want or ('like this' in out or 'no room' in out) and set(l) | dark == set(want) and (not dark or ' '.join(want.values()).count('3840x2160') > 2) and l[first][2] == want[first]
        ok('random %d: %s' % (i, '; '.join(ms)), rc == 0 and same and l[first][1] == 0 and 'refused' not in out and 'timeout' not in out, 'rc %s\n%s' % (rc, out))
subprocess.run(['rm', '-rf', T])
print('RESULT: %d passed, %d failed' % (passed, failed)); sys.exit(failed != 0)
