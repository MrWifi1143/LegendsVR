#!/usr/bin/env python3
# leg_report.py <before ikcheck.log> <after ikcheck.log>: the leg sweep's "legcheck" lines (body.c leg_check says what
# each number is) side by side - each flag's count before / after, then per pose the body's numbers (the hips' line, the
# body's sideways lean, the hips across from the feet, the knees' bends apart, the feet's asymmetry, the pelvis' pitch, the lean, the spine, the head over the hips, the balance, the stance's share, steps) and each leg's
# knee bend / its axis / twist / where it points, ankle, heel, the foot over the ground, slide, with the flags.
import re, sys
from collections import OrderedDict

def load(path):
    poses = OrderedDict()
    for line in open(path, errors='replace'):
        m = re.search(r'legcheck pose=(-?\d+) name=(\S+) (side=([LR])|body) (.*)', line)
        if not m: continue
        key = (int(m.group(1)), m.group(2))
        part = m.group(4) or 'B'
        kv = dict(re.findall(r'(\w+)=(\S+)', m.group(5)))
        kv['stepping'] = 'stepping' in m.group(5)
        poses.setdefault(key, {})[part] = kv
    return poses

a, b = load(sys.argv[1]), load(sys.argv[2])
def flags(p):
    out = []
    for part in ('L', 'R', 'B'):
        f = p.get(part, {}).get('flags', '-')
        if f != '-': out += ['%s:%s' % (part, x) for x in f.split(',')]
    return out
counts = {}
for i, d in enumerate((a, b)):
    for p in d.values():
        for f in flags(p):
            name = f.split(':')[1]
            counts.setdefault(name, [0, 0])[i] += 1
print('| flag | before | after |\n|---|---|---|')
for k in sorted(counts): print('| %s | %d | %d |' % (k, counts[k][0], counts[k][1]))
print('| **poses with any flag** | **%d of %d** | **%d of %d** |\n' % (sum(1 for p in a.values() if flags(p)), len(a),
                                                                     sum(1 for p in b.values() if flags(p)), len(b)))
print('| pose | | hipline | side | hipsx | kdiff | fasym | hpitch | lean | spine | headoff | bal | w | steps | knee L/R flex,kbend | kover L/R | dorsi L/R | heel L/R | fy L/R | slide L/R | flags |')
print('|---|---|' + '---|' * 18)
for key in list(OrderedDict.fromkeys(list(a) + list(b))):
    for tag, d in (('before', a), ('after', b)):
        p = d.get(key)
        if not p: continue
        B, L, R = p.get('B', {}), p.get('L', {}), p.get('R', {})
        g = lambda x, k: x.get(k, '?')
        print('| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s,%s / %s,%s | %s / %s | %s / %s | %s / %s | %s / %s | %s / %s | %s |' % (
            '%d %s' % key if tag == 'before' else '', tag, g(B, 'hipline'), g(B, 'side'), g(B, 'hipsx'), g(B, 'kdiff'), g(B, 'fasym'), g(B, 'hpitch'), g(B, 'lean'), g(B, 'spine'), g(B, 'headoff'),
            g(B, 'bal'), g(B, 'w'), g(B, 'steps'), g(L, 'flex'), g(L, 'kbend'), g(R, 'flex'), g(R, 'kbend'), g(L, 'kover'), g(R, 'kover'),
            g(L, 'dorsi'), g(R, 'dorsi'), g(L, 'heel'), g(R, 'heel'), g(L, 'fy'), g(R, 'fy'), g(L, 'slide'), g(R, 'slide'), ' '.join(flags(p)) or '-'))
