#!/usr/bin/env python3
# ik_sheet.py <shots dir> <out prefix> [ikcheck.log] [--rows N] [--poses a,b,..] [--views v1,v2,..] [--tile W] [--crop F]
# The IK pose sweep's shots (legendsvr_pose_<n>_<name>_<view>.png) as contact sheets: a row per pose (its name, and its
# flags from the ikcheck log in red: arms L / R, legs legL / legR, B the body's legcheck), a column per view (the middle F of each shot's width: the body - default 0.5). Several sheets of N rows: <out prefix>_1.png ...
import glob, os, re, sys
from PIL import Image, ImageDraw, ImageFont

args = sys.argv[1:]
def opt(name, default):
    if name in args:
        i = args.index(name); v = args[i + 1]; del args[i:i + 2]; return v
    return default
rows = int(opt('--rows', '12')); want = opt('--poses', ''); views = opt('--views', ''); tw = int(opt('--tile', '260')); crop = float(opt('--crop', '0.5'))
d, prefix = args[0], args[1]
log = args[2] if len(args) > 2 else None
flags = {}
if log:
    for line in open(log, errors='replace'):
        m = re.search(r'ikcheck pose=(\d+) name=\S+ side=([LR]) .*flags=(\S+)', line)
        if m and m.group(3) != '-': flags.setdefault(int(m.group(1)), []).append('%s:%s' % (m.group(2), m.group(3)))
        m = re.search(r'legcheck pose=(\d+) name=\S+ (?:side=)?([LR]|body) .*flags=(\S+)', line)  # (the legs': leg L / R, body B)
        if m and m.group(3) != '-': flags.setdefault(int(m.group(1)), []).append('%s:%s' % ({'L': 'legL', 'R': 'legR'}.get(m.group(2), 'B'), m.group(3)))
shots = {}
for f in glob.glob(os.path.join(d, 'legendsvr_pose_*.png')):
    m = re.match(r'legendsvr_pose_(\d+)_(.+)_([a-z]+)\.png$', os.path.basename(f))
    if m: shots.setdefault((int(m.group(1)), m.group(2)), {})[m.group(3)] = f
order = ['eye', 'down', 'front', 'left', 'right', 'back', 'above']
vs = views.split(',') if views else [v for v in order if any(v in s for s in shots.values())]
keys = sorted(shots)
if want:
    w = want.split(',')
    keys = [k for k in keys if k[1] in w or str(k[0]) in w]
try:
    font = ImageFont.truetype('/usr/share/fonts/TTF/DejaVuSans.ttf', 15); small = ImageFont.truetype('/usr/share/fonts/TTF/DejaVuSans.ttf', 12)
except OSError:
    font = small = ImageFont.load_default()
lw = 210
for si in range(0, len(keys), rows):
    part = keys[si:si + rows]
    th = None
    for k in part:
        for v in vs:
            if v in shots[k]:
                im = Image.open(shots[k][v]); th = int(tw * im.size[1] / (im.size[0] * crop)); break
        if th: break
    th = th or tw
    sheet = Image.new('RGB', (lw + tw * len(vs), 24 + th * len(part)), (24, 24, 28))
    dr = ImageDraw.Draw(sheet)
    for j, v in enumerate(vs): dr.text((lw + j * tw + 6, 4), v, fill=(230, 230, 230), font=font)
    for i, k in enumerate(part):
        y = 24 + i * th
        dr.text((6, y + 6), '%d %s' % k, fill=(240, 240, 240), font=font)
        yy = y + 28
        for fl in flags.get(k[0], []):
            for chunk in [fl[x:x + 30] for x in range(0, len(fl), 30)]:
                dr.text((6, yy), chunk, fill=(255, 110, 110), font=small); yy += 14
        if not flags.get(k[0]) and log: dr.text((6, yy), 'ok', fill=(120, 220, 120), font=small)
        for j, v in enumerate(vs):
            if v in shots[k]:
                im = Image.open(shots[k][v]).convert('RGB'); w, h = im.size; x0 = int(w * (1 - crop) / 2)
                sheet.paste(im.crop((x0, 0, w - x0, h)).resize((tw, th)), (lw + j * tw, y))
    out = '%s_%d.png' % (prefix, si // rows + 1)
    sheet.save(out)
    print(out, sheet.size)
