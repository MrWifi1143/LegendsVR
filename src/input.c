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
enum { ST_L = NBTN, ST_R, NACT };  // (the sticks: vector2 actions)
static XrAction g_act[NACT];
static bool g_have;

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
};
static const Bind k_touch[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"},
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "y/click"}, {B_Y, LH "x/click"}, {B_PLUS, LH "menu/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
};
static const Bind k_index[] = {
    {-1, LH "grip/pose"}, {-1, RH "grip/pose"},
    {B_A, RH "a/click"}, {B_B, RH "b/click"}, {B_X, LH "b/click"}, {B_Y, LH "a/click"},
    {B_L, LH "squeeze/value"}, {B_R, RH "squeeze/value"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
    {B_LSTICK, LH "thumbstick/click"}, {B_RSTICK, RH "thumbstick/click"}, {ST_L, LH "thumbstick"}, {ST_R, RH "thumbstick"},
};
static const Bind k_simple[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, {B_A, RH "select/click"}, {B_PLUS, LH "menu/click"}};
static const Bind k_vive[] = {{-1, LH "grip/pose"}, {-1, RH "grip/pose"}, {B_ZL, LH "trigger/value"}, {B_ZR, RH "trigger/value"},
                              {B_L, LH "squeeze/click"}, {B_R, RH "squeeze/click"}, {B_PLUS, LH "menu/click"}};

static void suggest(XrInstance inst, const char *profile, const Bind *b, size_t n, XrAction grip) {
    XrActionSuggestedBinding sb[32];
    size_t k = 0;
    for (size_t i = 0; i < n && k < 32; i++) {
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
    for (int i = 0; i < NACT; i++) {
        XrActionCreateInfo ac = {XR_TYPE_ACTION_CREATE_INFO, NULL, "", i < NBTN ? XR_ACTION_TYPE_BOOLEAN_INPUT : XR_ACTION_TYPE_VECTOR2F_INPUT};
        const char *n = i < NBTN ? k_btn_name[i] : i == ST_L ? "left_stick" : "right_stick";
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

void vr_input_poll(XrSession s, bool focused) {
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
