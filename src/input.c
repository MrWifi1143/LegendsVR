// The controllers' buttons and sticks as the game's controller (milestone 4): an OpenXR action per Switch button and
// stick, sent to the recomp each headset frame (plugin.h set_pad, ABI 2: added to the player's own controller).
//
// By position, as the recomp maps a gamepad (Nintendo's A is the right face button, B the bottom one):
//   Steam Frame controllers (XR_VALVE_frame_controller_interaction: a gamepad split in two)
//     right: b A, a B, y X, x Y, menu +, bumper R, trigger ZR, stick the right stick (click: its button)
//     left:  the d-pad, view -, bumper L, trigger ZL, stick the left stick (click: its button)
//   Oculus Touch: a A, b B, y X, x Y, grips L / R, triggers ZL / ZR, left menu +, the sticks
//   Valve Index: right a A, b B; left b X, a Y; grips L / R, triggers ZL / ZR, the sticks
//   (other controllers: the runtime's own remapping of one of these)
#include <stdlib.h>
#include <string.h>

#include "vrinput.h"

enum { B_A, B_B, B_X, B_Y, B_LSTICK, B_RSTICK, B_L, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS, B_LEFT, B_UP, B_RIGHT, B_DOWN, NBTN };
static const char *const k_btn_name[NBTN] = {"a", "b", "x", "y", "lstick", "rstick", "l", "r", "zl", "zr", "plus", "minus",
                                             "dpad_left", "dpad_up", "dpad_right", "dpad_down"};
enum { ST_L = NBTN, ST_R, A_GRIP, A_TRIG, A_ITOUCH, A_TTOUCH, NACT };  // (the sticks: vector2 actions; then the fingers'
// inputs, per hand: the grip's and the trigger's pull, the trigger touched, the thumb on something)
#define A_FINGERS A_GRIP
static XrAction g_act[NACT];
static bool g_have;
static XrPath g_hand_path[2];

typedef struct { int act; const char *path; } Bind;  // (act -1: the grip pose)
#define LH "/user/hand/left/input/"
#define RH "/user/hand/right/input/"
static const Bind k_frame[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"},
    {B_A, RH "b/click"}, {B_B, RH "a/click"}, {B_X, RH "y/click"}, {B_Y, RH "x/click"}, {B_PLUS, RH "menu/click"},
    {B_MINUS, LH "view/click"}, {B_LEFT, LH "dpad_left/click"}, {B_UP, LH "dpad_up/click"}, {B_RIGHT, LH "dpad_right/click"},
    {B_DOWN, LH "dpad_down/click"}, {B_L, LH "bumper/click"}, {B_R, RH "bumper/click"}, {B_ZL, LH "trigger/value"},
    {B_ZR, RH "trigger/value"}, {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"},
    {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "grip/value"}, {A_GRIP, RH "grip/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, RH "x/touch"},
    {A_TTOUCH, RH "y/touch"}, {A_TTOUCH, LH "dpad_up/touch"}, {A_TTOUCH, LH "dpad_down/touch"},
    {A_TTOUCH, LH "dpad_left/touch"}, {A_TTOUCH, LH "dpad_right/touch"},
};
static const Bind k_touch[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"},
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "y/click"}, {B_Y, LH "x/click"}, {B_PLUS, LH "menu/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "squeeze/value"}, {A_GRIP, RH "squeeze/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, LH "x/touch"},
    {A_TTOUCH, LH "y/touch"}, {A_TTOUCH, LH "thumbrest/touch"}, {A_TTOUCH, RH "thumbrest/touch"},
};
static const Bind k_index[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"},
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "b/click"}, {B_Y, LH "a/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "squeeze/value"}, {A_GRIP, RH "squeeze/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, LH "a/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, LH "b/touch"},
    {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, LH "trackpad/touch"}, {A_TTOUCH, RH "trackpad/touch"},
};
static const Bind k_simple[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, {B_A, RH "select/click"}, {B_PLUS, LH "menu/click"}};
static const Bind k_vive[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
                              {B_L, LH "squeeze/click"}, {B_R, RH "squeeze/click"}, {B_PLUS, LH "menu/click"},
                              {A_GRIP, LH "squeeze/click"}, {A_GRIP, RH "squeeze/click"}, {A_TRIG, LH "trigger/value"},
                              {A_TRIG, RH "trigger/value"}, {A_TTOUCH, LH "trackpad/touch"}, {A_TTOUCH, RH "trackpad/touch"}};

static void suggest(XrInstance inst, const char *profile, const Bind *b, size_t n, XrAction grip) {
    XrActionSuggestedBinding sb[64];
    size_t k = 0;
    for (size_t i = 0; i < n && k < 64; i++) {
        XrPath p;
        if (b[i].act >= 0 && !g_act[b[i].act]) continue;
        if (!XR_SUCCEEDED(xrStringToPath(inst, b[i].path, &p))) continue;
        sb[k++] = (XrActionSuggestedBinding){b[i].act < 0 ? grip : g_act[b[i].act], p};
    }
    XrPath prof;
    xrStringToPath(inst, profile, &prof);
    XrInteractionProfileSuggestedBinding is = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, NULL, prof, (uint32_t)k, sb};
    XrResult r = xrSuggestInteractionProfileBindings(inst, &is);
    if (!XR_SUCCEEDED(r)) VLOG("controller bindings for %s refused (%d)\n", profile, r);
}

