#!/usr/bin/env python3
# legposes.py [out]: writes the leg sweep's poses (LEGENDSVR_TEST_POSES; camera.c says the format) - default
# test/legposes.txt next to this file. The hands rest before the belly (the arm sweep's "neutral"); the head leans,
# crouches, steps and turns. One after another as listed: the feet's state carries over from pose to pose (a step aside
# is followed by standing back), so the order is part of the test. Run it with LEGENDSVR_TEST_POSE_SETTLE=70 (the steps
# take their time) and LEGENDSVR_TEST_POSE_FRAME=body (the whole body in the outside views).
#   head = (pitch, yaw, roll): degrees - pitch + up, yaw + left, roll + tips it to the left
#   lean = (across, ahead): meters your head moved (+ right, + ahead); crouch: meters it dropped
import math, os, sys

poses = []
NEUTRAL = ((0.20, -0.45, -0.30), (0, -10, 0))

def mirror(h):
    (x, y, z), (yw, p, r) = h
    return ((-x, y, z), (-yw, p, -r))

def turned(h, yaw):  # (a hand turned with the whole body by yaw degrees, left +)
    (x, y, z), (yw, p, r) = h
    a = math.radians(yaw)
    return ((x * math.cos(a) + z * math.sin(a), y, -x * math.sin(a) + z * math.cos(a)), (yw + yaw, p, r))

def pose(name, head=(0, 0, 0), lean=(0, 0), crouch=0.0, right=NEUTRAL, left=None, turn=0):
    if left is None: left = mirror(right)
    poses.append((name, turned(left, turn), turned(right, turn), head, lean, crouch))

pose('stand_neutral')
pose('chest_touch', right=((0.03, -0.36, -0.12), (60, 0, 0)))
pose('lean_fwd_10', head=(-15, 0, 0), lean=(0, 0.10))
pose('lean_fwd_25', head=(-35, 0, 0), lean=(0, 0.25))
pose('lean_back_15', head=(20, 0, 0), lean=(0, -0.15))
pose('lean_left_20', head=(0, 0, 25), lean=(-0.20, 0))
pose('lean_right_20', head=(0, 0, -25), lean=(0.20, 0))
pose('stand_again')
pose('half_crouch', crouch=0.30)
pose('full_squat', crouch=0.75, head=(-20, 0, 0))
pose('crouch_lean', crouch=0.45, lean=(0, 0.15), head=(-30, 0, 0))
pose('stand_up')
pose('step_aside_30', lean=(0.30, 0))
pose('step_back_in', lean=(0, 0))
pose('step_fwd_30', lean=(0, 0.30))
pose('stand_back')
pose('turn_60', head=(0, 60, 0), turn=60)
pose('turn_back')
pose('turn_right_100', head=(0, -100, 0), turn=-100)
pose('look_down_feet', head=(-70, -100, 0), turn=-100)
pose('turn_front')
pose('look_down_feet_ahead', head=(-70, 0, 0))
pose('lean_fwd_reach', head=(-40, 0, 0), lean=(0, 0.20), right=((0.20, -0.85, -0.45), (0, -60, 0)))
pose('end_neutral')

out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'legposes.txt')
with open(out, 'w') as f:
    f.write('# LEGENDSVR_TEST_POSES (made by test/legposes.py): name, left hand, right hand (x y z yaw pitch roll, or -),\n')
    f.write('# head pitch yaw, lean across ahead, crouch, head roll\n')
    def hs(h):
        if h is None: return '-'
        (x, y, z), (yw, p, r) = h
        return '%.3f %.3f %.3f %g %g %g' % (x, y, z, yw, p, r)
    for name, l, r, head, lean, crouch in poses:
        f.write('%s  %s  %s  %g %g  %g %g  %g  %g\n' % (name, hs(l), hs(r), head[0], head[1], lean[0], lean[1], crouch, head[2]))
print(len(poses), 'poses ->', out)
