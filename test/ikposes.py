#!/usr/bin/env python3
# ikposes.py [out]: writes the IK pose sweep's poses (LEGENDSVR_TEST_POSES; camera.c says the format) - default
# test/ikposes.txt next to this file. Each hand is given as the RIGHT hand would be: place from your eyes (meters, +x
# right, +y up, -z ahead) and turn (degrees: yaw left, pitch up, roll about where the grip points - identity points
# ahead with the palm facing in; for the right hand roll +90 turns the palm down, -90 up, 180 out). The left hand is
# that mirrored (x, yaw and roll negated) unless given on its own.
import math, os, sys

poses = []

def mirror(h):
    if h is None: return None
    (x, y, z), (yw, p, r) = h
    return ((-x, y, z), (-yw, p, -r))

def pose(name, right, left='mirror', head=(0, 0), lean=(0, 0), crouch=0.0):
    if isinstance(left, str): left = mirror(right)
    poses.append((name, left, right, head, lean, crouch))

H = lambda p, e=(0, 0, 0): (p, e)
SH = (0.19, -0.23, 0.05)  # (your right shoulder from your eyes)

pose('neutral',          H((0.20, -0.45, -0.30), (0, -10, 0)))
pose('reach_fwd',        H((0.18, -0.25, -0.62)))
pose('reach_fwd_2x',     H((0.18, -0.25, -1.30)))
pose('high_fwd',         H((0.20, 0.15, -0.50), (0, 45, 0)))
pose('overhead',         H((0.18, 0.40, -0.02), (0, 90, 0)))
pose('overhead_2x',      H((0.20, 1.00, 0.00), (0, 90, 0)))
pose('side_wide',        H((0.75, -0.20, 0.02), (-90, 0, 0)))
pose('side_2x',          H((1.35, -0.25, 0.05), (-90, 0, 0)))
pose('down_side',        H((0.24, -0.85, 0.05), (0, -90, 0)))
pose('down_2x',          H((0.25, -1.60, 0.05), (0, -90, 0)))
pose('behind_hip',       H((0.24, -0.75, 0.28), (0, -100, 0)))
pose('behind_back',      H((0.02, -0.58, 0.22), (90, -20, 90)))
pose('behind_head',      H((0.08, 0.05, 0.18), (90, 0, 0)))
pose('cross_chest',      H((-0.18, -0.38, -0.25), (45, 0, 0)))
pose('opposite_shoulder', H((-0.17, -0.20, -0.06), (90, 30, 0)))
pose('face',             H((0.04, -0.06, -0.14), (0, 60, 0)))
pose('chest_touch',      H((0.03, -0.36, -0.12), (60, 0, 0)))
pose('inside_chest',     H((0.05, -0.42, 0.02), (0, -30, 0)))
pose('at_shoulder',      H((0.19, -0.18, -0.02), (0, 80, 0)))
pose('hands_touch',      H((0.03, -0.38, -0.38)))
pose('hands_pray',       H((0.02, -0.30, -0.25), (0, 70, 0)))
# the belt (vrmod.h: slot k at 85 - 34 (k - 1) degrees from ahead toward the right, 0.22 m out, 0.62 m below the eyes)
def slot(k):
    th = math.radians(85 - 34 * (k - 1))
    return (math.sin(th) * 0.22, -0.62, -math.cos(th) * 0.22)
pose('belt_slot1',       H(slot(1), (0, -90, 0)), left=H(slot(6), (0, -90, 0)))
pose('belt_slot3',       H(slot(3), (0, -90, 0)), left=H(slot(4), (0, -90, 0)))
pose('belt_slot6_cross', H(slot(6), (30, -80, 0)), left=None)
# the wrist's turns at a comfortable reach ahead
F = (0.20, -0.30, -0.42)
for r in (-180, -135, -90, 90, 135):
    pose('roll_%+d' % r, H(F, (0, 0, r)))
pose('flex_down_75',     H(F, (0, -75, 0)))
pose('ext_up_75',        H(F, (0, 75, 0)))
pose('dev_in_70',        H(F, (70, 0, 0)))
pose('dev_out_70',       H(F, (-70, 0, 0)))
pose('palm_up_overhead', H((0.18, 0.40, -0.02), (0, 90, -90)))
pose('roll180_overhead', H((0.18, 0.40, -0.02), (0, 90, 180)))
pose('palm_out_behind',  H((0.24, -0.70, 0.25), (0, -90, 180)))
pose('palm_up_side',     H((0.70, -0.15, 0.00), (-90, 0, -90)))
# one hand, the head, leaning, crouching
pose('onehand_right_high', H((0.35, 0.10, -0.35), (0, 40, 0)), left=None)
pose('onehand_left_low',   None, left=mirror(H((0.30, -0.70, -0.10), (0, -60, 0))))
pose('look_down_hands',  H((0.15, -0.50, -0.30), (0, -20, 0)), head=(-60, 0))
pose('look_over_left',   H((0.20, -0.45, -0.30)), head=(0, 120))
pose('look_over_right',  H((0.20, -0.45, -0.30)), head=(0, -120))
pose('lean_reach_ground', H((0.20, -1.30, -0.40), (0, -90, 0)), lean=(0, 0.30), head=(-50, 0))
pose('lean_side_wide',   H((0.70, -0.25, -0.05), (-90, 0, 0)), lean=(0.25, 0))
pose('crouch_fwd',       H((0.20, -0.35, -0.40)), crouch=0.55)
# grids over the sphere around the shoulders: across, ahead, 45 out, out, behind x down, level, up - at your full reach
# (0.6 m: past the character's - its arm straight) and within it (0.35 m: the elbow bent)
for rad, tag in ((0.6, 'grid'), (0.35, 'near')):
    for el in (-60, 0, 60):
        for az in (-40, 0, 45, 90, 135):
            a, e = math.radians(az), math.radians(el)
            d = (math.cos(e) * math.sin(a), math.sin(e), -math.cos(e) * math.cos(a))
            p = tuple(SH[i] + rad * d[i] for i in range(3))
            pose('%s_az%+d_el%+d' % (tag, az, el), H(p, (-az if az < 120 else 0, el, 0)))

out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ikposes.txt')
with open(out, 'w') as f:
    f.write('# LEGENDSVR_TEST_POSES (made by test/ikposes.py): name, left hand, right hand (x y z yaw pitch roll, or -),\n')
    f.write('# head pitch yaw, lean across ahead, crouch\n')
    def hs(h):
        if h is None: return '-'
        (x, y, z), (yw, p, r) = h
        return '%.3f %.3f %.3f %g %g %g' % (x, y, z, yw, p, r)
    for name, l, r, head, lean, crouch in poses:
        f.write('%s  %s  %s  %g %g  %g %g  %g\n' % (name, hs(l), hs(r), head[0], head[1], lean[0], lean[1], crouch))
print(len(poses), 'poses ->', out)