void vr_input_setup(XrInstance inst, XrActionSet set, XrAction grip, bool frame_ext) {
    xrStringToPath(inst, "/user/hand/left", &g_hand_path[0]);
    xrStringToPath(inst, "/user/hand/right", &g_hand_path[1]);
    static const char *const fname[] = {"grip_curl", "trigger_curl", "trigger_touch", "thumb_touch"};
    for (int i = 0; i < NACT; i++) {
        XrActionType ty = i < NBTN ? XR_ACTION_TYPE_BOOLEAN_INPUT : i < A_FINGERS ? XR_ACTION_TYPE_VECTOR2F_INPUT
                        : i == A_GRIP || i == A_TRIG ? XR_ACTION_TYPE_FLOAT_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT;
        XrActionCreateInfo ac = {XR_TYPE_ACTION_CREATE_INFO, NULL, "", ty};
        if (i >= A_FINGERS) ac.countSubactionPaths = 2, ac.subactionPaths = g_hand_path;  // (per hand)
        const char *n = i < NBTN ? k_btn_name[i] : i == ST_L ? "left_stick" : i == ST_R ? "right_stick" : fname[i - A_FINGERS];
        snprintf(ac.actionName, sizeof ac.actionName, "%s", n);
        snprintf(ac.localizedActionName, sizeof ac.localizedActionName, "Switch %s", n);
        if (!XR_SUCCEEDED(xrCreateAction(set, &ac, &g_act[i]))) g_act[i] = XR_NULL_HANDLE;
        else g_have = true;
    }
    if (frame_ext) suggest(inst, "/interaction_profiles/valve/frame_controller", k_frame, sizeof k_frame / sizeof *k_frame, grip);
    suggest(inst, "/interaction_profiles/oculus/touch_controller", k_touch, sizeof k_touch / sizeof *k_touch, grip);
    suggest(inst, "/interaction_profiles/valve/index_controller", k_index, sizeof k_index / sizeof *k_index, grip);
    suggest(inst, "/interaction_profiles/htc/vive_controller", k_vive, sizeof k_vive / sizeof *k_vive, grip);
    suggest(inst, "/interaction_profiles/khr/simple_controller", k_simple, sizeof k_simple / sizeof *k_simple, grip);
}

