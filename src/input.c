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
static volatile bool g_left_idle = true;
static const char *const k_btn_name[NBTN] = {"a", "b", "x", "y", "lstick", "rstick", "l", "r", "zl", "zr", "plus", "minus",
                                             "dpad_left", "dpad_up", "dpad_right", "dpad_down"};
enum { ST_L = NBTN, ST_R, A_GRIP, A_TRIG, A_ITOUCH, A_TTOUCH, A_HAPTIC, NACT };  // (the sticks: vector2 actions; then the fingers'
// inputs, per hand: the grip's and the trigger's pull, the trigger touched, the thumb on something)
#define A_FINGERS A_GRIP
static int g_test_gripb = -1;  // (LEGENDSVR_TEST_GRIP_BUTTONS: the made-up hands' grips are the game's L / R too)
static XrAction g_act[NACT];
static bool g_have;
static XrPath g_hand_path[2];

typedef struct { int act; const char *path; } Bind;  // (act -1: the grip pose, -2: the aim pose)
#define LH "/user/hand/left/input/"
#define RH "/user/hand/right/input/"
#define AIMS {-2, LH "aim/pose"}, {-2, RH "aim/pose"}
static const Bind k_frame[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"}, AIMS,
    {B_A, RH "b/click"}, {B_B, RH "a/click"}, {B_X, RH "y/click"}, {B_Y, RH "x/click"}, {B_PLUS, RH "menu/click"},
    {B_MINUS, LH "view/click"}, {B_LEFT, LH "dpad_left/click"}, {B_UP, LH "dpad_up/click"}, {B_RIGHT, LH "dpad_right/click"},
    {B_DOWN, LH "dpad_down/click"}, {B_L, LH "bumper/click"}, {B_R, RH "bumper/click"}, {B_ZL, LH "trigger/value"},
    {B_ZR, RH "trigger/value"}, {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"},
    {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "grip/value"}, {A_GRIP, RH "grip/value"},  // (SteamVR 2.18 on the PC refuses these: squeeze/value it is)
    {A_GRIP, LH "squeeze/value"}, {A_GRIP, RH "squeeze/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, RH "x/touch"},
    {A_TTOUCH, RH "y/touch"}, {A_TTOUCH, LH "dpad_up/touch"}, {A_TTOUCH, LH "dpad_down/touch"},
    {A_TTOUCH, LH "dpad_left/touch"}, {A_TTOUCH, LH "dpad_right/touch"},
    {A_HAPTIC, "/user/hand/left/output/haptic"}, {A_HAPTIC, "/user/hand/right/output/haptic"},
};
static const Bind k_touch[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"}, AIMS,
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "y/click"}, {B_Y, LH "x/click"}, {B_PLUS, LH "menu/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "squeeze/value"}, {A_GRIP, RH "squeeze/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, LH "x/touch"},
    {A_TTOUCH, LH "y/touch"}, {A_TTOUCH, LH "thumbrest/touch"}, {A_TTOUCH, RH "thumbrest/touch"},
    {A_HAPTIC, "/user/hand/left/output/haptic"}, {A_HAPTIC, "/user/hand/right/output/haptic"},
};
static const Bind k_index[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"}, AIMS,
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "b/click"}, {B_Y, LH "a/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
    {A_GRIP, LH "squeeze/value"}, {A_GRIP, RH "squeeze/value"}, {A_TRIG, LH "trigger/value"}, {A_TRIG, RH "trigger/value"},
    {A_ITOUCH, LH "trigger/touch"}, {A_ITOUCH, RH "trigger/touch"}, {A_TTOUCH, LH "thumbstick/touch"},
    {A_TTOUCH, RH "thumbstick/touch"}, {A_TTOUCH, LH "a/touch"}, {A_TTOUCH, RH "a/touch"}, {A_TTOUCH, LH "b/touch"},
    {A_TTOUCH, RH "b/touch"}, {A_TTOUCH, LH "trackpad/touch"}, {A_TTOUCH, RH "trackpad/touch"},
    {A_HAPTIC, "/user/hand/left/output/haptic"}, {A_HAPTIC, "/user/hand/right/output/haptic"},
};
static const Bind k_simple[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, AIMS, {B_A, RH "select/click"}, {B_PLUS, LH "menu/click"},
                                {A_HAPTIC, "/user/hand/left/output/haptic"}, {A_HAPTIC, "/user/hand/right/output/haptic"}};
static const Bind k_vive[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, AIMS, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
                              {B_L, LH "squeeze/click"}, {B_R, RH "squeeze/click"}, {B_PLUS, LH "menu/click"},
                              {A_GRIP, LH "squeeze/click"}, {A_GRIP, RH "squeeze/click"}, {A_TRIG, LH "trigger/value"},
                              {A_TRIG, RH "trigger/value"}, {A_TTOUCH, LH "trackpad/touch"}, {A_TTOUCH, RH "trackpad/touch"},
                              {A_HAPTIC, "/user/hand/left/output/haptic"}, {A_HAPTIC, "/user/hand/right/output/haptic"}};

static void suggest(XrInstance inst, const char *profile, const Bind *b, size_t n, XrAction grip, XrAction aim) {
    XrActionSuggestedBinding sb[64];
    size_t k = 0;
    for (size_t i = 0; i < n && k < 64; i++) {
        XrPath p;
        if ((b[i].act >= 0 && !g_act[b[i].act]) || (b[i].act == -2 && !aim)) continue;
        if (!XR_SUCCEEDED(xrStringToPath(inst, b[i].path, &p))) continue;
        sb[k++] = (XrActionSuggestedBinding){b[i].act == -1 ? grip : b[i].act == -2 ? aim : g_act[b[i].act], p};
    }
    XrPath prof;
    xrStringToPath(inst, profile, &prof);
    XrInteractionProfileSuggestedBinding is = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, NULL, prof, (uint32_t)k, sb};
    XrResult r = xrSuggestInteractionProfileBindings(inst, &is);
    if (XR_SUCCEEDED(r)) return;
    // one path the runtime doesn't have refuses them all (SteamVR 2.18 on the PC: the Frame's controllers lost every
    // button): each tried alone with the grips, the refused ones dropped and logged, the rest suggested together
    XrActionSuggestedBinding ok[64];
    size_t m = 0;
    for (size_t i = 0; i < k; i++) {
        XrActionSuggestedBinding one[3];
        uint32_t c = 0;
        for (size_t g = 0; g < k; g++) if (sb[g].action == grip) one[c++] = sb[g];
        if (sb[i].action != grip) one[c++] = sb[i];
        XrInteractionProfileSuggestedBinding t = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, NULL, prof, c, one};
        if (XR_SUCCEEDED(xrSuggestInteractionProfileBindings(inst, &t))) ok[m++] = sb[i];
        else {
            char path[256];
            uint32_t len = 0;
            if (XR_SUCCEEDED(xrPathToString(inst, sb[i].binding, sizeof path, &len, path))) VLOG("controller binding %s %s refused (%d)\n", profile, path, r);
        }
    }
    is.countSuggestedBindings = (uint32_t)m, is.suggestedBindings = ok;
    r = xrSuggestInteractionProfileBindings(inst, &is);
    VLOG("controller bindings for %s: %zu of %zu %s\n", profile, m, k, XR_SUCCEEDED(r) ? "taken" : "refused again");
}

