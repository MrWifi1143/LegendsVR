#!/usr/bin/env python3
# ik_report.py <ikcheck.log> [<after ikcheck.log>]: the IK pose sweep's checks (body.c's "ikcheck" lines) as a markdown
# table - every flagged pose/arm with its numbers; with two logs, before -> after for each pose/arm flagged in either.
import re, sys

KEYS = ['reach', 'miss', 'out', 'rot', 'epoint', 'stretch', 'flex', 'bend', 'hum', 'uroll', 'pro', 'seg', 'wf', 'wd', 'ext', 'acr', 'torso']

def load(path):
    out = {}
    for line in open(path, errors='replace'):
        m = re.search(r'ikcheck pose=(-?\d+) name=(\S+) side=([LR]) (.*)', line)
        if not m or m.group(4).strip() == 'off': continue
        kv = dict(re.findall(r'(\w+)=(\S+)', m.group(4)))
        d = {'pose': int(m.group(1)), 'name': m.group(2), 'side': m.group(3), 'flags': kv.get('flags', '-')}
        for k in KEYS:
            v = kv.get(k, '')
            d[k] = v.split('@')[0] if k in ('stretch', 'torso') else v
        d['torso_at'] = kv.get('torso', '@-').split('@')[-1]
        out[(d['pose'], d['side'])] = d
    return out

def flags(d): return [] if d['flags'] == '-' else d['flags'].split(',')

def cell(d):
    return ('reach %s miss %s out %s rot %s; str %s%%; flex %s bend %s; hum %s epoint %s pro %s seg %s; wrist %s/%s; ext %s acr %s; torso %s (%s)' %
            (d['reach'], d['miss'], d['out'], d['rot'], d['stretch'], d['flex'], d['bend'], d['hum'], d['epoint'], d['pro'], d['seg'], d['wf'], d['wd'],
             d['ext'], d['acr'], d['torso'], d['torso_at']))

def summary(r, title):
    cnt = {}
    for d in r.values():
        for f in flags(d): cnt[f] = cnt.get(f, 0) + 1
    nf = sum(1 for d in r.values() if flags(d))
    print('**%s**: %d arm checks, %d flagged; ' % (title, len(r), nf) + (', '.join('%s %d' % kv for kv in sorted(cnt.items())) or 'no flags'))
    print()

a = load(sys.argv[1])
b = load(sys.argv[2]) if len(sys.argv) > 2 else None
summary(a, 'before' if b else 'checks')
if b: summary(b, 'after')
keys = sorted(set(a) | set(b or {}))
print('| pose | arm | flags%s | numbers%s |' % ((' before -> after', ' before / after') if b else ('', '')))
print('|---|---|---|---|')
for k in keys:
    da, db = a.get(k), (b or {}).get(k)
    if not ((da and flags(da)) or (db and flags(db))): continue
    name = (da or db)['name']
    if b:
        fa = ','.join(flags(da)) if da else 'n/a'
        fb = ','.join(flags(db)) if db else 'n/a'
        print('| %d %s | %s | %s -> **%s** | %s<br>%s |' % (k[0], name, k[1], fa or 'ok', fb or 'ok', cell(da) if da else '', cell(db) if db else ''))
    else:
        print('| %d %s | %s | %s | %s |' % (k[0], name, k[1], ','.join(flags(da)), cell(da)))