// ---- The fingers. Hand tracking (XR_EXT_hand_tracking - SteamVR gives it for the Valve Index's and the Steam Frame's
// controllers, from their finger sensing): each finger joint's bend measured from the tracked joints, toward the palm.
// Otherwise (Quest / Touch, Vive...: LEGENDSVR_FINGERS=controller too) from the controller: the grip's pull closes the
// middle, ring and little fingers, the trigger's the index (a touch on the trigger bends it a little), the thumb goes
// down while it touches the stick, a button, the thumbrest. LEGENDSVR_FINGERS=off: the hand open.
static int g_fmode = -1;  // 0 off, 1 the controller's inputs only, 2 hand tracking where there is any
static bool g_ext_ht, g_ext_range;
static PFN_xrCreateHandTrackerEXT pCreateHT;
static PFN_xrLocateHandJointsEXT pLocateHT;
static XrHandTrackerEXT g_ht[2];
static void fmode_init(void) {
    if (g_fmode >= 0) return;
    const char *e = getenv("LEGENDSVR_FINGERS");
    g_fmode = e && !strcmp(e, "off") ? 0 : e && !strcmp(e, "controller") ? 1 : 2;
}
void vr_fingers_extensions(const XrExtensionProperties *props, uint32_t n, const char **ext, uint32_t *next) {
    fmode_init();
    if (g_fmode < 2) return;
    for (uint32_t i = 0; i < n; i++) {
        if (!strcmp(props[i].extensionName, XR_EXT_HAND_TRACKING_EXTENSION_NAME)) ext[(*next)++] = props[i].extensionName, g_ext_ht = true;
        else if (!strcmp(props[i].extensionName, XR_EXT_HAND_JOINTS_MOTION_RANGE_EXTENSION_NAME))
            ext[(*next)++] = props[i].extensionName, g_ext_range = true;
    }
}
void vr_fingers_setup(XrInstance inst, XrSystemId sys, XrSession s) {
    fmode_init();
    if (!g_ext_ht) { VLOG("fingers: %s\n", g_fmode ? "from the controllers' grip, trigger and touch" : "off"); return; }
    XrSystemHandTrackingPropertiesEXT ht = {XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT};
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES, &ht};
    xrGetSystemProperties(inst, sys, &sp);
    xrGetInstanceProcAddr(inst, "xrCreateHandTrackerEXT", (PFN_xrVoidFunction *)&pCreateHT);
    xrGetInstanceProcAddr(inst, "xrLocateHandJointsEXT", (PFN_xrVoidFunction *)&pLocateHT);
    if (!ht.supportsHandTracking || !pCreateHT || !pLocateHT) { VLOG("fingers: no hand tracking here - from the controllers\n"); return; }
    for (int h = 0; h < 2; h++) {
        XrHandTrackerCreateInfoEXT ci = {XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT, NULL, h ? XR_HAND_RIGHT_EXT : XR_HAND_LEFT_EXT,
                                         XR_HAND_JOINT_SET_DEFAULT_EXT};
        if (!XR_SUCCEEDED(pCreateHT(s, &ci, &g_ht[h]))) g_ht[h] = XR_NULL_HANDLE;
    }
    VLOG("fingers: hand tracking (every joint)%s, the controllers' inputs when it has none\n",
         g_ext_range ? ", held as around the controller" : "");
}

// A finger joint's bend toward the palm: the angle between the bone before it (a) and after it (b), positive when b
// turns to the palm side (`palm`: out of the palm)
static float joint_bend(XrVector3f p0, XrVector3f p1, XrVector3f p2, const float palm[3]) {
    float a[3] = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}, b[3] = {p2.x - p1.x, p2.y - p1.y, p2.z - p1.z};
    float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
    if (la < 1e-6f || lb < 1e-6f) return 0;
    float c = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb);
    float ang = acosf(fminf(fmaxf(c, -1.0f), 1.0f));
    float side = (b[0] / lb - a[0] / la) * palm[0] + (b[1] / lb - a[1] / la) * palm[1] + (b[2] / lb - a[2] / la) * palm[2];
    return side >= 0 ? ang : -ang;
}
// The bends from a hand's joints (XR_EXT_hand_tracking's 26: palm, wrist, then the thumb's 4, each finger's 5)
static void bends_from_joints(const XrHandJointLocationEXT *j, VrFingers *f) {
    XrQuaternionf q = j[XR_HAND_JOINT_PALM_EXT].pose.orientation;
    // out of the palm: the palm joint's -y (its +y is out of the back of the hand)
    float palm[3] = {-(2 * (q.x * q.y - q.w * q.z)), -(1 - 2 * (q.x * q.x + q.z * q.z)), -(2 * (q.y * q.z + q.w * q.x))};
    static const int base[5] = {XR_HAND_JOINT_THUMB_METACARPAL_EXT, XR_HAND_JOINT_INDEX_METACARPAL_EXT, XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
                                XR_HAND_JOINT_RING_METACARPAL_EXT, XR_HAND_JOINT_LITTLE_METACARPAL_EXT};
    for (int k = 0; k < 5; k++) {
        if (k == 0) {  // (the thumb: metacarpal, proximal, distal, tip - its two joints; the metacarpal's angle off the wrist's
            // line is ~0.6 rad at rest already: left alone, it would bend the resting thumb)
            int b0 = base[0];
            f->bend[0][0] = 0;
            f->bend[0][1] = joint_bend(j[b0].pose.position, j[b0 + 1].pose.position, j[b0 + 2].pose.position, palm);
            f->bend[0][2] = joint_bend(j[b0 + 1].pose.position, j[b0 + 2].pose.position, j[b0 + 3].pose.position, palm);
        } else
            for (int i = 0; i < 3; i++)
                f->bend[k][i] = joint_bend(j[base[k] + i].pose.position, j[base[k] + i + 1].pose.position, j[base[k] + i + 2].pose.position, palm);
        for (int i = 0; i < 3; i++) f->bend[k][i] = fminf(fmaxf(f->bend[k][i], -0.35f), 1.9f);
    }
    f->valid = f->tracked = true;
}