void vr_input_setup(XrInstance inst, XrActionSet set, XrAction grip, XrAction aim, bool frame_ext) {
    xrStringToPath(inst, "/user/hand/left", &g_hand_path[0]);
    xrStringToPath(inst, "/user/hand/right", &g_hand_path[1]);
    static const char *const fname[] = {"grip_curl", "trigger_curl", "trigger_touch", "thumb_touch", "haptic"};
    for (int i = 0; i < NACT; i++) {
        XrActionType ty = i < NBTN ? XR_ACTION_TYPE_BOOLEAN_INPUT : i < A_FINGERS ? XR_ACTION_TYPE_VECTOR2F_INPUT
                        : i == A_GRIP || i == A_TRIG ? XR_ACTION_TYPE_FLOAT_INPUT : i == A_HAPTIC ? XR_ACTION_TYPE_VIBRATION_OUTPUT
                        : XR_ACTION_TYPE_BOOLEAN_INPUT;
        XrActionCreateInfo ac = {XR_TYPE_ACTION_CREATE_INFO, NULL, "", ty};
        if (i >= A_FINGERS) ac.countSubactionPaths = 2, ac.subactionPaths = g_hand_path;  // (per hand)
        const char *n = i < NBTN ? k_btn_name[i] : i == ST_L ? "left_stick" : i == ST_R ? "right_stick" : fname[i - A_FINGERS];
        snprintf(ac.actionName, sizeof ac.actionName, "%s", n);
        snprintf(ac.localizedActionName, sizeof ac.localizedActionName, "Switch %s", n);
        if (!XR_SUCCEEDED(xrCreateAction(set, &ac, &g_act[i]))) g_act[i] = XR_NULL_HANDLE;
        else g_have = true;
    }
    if (frame_ext) suggest(inst, "/interaction_profiles/valve/frame_controller", k_frame, sizeof k_frame / sizeof *k_frame, grip, aim);
    suggest(inst, "/interaction_profiles/oculus/touch_controller", k_touch, sizeof k_touch / sizeof *k_touch, grip, aim);
    suggest(inst, "/interaction_profiles/valve/index_controller", k_index, sizeof k_index / sizeof *k_index, grip, aim);
    suggest(inst, "/interaction_profiles/htc/vive_controller", k_vive, sizeof k_vive / sizeof *k_vive, grip, aim);
    suggest(inst, "/interaction_profiles/khr/simple_controller", k_simple, sizeof k_simple / sizeof *k_simple, grip, aim);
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

// ---- Hand tracking's joints -> the bends. A finger's joint: the signed angle between the bones before and after it
// about the finger's hinge - across the hand (the forward direction x the palm normal) - so it stays right however far
// the finger curls and mirrors for the left hand. The thumb bends another way: its two joints' plain angles. The palm
// normal from the knuckles (little - index) x (middle knuckle - wrist), toward the palm.
// Measured on SteamVR's own reference hand (its Index poses, the skeleton its hand tracking reports): the open hand
// reads these (knuckle, middle, tip; thumb: its two joints) - taken off, so an open hand is the model's flat one. A
// hand that keeps reading more open than them moves them there (another hand model behind the runtime).
static float g_open[2][5][3] = {
    {{0, 0, 0.046f}, {0.564f, 0, 0.169f}, {0.518f, 0, -0.026f}, {0.498f, 0, 0.034f}, {0.262f, 0, -0.038f}},
    {{0, 0, 0.046f}, {0.564f, 0, 0.169f}, {0.518f, 0, -0.026f}, {0.498f, 0, 0.034f}, {0.262f, 0, -0.038f}}};
typedef struct { float x, y, z; } F3;
static F3 f3(XrVector3f v) { return (F3){v.x, v.y, v.z}; }
static F3 fsub(F3 a, F3 b) { return (F3){a.x - b.x, a.y - b.y, a.z - b.z}; }
static float fdot(F3 a, F3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static F3 fcross(F3 a, F3 b) { return (F3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static F3 fnorm(F3 a) { float l = sqrtf(fdot(a, a)); return l > 1e-9f ? (F3){a.x / l, a.y / l, a.z / l} : a; }
static float sangle(F3 a, F3 b, F3 ax) { a = fnorm(a), b = fnorm(b); return atan2f(fdot(fcross(a, b), ax), fdot(a, b)); }
static float uangle(F3 a, F3 b) { a = fnorm(a), b = fnorm(b); return acosf(fminf(fmaxf(fdot(a, b), -1.0f), 1.0f)); }

// raw readings (no offsets): side 0 left, 1 right
static void joint_readings(const XrHandJointLocationEXT *j, int side, float r[5][3]) {
#define P(i) f3(j[i].pose.position)
    F3 n = fnorm(fcross(fsub(P(XR_HAND_JOINT_LITTLE_PROXIMAL_EXT), P(XR_HAND_JOINT_INDEX_PROXIMAL_EXT)),
                        fsub(P(XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT), P(XR_HAND_JOINT_WRIST_EXT))));
    if (side == 1) n = (F3){-n.x, -n.y, -n.z};  // (toward the palm: the right hand's cross product points out of its back)
    F3 L = fnorm(fcross(fnorm(fsub(P(XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT), P(XR_HAND_JOINT_WRIST_EXT))), n));
    static const int base[5] = {XR_HAND_JOINT_THUMB_METACARPAL_EXT, XR_HAND_JOINT_INDEX_METACARPAL_EXT, XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
                                XR_HAND_JOINT_RING_METACARPAL_EXT, XR_HAND_JOINT_LITTLE_METACARPAL_EXT};
    for (int k = 1; k < 5; k++)
        for (int i = 0; i < 3; i++) r[k][i] = sangle(fsub(P(base[k] + i + 1), P(base[k] + i)), fsub(P(base[k] + i + 2), P(base[k] + i + 1)), L);
    int t = base[0];
    r[0][0] = 0;
    r[0][1] = uangle(fsub(P(t + 1), P(t)), fsub(P(t + 2), P(t + 1)));
    r[0][2] = uangle(fsub(P(t + 2), P(t + 1)), fsub(P(t + 3), P(t + 2)));
#undef P
}

// One Euro filter (Casiez et al. 2012): little smoothing when fast, more when still - tracked fingers stop shimmering
// without lagging a quick move. Per joint, at the headset's frame rate.
typedef struct { float x, dx; bool init; } Euro;
static float euro(Euro *e, float v, float dt) {
    const float mincut = 1.5f, beta = 0.6f, dcut = 1.0f;
    if (!e->init || dt <= 0) { e->x = v, e->dx = 0, e->init = true; return v; }
    float ad = 1.0f / (1.0f + 1.0f / (6.2831853f * dcut * dt));
    e->dx += ((v - e->x) / dt - e->dx) * ad;
    float cut = mincut + beta * fabsf(e->dx), a = 1.0f / (1.0f + 1.0f / (6.2831853f * cut * dt));
    e->x += (v - e->x) * a;
    return e->x;
}

static void bends_from_joints(const XrHandJointLocationEXT *j, int side, float dt, VrFingers *f) {
    static Euro flt[2][5][3];
    float r[5][3];
    joint_readings(j, side, r);
    for (int k = 0; k < 5; k++)
        for (int i = 0; i < 3; i++) {
            if (k && i == 1) continue;  // (a finger's middle joint reads 0 open: nothing to learn there)
            // (eased: a glitch of one frame hardly moves it, another hand model's open hand is learned within a second)
            if (r[k][i] < g_open[side][k][i]) g_open[side][k][i] += (r[k][i] - g_open[side][k][i]) * 0.05f;
        }
    for (int k = 0; k < 5; k++)
        for (int i = 0; i < 3; i++) f->bend[k][i] = euro(&flt[side][k][i], fminf(fmaxf(r[k][i] - g_open[side][k][i], -0.3f), 1.9f), dt);
    f->bend[0][0] = 0;
    // the wrist: its place, and the palm's turn
    f->wrist_valid = (j[XR_HAND_JOINT_PALM_EXT].locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
    XrPosef pp = j[XR_HAND_JOINT_PALM_EXT].pose;
    XrVector3f w = j[XR_HAND_JOINT_WRIST_EXT].pose.position;
    f->wrist = (VrPose){{pp.orientation.x, pp.orientation.y, pp.orientation.z, pp.orientation.w}, {w.x, w.y, w.z}};
    f->valid = f->tracked = true;
}

// The controller's inputs -> the bends, from the same reference hand's poses (each joint's turn from its open hand):
// relaxed (SteamVR's rest pose), around the grip, the index resting on / pulling the trigger, the thumb on a button
static const float k_relaxed[5][3] = {{0, 0.5f, 0.35f}, {0, 0.37f, 0}, {0, 0.31f, 0.31f}, {0, 0.26f, 0.23f}, {0, 0.26f, 0.26f}};
static const float k_grip[5][3] = {{0}, {0}, {0.53f, 1.15f, 0.54f}, {0.62f, 1.19f, 0.16f}, {0.94f, 1.02f, 0.14f}};
static const float k_trig_rest[3] = {0, 0.72f, 0.21f}, k_trig_pull[3] = {0, 0.89f, 0.53f}, k_thumb_on[3] = {0, 0.52f, 0.90f};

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

// (test) A made-up right hand - fingers along -z, palm toward -y - read flat, then with each finger's joints bent toward
// the palm by known angles: the difference of the readings should be those angles
static void make_hand(XrHandJointLocationEXT *j, const float bend[3]) {
    memset(j, 0, sizeof *j * XR_HAND_JOINT_COUNT_EXT);
    for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; i++) j[i].pose.orientation.w = 1;
    static const float seg[4] = {0.06f, 0.04f, 0.025f, 0.02f};
    static const int base[5] = {XR_HAND_JOINT_THUMB_METACARPAL_EXT, XR_HAND_JOINT_INDEX_METACARPAL_EXT, XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
                                XR_HAND_JOINT_RING_METACARPAL_EXT, XR_HAND_JOINT_LITTLE_METACARPAL_EXT};
    j[XR_HAND_JOINT_WRIST_EXT].pose.position = (XrVector3f){0, 0, 0};
    for (int k = 0; k < 5; k++) {  // (right hand, palm down: the thumb at -x... the little finger at +x)
        float x = (k - 2.0f) * 0.02f, y = 0, z = -0.02f, ang = 0;
        j[base[k]].pose.position = (XrVector3f){x, y, z};
        for (int i = 0; i < (k ? 4 : 3); i++) {
            if (i >= 1 || !k) ang += k ? bend[i - 1] : (i ? bend[i] : 0);
            y -= seg[i] * sinf(ang), z -= seg[i] * cosf(ang);
            j[base[k] + i + 1].pose.position = (XrVector3f){x, y, z};
        }
    }
}
static void fingers_selftest(void) {
    static const float flat[3] = {0}, bent[3] = {0.3f, 0.6f, 0.9f};
    XrHandJointLocationEXT j[XR_HAND_JOINT_COUNT_EXT];
    float r0[5][3], r1[5][3];
    make_hand(j, flat);
    joint_readings(j, 1, r0);
    make_hand(j, bent);
    joint_readings(j, 1, r1);
    for (int k = 0; k < 5; k++)
        VLOG("fingers test: finger %d bends %.3f %.3f %.3f (made %s)\n", k, r1[k][0] - r0[k][0], r1[k][1] - r0[k][1], r1[k][2] - r0[k][2],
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
                static XrTime last[2];
                float dt = last[h] && t > last[h] ? (float)((double)(t - last[h]) * 1e-9) : 0.011f;
                last[h] = t;
                if (ok) bends_from_joints(jl, h, fminf(dt, 0.1f), &want), tracked = true;
            }
        }
        static int test_track = -1;  // (LEGENDSVR_TEST_TRACK=1: a made-up tracked hand closing and opening, through the
        // whole tracking path - the left hand mirrored; camera.c's made-up controllers place it)
        if (test_track < 0) test_track = getenv("LEGENDSVR_TEST_TRACK") != NULL;
        if (test_track && !tracked) {
            static float ph;
            ph += 0.02f;
            float k = 0.5f - 0.5f * cosf(ph), bent[3] = {0.9f * k, 1.4f * k, 0.8f * k};
            XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
            make_hand(jl, bent);
            for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; i++) {
                if (!h) jl[i].pose.position.x = -jl[i].pose.position.x;
                jl[i].locationFlags = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            }
            bends_from_joints(jl, h, 0.011f, &want), tracked = true;
        }
        if (!tracked && g_fmode >= 1 && focused) {
            float g = act_float(s, A_GRIP, h), tr = act_float(s, A_TRIG, h);
            bool on_trig = tr > 0.02f || act_bool(s, A_ITOUCH, h), thumb = act_bool(s, A_TTOUCH, h);
            for (int i = 0; i < 3; i++) {
                want.bend[0][i] = thumb ? k_thumb_on[i] : k_relaxed[0][i];
                want.bend[1][i] = on_trig ? k_trig_rest[i] + (k_trig_pull[i] - k_trig_rest[i]) * tr : k_relaxed[1][i];
                for (int k = 2; k < 5; k++) want.bend[k][i] = k_relaxed[k][i] + (k_grip[k][i] - k_relaxed[k][i]) * g;
            }
        }
        if (!tracked && !(g_fmode >= 1 && focused))  // (no input at all: the relaxed hand)
            for (int k = 0; k < 5; k++) for (int i = 0; i < 3; i++) want.bend[k][i] = k_relaxed[k][i];
        float a = tracked ? 1.0f : 0.35f;  // (tracking: filtered already; the controller's: eased)
        for (int k = 0; k < 5; k++)
            for (int i = 0; i < 3; i++) sm[h].bend[k][i] += (want.bend[k][i] - sm[h].bend[k][i]) * a;
        sm[h].valid = g_fmode > 0;
        sm[h].tracked = tracked;
        sm[h].wrist_valid = tracked && want.wrist_valid;
        sm[h].grip = focused && g_fmode >= 0 ? act_float(s, A_GRIP, h) : 0;
        sm[h].trigger = focused && g_fmode >= 0 ? act_float(s, A_TRIG, h) : 0;
        sm[h].wrist = want.wrist;
        out[h] = sm[h];
    }
    static int test = -1;  // (LEGENDSVR_TEST_JOINTS=1: the joints-to-bends math checked once on a made-up hand)
    if (test < 0 && (test = getenv("LEGENDSVR_TEST_JOINTS") != NULL)) fingers_selftest();
}

static volatile int g_buzz_ms[2];
static volatile float g_buzz_amp[2];
void vr_haptic(int hand, float amplitude, float seconds) {
    if (hand < 0 || hand > 1) return;
    g_buzz_amp[hand] = amplitude;
    __atomic_store_n(&g_buzz_ms[hand], (int)(seconds * 1000) > 0 ? (int)(seconds * 1000) : 1, __ATOMIC_RELAXED);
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

void vr_input_poll(XrSession s, bool focused, XrSpace base, XrTime t, VrViews *v) {
    fingers_poll(s, focused, base, t, v->fingers);
    uint64_t b = 0;
    int32_t ax[4] = {0, 0, 0, 0};
    float st[2][2] = {{0, 0}, {0, 0}};
    bool st_ok[2] = {false, false};
    if (g_have && focused) {  // (xrSyncActions already ran this frame)
        for (int i = 0; i < NBTN; i++) {
            XrActionStateBoolean bs = {XR_TYPE_ACTION_STATE_BOOLEAN};
            XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[i], XR_NULL_PATH};
            if (g_act[i] && XR_SUCCEEDED(xrGetActionStateBoolean(s, &gi, &bs)) && bs.isActive && bs.currentState) b |= 1ull << i;
        }
        for (int k = 0; k < 2; k++) {
            XrActionStateVector2f vs = {XR_TYPE_ACTION_STATE_VECTOR2F};
            XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO, NULL, g_act[ST_L + k], XR_NULL_PATH};
            if (g_act[ST_L + k] && XR_SUCCEEDED(xrGetActionStateVector2f(s, &gi, &vs)) && vs.isActive)
                st[k][0] = vs.currentState.x, st[k][1] = vs.currentState.y, st_ok[k] = true;
        }
    }
    // The height menu: hold + a second (or both stick buttons: the Index has no +) - while it's open the controllers are
    // its own, the game gets nothing (the belt, snap turns, the buttons); a short press of + still goes to the game
    VrMenuIn mi = {.plus = (b >> B_PLUS) & 1, .sticks = ((b >> B_LSTICK) & 1) && ((b >> B_RSTICK) & 1), .b = (b >> B_B) & 1,
                   .trigger = {v->fingers[0].trigger, v->fingers[1].trigger}, .stick = {{st[0][0], st[0][1]}, {st[1][0], st[1][1]}}};
    uint64_t tb = vr_menu_test(v, &mi);  // (LEGENDSVR_TEST_MENU: made-up presses - into mi, and the game's buttons it presses)
    if (tb) b |= tb, mi.b |= (tb >> B_B) & 1;
    int m = vr_menu_input(v, &mi);
    b &= ~(1ull << B_PLUS);
    if (m & VR_MENU_PLUS) b |= 1ull << B_PLUS;
    // (just closed: what closed it - the trigger on Done, B, the stick - and whatever else is held stays the menu's until
    // let go, not a press for the game)
    static bool was_open, guard;
    if (was_open && !(m & VR_MENU_TAKES)) guard = true;
    was_open = (m & VR_MENU_TAKES) != 0;
    if (guard) {
        bool held = b || mi.trigger[0] > 0.2f || mi.trigger[1] > 0.2f;
        for (int k = 0; k < 2; k++) held |= fabsf(st[k][0]) > 0.3f || fabsf(st[k][1]) > 0.3f;
        if (held) m |= VR_MENU_TAKES;
        else guard = false;
    }
    if (m & VR_MENU_TAKES) {
        static uint64_t said;
        if (b && vr_present_count > said + 60) said = vr_present_count, VLOG("menu: open - the game's buttons kept from it (held 0x%llx)\n", (unsigned long long)b);
        b = 0, st_ok[0] = st_ok[1] = false;
    } else if (tb) {
        static uint64_t said;
        if (vr_present_count > said + 60) said = vr_present_count, VLOG("input: buttons 0x%llx to the game\n", (unsigned long long)b);
    }
    for (int k = 0; k < 2; k++) {
        if (!st_ok[k]) continue;
        float x = st[k][0], y = st[k][1];
        if (vr_throw_stick(k, x)) x = 0;      // (the hand holding an empty ball: its stick picks the ball)
        else if (k == 1 && snap_turn(x)) x = 0;  // (the right stick across: snap turns)
        ax[k * 2] = (int32_t)(fmaxf(-1.0f, fminf(1.0f, x)) * 32767), ax[k * 2 + 1] = (int32_t)(fmaxf(-1.0f, fminf(1.0f, y)) * 32767);
    }
    if (vr_api->abi < 2 || !vr_api->set_pad) return;  // (an older recomp: no controller input)
    {   // (LEGENDSVR_TEST_FLICK=<present>: two flicks of the right stick then, 20 presents apart - the belt's ball kinds)
        static long tf = -1;
        if (tf < 0) tf = getenv("LEGENDSVR_TEST_FLICK") ? atol(getenv("LEGENDSVR_TEST_FLICK")) : 0;
        long k = (long)vr_present_count - tf;
        if (tf && k >= -10 && k < 40) vr_throw_stick(1, k >= 0 && (k % 15) < 4 ? 1.0f : 0.0f);
    }
    {   // (LEGENDSVR_TEST_GRIP_BUTTONS=1: the made-up hands' grips (the pose sweep's g=) are the game's L / R too, as a
        // controller's are - tests of what reaches the game)
        if (g_test_gripb < 0) g_test_gripb = getenv("LEGENDSVR_TEST_GRIP_BUTTONS") && atoi(getenv("LEGENDSVR_TEST_GRIP_BUTTONS")) != 0;
        if (g_test_gripb) for (int h = 0; h < 2; h++) if (vr_collide_grip(h) > 0.5f) b |= 1ull << (B_L + h);
    }
    if (!(m & VR_MENU_TAKES)) {
        b &= ~vr_throw_mask();     // (a grip at the belt isn't the game's L / R)
        b &= ~vr_collide_mask(b);  // (nor one taking hold of a Pokemon, or holding one up)
        b &= ~vr_climb_mask(b);    // (nor one taking hold of the world - climbing)
        b |= vr_throw_buttons();  // (the belt's presses: the wheel, the throw)
        static uint64_t lr;  // (the game's L / R as sent: the test's log)
        if (g_test_gripb > 0 && (b & (3ull << B_L)) != lr) lr = b & (3ull << B_L), VLOG("input: the game's L / R now %s%s%s\n", lr ? "" : "up", lr >> B_L & 1 ? "L " : "", lr >> B_R & 1 ? "R" : "");
    }
    for (int h = 0; h < 2; h++) {  // (buzzes asked for since the last poll)
        int ms = __atomic_exchange_n(&g_buzz_ms[h], 0, __ATOMIC_RELAXED);
        if (ms <= 0 || !g_act[A_HAPTIC] || !focused) continue;
        XrHapticVibration hv = {XR_TYPE_HAPTIC_VIBRATION, NULL, (XrDuration)ms * 1000000, XR_FREQUENCY_UNSPECIFIED, g_buzz_amp[h]};
        XrHapticActionInfo hi = {XR_TYPE_HAPTIC_ACTION_INFO, NULL, g_act[A_HAPTIC], g_hand_path[h]};
        xrApplyHapticFeedback(s, &hi, (const XrHapticBaseHeader *)&hv);
    }
    {   // (LEGENDSVR_TEST_STICK=<present>: the left stick from then - a walk ahead 1.5 s, still 2.5 s, a run ahead 1 s, still,
        // a walk right 0.7 s, still: the legs' blend between the game's walk and the stance)
        static long ts = -1;
        if (ts < 0) ts = getenv("LEGENDSVR_TEST_STICK") ? atol(getenv("LEGENDSVR_TEST_STICK")) : 0;
        long k = (long)vr_present_count - ts;
        if (ts && k >= 0 && k < 640) {
            if (k < 90) ax[1] = 14000;
            else if (k >= 240 && k < 300) ax[1] = 32767;
            else if (k >= 450 && k < 490) ax[0] = 14000;
        }
    }
    if (vr_climb_stick()) ax[0] = ax[1] = 0;  // (climbing: the game's walk would fight the pull)
    g_left_idle = abs(ax[0]) < 8000 && abs(ax[1]) < 8000;
    vr_api->set_pad(b, ax[0], ax[1], ax[2], ax[3]);
}
bool vr_input_left_idle(void) { return g_left_idle; }  // (the left stick near its middle: not walking)