static float act_float(XrSession s, int a, int h) {
    if (!g_act[a]) return 0;
    XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[a], g_hand_path[h]};
    return XR_SUCCEEDED(xrGetActionStateFloat(s, &gi, &st)) && st.isActive ? st.currentState : 0;
}
static bool act_bool(XrSession s, int a, int h) {
    if (!g_act[a]) return false;
    XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[a], g_hand_path[h]};
    return XR_SUCCEEDED(xrGetActionStateBoolean(s, &gi, &st)) && st.isActive && st.currentState;
}

// (test) A made-up tracked hand - palm joint unturned (out of the palm: -y), fingers along -z - each finger's joints
// bent by known angles toward the palm: what bends_from_joints gets back
static void fingers_selftest(void) {
    XrHandJointLocationEXT j[XR_HAND_JOINT_COUNT_EXT];
    memset(j, 0, sizeof j);
    for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; i++) j[i].pose.orientation.w = 1;
    static const float want[3] = {0.3f, 0.6f, 0.9f}, seg[4] = {0.06f, 0.04f, 0.025f, 0.02f};
    static const int base[5] = {XR_HAND_JOINT_THUMB_METACARPAL_EXT, XR_HAND_JOINT_INDEX_METACARPAL_EXT, XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
                                XR_HAND_JOINT_RING_METACARPAL_EXT, XR_HAND_JOINT_LITTLE_METACARPAL_EXT};
    for (int k = 1; k < 5; k++) {  // (metacarpal straight from the wrist, then each joint turned a little more toward -y)
        float x = (k - 2.5f) * 0.02f, y = 0, z = -0.02f, ang = 0;
        j[base[k]].pose.position = (XrVector3f){x, y, z};
        for (int i = 0; i < 4; i++) {
            if (i >= 1) ang += want[i - 1];
            y -= seg[i] * sinf(ang), z -= seg[i] * cosf(ang);
            j[base[k] + i + 1].pose.position = (XrVector3f){x, y, z};
        }
    }
    {   // (the thumb: from the wrist out to its side, then bent at its two joints)
        float x = 0.03f, y = 0, z = 0, ang = 0;
        int b = base[0];
        j[b].pose.position = (XrVector3f){x, y, z - 0.01f};
        z -= 0.01f;
        for (int i = 0; i < 3; i++) {
            ang += want[i + 1 > 2 ? 2 : i] * (i ? 1.0f : 0.0f);
            y -= seg[i] * sinf(ang), z -= seg[i] * cosf(ang);
            j[b + i + 1].pose.position = (XrVector3f){x, y, z};
        }
    }
    VrFingers f = {0};
    bends_from_joints(j, &f);
    for (int k = 0; k < 5; k++)
        VLOG("fingers test: finger %d bends %.3f %.3f %.3f (made %s)\n", k, f.bend[k][0], f.bend[k][1], f.bend[k][2],
             k ? "0.300 0.600 0.900" : "thumb 0 0.600 0.900");
}

static void fingers_poll(XrSession s, bool focused, XrSpace base, XrTime t, VrFingers out[2]) {
    fmode_init();
    static VrFingers sm[2];  // (smoothed: a touch doesn't snap the finger)
    for (int h = 0; h < 2; h++) {
        VrFingers want = {.valid = true};
        bool tracked = false;
        if (g_fmode == 2 && g_ht[h] && focused) {
            XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
            XrHandJointLocationsEXT locs = {XR_TYPE_HAND_JOINT_LOCATIONS_EXT, NULL, XR_FALSE, XR_HAND_JOINT_COUNT_EXT, jl};
            XrHandJointsMotionRangeInfoEXT range = {XR_TYPE_HAND_JOINTS_MOTION_RANGE_INFO_EXT, NULL,
                                                    XR_HAND_JOINTS_MOTION_RANGE_CONFORMING_TO_CONTROLLER_EXT};
            XrHandJointsLocateInfoEXT li = {XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT, g_ext_range ? &range : NULL, base, t};
            if (XR_SUCCEEDED(pLocateHT(g_ht[h], &li, &locs)) && locs.isActive) {
                bool ok = true;
                for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; i++) ok = ok && (jl[i].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT);
                if (ok) bends_from_joints(jl, &want), tracked = true;
            }
        }
        if (!tracked && g_fmode >= 1 && focused) {
            float g = act_float(s, A_GRIP, h), tr = act_float(s, A_TRIG, h);
            if (tr < 0.12f && act_bool(s, A_ITOUCH, h)) tr = 0.12f;  // (resting on the trigger)
            bool thumb = act_bool(s, A_TTOUCH, h);
            static const float kf[3] = {1.2f, 1.45f, 1.0f}, ki[3] = {1.0f, 1.3f, 0.9f}, kt[3] = {0.25f, 0.55f, 0.5f};
            for (int i = 0; i < 3; i++) {
                want.bend[0][i] = thumb ? kt[i] : 0;
                want.bend[1][i] = tr * ki[i];
                for (int k = 2; k < 5; k++) want.bend[k][i] = g * kf[i];
            }
        }
        float a = tracked ? 1.0f : 0.35f;  // (tracking: as it comes; the controller's: eased)
        for (int k = 0; k < 5; k++)
            for (int i = 0; i < 3; i++) sm[h].bend[k][i] += (want.bend[k][i] - sm[h].bend[k][i]) * a;
        sm[h].valid = g_fmode > 0;
        sm[h].tracked = tracked;
        out[h] = sm[h];
    }
    static int test = -1;  // (LEGENDSVR_TEST_JOINTS=1: the joints-to-bends math checked once on a made-up hand)
    if (test < 0 && (test = getenv("LEGENDSVR_TEST_JOINTS") != NULL)) fingers_selftest();
}

// Turning (LEGENDSVR_TURN): "snap" (the default) - a flick of the right stick across turns the view a step at once
// (camera.c), the stick's sideways tilt kept from the game; "smooth": the stick turns the game's camera as on a gamepad.
// (The player's own gamepad always turns it the game's way.) A flick: past 0.7, then back under 0.3 before the next.
static int g_snap = -1;
static int snap_turn(float x) {
    static bool armed = true;
    if (g_snap < 0) { const char *e = getenv("LEGENDSVR_TURN"); g_snap = !(e && !strcmp(e, "smooth")); }
    if (!g_snap || !vr_camera_can_snap()) return 0;
    if (fabsf(x) < 0.3f) armed = true;
    else if (armed && fabsf(x) > 0.7f) armed = false, vr_camera_snap(x > 0 ? 1 : -1);
    return 1;
}

void vr_input_poll(XrSession s, bool focused, XrSpace base, XrTime t, VrFingers out[2]) {
    fingers_poll(s, focused, base, t, out);
    if (vr_api->abi < 2 || !vr_api->set_pad) return;  // (an older recomp: no controller input)
    uint64_t b = 0;
    int32_t ax[4] = {0, 0, 0, 0};
    if (g_have && focused) {  // (xrSyncActions already ran this frame)
        for (int i = 0; i < NBTN; i++) {
            XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
            XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[i], XR_NULL_PATH};
            if (g_act[i] && XR_SUCCEEDED(xrGetActionStateBoolean(s, &gi, &st)) && st.isActive && st.currentState) b |= 1ull << i;
        }
        for (int k = 0; k < 2; k++) {
            XrActionStateVector2f st = {XR_TYPE_ACTION_STATE_VECTOR2F};
            XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[ST_L + k], XR_NULL_PATH};
            if (g_act[ST_L + k] && XR_SUCCEEDED(xrGetActionStateVector2f(s, &gi, &st)) && st.isActive) {
                float x = st.currentState.x, y = st.currentState.y;
                if (k == 1 && snap_turn(x)) x = 0;  // (the right stick across: snap turns)
                ax[k * 2] = (int32_t)(fmaxf(-1.0f, fminf(1.0f, x)) * 32767), ax[k * 2 + 1] = (int32_t)(fmaxf(-1.0f, fminf(1.0f, y)) * 32767);
            }
        }
    }
    vr_api->set_pad(b, ax[0], ax[1], ax[2], ax[3]);
}
