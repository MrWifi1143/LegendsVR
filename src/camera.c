// Per-game camera hooks (milestone 2: the headset drives the game camera). Until a game's camera is found, nothing is
// hooked and the mod shows the game on a virtual screen (vrmod.c, cinema mode).
//
// Legends: Arceus 1.1.1 (main build id AEE8F150DDA1B5A8): the render camera's update, twice a frame,
//     0x7002994b70(RenderCamera *cam)
// takes the camera node's world matrix (a virtual call) and writes the camera's eye and view matrix:
//     +0x234 near, +0x238 far, +0x23c vertical field of view (radians), +0x240 aspect
//     +0x260 eye (x, y, z, 0)
//     +0x270, +0x280, +0x290  the view matrix' first three columns: (X.x, Y.x, Z.x, 0), (X.y, Y.y, Z.y, 0), (X.z, Y.z, Z.z, 0)
//                             - X right, Y up, Z back (the camera looks along -Z), in world space
//     +0x2a0 (-X.eye, -Y.eye, -Z.eye, 1)
//     +0x2b0 the projection matrix (rebuilt from the field of view and aspect later in the frame: writing it does nothing)
// which the renderer copies into its per-view constants (the scene's vertex shaders, constant buffer 4). The hook runs
// the game's function, then turns and moves that camera by the headset's view: the game's camera stays the base (the
// right stick still turns it; its pitch is dropped so the horizon stays level and the head pitches), the eye's
// rotation and position apply in that base, and the field of view becomes the symmetric one around the eye's. Found
// with the runtime's research switches (LARECOMP_FIND_VIEW_AT, LARECOMP_CAMSCAN, LARECOMP_HWWATCH[_SRC],
// LARECOMP_HOOK_DUMP); 0x7002812074, the setter of another camera object fed by the same controller, does not reach
// the image.
//
// Stereo: one eye per game frame, alternating (LEGENDSVR_STEREO=0: both eyes see the head's view). Both updates of a
// frame use the same setup, kept by present count for vrmod.c to show each image with what it was drawn with.
#include <math.h>
#include <stdio.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vrmod.h"


static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static VrViews g_views;
static float g_scale = 1.0f;      // LEGENDSVR_WORLD_SCALE: game units per meter (Legends: Arceus' world is in meters)
// Your height matched to the character's (LEGENDSVR_MATCH_HEIGHT=0: off, your movement 1:1 in meters): your head's and
// hands' movement is scaled by the character's eye height over yours, so your reach is its reach - its arms don't
// stretch for a tall player's hands or bunch up for a short one's - and the world, the hands, your eyes' distance apart
// all scale alike, so your hands still look exactly where they are. Your eye height: LEGENDSVR_HEIGHT (your height,
// cm - eyes at 93.5% of it) or, auto, measured over the floor (the runtime's STAGE space): the highest you've stood
// (a second's average), from 3 s of standing on - 1.35 m at least; again after a recenter.
// Standing, your eyes are at the character's when you stand straight - your head's height over the floor against your eye
// height - not where your head happened to be at the start; seated (LEGENDSVR_SEATED=1) from where it was at the start
// (or the last recenter), your height not measured (LEGENDSVR_HEIGHT, else from your arm span) and crouching off.
// LEGENDSVR_FLOOR_OFFSET: cm the runtime's floor is off (+: the real floor is higher) - the height menu sets these.
static bool g_match = true;
static bool g_crouch = true;      // LEGENDSVR_CROUCH=0: your crouching doesn't crouch your character
static volatile float g_height_cm;  // (0: auto)
static float g_user_eye;          // (meters; 0 not known yet: an average adult's 1.63 m)
static float g_k = 1.0f;          // (your movement's scale, eased toward the target)
static volatile bool g_user_reset;
static volatile float g_floor_eye;  // (your eyes over the floor now - the runtime's STAGE, corrected - 0: not known)
static volatile float g_floor_off;  // LEGENDSVR_FLOOR_OFFSET (meters here)
static volatile bool g_seated;      // LEGENDSVR_SEATED=1
static bool g_stand_eye;            // (your crouch crouched the character: the eyes at the standing head's height - body.c)
static volatile float g_floor_y;    // (the real floor's height in the local space; g_floor_have: known)
static volatile bool g_floor_have;
static volatile float g_rc_yaw;     // (the height menu's recenter: the local space's heading that is ahead - radians)
static volatile float g_test_eye_feet;  // (the eye over the character's feet last drawn, meters: the menu test's log)
float vr_test_eye_feet(void) { return g_test_eye_feet; }
static bool g_keep_pitch;          // LEGENDSVR_KEEP_PITCH=1: the game camera's pitch stays (the head adds to it)
static bool g_stereo = true;       // LEGENDSVR_STEREO=0: mono
static bool g_no_head;             // LEGENDSVR_TEST_NOHEAD=1: the head pose is ignored (tests: the simulated headset wobbles)
static float g_test_yaw;           // LEGENDSVR_TEST_YAW=<degrees>: a fixed extra yaw (testing without a headset)
static uint64_t g_test_step;       // LEGENDSVR_TEST_STEP=<present>: 45 degrees more from that present on (latency)
static float g_test_fov;           // LEGENDSVR_TEST_FOV=<degrees>: a vertical field of view instead of the headset's
// First person (LEGENDSVR_FIRST_PERSON, on by default): both eyes at the player character's head - the character's
// feet (where its body stands) + the eye height, a little in front of the face (so the head's own model isn't in the
// way), and your head's movement on top; the game camera only gives the direction (the right stick still turns it)
static bool g_first = true;
static float g_eye_height = 1.45f;  // LEGENDSVR_EYE_HEIGHT: meters above the character's feet
static float g_face = 0.12f;        // LEGENDSVR_FACE_OFFSET: meters in front of the head
static float g_near = 0.03f;        // LEGENDSVR_NEAR: the near plane in first person (the game's is far for a body this close)
// ... where the character's head is known (body.c: the head joint as drawn - crouching, riding, swimming move it), the
// eyes are that far above and in front of it instead, the head's animated bobbing smoothed away
static float g_eye_up = 0.08f;      // LEGENDSVR_EYE_UP: meters above the head joint (it's at the top of the neck)
static float g_eye_fwd = 0.10f;     // LEGENDSVR_EYE_FORWARD: meters in front of it (as yours sit well ahead of your neck;
                                    // 0.06 left the chest inside a round collar in view looking down)
// LEGENDSVR_HEAD_SETTLE: seconds the eyes take to follow the head's move from the feet (a time constant: 0.5 lets through
// under a tenth of a running stride's bob - measured ±7 cm of the head joint at 3.3 a second in Legends: Arceus, of which
// the old 12 % a frame let ±5 cm into your eyes; crouching or swimming still come within about half a second; 0: at once)
static float g_head_settle = 0.5f;
static bool g_test_hands;           // LEGENDSVR_TEST_HANDS=1: made-up controllers in front of you (tests without them)

// The setups by present count, with the view each camera update of that frame wrote (its first column and
// translation: what cbuf_bound finds again in the per-view constants the frame draws with)
#define RING 16
#undef NSIG  // (signal.h's, on Windows)
#define NSIG 4
static struct { uint64_t present; VrShot shot; float sig[NSIG][6], view1[NSIG][16]; int nsig; } g_ring[RING];
static volatile uint64_t g_drawn = 0;
static VrPose g_tov_pose, g_tov_head;  // (tests: the sweep's latest camera and made-up head - the mod's drawing from them)
static uint64_t g_tov_present;  // the present count of the setup the frame being recorded draws with

typedef struct { float x, y, z; } V3;
static V3 g_test_cam;               // (LEGENDSVR_TEST_CAM: the mirror camera's offset, world)
static float g_yaw_step = 20.0f;    // LEGENDSVR_YAW_STEP (render_cam: the game camera's own turns in steps)
static float g_event_turn = 60.0f;  // LEGENDSVR_EVENT_TURN (render_cam: an event's heading held unless the body turns this far away)
static bool g_snap_on = true;       // (LEGENDSVR_TURN: snap turning chosen)
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static V3 norm(V3 a) {
    float l = sqrtf(dot(a, a));
    return l > 1e-6f ? mul(a, 1.0f / l) : a;
}
// q (x, y, z, w) applied to v
static V3 qrot(const float q[4], V3 v) {
    V3 u = v3(q[0], q[1], q[2]);
    V3 t = mul(cross(u, v), 2.0f);
    return add(add(v, mul(t, q[3])), cross(u, t));
}
static void qmul(const float a[4], const float b[4], float out[4]) {
    float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    memcpy(out, r, sizeof r);
}

// The setup for the frame being prepared now (present count `present`): made once, the same for both updates
static VrShot shot_for(uint64_t present) {
    pthread_mutex_lock(&g_lock);
    unsigned slot = present % RING;
    if (g_ring[slot].present == present && g_ring[slot].shot.valid) {
        VrShot s = g_ring[slot].shot;
        pthread_mutex_unlock(&g_lock);
        return s;
    }
    VrViews v = g_views;
    VrShot s = {.valid = true, .eye = -1, .pose = {{0, 0, 0, 1}, {0, 0, 0}}, .fov = {-0.83f, 0.83f, 0.4663f, -0.4663f}};  // (no head yet: the game's own)
    if (v.valid) {
        s.head = v.head;
        for (int h = 0; h < 2; h++) s.hand_ok[h] = v.hand_valid[h], s.hand[h] = v.hand[h];
    }
    if (v.valid && !g_no_head) {
        if (vr_pairs) {  // (both eyes of this moment: eye 0 drawn by the game, eye 1 by the recomp's second run)
            s.eye = 0, s.pair = true;
            s.pose = v.eye[0], s.fov = v.fov[0];
            s.pose1 = v.eye[1], s.fov1 = v.fov[1];
            static float ipd_k = -1;  // (LEGENDSVR_TEST_IPD=<k>: the eyes k times as far apart - eye 1's artifacts show)
            if (ipd_k < 0) ipd_k = getenv("LEGENDSVR_TEST_IPD") ? (float)atof(getenv("LEGENDSVR_TEST_IPD")) : 1.0f;
            if (ipd_k != 1.0f) for (int i = 0; i < 3; i++) s.pose1.p[i] = s.pose.p[i] + (s.pose1.p[i] - s.pose.p[i]) * ipd_k;
        } else if (g_stereo) {
            // (eyes taken in turn by the setups the game asks for - not by present number: a frame the game doesn't
            // draw again would show one eye twice)
            static int next_eye;
            s.eye = next_eye, next_eye ^= 1;
            s.pose = v.eye[s.eye];
            s.fov = v.fov[s.eye];
        } else {  // the head, seeing what both eyes see
            s.pose = v.head;
            s.fov = (VrFov){fminf(v.fov[0].l, v.fov[1].l), fmaxf(v.fov[0].r, v.fov[1].r), fmaxf(v.fov[0].u, v.fov[1].u),
                            fminf(v.fov[0].d, v.fov[1].d)};
        }
    }
    if (g_test_fov > 0) {
        float t = tanf(g_test_fov * 3.14159265f / 360.0f);
        s.fov = (VrFov){-t * 16 / 9, t * 16 / 9, t, -t};
    }
    // the game draws a symmetric frustum in its image's shape, just around the eye's (wider than it across, for a
    // headset's eye is near square): the image isn't stretched, and the eye's part of it keeps the full height
    float hx = fmaxf(-s.fov.l, s.fov.r), hy = fmaxf(s.fov.u, -s.fov.d), a = vr_image_aspect > 0.1f ? vr_image_aspect : 16.0f / 9.0f;
    if (s.pair) hx = fmaxf(hx, fmaxf(-s.fov1.l, s.fov1.r)), hy = fmaxf(hy, fmaxf(s.fov1.u, -s.fov1.d));  // (one frustum for both)
    s.ry = fmaxf(hy, hx / a), s.rx = s.ry * a;
    float yaw = g_test_yaw * 3.14159265f / 180.0f;
    if (getenv("LEGENDSVR_TEST_EYEYAW") && s.eye >= 0) yaw += (s.eye ? -20.0f : 20.0f) * 3.14159265f / 180.0f;  // (eye test)
    if (g_test_step && present >= g_test_step) {
        static bool said;
        if (!said) said = true, VLOG("test step: camera turned at present %llu\n", (unsigned long long)present);
        yaw += 45.0f * 3.14159265f / 180.0f;
    }
    if (yaw != 0.0f) {
        float qy[4] = {0, sinf(yaw / 2), 0, cosf(yaw / 2)};
        qmul(qy, s.pose.q, s.pose.q);
    }
    if (getenv("LEGENDSVR_TEST_PITCH") || vr_menu_test_pitch() != 0) {  // (tests: looking up / down by that many degrees)
        float p = (vr_menu_test_pitch() != 0 ? vr_menu_test_pitch() : (float)atof(getenv("LEGENDSVR_TEST_PITCH"))) * 3.14159265f / 180.0f;
        float qp[4] = {sinf(p / 2), 0, 0, cosf(p / 2)};
        qmul(s.pose.q, qp, s.pose.q);
    }
    g_ring[slot].present = present;
    g_ring[slot].shot = s;
    g_ring[slot].nsig = 0;
    pthread_mutex_unlock(&g_lock);
    return s;
}

// Where your head was at the start (the first valid views): first person puts that at the character's head, so only
// your head's movement from there moves the eyes
static volatile bool g_origin_have;
void vr_camera_recenter(void) { g_origin_have = false, g_user_reset = true, g_rc_yaw = 0; }  // (vrmod.c: the headset's space was recentered: your height measured again too)
static V3 head_origin(void) {
    bool have = g_origin_have;
    static V3 o;
    pthread_mutex_lock(&g_lock);
    if (!have && g_views.valid && !g_no_head) {
        g_origin_have = true, o = v3(g_views.head.p[0], g_views.head.p[1], g_views.head.p[2]);
        VLOG("first person: your head here is the character's\n");
    }
    pthread_mutex_unlock(&g_lock);
    return o;
}

// Your eye height (meters) and the scale your movement takes (track_scale: world units per meter of it). Seated without a
// height set: from your arm span (controller to controller, about 0.92 of your height) when it's been measured
static float user_eye(void) {
    if (g_height_cm > 0) return g_height_cm * 0.00935f;
    if (g_seated) { float sp = vr_arm_span(); return sp > 0.8f ? sp / 0.92f * 0.935f : 1.63f; }
    return g_user_eye > 0 ? g_user_eye : 1.63f;
}
float vr_user_size(void) { return user_eye() / 1.63f; }
float vr_user_height(void) { return user_eye() / 0.935f; }
float vr_height_cm(void) { return g_height_cm; }
void vr_set_height_cm(float cm) { g_height_cm = cm > 0 ? cm : 0; }
float vr_floor_offset(void) { return g_floor_off; }
void vr_set_floor_offset(float m) { g_floor_off = m; }
bool vr_seated(void) { return g_seated; }
void vr_set_seated(bool on) {
    if (on != g_seated) g_seated = on, g_origin_have = false, VLOG("%s\n", on ? "seated: your height not measured, crouching off" : "standing");
}
float vr_eye_over_floor(void) { return g_floor_eye; }
// The view's start where your head is now - your facing ahead (the height menu's Recenter: no runtime has one an
// application can ask for); standing, the height stays the floor's
void vr_camera_recenter_here(void) {
    pthread_mutex_lock(&g_lock);
    VrViews v = g_views;
    pthread_mutex_unlock(&g_lock);
    if (!v.valid) return;
    V3 f = qrot(v.head.q, v3(0, 0, -1));
    if (f.x * f.x + f.z * f.z > 1e-4f) g_rc_yaw = atan2f(-f.x, -f.z);
    g_origin_have = false;
    VLOG("recentered: your facing is ahead (%.0f degrees in the headset's space), your head here the character's\n", g_rc_yaw * 57.29578f);
}
// Where your eyes are the character's: where your head was at the start (or the last recenter); standing with a floor,
// its height where your eyes are when you stand straight
static V3 view_origin(void) {
    V3 o = head_origin();
    if (!g_seated && g_floor_have) o.y = g_floor_y + user_eye();
    return o;
}
static float track_scale(float dt) {
    VrViews v;
    pthread_mutex_lock(&g_lock);
    v = g_views;
    pthread_mutex_unlock(&g_lock);
    static float avg, since, best;
    if (g_user_reset) g_user_reset = false, since = 0, best = 0;
    float ef = v.valid && v.floor_valid ? v.eye_floor - g_floor_off : 0;  // (over the real floor)
    g_floor_eye = ef;
    if (v.valid && v.floor_valid) g_floor_y = v.head.p[1] - ef, g_floor_have = true;
    if (g_height_cm <= 0 && !g_seated && v.valid && v.floor_valid && ef > 0.5f && ef < 2.5f) {
        avg = since > 0 ? avg + (ef - avg) * fminf(dt, 1.0f) : ef;  // (a second's average: no jumps)
        since += dt;
        if (since > 3.0f && avg > best + 0.005f) {
            best = avg;
            float e = fminf(fmaxf(best, 1.35f), 2.05f);
            if (fabsf(e - g_user_eye) > 0.01f) {
                g_user_eye = e;
                float ce = vr_body_eye_height() / g_scale + g_eye_up;
                VLOG("your eyes %.2f m over the floor (the character's %.2f m): your movement x%.2f\n", e, ce,
                     g_match && ce > 0.5f ? fminf(fmaxf(ce / e, 0.6f), 1.5f) : 1.0f);
            }
        }
    }
    float ce = vr_body_eye_height() / g_scale + g_eye_up, kt = g_match && ce > 0.5f ? fminf(fmaxf(ce / user_eye(), 0.6f), 1.5f) : 1.0f;
    static float said_ce;
    if (ce > 0.5f && fabsf(ce - said_ce) > 0.02f)
        said_ce = ce, VLOG("the character's eyes %.2f m over its feet, yours %.2f m%s: your movement x%.2f\n", ce, user_eye(),
                           g_height_cm > 0 ? " (height)" : g_user_eye > 0 ? " (measured)" : " (not measured yet: an average adult's)", kt);
    g_k += (kt - g_k) * fminf(dt, 1.0f);  // (eased over a second: a new measure doesn't jerk the view)
    return g_scale * g_k;
}

// The guest's registers: x0..x30 are the first 31 64-bit words of struct Cpu (runtime/cpu.h)
#define XREG(c, i) (((uint64_t *)(c))[i])

// The games: the render camera update, and where the eye is in a camera (the field of view and aspect are 0x24 and
// 0x20 bytes before it, the view's columns right after it, in both)
// Where the player stands: Legends: Arceus' render camera follows it - its target at +0x320 is the player body's
// position; the bodies (vtable 0x7004187048: the player's, the NPCs', their parts; position +0x90, rotation matrix
// +0x60) are x0 of the physics step 0x7002fee4e0, the player's the one standing at the target (the recomp's warp
// finds it so too). Legends Z-A's player body (the one object of vtable 0x7003be6218, laid out the same) is x0 of
// 0x7000081ce0, called for it every frame.
typedef struct {
    uint64_t title, update, eye_off;
    uint64_t target_off;              // (in the camera: the player's position; 0 none)
    uint64_t near_off;                // (in the camera: the near plane; 0 not known)
    bool near_in_update;              // (the update itself builds the projection from it: set before it while first person lasts)
    uint64_t body_fn, body_vtable;    // (a function given the player's body as x0, and its class; 0 none)
    const char *name;
    uint64_t turn_fn, yaw_off;        // (the free camera's input turn, x0 = that camera, and its yaw in radians: snap turns; 0 none)
    uint64_t turn_lr;                 // (the turn only when called from there; 0: any call)
    uint64_t event_fn; unsigned event_hold;  // (called while an event - a cutscene, a talk - runs; presents it lasts after)
    uint64_t battle_fn;               // (called while a battle runs; 0 none)
} Game;
static const Game k_games[] = {
    {0x01001F5010DFA000ull, 0x7002994b70ull, 0x260, 0x320, 0x234, false, 0x7002fee4e0ull, 0x7004187048ull, "Legends: Arceus 1.1.1",
     0x700193d16cull, 0x360, 0,
     // (an event script's step, once an update while any runs - never in free roam: measured 0 calls walking the field,
     // 1 a frame from the trigger near Volo through his whole scene)
     0x70015ba460ull, 15,
     // (the battle list updater - runs only while battle state [battle+0xf8] is 7: a battle in progress)
     0x700089b190ull},
    // Legends Z-A (main build id B1F12FD919EAE86A): 0x70018cff60 also computes the projection from the field of
    // view, and serves several cameras a frame (shadows, reflections...) - the scene's is found by its view (below)
    // (its body function is given every character's body - people, Pokemon - not only the player's: the player's is the
    // nearest to the scene camera's look-at point +0x280, ~1.8 m over the feet, as in Arceus). Its near plane is +0x194
    // (far +0x198, then the field of view, the aspect: as Arceus' +0x234...), read by that projection
    // (generated f_70018cff60: near * far / (far - near)); the game's own cut a sleeve within ~8 cm of the eyes away -
    // reaching high ahead, the far side of the sleeves stood as broad dark fins ("are we seeing inside the arms?")
    {0x0100F43008C44000ull, 0x70018cff60ull, 0x1c0, 0x280, 0x194, true, 0x7000081ce0ull, 0x7003be6218ull, "Legends Z-A",
     // (the gameplay camera's angles 0x7000371af0 (camera, yaw, pitch), from its update: +0x158 a yaw added once
     // and cleared - the recomp's mouse look writes it too)
     0x7000371af0ull, 0x158, 0x700037106cull,
     // (once a frame while an event runs - found by profiling the new game's intro against a Lumiose walk: on through
     // every cutscene and talk, off whenever the player has control - "Move / Control Camera" - and never on the walk)
     0x7000244324ull, 15},
};
static const Game *g_game;

// Which camera object is the scene's: the one whose view the per-view constants hold (vr_camera_cbuf). Each camera
// the update serves is kept with the view the game gave it, to be recognized before the mod changed it.
#define NCAM 16
static struct { uint64_t obj; float sig[6]; } g_cams[NCAM];
static volatile uint64_t g_main;

static void sig_of(const float *cam, float sig[6]) {
    sig[0] = cam[4], sig[1] = cam[5], sig[2] = cam[6], sig[3] = cam[16], sig[4] = cam[17], sig[5] = cam[18];
}
static bool sig_match(const float *v, const float *g) {  // v: a view matrix (column-major), g: a signature
    return fabsf(v[0] - g[0]) < 1e-3f && fabsf(v[1] - g[1]) < 1e-3f && fabsf(v[2] - g[2]) < 1e-3f &&
           fabsf(v[12] - g[3]) < 0.01f && fabsf(v[13] - g[4]) < 0.01f && fabsf(v[14] - g[5]) < 0.01f;
}

static volatile uint64_t g_body;  // (Z-A: the player's body, as last seen)
// Legends: Arceus' bodies are many (the player's, the people's, their parts): the player's is the nearest, across, to
// where the camera looks (outdoors the target is the body's position; indoors a point near it, higher). The target
// trails the player while it walks, so a person passing close used to win every other frame and the first-person eye
// jumped between them: once found, the player's body is kept until it has been more than 2.5 m from the target for
// half a second (a new area, a reload) - each frame's nearest only decides then.
static uint64_t g_cand;  // (this frame's nearest so far)
static float target_dist2(uint64_t body, uint64_t cam) {
    const float *p = (const float *)(uintptr_t)(body + 0x90), *t = (const float *)(uintptr_t)(cam + g_game->target_off);
    if (fabsf(p[1] - t[1]) > 3.0f) return 1e30f;
    return (p[0] - t[0]) * (p[0] - t[0]) + (p[2] - t[2]) * (p[2] - t[2]);
}
// Once found, the player's body is LOCKED: the camera's target only finds it (the camera looks at whoever acts in a
// cutscene - the professor running, a Pokemon - and the eyes went into them). It's let go only once the game stops
// stepping it (gone: a new area, a reload) - then the nearest to the target is taken up again.
static bool in_event(void);
static volatile uint64_t g_body_step;  // (the frame the kept body was last stepped by the physics)
static void body_choose(uint64_t cam) {  // (at a frame's first body step)
    (void)cam;
    uint64_t cur = g_body, cand = g_cand;
    g_cand = 0;
    // (not stepped for 90 presents: gone - except in an event, which may leave the field body still while its actors move)
    bool cur_ok = cur && *(const uint64_t *)(uintptr_t)cur == g_game->body_vtable && (vr_present_count - g_body_step < 90 || in_event());
    if (cur_ok || !cand || cand == cur) return;
    VLOG("the player's body: %llx (present %llu) - kept from now on\n", (unsigned long long)cand, (unsigned long long)vr_present_count);
    g_body = cand, g_body_step = vr_present_count;
}
static int body_seen(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t o = XREG(c, 0);
    if (o <= 0x10000 || *(const uint64_t *)(uintptr_t)o != g_game->body_vtable) return 0;
    if (!g_game->target_off) { g_body = o; return 0; }  // (a game whose function sees the player's body only)
    static uint64_t frame;
    static float best;
    uint64_t cam = g_main;
    if (!cam) return 0;
    if (o == g_body) {
        g_body_step = vr_present_count;
        if (g_first) vr_collide_player_push(o);  // (leaning on a heavy body: pushed back - collide.c's shoving)
    }
    else vr_collide_body(o);  // (a body held in the hands (collide.c): put where they hold it)
    if (frame != vr_present_count) frame = vr_present_count, body_choose(cam), best = 2.0f * 2.0f;  // (within 2 m)
    float d = target_dist2(o, cam);
    if (d < best) best = d, g_cand = o;
    // (climbing: the player's velocity over this step is the climb's, the step run here and the velocity after it set for
    // the game's next look at it - climb.c)
    if (o == g_body && vr_climb_body(c, o)) {
        if (!(g_first && vr_collide_player_step(c, addr, o))) vr_api->call_original(c, addr);
        vr_climb_after(o);
        return 1;
    }
    // (Z-A first person: the player's step run by collide.c - the Pokemon's personal space)
    if (o == g_body && g_first && vr_collide_player_step(c, addr, o)) return 1;
    return 0;  // (the game's function runs as usual)
}

uint64_t vr_player_body(void) {
    uint64_t b = g_body;
    return b && g_game && *(const uint64_t *)(uintptr_t)b == g_game->body_vtable ? b : 0;
}

// where the player character stands now (false: not known)
static bool player_at(uint64_t cam_obj, V3 *out) {
    uint64_t b = g_body;
    if (g_game->target_off && (!b || *(const uint64_t *)(uintptr_t)b != g_game->body_vtable)) {  // (no body yet: the target)
        if (in_event()) return false;  // (not in an event: the target is whoever acts)
        const float *t = (const float *)(uintptr_t)(cam_obj + g_game->target_off);
        *out = v3(t[0], t[1], t[2]);
        return isfinite(t[0]) && (t[0] != 0 || t[1] != 0 || t[2] != 0);
    }
    if (!b || *(const uint64_t *)(uintptr_t)b != g_game->body_vtable) return false;
    const float *p = (const float *)(uintptr_t)(b + 0x90);
    *out = v3(p[0], p[1], p[2]);
    return true;
}

// Culling (Legends: Arceus): what's drawn is chosen from the game camera's own pose - its offset from the target
// (+0x340) and turn (+0x350, a quaternion: camera to world, +z back) - not from the view the mod writes, so whatever
// the game camera didn't face vanished (the professor talking beside you, anyone you turned your head to). After the
// update the pose is set to the view's; the game's own is put back before its next update (its camera logic sees no
// change). LEGENDSVR_CULL_FIX=0: off.
static int g_cull_fix = -1;
static struct { uint64_t cam; float off[4], q[4]; bool saved; } g_cull;
static void cull_restore(uint64_t self) {
    if (!g_cull.saved || g_cull.cam != self) return;
    float *f = (float *)(uintptr_t)self;
    memcpy(f + 0x340 / 4, g_cull.off, 16), memcpy(f + 0x350 / 4, g_cull.q, 16);
    g_cull.saved = false;
}
static void cull_set(uint64_t self, V3 eye, V3 X, V3 Y, V3 Z) {
    float *f = (float *)(uintptr_t)self;
    g_cull.cam = self, memcpy(g_cull.off, f + 0x340 / 4, 16), memcpy(g_cull.q, f + 0x350 / 4, 16), g_cull.saved = true;
    const float *t = f + 0x320 / 4;
    f[0x340 / 4] = eye.x - t[0], f[0x340 / 4 + 1] = eye.y - t[1], f[0x340 / 4 + 2] = eye.z - t[2];
    // (the rotation's columns X, Y, Z -> its quaternion)
    float m00 = X.x, m11 = Y.y, m22 = Z.z, tr = m00 + m11 + m22, qx, qy, qz, qw;
    if (tr > 0) { float k = sqrtf(tr + 1) * 2; qw = 0.25f * k, qx = (Y.z - Z.y) / k, qy = (Z.x - X.z) / k, qz = (X.y - Y.x) / k; }
    else if (m00 > m11 && m00 > m22) { float k = sqrtf(1 + m00 - m11 - m22) * 2; qw = (Y.z - Z.y) / k, qx = 0.25f * k, qy = (Y.x + X.y) / k, qz = (Z.x + X.z) / k; }
    else if (m11 > m22) { float k = sqrtf(1 + m11 - m00 - m22) * 2; qw = (Z.x - X.z) / k, qx = (Y.x + X.y) / k, qy = 0.25f * k, qz = (Z.y + Y.z) / k; }
    else { float k = sqrtf(1 + m22 - m00 - m11) * 2; qw = (X.y - Y.x) / k, qx = (Z.x + X.z) / k, qy = (Z.y + Y.z) / k, qz = 0.25f * k; }
    f[0x350 / 4] = qx, f[0x350 / 4 + 1] = qy, f[0x350 / 4 + 2] = qz, f[0x350 / 4 + 3] = qw;
}

// LEGENDSVR_TEST_MEGA_TAP=<present | ready[+n]>[,...]: the presents of the Mega Ring tap tests ("ready+n": n presents after
// Mega first became ready - mega.c); how far into one this present is (-1 none)
static long mega_tap_k(uint64_t present) {
    static long tap[8], tapoff[8];
    static int ntap = -1;
    if (ntap < 0) {
        ntap = 0;
        const char *e = getenv("LEGENDSVR_TEST_MEGA_TAP");
        for (const char *p = e; p && *p && ntap < 8; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) {
            if (!strncmp(p, "ready", 5)) tapoff[ntap] = p[5] == '+' ? atol(p + 6) : 60, tap[ntap++] = -1;
            else tap[ntap++] = atol(p);
        }
    }
    long k = -1;
    for (int i = 0; i < ntap; i++) {
        if (tap[i] == -1 && vr_mega_ready_present()) tap[i] = (long)vr_mega_ready_present() + tapoff[i], VLOG("test: a Mega tap set for present %ld (Mega ready)\n", tap[i]);
        if (tap[i] >= 0 && (long)present >= tap[i] && (long)present < tap[i] + 150) k = (long)present - tap[i];
    }
    return k;
}

// The IK pose sweep (LEGENDSVR_TEST_POSES=<file>[@<present>]: tests without a headset - the upper body seen from
// outside): from that present on (default 2400), made-up hands and head go through the file's poses, one line each -
//     <name> <left> <right> <head pitch> <head yaw> <lean across> <lean ahead> <crouch> [<head roll>]
// a hand "-" (no controller) or "x y z yaw pitch roll": the grip from your eyes (meters: +x right, +y up, -z ahead) and
// its turn (degrees: yaw left, pitch up, roll about where it points - identity: pointing ahead, the palm facing in);
// the head's turn in degrees (the roll: + tips it to the left), the lean and the crouch in meters, and optionally m=<n>:
// the hands glide in a straight line from the pose before over its first n presents (a punch, a slow touch), g=<l|r|lr>:
// those hands' grips squeezed through it (picking up). Each pose is held LEGENDSVR_TEST_POSE_SETTLE presents
// (default 24; body.c checks the posed skeleton at its end: LEGENDSVR_TEST_POSES's "ikcheck" lines), then shown from
// each view of LEGENDSVR_TEST_POSE_VIEWS (default eye,front,left,right,back,above) LEGENDSVR_TEST_POSE_HOLD presents
// each (default 16), the headset's eye 0 written in each to legendsvr_pose_<pose>_<view>.ppm (draw.c). The
// views other than the eye look at the chest from 0.8 character eye heights away (in the frame of the game camera: front
// = before the character); LEGENDSVR_TEST_POSE_FRAME=body: at the hips from 1.3 - the whole body, the feet too.
enum { SV_EYE, SV_FRONT, SV_LEFT, SV_RIGHT, SV_BACK, SV_ABOVE, SV_DOWN, SV_N };  // (down: the eye looking 65 degrees down)
static const char *const k_view_name[SV_N] = {"eye", "front", "left", "right", "back", "above", "down"};
typedef struct {
    char name[48];
    bool hand[2];
    float p[2][3], e[2][3];  // (the grips' places and turns: yaw, pitch, roll)
    float pitch, yaw, lean[2], crouch, roll;
    int move;  // (m=<presents> at the line's end: the hands glide there from the pose before over that many - its speed)
    float grip[2];  // (g=<l|r|lr>: those hands' grips squeezed through the pose - collide.c's picking up)
    bool at[2];     // (at=<l|r|lr>: those hands from the nearest Pokemon's middle where it is now (collide.c), not from the eyes -
                    // a place written "0.8h" is that much of its half size along that axis)
    uint8_t ph[2];  // (which of a hand's x y z were written with h)
} SweepPose;
static struct {
    int n, settle, hold, nview, view[SV_N];
    SweepPose *p;
    long start;
    volatile long t0;  // (the present it started: the start's present passed and the body posed for 5 s)
} g_sw;

static void sweep_load(const char *spec) {
    char path[1024];
    snprintf(path, sizeof path, "%s", spec);
    char *at = strrchr(path, '@');
    g_sw.start = 2400;
    if (at) *at = 0, g_sw.start = atol(at + 1);
    FILE *f = fopen(path, "r");
    if (!f) { VLOG("pose sweep: can't read %s\n", path); return; }
    g_sw.p = calloc(256, sizeof *g_sw.p);
    char line[512];
    while (g_sw.p && g_sw.n < 256 && fgets(line, sizeof line, f)) {
        char *t[32];
        int nt = 0;
        for (char *s = strtok(line, " \t\r\n"); s && nt < 32; s = strtok(NULL, " \t\r\n")) t[nt++] = s;
        if (!nt || t[0][0] == '#') continue;
        SweepPose *sp = &g_sw.p[g_sw.n];
        memset(sp, 0, sizeof *sp);
        snprintf(sp->name, sizeof sp->name, "%s", t[0]);
        int k = 1;
        bool ok = true;
        for (int h = 0; h < 2 && ok; h++) {
            if (k < nt && !strcmp(t[k], "-")) { k++; continue; }
            if (k + 6 > nt) { ok = false; break; }
            sp->hand[h] = true;
            for (int i = 0; i < 3; i++) {
                sp->p[h][i] = (float)atof(t[k + i]), sp->e[h][i] = (float)atof(t[k + 3 + i]);
                if (strchr(t[k + i], 'h')) sp->ph[h] |= (uint8_t)(1 << i);
            }
            k += 6;
        }
        if (!ok || k + 5 > nt) { VLOG("pose sweep: line for %s not understood\n", t[0]); continue; }
        sp->pitch = (float)atof(t[k]), sp->yaw = (float)atof(t[k + 1]);
        sp->lean[0] = (float)atof(t[k + 2]), sp->lean[1] = (float)atof(t[k + 3]), sp->crouch = (float)atof(t[k + 4]);
        sp->roll = k + 5 < nt && strncmp(t[k + 5], "m=", 2) && strncmp(t[k + 5], "g=", 2) && strncmp(t[k + 5], "at=", 3) ? (float)atof(t[k + 5]) : 0;
        for (int j = k + 5; j < nt; j++) if (!strncmp(t[j], "m=", 2)) sp->move = atoi(t[j] + 2);
        for (int j = k + 5; j < nt; j++)
            if (!strncmp(t[j], "g=", 2)) sp->grip[0] = strchr(t[j] + 2, 'l') ? 1.0f : 0.0f, sp->grip[1] = strchr(t[j] + 2, 'r') ? 1.0f : 0.0f;
        for (int j = k + 5; j < nt; j++)
            if (!strncmp(t[j], "at=", 3)) sp->at[0] = strchr(t[j] + 3, 'l') != NULL, sp->at[1] = strchr(t[j] + 3, 'r') != NULL;
        g_sw.n++;
    }
    fclose(f);
    const char *e = getenv("LEGENDSVR_TEST_POSE_VIEWS");
    char vs[256];
    snprintf(vs, sizeof vs, "%s", e ? e : "eye,front,left,right,back,above");
    for (char *s = strtok(vs, ","); s && g_sw.nview < SV_N; s = strtok(NULL, ","))
        for (int v = 0; v < SV_N; v++) if (!strcmp(s, k_view_name[v])) g_sw.view[g_sw.nview++] = v;
    if (!g_sw.nview) g_sw.view[g_sw.nview++] = SV_EYE;
    g_sw.settle = getenv("LEGENDSVR_TEST_POSE_SETTLE") ? atoi(getenv("LEGENDSVR_TEST_POSE_SETTLE")) : 24;
    g_sw.hold = getenv("LEGENDSVR_TEST_POSE_HOLD") ? atoi(getenv("LEGENDSVR_TEST_POSE_HOLD")) : 16;
    if (g_sw.settle < 8) g_sw.settle = 8;
    if (g_sw.hold < 10) g_sw.hold = 10;
    g_test_hands = true;
    VLOG("pose sweep: %d poses from %s, from present %ld, %d views, %d presents each\n", g_sw.n, path, g_sw.start, g_sw.nview,
         g_sw.settle + g_sw.nview * g_sw.hold);
}

// the sweep at a present: the pose, the view shown (vi -1: settling - the first view), the presents into the pose
static bool sweep_at(uint64_t present, int *pi, int *vi, int *off) {
    long t0 = g_sw.t0;
    if (!g_sw.n || !t0 || (long)present < t0) return false;
    long dur = g_sw.settle + (long)g_sw.nview * g_sw.hold, k = (long)present - t0;
    if (k / dur >= g_sw.n) {
        static bool said;
        if (!said) said = true, VLOG("pose sweep: done (present %llu)\n", (unsigned long long)present);
        return false;
    }
    *pi = (int)(k / dur), *off = (int)(k % dur);
    *vi = *off < g_sw.settle ? -1 : (*off - g_sw.settle) / g_sw.hold;
    return true;
}
// body.c: the pose being swept at a present (-1 none), its name; measure: the end of its settling (check it then)
int vr_sweep_pose(uint64_t present, const char **name, bool *measure) {
    int pi, vi, off;
    if (!sweep_at(present, &pi, &vi, &off)) return -1;
    if (name) *name = g_sw.p[pi].name;
    if (measure) *measure = vi < 0 && off >= g_sw.settle - 6;
    return pi;
}
// body.c: the sweep shows the body from outside now (its head drawn)
// (LEGENDSVR_TEST_HIDE_OUTSIDE=1: the first person's hidden head and neck stay hidden there - to see what's left from outside)
bool vr_sweep_outside(uint64_t present) {
    int pi, vi, off;
    static int keep = -1;
    if (keep < 0) keep = getenv("LEGENDSVR_TEST_HIDE_OUTSIDE") && atoi(getenv("LEGENDSVR_TEST_HIDE_OUTSIDE"));
    if (keep) return false;
    if (vr_menu_test_view() > 0) return true;
    return sweep_at(present, &pi, &vi, &off) && g_sw.view[vi < 0 ? 0 : vi] != SV_EYE && g_sw.view[vi < 0 ? 0 : vi] != SV_DOWN;
}
// draw.c: a shot due at this present (the first from 6 presents into each view's hold on, while the image drawn - of a
// setup 2-3 presents old - is still that view's: a slow headset frame can skip a few presents): its file name
bool vr_sweep_shot(uint64_t present, char *name, size_t n) {
    static long next;  // (the next shot: pose * views + view)
    long t0 = g_sw.t0;
    if (!g_sw.n || !t0 || (long)present < t0) return false;
    long dur = g_sw.settle + (long)g_sw.nview * g_sw.hold;
    {   // (LEGENDSVR_TEST_POSE_BURST=<pose>,<n>,<every>: that pose's settling shot n times, every that many presents from its start -
        // the first view's camera; a frame strip of what happens as the pose begins: a release, a spring back)
        static int bp = -2, bn, be, bk;
        if (bp == -2) {
            bp = -1;
            const char *e = getenv("LEGENDSVR_TEST_POSE_BURST");
            char nm[48];
            if (e && sscanf(e, "%47[^,],%d,%d", nm, &bn, &be) == 3 && bn > 0 && be > 0)
                for (int i = 0; i < g_sw.n; i++) if (!strcmp(g_sw.p[i].name, nm)) bp = i;
        }
        if (bp >= 0 && bk < bn) {
            long due = t0 + bp * dur + (long)bk * be + 2;
            if ((long)present >= due && (long)present < due + be) {
                snprintf(name, n, "legendsvr_pose_%03d_%s_b%02d.ppm", bp, g_sw.p[bp].name, bk);
                bk++;
                return true;
            }
            if ((long)present >= due + be) bk++;
        }
    }
    while (next < (long)g_sw.n * g_sw.nview) {
        long pi = next / g_sw.nview, vi = next % g_sw.nview, due = t0 + pi * dur + g_sw.settle + vi * g_sw.hold + 6;
        if ((long)present < due) return false;
        next++;
        if ((long)present > due + g_sw.hold - 9) continue;  // (missed: that view's time is over)
        snprintf(name, n, "legendsvr_pose_%03ld_%s_%s.ppm", pi, g_sw.p[pi].name, k_view_name[g_sw.view[vi]]);
        return true;
    }
    return false;
}
// q (x, y, z, w) of a grip turned yaw (about +y), pitch (about +x), roll (about +z), degrees, in that order
static void euler_q(const float e[3], float q[4]) {
    float d = 3.14159265f / 360.0f;
    float qy[4] = {0, sinf(e[0] * d), 0, cosf(e[0] * d)}, qp[4] = {sinf(e[1] * d), 0, 0, cosf(e[1] * d)}, qr[4] = {0, 0, sinf(e[2] * d), cosf(e[2] * d)};
    float t[4];
    qmul(qy, qp, t);
    qmul(t, qr, q);
}

static int render_cam(struct Cpu *c, uint64_t addr) {
    vr_romfs_pump(c);  // (a Z-A file the belt asked for: read here, on a game thread - its Oodle)
    vr_collide_game(c);  // (a petted Pokémon's reaction: the game's own calls, from here)
    uint64_t self = XREG(c, 0);
    float *cam = (float *)(uintptr_t)(self + g_game->eye_off);
    uint64_t present = vr_present_count;
    bool main = self == g_main;
    if (g_cull_fix < 0) g_cull_fix = g_game->target_off == 0x320 && !(getenv("LEGENDSVR_CULL_FIX") && atoi(getenv("LEGENDSVR_CULL_FIX")) == 0);
    if (g_cull_fix) cull_restore(self);
    VrShot s = {0};
    static bool first_was;  // (the scene camera's last update was first person)
    static float near_game;  // (the game's own near plane while ours is in: put back when first person ends)
    static uint64_t near_cam;
    if (main && near_cam == self && (!first_was || vr_event_active())) {  // (first person over - or the virtual screen: the game's own)
        *(float *)(uintptr_t)(self + g_game->near_off) = near_game, near_cam = 0;
        VLOG("first person ended: the game's near plane %.3f back\n", near_game);
    }
    if (main && vr_event_active()) {  // (an event: the game's camera as it is, only in the image's shape - not stretched)
        float a = vr_image_aspect > 0.1f ? vr_image_aspect : 16.0f / 9.0f;
        cam[-0x20 / 4] = a;
        vr_api->call_original(c, addr);
        cam[-0x20 / 4] = a;
        return 1;
    }
    if (main) {  // (before the update too: Z-A's builds the projection from these)
        s = shot_for(present);
        cam[-0x24 / 4] = 2.0f * atanf(s.ry);  // vertical field of view
        cam[-0x20 / 4] = s.rx / s.ry;         // aspect
        // (first person: our near plane in before the update builds the projection - kept in while first person lasts,
        // so whatever else reads it agrees with the projection; the game's put back after)
        if (g_game->near_in_update && g_game->near_off && g_near > 0 && first_was) {
            float *np = (float *)(uintptr_t)(self + g_game->near_off);
            if (near_cam != self) {  // (a scene camera not seen yet: its own value kept - an old one may be gone, never written)
                near_cam = self, near_game = *np;
                VLOG("first person: the near plane %.3f (the game's %.3f)\n", g_near * g_scale, near_game);
            }
            *np = g_near * g_scale;
        }
    }
    vr_api->call_original(c, addr);
    {   // (research, LEGENDSVR_CAMDUMP=<present>: the camera object's first 0x800 bytes as floats after the game's update)
        static long at = -1;
        if (at < 0) at = getenv("LEGENDSVR_CAMDUMP") ? atol(getenv("LEGENDSVR_CAMDUMP")) : 0;
        if (at && main && (long)present >= at && (long)present < at + 3) {
            const float *f = (const float *)(uintptr_t)self;
            for (int o = 0; o < 0x800 / 4; o += 8)
                VLOG("camdump %llu +%03x: %9.4f %9.4f %9.4f %9.4f %9.4f %9.4f %9.4f %9.4f\n", (unsigned long long)present, o * 4,
                     f[o], f[o + 1], f[o + 2], f[o + 3], f[o + 4], f[o + 5], f[o + 6], f[o + 7]);
        }
    }
    V3 eye = v3(cam[0], cam[1], cam[2]);
    V3 Z = v3(cam[6], cam[10], cam[14]), Y = v3(cam[5], cam[9], cam[13]);
    if (dot(Y, Y) < 0.5f || dot(Z, Z) < 0.5f) return 1;  // (not set up yet)
    {   // the view the game gave this camera
        pthread_mutex_lock(&g_lock);
        int i = 0;
        while (i < NCAM && g_cams[i].obj && g_cams[i].obj != self) i++;
        if (i == NCAM) i = (int)(present % NCAM);
        g_cams[i].obj = self;
        sig_of(cam, g_cams[i].sig);
        pthread_mutex_unlock(&g_lock);
    }
    if (!main) return 1;
    // (LEGENDSVR_TEST_LEAN=<m>: your head swaying across and back and forth that far, 8 s around - the body following it)
    static float test_lean = -1;
    if (test_lean < 0) test_lean = getenv("LEGENDSVR_TEST_LEAN") ? (float)atof(getenv("LEGENDSVR_TEST_LEAN")) : 0;
    float tlo[3] = {0, 0, 0};
    {   // (LEGENDSVR_TEST_CROUCH=<present>: your head 0.6 m lower for 400 presents from then - a crouch)
        static long tc = -1;
        if (tc < 0) tc = getenv("LEGENDSVR_TEST_CROUCH") ? atol(getenv("LEGENDSVR_TEST_CROUCH")) : 0;
        if (tc && (long)present >= tc && (long)present < tc + 400) {
            tlo[1] = -0.6f;
            s.pose.p[1] += tlo[1], s.pose1.p[1] += tlo[1];
        }
    }
    if (test_lean > 0) {
        float t = (float)present * (6.2831853f / 480.0f);
        tlo[0] = test_lean * sinf(t), tlo[2] = -test_lean * sinf(2.0f * t) * 0.6f;
        for (int i = 0; i < 3; i++) s.pose.p[i] += tlo[i], s.pose1.p[i] += tlo[i];
    }
    // (LEGENDSVR_TEST_POSES: the sweep's head - where it was at the start, still, turned and moved as the pose says)
    const SweepPose *sp = NULL;
    int sview = SV_EYE, sw_pi = 0, sw_off = 0;
    V3 sw_head = v3(0, 0, 0);
    if (g_sw.n && !g_sw.t0 && (long)present >= g_sw.start) {  // (started once the body has been posed for 5 s)
        static uint64_t since;
        float hp[3], hf[3], hu[3];
        if (!vr_body_head(hp, hf, hu) || in_event()) since = 0;
        else if (!since) since = present;
        else if (present > since + 300) g_sw.t0 = (long)present + 1, VLOG("pose sweep: started at present %llu\n", (unsigned long long)present + 1);
    }
    if (g_first && vr_menu_test_view() > 0) sview = vr_menu_test_view();  // (LEGENDSVR_TEST_MENU's outside views)
    {
        int pi, vi, off;
        if (g_first && sweep_at(present, &pi, &vi, &off)) {
            sp = &g_sw.p[pi], sview = g_sw.view[vi < 0 ? 0 : vi], sw_head = view_origin(), sw_pi = pi, sw_off = off;
            tlo[0] = sp->lean[0], tlo[1] = -sp->crouch, tlo[2] = -sp->lean[1];
            if (sp->move > 0 && pi > 0 && off < sp->move) {  // (m=: the head glides from the pose before too - a real head moves, it doesn't jump)
                const SweepPose *pp = &g_sw.p[pi - 1];
                float u = (float)off / (float)sp->move;
                tlo[0] = pp->lean[0] + (tlo[0] - pp->lean[0]) * u, tlo[1] = -pp->crouch + (tlo[1] + pp->crouch) * u;
                tlo[2] = -pp->lean[1] + (tlo[2] + pp->lean[1]) * u;
            }
            float e[3] = {sp->yaw, sp->pitch, sp->roll};
            euler_q(e, s.pose.q);
            s.pose.p[0] = sw_head.x + tlo[0], s.pose.p[1] = sw_head.y + tlo[1], s.pose.p[2] = sw_head.z + tlo[2];
        }
    }
    // the base: the game camera, levelled unless asked not to
    V3 Zb = norm(Z), Yb = norm(Y);
    if (!g_keep_pitch) {
        V3 flat = v3(Zb.x, 0, Zb.z);
        // first person in a cutscene, a talk, a battle: facing as your character's body faces - the game's camera there
        // cuts and pans around (behind the professor looking back at you): its turn would be yours
        float bf[3];
        static float view_yaw;   // (the levelled view's heading as last shown: an event starts from it)
        static bool ev_was, ev_have;
        static float ev_yaw;     // (an event's heading, held)
        static uint64_t ev_away;
        bool ev = g_first && in_event() && vr_body_facing(bf);
        if (ev) {
            flat = v3(-bf[0], 0, -bf[2]);
            static int said;
            if (!said++) VLOG("events: facing as the player's body faces (not the cutscene camera)%s\n",
                              g_event_turn > 0 ? ", held still through a talk's turns" : "");
            // A talk or a cutscene turns the character (toward who's speaking, the way it walks): its turns would turn the
            // world around you. The heading is held where it was when the event began - you turn your head to look; only
            // a body turned more than LEGENDSVR_EVENT_TURN degrees away for a second (a cutscene that walks you off
            // elsewhere) moves it, at once, as a cut (0: the body's facing followed as it turns).
            float body = atan2f(flat.x, flat.z);
            if (g_event_turn > 0 && dot(flat, flat) > 1e-6f) {
                if (!ev_was) ev_yaw = ev_have ? view_yaw : body, ev_away = 0;
                bool away = fabsf(remainderf(body - ev_yaw, 6.2831853f)) > g_event_turn * 3.14159265f / 180.0f;
                if (!away) ev_away = 0;
                else if (!ev_away) ev_away = present ? present : 1;
                if (away && present > ev_away + 60) ev_yaw = body, ev_away = 0;
                flat = v3(sinf(ev_yaw), 0, cosf(ev_yaw));
                if (getenv("LEGENDSVR_YAW_LOG") && present % 3 == 0)
                    VLOG("yawlog %llu event: body %.1f held %.1f\n", (unsigned long long)present, body * 57.29578f, ev_yaw * 57.29578f);
            }
        }
        ev_was = ev;
        if (dot(flat, flat) > 1e-6f) Zb = norm(flat), Yb = v3(0, 1, 0);
        // The view's turn in steps (snap turning on; LEGENDSVR_YAW_STEP degrees, 0: off): the game's camera turning on
        // its own - a cutscene's pan, a gamepad's stick - would turn the world around you smoothly, the strongest nausea
        // trigger. The view follows it only once it is more than a step away (a cut, your snap: at once), and catches up
        // with what's left once it has been still for a second: walking is never more than a step off where you look.
        if (g_yaw_step > 0 && g_snap_on && dot(flat, flat) > 1e-6f) {
            static float shown;
            static bool have;
            static uint64_t still_since, last_p;
            static float last_game;
            float game = atan2f(Zb.x, Zb.z), d = remainderf(game - shown, 6.2831853f);
            if (!have || fabsf(d) > g_yaw_step * 3.14159265f / 180.0f) shown = game, have = true;
            if (fabsf(remainderf(game - last_game, 6.2831853f)) > 0.002f || present < last_p) still_since = present;
            last_game = game, last_p = present;
            if (present > still_since + 60 && fabsf(d) > 0.002f) shown = game;  // (settled: the rest at once)
            Zb = v3(sinf(shown), 0, cosf(shown));
            if (getenv("LEGENDSVR_YAW_LOG") && present % 3 == 0) VLOG("yawlog %llu game %.1f shown %.1f\n", (unsigned long long)present, game * 57.29578f, shown * 57.29578f);
        }
        if (dot(Zb, Zb) > 1e-6f && fabsf(Zb.y) < 0.99f) view_yaw = atan2f(Zb.x, Zb.z), ev_have = true;  // (as shown: an event starts there)
    }
    if (sp) {  // (the sweep: the base kept as it was at its start - the outside views turn the game camera with them)
        static V3 bz, by;
        static long t0;
        if (t0 != g_sw.t0) t0 = g_sw.t0, bz = Zb, by = Yb;
        Zb = bz, Yb = by;
    }
    V3 Xb = norm(cross(Yb, Zb));
    Yb = cross(Zb, Xb);
    // (the height menu's recenter: the local space turned so the heading you faced then is ahead)
    float rcy = g_rc_yaw, rc_c = cosf(-rcy), rc_s = sinf(-rcy);
#define YFIX(h) (rcy != 0.0f ? v3((h).x * rc_c + (h).z * rc_s, (h).y, -(h).x * rc_s + (h).z * rc_c) : (h))
#define TO_WORLD(h0) ({ V3 h_ = (h0); h_ = YFIX(h_); add(add(mul(Xb, h_.x), mul(Yb, h_.y)), mul(Zb, h_.z)); })
    V3 X = TO_WORLD(qrot(s.pose.q, v3(1, 0, 0)));
    Y = TO_WORLD(qrot(s.pose.q, v3(0, 1, 0)));
    Z = TO_WORLD(qrot(s.pose.q, v3(0, 0, 1)));
    V3 feet = v3(0, 0, 0);
    bool first = g_first && player_at(self, &feet);
    first_was = first;
    V3 origin = v3(0, 0, 0);  // (first person: your head where you stood at the start is the character's head)
    V3 joint = v3(0, 0, 0);   // (the head joint the eyes were put on, world; 0 none)
    float ts;                 // (world units per meter of your movement: your height matched to the character's)
    {
        static struct timespec lt;
        struct timespec nt;
        clock_gettime(CLOCK_MONOTONIC, &nt);
        float dt = lt.tv_sec ? (float)(nt.tv_sec - lt.tv_sec) + (float)(nt.tv_nsec - lt.tv_nsec) * 1e-9f : 0;
        lt = nt;
        ts = track_scale(fminf(dt, 0.25f));
    }
    if (first) {  // (the head: above the feet, in front of the face along the levelled view)
        V3 fwd = norm(v3(-Zb.x, 0, -Zb.z));
        float hp[3], hf[3], hu[3];
        static V3 rel;  // (the head from the feet, smoothed)
        static bool have_rel;
        if (vr_body_head(hp, hf, hu)) {
            joint = v3(hp[0], hp[1], hp[2]);
            V3 r = sub(v3(hp[0], hp[1], hp[2]), feet);
            // Crouching (Legends: Arceus' crouch is B, a toggle): when you crouch - your head more than 28% of your eye
            // height below where it stood (back up: less than 20%) - your character crouches too (B pressed, the left
            // stick at rest), and stands when you do. Only your own crouching changes it: one you made with B stays.
            // While it's yours the eyes keep the standing head's height, and your crouch lowers them: the game's crouch
            // under it - not both (they'd drop twice)
            {
                static bool want, ours;
                static float stand_y;
                static uint64_t last_press;
                // (your drop: from your eye height over the floor when the runtime has a floor, else from where your head
                // was at the start)
                float bind = vr_body_eye_height(), ue = user_eye(), drop = g_origin_have ? head_origin().y - s.pose.p[1] : 0;
                if (g_floor_eye > 0 && tlo[1] == 0) drop = ue - g_floor_eye;  // (LEGENDSVR_TEST_CROUCH's made-up crouch: from the start)
                // (the character's crouch: its head as the game animates it - standing still the drawn legs are the mod's)
                float gy = vr_body_game_head() > 0 ? vr_body_game_head() : r.y;
                bool gc = bind > 0 && gy < 0.75f * bind;  // (the character crouched)
                if (r.y > 0.97f * bind) stand_y = r.y;  // (upright: not on the way down)
                bool w = want ? drop > 0.20f * ue : drop > 0.28f * ue;
                // (the crouch's button: Arceus' B (its sneak), Z-A's left stick click (its "Crouch/rise": B dashes
                // there) - both toggles)
                uint32_t btn = g_game->target_off == 0x320 ? 1u << 1 : 1u << 4;
                bool on = g_crouch && !g_seated && !vr_menu_is_open();  // (seated, or reaching for the floor in the menu: never)
                if (on && !in_event() && w != want && present > last_press + 30 && vr_input_left_idle()) {
                    bool upright = gy > 0.9f * bind && gy < 1.1f * bind;  // (on foot, standing - not riding, swimming...)
                    if (w && !gc && upright) vr_press(btn), ours = true, last_press = present, VLOG("crouch: you crouched - so does your character\n");
                    else if (!w && gc && ours) vr_press(btn), ours = false, last_press = present, VLOG("crouch: you stood up - so does your character\n");
                    want = w;
                } else if (w == want) {}
                else if (!on || in_event()) want = w;
                if (!gc && !w) ours = false;
                if (gc && ours && stand_y > 0) r.y = stand_y;
                g_stand_eye = gc && ours && stand_y > 0;
            }
            if (have_rel && vr_climbing()) {}  // (climbing: the eyes kept where they are on the body - the game's fall and landing
            // poses (its head 10-15 cm lower or higher on the feet) flipping as you lift off would bob them, and the pull with them)
            else if (!have_rel || dot(sub(r, rel), sub(r, rel)) > 1.0f * g_scale * g_scale) rel = r, have_rel = true;  // (a jump: taken at once)
            else {  // (followed with a time constant: the stride's bob - ±7 cm, 3.3 a second running - stays out of your eyes)
                static struct timespec last;
                struct timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                float dt = last.tv_sec ? (float)(now.tv_sec - last.tv_sec) + (float)(now.tv_nsec - last.tv_nsec) * 1e-9f : 0.016f;
                last = now;
                rel = add(rel, mul(sub(r, rel), g_head_settle > 0 ? fminf(dt, 0.1f) / (g_head_settle + fminf(dt, 0.1f)) : 1.0f));
            }
            eye = add(add(add(feet, rel), v3(0, g_eye_up * g_scale, 0)), mul(fwd, g_eye_fwd * g_scale));
            if (getenv("LEGENDSVR_EYE_LOG")) VLOG("eyelog %llu head %.4f eye %.4f\n", (unsigned long long)present, r.y, rel.y);  // (research: the head joint's height over the feet, and the eye's)
        } else {
            have_rel = false;
            eye = add(add(feet, v3(0, g_eye_height * g_scale, 0)), mul(fwd, g_face * g_scale));
        }
        if (g_game->near_off && !g_game->near_in_update && g_near > 0) *(float *)(uintptr_t)(self + g_game->near_off) = g_near * g_scale;
        origin = view_origin();
    }
    V3 head_world = eye;  // (where your starting head is in the world: the hands are placed from it)
    eye = add(eye, mul(TO_WORLD(sub(v3(s.pose.p[0], s.pose.p[1], s.pose.p[2]), origin)), ts));
    {   // the controllers in the world (the upper body's IK reaches for them: body.c)
        VrViews hv;
        pthread_mutex_lock(&g_lock);
        hv = g_views;
        pthread_mutex_unlock(&g_lock);
        if (sp) hv.head.p[0] = sw_head.x, hv.head.p[1] = sw_head.y, hv.head.p[2] = sw_head.z;  // (the sweep's: still)
        for (int i = 0; i < 3; i++) hv.head.p[i] += tlo[i];  // (LEGENDSVR_TEST_LEAN)
        if (g_test_hands && hv.valid) {  // (made up: in front of the head, the left lower, both waving slowly)
            float t = (float)present * 0.01f;
            // (the sweep's at=: the nearest Pokemon's middle in the headset's space - where the made-up hands are)
            V3 aim = v3(0, 0, 0), aim_h = v3(0, 0, 0);
            bool aim_ok = false;
            if (sp && (sp->at[0] || sp->at[1] || (sw_pi > 0 && (g_sw.p[sw_pi - 1].at[0] || g_sw.p[sw_pi - 1].at[1])))) {
                float am[3], ah[3];
                if (vr_collide_aim(am, ah) && ts > 1e-4f) {
                    // (body.c reaches for a hand at its offset from the head joint times the arms' scale: where the hand
                    // must be for the grip to be there - and its sizes the same way)
                    float as = vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f;
                    V3 m = v3(am[0], am[1], am[2]), jt = dot(joint, joint) > 0 ? joint : head_world;
                    m = add(jt, mul(sub(m, jt), 1.0f / as));
                    V3 d = mul(sub(m, head_world), 1.0f / ts), q = v3(dot(d, Xb), dot(d, Yb), dot(d, Zb));
                    if (rcy != 0.0f) q = v3(q.x * rc_c - q.z * rc_s, q.y, q.x * rc_s + q.z * rc_c);  // (YFIX undone)
                    aim = add(origin, q), aim_ok = true;
                    // (its half size along the headset's axes - near enough: a level view)
                    V3 hw = mul(v3(ah[0], ah[1], ah[2]), 1.0f / (ts * as));
                    aim_h = v3(fabsf(Xb.x) * hw.x + fabsf(Xb.z) * hw.z, hw.y, fabsf(Zb.x) * hw.x + fabsf(Zb.z) * hw.z);
                }
            }
            for (int h = 0; h < 2; h++) {
                const float *hp = hv.head.p;
                hv.hand_valid[h] = true;
                hv.hand[h] = (VrPose){{0, 0, 0, 1}, {hp[0] + (h ? 0.22f : -0.2f), hp[1] - (h ? 0.12f : 0.3f) + 0.08f * sinf(t + h),
                                                    hp[2] - 0.4f + 0.1f * cosf(t * 0.7f + h)}};
                if (getenv("LEGENDSVR_TEST_REACH")) {  // (the hands through reach poses, 1 s each: high, wide, low, crossed, far, close)
                    static const float P[6][2][3] = {{{-0.25f, 0.35f, -0.25f}, {0.25f, 0.35f, -0.25f}}, {{-0.65f, -0.1f, -0.05f}, {0.65f, -0.1f, -0.05f}},
                                                     {{-0.25f, -0.85f, -0.15f}, {0.25f, -0.85f, -0.15f}}, {{0.2f, -0.35f, -0.3f}, {-0.2f, -0.35f, -0.3f}},
                                                     {{-0.15f, -0.2f, -0.7f}, {0.15f, -0.2f, -0.7f}}, {{-0.1f, -0.35f, -0.15f}, {0.1f, -0.35f, -0.15f}}};
                    const float *q = P[(present / 60) % 6][h], *hp2 = hv.head.p;
                    for (int i = 0; i < 3; i++) hv.hand[h].p[i] = hp2[i] + q[i];
                }
                if (sp) {  // (LEGENDSVR_TEST_POSES: the pose's grip, from the eyes, turned as it says - or none)
                    hv.hand_valid[h] = sp->hand[h];
                    const SweepPose *pp = sw_pi > 0 ? &g_sw.p[sw_pi - 1] : NULL;
                    float u = sp->move > 0 && pp && pp->hand[h] && sw_off < sp->move ? (float)sw_off / (float)sp->move : 1.0f;
                    const float am[3] = {aim.x, aim.y, aim.z}, ahs[3] = {aim_h.x, aim_h.y, aim_h.z};
                    const float *b1 = sp->at[h] && aim_ok ? am : hp, *b0 = pp && pp->at[h] && aim_ok ? am : hp;
                    for (int i = 0; i < 3; i++) {
                        float o1 = sp->p[h][i] * (sp->ph[h] >> i & 1 && aim_ok ? ahs[i] : 1.0f);
                        float o0 = pp ? pp->p[h][i] * (pp->ph[h] >> i & 1 && aim_ok ? ahs[i] : 1.0f) : 0;
                        hv.hand[h].p[i] = u < 1 ? b0[i] + o0 + (b1[i] + o1 - b0[i] - o0) * u : b1[i] + o1;
                    }
                    euler_q(sp->e[h], hv.hand[h].q);
                    hv.fingers[h].grip = sp->grip[h];
                }
                if (hv.fingers[h].wrist_valid) memcpy(hv.fingers[h].wrist.p, hv.hand[h].p, 12);  // (LEGENDSVR_TEST_TRACK: put there)
                if (getenv("LEGENDSVR_TEST_ONEHAND") && atoi(getenv("LEGENDSVR_TEST_ONEHAND")) != h) hv.hand_valid[h] = false;  // (only that one)
                static long tthrow = -1;  // (LEGENDSVR_TEST_THROW=<present>: the right hand to the hip, a grip, a swing ahead and right)
                if (tthrow < 0) tthrow = getenv("LEGENDSVR_TEST_THROW") ? atol(getenv("LEGENDSVR_TEST_THROW")) : 0;
                if (tthrow && h == 1 && (long)present >= tthrow) {
                    long k = (long)present - tthrow;
                    float hip[3] = {hp[0] + 0.25f, hp[1] - 0.75f, hp[2] + 0.05f}, out[3] = {hp[0] + 0.40f, hp[1] - 0.40f, hp[2] - 0.75f};
                    const char *tg = getenv("LEGENDSVR_TEST_GRAB");  // (slot<k>: party ball k (1..6); shoulder: over the right one)
                    if (tg && !strncmp(tg, "slot", 4)) {
                        float th = (BELT_A0 - BELT_STEP * (float)(atoi(tg + 4) - 1)) * 3.14159265f / 180.0f;
                        hip[0] = hp[0] + sinf(th) * BELT_R, hip[1] = hp[1] - BELT_DROP, hip[2] = hp[2] - cosf(th) * BELT_R;
                        float fru[3];
                        if (vr_body_belt(atoi(tg + 4) - 1, fru)) {  // (on the body: where your hand goes for the drawn one to be there)
                            float as = vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f;
                            hip[0] = hp[0] + fru[1] / as, hip[1] = hp[1] + fru[2] / as, hip[2] = hp[2] - fru[0] / as;
                        }
                    } else if (tg && !strcmp(tg, "shoulder")) hip[0] = hp[0] + 0.15f, hip[1] = hp[1] + 0.05f, hip[2] = hp[2] + 0.18f;
                    if (getenv("LEGENDSVR_TEST_DROP")) memcpy(out, hip, sizeof out);  // (no swing: the grip just opened - a drop)
                    if (getenv("LEGENDSVR_TEST_AHEAD")) out[0] = hp[0], out[1] = hp[1] + 0.05f, out[2] = hp[2] - 1.0f;  // (straight ahead, a little up)
                    float u = k < 40 ? 1.0f : k < 70 ? 1.0f : k < 80 ? (float)(k - 70) / 10.0f : 1.0f;
                    const float *from = k < 70 ? hv.hand[h].p : hip;
                    if (k < 40) for (int i = 0; i < 3; i++) hv.hand[h].p[i] = from[i] + (hip[i] - from[i]) * (float)k / 40.0f;
                    else if (k < 70) memcpy(hv.hand[h].p, hip, 12);
                    else for (int i = 0; i < 3; i++) hv.hand[h].p[i] = hip[i] + (out[i] - hip[i]) * fminf(u, 1.0f);
                    hv.fingers[h].grip = k >= 40 && k < 80 ? 1.0f : 0.0f;
                    // (LEGENDSVR_TEST_HOLD=1: the grip kept - the ball held out where the swing ended, never thrown:
                    // with LEGENDSVR_TEST_AHEAD a metre before your eyes, past where the character's arm reaches)
                    if (getenv("LEGENDSVR_TEST_HOLD") && k >= 40) hv.fingers[h].grip = 1.0f;
                    if (getenv("LEGENDSVR_TEST_DROP") && k >= 40) {  // (the ball carried slowly to before your chest, held still,
                        // let go there - a drop; then down to it on the ground and a grip: picked up)
                        float front[3] = {hp[0] + 0.15f, hp[1] - 0.35f, hp[2] - 0.40f};
                        float g[3] = {front[0], hp[1] - 1.55f, front[2]};
                        float f = fminf(fmaxf((float)(k - 50) / 40.0f, 0.0f), 1.0f), d = fminf(fmaxf((float)(k - 140) / 60.0f, 0.0f), 1.0f);
                        for (int i = 0; i < 3; i++) hv.hand[h].p[i] = hip[i] + (front[i] - hip[i]) * f + (g[i] - front[i]) * d;
                        hv.fingers[h].grip = (k < 110 || (k >= 210 && k < 290)) ? 1.0f : 0.0f;
                    }
                    // its velocity as a runtime gives it (tracking space): per headset frame, over the time between them
                    static long last_k = -1;
                    static float prev[3], vel[3];
                    static struct timespec pt;
                    struct timespec nt;
                    clock_gettime(CLOCK_MONOTONIC, &nt);
                    if (k != last_k) {
                        float d = (float)(nt.tv_sec - pt.tv_sec) + (float)(nt.tv_nsec - pt.tv_nsec) * 1e-9f;
                        for (int i = 0; i < 3; i++) vel[i] = last_k >= 0 && d > 0 && d < 0.2f ? (hv.hand[h].p[i] - prev[i]) / d : 0;
                        memcpy(prev, hv.hand[h].p, 12), pt = nt, last_k = k;
                    }
                    memcpy(hv.hand_vel[h], vel, 12);
                    hv.vel_valid[h] = true;
                }
                static long trec = -1;  // (LEGENDSVR_TEST_RECALL=<present>: the right hand to the same ball, a grip, forward,
                // the trigger, a flick of the wrist back - the belt's recall)
                if (trec < 0) trec = getenv("LEGENDSVR_TEST_RECALL") ? atol(getenv("LEGENDSVR_TEST_RECALL")) : 0;
                if (trec && h == 1 && (long)present >= trec && (long)present < trec + 110) {
                    long k = (long)present - trec;
                    float hip[3] = {hp[0] + 0.25f, hp[1] - 0.75f, hp[2] + 0.05f}, fwd[3] = {hp[0] + 0.2f, hp[1] - 0.3f, hp[2] - 0.45f};
                    const char *tg = getenv("LEGENDSVR_TEST_GRAB");
                    if (tg && !strncmp(tg, "slot", 4)) {
                        float th = (BELT_A0 - BELT_STEP * (float)(atoi(tg + 4) - 1)) * 3.14159265f / 180.0f;
                        hip[0] = hp[0] + sinf(th) * BELT_R, hip[1] = hp[1] - BELT_DROP, hip[2] = hp[2] - cosf(th) * BELT_R;
                        float fru[3];
                        if (vr_body_belt(atoi(tg + 4) - 1, fru)) {  // (on the body: where your hand goes for the drawn one to be there)
                            float as = vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f;
                            hip[0] = hp[0] + fru[1] / as, hip[1] = hp[1] + fru[2] / as, hip[2] = hp[2] - fru[0] / as;
                        }
                    }
                    float u = k < 40 ? 0 : k < 60 ? (float)(k - 40) / 20.0f : 1.0f;
                    if (k < 40) for (int i = 0; i < 3; i++) hv.hand[h].p[i] += (hip[i] - hv.hand[h].p[i]) * (float)k / 40.0f;
                    else for (int i = 0; i < 3; i++) hv.hand[h].p[i] = hip[i] + (fwd[i] - hip[i]) * u;
                    hv.hand[h].q[0] = hv.hand[h].q[1] = hv.hand[h].q[2] = 0, hv.hand[h].q[3] = 1;  // (pointing ahead, -z)
                    hv.fingers[h].grip = k >= 40 && k < 95 ? 1.0f : 0.0f;
                    hv.fingers[h].trigger = k >= 65 && k < 95 ? 1.0f : 0.0f;
                    hv.vel_valid[h] = true, memset(hv.hand_vel[h], 0, 12);
                    hv.avel_valid[h] = k >= 75 && k < 79;
                    hv.hand_avel[h][0] = 9.0f, hv.hand_avel[h][1] = hv.hand_avel[h][2] = 0;  // (about the right: the tip up and back)
                }
                if (getenv("LEGENDSVR_TEST_CURL")) {  // (the fingers closing and opening, the right hand's from the pinky)
                    hv.fingers[h].valid = true;
                    for (int f = 0; f < 5; f++)
                        for (int j = 0; j < 3; j++) {
                            float k = 0.5f - 0.5f * cosf(t * 2.0f - (h ? (4 - f) * 0.5f : 0.0f));
                            hv.fingers[h].bend[f][j] = k * (f == 0 ? 0.6f : 1.4f);
                        }
                }
            }
        }
        {   // (LEGENDSVR_TEST_MEGA_TAP=<present>[,<present>...]: a tap on the Mega Ring from each of those presents (mega.c) - the
            // left wrist held up before the chest (looking at a watch), the right index finger pointing at it from 12 cm to
            // the right of it for 70 presents, then onto the ring in 15 (about 0.5 m/s), kept there 45, away again in 20. The
            // right grip's place is corrected while it waits (body.c's fingertip measured against the ring's place: the hand
            // goes where the fingertip lands right, whatever the arm's scale), then moved rigidly - the tap as a hand makes it)
            long k = mega_tap_k(present);
            static V3 corr, base;
            static long started = -1;
            if (k >= 0) {
                const float *hp = hv.head.p;
                float le[3] = {-80, 15, 0}, re[3] = {75, -5, 0};
                hv.hand_valid[0] = hv.hand_valid[1] = true;
                hv.hand[0].p[0] = hp[0] - 0.05f, hv.hand[0].p[1] = hp[1] - 0.20f, hv.hand[0].p[2] = hp[2] - 0.33f;
                euler_q(le, hv.hand[0].q);
                euler_q(re, hv.hand[1].q);
                for (int h = 0; h < 2; h++) hv.fingers[h].grip = 0, hv.fingers[h].trigger = 0, hv.vel_valid[h] = false;
                if (started != (long)present - k) started = (long)present - k, corr = v3(0, 0, 0), base = v3(hp[0] + 0.12f, hp[1] - 0.18f, hp[2] - 0.30f);
                float ring[3], rax[3], tip[3], ts2 = ts > 0 ? ts : 1.0f;
                V3 away = norm(add(Xb, mul(Yb, 0.3f)));  // (world: to the right, a little up)
                float dist = k < 70 ? 0.12f : k < 85 ? 0.12f * (1.0f - (float)(k - 70) / 15.0f) : k < 130 ? 0.0f : 0.12f * fminf((float)(k - 130) / 20.0f, 1.0f);
                V3 ghs = v3(dot(away, Xb), dot(away, Yb), dot(away, Zb));  // (the same way in the headset's space)
                static uint64_t corr_p;
                if (k < 70 && present != corr_p && vr_body_mega(ring, rax, tip)) {  // (waiting: the grip corrected until the fingertip
                    corr_p = present;                                              // is where it should be - once a present)
                    V3 goal = add(v3(ring[0], ring[1], ring[2]), mul(away, 0.12f * ts2));
                    V3 err = sub(goal, v3(tip[0], tip[1], tip[2]));
                    corr = add(corr, mul(v3(dot(err, Xb), dot(err, Yb), dot(err, Zb)), 0.5f / ts2));
                }
                V3 at = add(add(base, corr), mul(ghs, dist - 0.12f));
                hv.hand[1].p[0] = at.x, hv.hand[1].p[1] = at.y, hv.hand[1].p[2] = at.z;
                if (k == 0 || k == 69 || k == 85 || k == 129) VLOG("test: the Mega tap at %ld - the right hand %s\n", k, k == 0 ? "waits by the ring" : k == 69 ? "goes" : k == 85 ? "on the ring" : "away");
            }
        }
        {   // (the hands as this frame's setup has them, made-up ones included: the balls in hand are drawn there)
            pthread_mutex_lock(&g_lock);
            unsigned slot = present % RING;
            if (g_ring[slot].present == present) {
                for (int h = 0; h < 2; h++) g_ring[slot].shot.hand_ok[h] = hv.hand_valid[h], g_ring[slot].shot.hand[h] = hv.hand[h];
                g_ring[slot].shot.unit = ts;
            }
            pthread_mutex_unlock(&g_lock);
        }
        V3 pf = v3(0, 0, 0);
        VrBody b = {.valid = player_at(self, &pf), .first = first, .feet = {pf.x, pf.y, pf.z}, .yaw = atan2f(-Zb.x, -Zb.z),
                    .scale = ts, .head_joint = {joint.x, joint.y, joint.z}, .user_height = vr_user_height(),
                    .eye_off = {0, g_eye_up * g_scale, g_eye_fwd * g_scale}};
        {   // (your head's turn: the headset's - the sweep's made-up one; not the tests' extra turn of the picture)
            const float *hq = sp ? s.pose.q : hv.head.q;
            V3 f = TO_WORLD(qrot(hq, v3(0, 0, -1))), u = TO_WORLD(qrot(hq, v3(0, 1, 0)));
            b.head_fwd[0] = f.x, b.head_fwd[1] = f.y, b.head_fwd[2] = f.z, b.head_up[0] = u.x, b.head_up[1] = u.y, b.head_up[2] = u.z;
            b.seated = g_seated, b.stand_eye = g_stand_eye;
        }
        V3 hd = add(head_world, mul(TO_WORLD(sub(v3(hv.head.p[0], hv.head.p[1], hv.head.p[2]), origin)), ts));
        b.head[0] = hd.x, b.head[1] = hd.y, b.head[2] = hd.z;
        b.lean[0] = hd.x - head_world.x, b.lean[1] = hd.y - head_world.y, b.lean[2] = hd.z - head_world.z;
        for (int h = 0; h < 2; h++) {
            b.fingers[h] = hv.fingers[h];
            if (vr_throw_holding(h)) {  // (a ball in that hand: the fingers closed around it - the belt's sign, with the buzz)
                static const float ball[5][3] = {{0, 0.55f, 0.6f}, {0.5f, 0.75f, 0.45f}, {0.55f, 0.8f, 0.45f}, {0.6f, 0.8f, 0.4f}, {0.7f, 0.75f, 0.35f}};
                memcpy(b.fingers[h].bend, ball, sizeof ball);
                b.fingers[h].valid = true;
            }
            float wr = vr_collide_hold_wrap(h);
            if (wr > 0 && !hv.fingers[h].tracked) {  // (holding a body: the fingers lie along its surface - a joint's bend its length over
                // the surface's radius along them (a knuckle's 3 cm, then 2.2, 1.8 of a person's hand), the thumb half that)
                static const float seg[3] = {0.030f, 0.022f, 0.018f};
                float k = wr / fmaxf(g_scale, 1e-3f);
                for (int f = 0; f < 5; f++)
                    for (int j = 0; j < 3; j++) b.fingers[h].bend[f][j] = fminf(seg[j] / fmaxf(k, 0.01f), 1.3f) * (f == 0 ? 0.5f : 1.0f);
                b.fingers[h].valid = true;
            }
            if (hv.valid && hv.fingers[h].wrist_valid) {  // (hand tracking: the real wrist, world; the hand shows without a controller too)
                const VrPose *wp = &hv.fingers[h].wrist;
                V3 w = add(head_world, mul(TO_WORLD(sub(v3(wp->p[0], wp->p[1], wp->p[2]), origin)), ts));
                b.wrist_valid[h] = true, b.wrist[h][0] = w.x, b.wrist[h][1] = w.y, b.wrist[h][2] = w.z;
                V3 ax[3] = {TO_WORLD(qrot(wp->q, v3(1, 0, 0))), TO_WORLD(qrot(wp->q, v3(0, 1, 0))), TO_WORLD(qrot(wp->q, v3(0, 0, 1)))};
                for (int k = 0; k < 3; k++) b.wrist_rot[h][k * 3] = ax[k].x, b.wrist_rot[h][k * 3 + 1] = ax[k].y, b.wrist_rot[h][k * 3 + 2] = ax[k].z;
            }
            if (!hv.valid || !hv.hand_valid[h]) continue;
            V3 w = add(head_world, mul(TO_WORLD(sub(v3(hv.hand[h].p[0], hv.hand[h].p[1], hv.hand[h].p[2]), origin)), ts));
            b.hand_valid[h] = true, b.hand[h][0] = w.x, b.hand[h][1] = w.y, b.hand[h][2] = w.z;
            V3 ax[3] = {TO_WORLD(qrot(hv.hand[h].q, v3(1, 0, 0))), TO_WORLD(qrot(hv.hand[h].q, v3(0, 1, 0))),
                        TO_WORLD(qrot(hv.hand[h].q, v3(0, 0, 1)))};
            for (int k = 0; k < 3; k++) b.hand_rot[h][k * 3] = ax[k].x, b.hand_rot[h][k * 3 + 1] = ax[k].y, b.hand_rot[h][k * 3 + 2] = ax[k].z;
        }
        vr_world_hands(c, &b);  // (the hands stopped at the world - walls, rocks, the ground: world.c, the game's own queries)
        vr_body_set(&b);
        {   // (the grips for picking up (collide.c): none while the menu has the controllers, in an event or a battle, or
            // out of first person)
            float g[2] = {hv.fingers[0].grip, hv.fingers[1].grip};
            vr_collide_input(g, b.yaw, first && b.valid && !in_event() && !vr_menu_is_open());
        }
        {   // the belt (throw.c): the hands, their velocity, the grips - world units
            static struct timespec last;
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            float dt = last.tv_sec ? (float)(now.tv_sec - last.tv_sec) + (float)(now.tv_nsec - last.tv_nsec) * 1e-9f : 0;
            last = now;
            V3 fw = TO_WORLD(qrot(hv.head.q, v3(0, 0, -1)));
            fw = norm(sub(fw, mul(Yb, dot(fw, Yb))));
            VrThrowIn ti = {.present = present, .dt = dt, .head = {b.head[0], b.head[1], b.head[2]}, .up = {Yb.x, Yb.y, Yb.z},
                            .forward = {fw.x, fw.y, fw.z}, .scale = ts};
            for (int h = 0; h < 2; h++) {
                ti.hand_valid[h] = b.hand_valid[h];
                memcpy(ti.hand[h], b.hand[h], 12);
                ti.grip[h] = hv.fingers[h].grip, ti.trigger[h] = hv.fingers[h].trigger;
                if (vr_menu_is_open()) ti.grip[h] = ti.trigger[h] = 0;  // (the menu has the controllers)
                V3 dw = TO_WORLD(qrot(hv.hand[h].q, v3(0, 0, -1)));
                ti.hand_dir[h][0] = dw.x, ti.hand_dir[h][1] = dw.y, ti.hand_dir[h][2] = dw.z;
                memcpy(ti.hand_rot[h], b.hand_rot[h], sizeof ti.hand_rot[h]);
                if (hv.avel_valid[h]) {
                    V3 aw = TO_WORLD(v3(hv.hand_avel[h][0], hv.hand_avel[h][1], hv.hand_avel[h][2]));
                    ti.avel_valid[h] = true, ti.hand_avel[h][0] = aw.x, ti.hand_avel[h][1] = aw.y, ti.hand_avel[h][2] = aw.z;
                }
                if (hv.vel_valid[h]) {
                    V3 vw = mul(TO_WORLD(v3(hv.hand_vel[h][0], hv.hand_vel[h][1], hv.hand_vel[h][2])), ts);
                    ti.vel_valid[h] = true, ti.hand_vel[h][0] = vw.x, ti.hand_vel[h][1] = vw.y, ti.hand_vel[h][2] = vw.z;
                }
            }
            ti.feet[0] = pf.x, ti.feet[1] = pf.y, ti.feet[2] = pf.z;
            vr_throw_update(&ti);
        }
    }
    {   // (LEGENDSVR_TEST_CAM="x,y,z": the picture drawn from there - meters in the character's frame, -z ahead - while
        // everything else stays first person: a mirror to see the body; with LEGENDSVR_TEST_YAW=180 it looks back at it)
        static int have = -1;
        static float off[3];
        if (have < 0) have = getenv("LEGENDSVR_TEST_CAM") && sscanf(getenv("LEGENDSVR_TEST_CAM"), "%f,%f,%f", &off[0], &off[1], &off[2]) == 3;
        if (have) { V3 o = mul(TO_WORLD(v3(off[0], off[1], off[2])), g_scale); eye = add(eye, o), g_test_cam = o; }
    }
    if (sview == SV_DOWN) {  // (the sweep's eye looking down at the body, 65 degrees - the picture only: the head's turn the body follows stays)
        float dd = sp && sp->pitch < -30.0f ? -sp->pitch : 65.0f;  // (a pose looking down further than 30 degrees: down that far)
        float pa = dd * 3.14159265f / 180.0f - asinf(fminf(fmaxf(-dot(mul(Z, -1.0f), Yb), -1.0f), 1.0f));
        float c = cosf(pa), sn = sinf(pa);
        V3 y2 = sub(mul(Y, c), mul(Z, sn)), z2 = add(mul(Y, sn), mul(Z, c));
        Y = y2, Z = z2;
    } else if (sview != SV_EYE) {  // (the sweep's outside views - or the menu test's: looking at the chest from around the character)
        static const float dir[SV_N][3] = {{0, 0, 0}, {0, 0.12f, -1}, {-1, 0.12f, 0}, {1, 0.12f, 0}, {0, 0.2f, 1}, {0.2f, 1, -0.45f}};
        float ch = vr_body_eye_height();  // (the character's eyes over its feet, world units)
        if (ch <= 0) ch = 1.3f * g_scale;
        V3 hj = dot(joint, joint) > 0 ? joint : head_world;
        static int whole = -1;
        if (whole < 0) whole = getenv("LEGENDSVR_TEST_POSE_FRAME") && !strcmp(getenv("LEGENDSVR_TEST_POSE_FRAME"), "body");
        V3 tgt = sub(hj, mul(Yb, (whole ? 0.52f : 0.28f) * ch));
        V3 d = norm(TO_WORLD(v3(dir[sview][0], dir[sview][1], dir[sview][2])));
        // (LEGENDSVR_TEST_POSE_AIM=l|r: at that hand (body.c's last posed wrist and fingers' middle) - close-ups;
        // LEGENDSVR_TEST_POSE_DIST=<eye heights>: from that far; LEGENDSVR_TEST_POSE_DIR="x,y,z": the views' way round (the
        // character's frame, -z ahead) for the front view instead)
        static int aim = -2;
        static float vdist = -1, vdir[3];
        static int hdir = -1;
        if (aim == -2) {
            const char *e = getenv("LEGENDSVR_TEST_POSE_AIM");
            aim = e ? (strchr(e, 'r') ? 1 : strchr(e, 'l') ? 0 : -1) : -1;
            vdist = getenv("LEGENDSVR_TEST_POSE_DIST") ? (float)atof(getenv("LEGENDSVR_TEST_POSE_DIST")) : 0;
            hdir = getenv("LEGENDSVR_TEST_POSE_DIR") && sscanf(getenv("LEGENDSVR_TEST_POSE_DIR"), "%f,%f,%f", &vdir[0], &vdir[1], &vdir[2]) == 3;
        }
        VrArmPose ap;
        if (aim >= 0 && vr_body_arm_pose(aim, &ap) && ap.ok) {
            V3 w = v3(ap.w[0], ap.w[1], ap.w[2]), e = v3(ap.e[0], ap.e[1], ap.e[2]);
            tgt = add(w, mul(norm(sub(w, e)), 0.06f * g_scale));  // (the hand's middle: past the wrist along the forearm)
        }
        if (hdir && sview == SV_FRONT) d = norm(TO_WORLD(v3(vdir[0], vdir[1], vdir[2])));
        V3 pos = add(tgt, mul(d, (vdist > 0 ? vdist : whole ? 1.3f : 0.8f) * ch));
        V3 up = sview == SV_ABOVE ? mul(Zb, -1.0f) : Yb;  // (from above: the character's ahead up the picture)
        Z = norm(sub(pos, tgt)), X = norm(cross(up, Z)), Y = cross(Z, X), eye = pos;
    }
    if (sp && sview == SV_EYE) {  // (the sweep's made-up head: the mod's own drawing (the belt's balls) from it - the setup had the headset's)
        pthread_mutex_lock(&g_lock);
        unsigned slot = present % RING;
        if (g_ring[slot].present == present) g_ring[slot].shot.pose = g_ring[slot].shot.pose1 = g_ring[slot].shot.head = s.pose;
        if (main) g_tov_pose = g_tov_head = s.pose, g_tov_present = present;
        if (getenv("LEGENDSVR_BELT_DEBUG") && present % 20 == 0)
            VLOG("belt cam: present %llu main %d ring %llu q %.2f %.2f %.2f %.2f\n", (unsigned long long)present, main, (unsigned long long)g_ring[slot].present,
                 s.pose.q[0], s.pose.q[1], s.pose.q[2], s.pose.q[3]);
        pthread_mutex_unlock(&g_lock);
    }
    if (sview != SV_EYE && g_sw.n) {  // (a sweep's outside view or the look down: the mod's own drawing (the belt's balls) drawn from
        // this camera too - its pose in the local space, put in this present's setup; the balls placed from the made-up head)
#define TO_LOCAL(w0) ({ V3 w_ = (w0); V3 h_ = v3(dot(w_, Xb), dot(w_, Yb), dot(w_, Zb)); rcy != 0.0f ? v3(h_.x * rc_c - h_.z * rc_s, h_.y, h_.x * rc_s + h_.z * rc_c) : h_; })
        V3 lx = norm(TO_LOCAL(X)), ly = norm(TO_LOCAL(Y)), lz = norm(TO_LOCAL(Z)), lp = add(origin, mul(TO_LOCAL(sub(eye, head_world)), 1.0f / fmaxf(ts, 1e-4f)));
#undef TO_LOCAL
        float m00 = lx.x, m11 = ly.y, m22 = lz.z, q[4], tr = m00 + m11 + m22;
        if (tr > 0) { float r = sqrtf(tr + 1) * 2; q[3] = 0.25f * r, q[0] = (ly.z - lz.y) / r, q[1] = (lz.x - lx.z) / r, q[2] = (lx.y - ly.x) / r; }
        else if (m00 > m11 && m00 > m22) { float r = sqrtf(1 + m00 - m11 - m22) * 2; q[3] = (ly.z - lz.y) / r, q[0] = 0.25f * r, q[1] = (ly.x + lx.y) / r, q[2] = (lz.x + lx.z) / r; }
        else if (m11 > m22) { float r = sqrtf(1 + m11 - m00 - m22) * 2; q[3] = (lz.x - lx.z) / r, q[0] = (ly.x + lx.y) / r, q[1] = 0.25f * r, q[2] = (lz.y + ly.z) / r; }
        else { float r = sqrtf(1 + m22 - m00 - m11) * 2; q[3] = (lx.y - ly.x) / r, q[0] = (lz.x + lx.z) / r, q[1] = (lz.y + ly.z) / r, q[2] = 0.25f * r; }
        pthread_mutex_lock(&g_lock);
        unsigned slot = present % RING;
        if (g_ring[slot].present == present) {
            VrShot *sh = &g_ring[slot].shot;
            if (sp) sh->head = s.pose;
            memcpy(sh->pose.q, q, sizeof q), sh->pose.p[0] = lp.x, sh->pose.p[1] = lp.y, sh->pose.p[2] = lp.z;
            sh->pose1 = sh->pose;
        }
        if (main && sp) {
            memcpy(g_tov_pose.q, q, sizeof q), g_tov_pose.p[0] = lp.x, g_tov_pose.p[1] = lp.y, g_tov_pose.p[2] = lp.z;
            g_tov_head = s.pose, g_tov_present = present;
        }
        pthread_mutex_unlock(&g_lock);
    }
    float view1[16] = {0};
    if (s.pair) {  // eye 1's view: its own turn and place in the same base, from the same head anchor
        V3 X1 = TO_WORLD(qrot(s.pose1.q, v3(1, 0, 0))), Y1 = TO_WORLD(qrot(s.pose1.q, v3(0, 1, 0))), Z1 = TO_WORLD(qrot(s.pose1.q, v3(0, 0, 1)));
        V3 e1 = add(add(head_world, mul(TO_WORLD(sub(v3(s.pose1.p[0], s.pose1.p[1], s.pose1.p[2]), origin)), ts)), g_test_cam);
        float m[16] = {X1.x, Y1.x, Z1.x, 0, X1.y, Y1.y, Z1.y, 0, X1.z, Y1.z, Z1.z, 0, -dot(X1, e1), -dot(Y1, e1), -dot(Z1, e1), 1};
        memcpy(view1, m, sizeof m);
    }
#undef TO_WORLD
    if (first && (sview == SV_EYE || sview == SV_DOWN)) g_test_eye_feet = (eye.y - feet.y) / g_scale;
    cam[0] = eye.x, cam[1] = eye.y, cam[2] = eye.z;
    cam[4] = X.x, cam[8] = X.y, cam[12] = X.z;
    cam[5] = Y.x, cam[9] = Y.y, cam[13] = Y.z;
    cam[6] = Z.x, cam[10] = Z.y, cam[14] = Z.z;
    cam[16] = -dot(X, eye), cam[17] = -dot(Y, eye), cam[18] = -dot(Z, eye);
    if (g_cull_fix && first) cull_set(self, eye, X, Y, Z);
    {
        pthread_mutex_lock(&g_lock);
        unsigned slot = present % RING;
        if (g_ring[slot].present == present) {
            int k = g_ring[slot].nsig < NSIG ? g_ring[slot].nsig++ : NSIG - 1;
            sig_of(cam, g_ring[slot].sig[k]);
            memcpy(g_ring[slot].view1[k], view1, sizeof view1);
        }
        pthread_mutex_unlock(&g_lock);
    }
    cam[-0x24 / 4] = 2.0f * atanf(s.ry);
    cam[-0x20 / 4] = s.rx / s.ry;
    return 1;  // (the game's function already ran)
}

// Snap turns (input.c: a flick of the controllers' right stick): the free camera's own yaw turned by a step at once, in
// its input turn (Legends: Arceus f_700193d16c: the stick turns it there, the mouse look too) - the view jumps, the
// world never slides past (smooth turning you don't feel is the strongest nausea trigger), and walking follows the new
// direction since it's the game's own camera that turned. A turn asked for while no free camera runs (menus, cutscenes)
// is dropped after half a second.
static volatile int g_snap_steps;          // (+: right)
static volatile uint64_t g_snap_present;   // (the present it was asked at)
static float g_snap_deg = 30.0f;           // LEGENDSVR_SNAP_DEG
bool vr_camera_can_snap(void) { return g_game && g_game->turn_fn; }

// Events (cutscenes, talks: LEGENDSVR_CUTSCENE=screen, the default): while one runs the game's own camera is left
// alone - its picture goes on the virtual screen (vrmod.c's cinema mode), the player's body is drawn as the game poses
// it (body.c) - no camera motion forced around you. LEGENDSVR_CUTSCENE=follow: head-tracked from your character's eyes.
// Battles (LEGENDSVR_BATTLE=screen, the default) the same way: the game's battle camera, its close-ups, its letterbox
// and menus as they're made for - on the screen; LEGENDSVR_BATTLE=follow: first person (the trainer's eyes).
static volatile uint64_t g_event_until, g_battle_until;
static int g_cutscene_screen = 0, g_battle_screen = 0;  // (first person by default - you're there; "screen": the virtual screen)
static int event_hook(struct Cpu *c, uint64_t addr) {
    (void)c, (void)addr;
    g_event_until = vr_present_count + g_game->event_hold;
    return 0;
}
static int battle_hook(struct Cpu *c, uint64_t addr) {
    (void)c, (void)addr;
    g_battle_until = vr_present_count + 15;
    return 0;
}
// First-person battles (battle = follow): the battle's letterbox - ViewCinemaMask (vtable 0x70040f9a40, the layout
// bin/appli/battle/bin/battle_cinema_mask_00_lyt.bin), drawn for a 16:9 picture: in the eye's shape it crossed the
// middle of your view as two dark bands - kept hidden: the views' show/hide 0x7000c42690(view, visible, ...) is asked
// for hidden when it's that view
#define PLA_VIEW_VISIBLE 0x7000c42690ull
#define PLA_CINEMA_MASK_VT 0x70040f9a40ull
static int view_visible_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t v = XREG(c, 0);
    if (!g_battle_screen && (XREG(c, 1) & 1) && v >= 0x7000000000ull && v < 0x8000000000ull && *(const uint64_t *)(uintptr_t)v == PLA_CINEMA_MASK_VT) {
        XREG(c, 1) &= ~1ull;
        static int said;
        if (!said++) VLOG("battle: its letterbox kept hidden (first person)\n");
    }
    return 0;
}
bool vr_battle_active(void) { return g_game && g_game->battle_fn && vr_present_count < g_battle_until; }
static bool in_event(void);
bool vr_in_event(void) { return in_event(); }
static bool in_event(void) {  // (an event or a battle running, whatever is shown for it)
    bool on = vr_battle_active() || (g_game && g_game->event_fn && vr_present_count < g_event_until);
    static int last = -1;
    if (on != last) last = on, VLOG("%s (present %llu)\n", on ? "an event: the player's body kept" : "free play", (unsigned long long)vr_present_count);
    return on;
}
bool vr_event_active(void) {
    bool ev = g_cutscene_screen && g_game && g_game->event_fn && vr_present_count < g_event_until;
    bool bt = g_battle_screen && vr_battle_active();
    static int last = -1;
    int now = bt ? 2 : ev ? 1 : 0;
    if (now != last) {
        VLOG("%s (present %llu)\n", now == 2 ? "a battle: on the screen" : now == 1 ? "an event: on the screen" : "first person again",
             (unsigned long long)vr_present_count);
        last = now;
    }
    return ev || bt;
}
void vr_camera_snap(int dir) {
    g_snap_present = vr_present_count;
    __atomic_add_fetch(&g_snap_steps, dir, __ATOMIC_RELAXED);
}
static uint64_t g_test_snap;  // LEGENDSVR_TEST_SNAP=<present>: one snap turn right from then (tests: no controllers)
static int turn_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (g_game->turn_lr && XREG(c, 30) != g_game->turn_lr) return 0;
    if (g_test_snap && vr_present_count >= g_test_snap) g_test_snap = 0, vr_camera_snap(1), VLOG("test: snap turn at present %llu\n", (unsigned long long)vr_present_count);
    int n = __atomic_exchange_n(&g_snap_steps, 0, __ATOMIC_RELAXED);
    if (!n || vr_present_count > g_snap_present + 30) return 0;
    float *yaw = (float *)(uintptr_t)(XREG(c, 0) + g_game->yaw_off);
    *yaw -= (float)n * g_snap_deg * 3.14159265f / 180.0f;  // (the yaw grows turning left)
    return 0;  // (the game's turn runs as usual)
}

bool vr_camera_install(uint64_t title_id) {
    const char *e;
    if ((e = getenv("LEGENDSVR_WORLD_SCALE"))) g_scale = (float)atof(e);
    if ((e = getenv("LEGENDSVR_MATCH_HEIGHT"))) g_match = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_CROUCH"))) g_crouch = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_HEIGHT")) && atof(e) > 0) g_height_cm = (float)atof(e) < 3.0f ? (float)atof(e) * 100.0f : (float)atof(e);  // (cm, or meters)
    if ((e = getenv("LEGENDSVR_FLOOR_OFFSET"))) g_floor_off = (float)atof(e) / 100.0f;
    if ((e = getenv("LEGENDSVR_SEATED"))) g_seated = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_KEEP_PITCH"))) g_keep_pitch = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_STEREO"))) g_stereo = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_TEST_NOHEAD"))) g_no_head = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_TEST_YAW"))) g_test_yaw = (float)atof(e);
    if ((e = getenv("LEGENDSVR_TEST_STEP"))) g_test_step = strtoull(e, NULL, 10);
    if ((e = getenv("LEGENDSVR_TEST_FOV"))) g_test_fov = (float)atof(e);
    if ((e = getenv("LEGENDSVR_FIRST_PERSON"))) g_first = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_EYE_HEIGHT"))) g_eye_height = (float)atof(e);
    if ((e = getenv("LEGENDSVR_FACE_OFFSET"))) g_face = (float)atof(e);
    if ((e = getenv("LEGENDSVR_NEAR"))) g_near = (float)atof(e);
    if ((e = getenv("LEGENDSVR_EYE_UP"))) g_eye_up = (float)atof(e);
    if ((e = getenv("LEGENDSVR_EYE_FORWARD"))) g_eye_fwd = (float)atof(e);
    if ((e = getenv("LEGENDSVR_HEAD_SETTLE"))) g_head_settle = (float)atof(e);
    if ((e = getenv("LEGENDSVR_TEST_HANDS"))) g_test_hands = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_SNAP_DEG"))) g_snap_deg = (float)atof(e);
    if ((e = getenv("LEGENDSVR_YAW_STEP"))) g_yaw_step = (float)atof(e);
    if ((e = getenv("LEGENDSVR_EVENT_TURN"))) g_event_turn = (float)atof(e);
    if ((e = getenv("LEGENDSVR_CUTSCENE"))) g_cutscene_screen = !strcmp(e, "screen");
    if ((e = getenv("LEGENDSVR_BATTLE"))) g_battle_screen = !strcmp(e, "screen");
    if ((e = getenv("LEGENDSVR_TURN")) && !strcmp(e, "smooth")) g_snap_on = false;
    if ((e = getenv("LEGENDSVR_TEST_SNAP"))) g_test_snap = strtoull(e, NULL, 10);
    if ((e = getenv("LEGENDSVR_TEST_POSES")) && *e) sweep_load(e);
    if ((e = getenv("LEGENDSVR_CAMERA")) && !strcmp(e, "0")) return false;  // cinema mode only
    for (size_t i = 0; i < sizeof k_games / sizeof *k_games; i++)
        if (k_games[i].title == title_id) {
            g_game = &k_games[i];
            vr_api->register_fnhook(g_game->update, render_cam);
            if (g_game->body_fn) vr_api->register_fnhook(g_game->body_fn, body_seen);
            if (g_game->turn_fn) vr_api->register_fnhook(g_game->turn_fn, turn_hook);
            if (g_game->event_fn) vr_api->register_fnhook(g_game->event_fn, event_hook);
            if (g_game->battle_fn) vr_api->register_fnhook(g_game->battle_fn, battle_hook);
            if (title_id == 0x01001F5010DFA000ull) vr_api->register_fnhook(PLA_VIEW_VISIBLE, view_visible_hook);
            vr_body_install(title_id);
            VLOG("%s: the render camera update at %llx\n", g_game->name, (unsigned long long)g_game->update);
            return true;
        }
    return false;
}

void vr_camera_set_views(const VrViews *v) {
    pthread_mutex_lock(&g_lock);
    g_views = *v;
    pthread_mutex_unlock(&g_lock);
}

// Each constant buffer a draw reads: Legends: Arceus' per-view constants (vertex stage, 0x100 bytes: view-projection,
// view at +0x40, projection, inverse view-projection) hold the view one of the setups wrote - the frame draws with it
void vr_camera_cbuf(int stage, uint64_t addr, uint32_t size) {
    if (stage != 0 || size != 0x100) return;
    const float *v = (const float *)(uintptr_t)(addr + 0x40);
    if (v[15] != 1.0f || v[3] != 0.0f || v[7] != 0.0f) return;  // (a view matrix' last row: 0 0 0 1)
    // per frame: how many draws read the mod's views, and each untouched camera's (the most read is the scene's)
    static uint64_t frame;
    static unsigned n_mod, n_cam[NCAM];
    if (frame != vr_present_count) {
        int best = -1;
        for (int i = 0; i < NCAM; i++) if (n_cam[i] && (best < 0 || n_cam[i] > n_cam[best])) best = i;
        if (best >= 0 && n_cam[best] > n_mod && n_cam[best] >= 20 && g_main != g_cams[best].obj) {
            g_main = g_cams[best].obj;  // (first found, or the game switched cameras)
            VLOG("the scene camera: %llx (%u draws)\n", (unsigned long long)g_main, n_cam[best]);
        }
        frame = vr_present_count;
        n_mod = 0;
        memset(n_cam, 0, sizeof n_cam);
    }
    for (int i = 0; i < RING; i++)
        for (int k = 0; k < g_ring[i].nsig && k < NSIG; k++)
            if (sig_match(v, g_ring[i].sig[k])) {
                g_drawn = g_ring[i].present, n_mod++;
                // (its projection after the view: the scene's depth values come from it - draw.c's balls in the scene)
                memcpy(g_ring[i].shot.proj, (const float *)(uintptr_t)(addr + 0x80), sizeof g_ring[i].shot.proj);
                g_ring[i].shot.has_proj = true;
                return;
            }
    for (int i = 0; i < NCAM; i++)
        if (g_cams[i].obj && sig_match(v, g_cams[i].sig)) { n_cam[i]++; return; }
}

uint64_t vr_camera_drawn(void) { return g_drawn; }

// Stereo pairs, the recomp's second run of a frame (eye 1): Legends: Arceus' per-view constants (vertex stage, 0x100
// bytes: view-projection, view at +0x40, projection at +0x80, inverse view-projection at +0xc0) get eye 1's view and
// what's made from it. Their layout is checked against the game's own numbers the first time (projection x view ==
// view-projection): a layout that doesn't check out leaves them as they are (eye 1 = eye 0, logged once).
static void mat_mul(const float *a, const float *b, float *o) {  // column-major: o = a * b
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}
static bool mat_inv(const float *m, float *o) {
    double inv[16], det;
    const float *a = m;
    inv[0] = a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
    inv[4] = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
    inv[8] = a[4]*a[9]*a[15] - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
    inv[12] = -a[4]*a[9]*a[14] + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
    inv[1] = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
    inv[5] = a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
    inv[9] = -a[0]*a[9]*a[15] + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
    inv[13] = a[0]*a[9]*a[14] - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
    inv[2] = a[1]*a[6]*a[15] - a[1]*a[7]*a[14] - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7] - a[13]*a[3]*a[6];
    inv[6] = -a[0]*a[6]*a[15] + a[0]*a[7]*a[14] + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7] + a[12]*a[3]*a[6];
    inv[10] = a[0]*a[5]*a[15] - a[0]*a[7]*a[13] - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7] - a[12]*a[3]*a[5];
    inv[14] = -a[0]*a[5]*a[14] + a[0]*a[6]*a[13] + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6] + a[12]*a[2]*a[5];
    inv[3] = -a[1]*a[6]*a[11] + a[1]*a[7]*a[10] + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7] + a[9]*a[3]*a[6];
    inv[7] = a[0]*a[6]*a[11] - a[0]*a[7]*a[10] - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7] - a[8]*a[3]*a[6];
    inv[11] = -a[0]*a[5]*a[11] + a[0]*a[7]*a[9] + a[4]*a[1]*a[11] - a[4]*a[3]*a[9] - a[8]*a[1]*a[7] + a[8]*a[3]*a[5];
    inv[15] = a[0]*a[5]*a[10] - a[0]*a[6]*a[9] - a[4]*a[1]*a[10] + a[4]*a[2]*a[9] + a[8]*a[1]*a[6] - a[8]*a[2]*a[5];
    det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (fabs(det) < 1e-30) return false;
    for (int i = 0; i < 16; i++) o[i] = (float)(inv[i] / det);
    return true;
}
static float mat_err(const float *a, const float *b) {  // (largest difference, relative to the larger value)
    float e = 0;
    for (int i = 0; i < 16; i++) e = fmaxf(e, fabsf(a[i] - b[i]) / fmaxf(1e-3f, fmaxf(fabsf(a[i]), fabsf(b[i]))));
    return e;
}
int vr_camera_stereo_cbuf(int stage, uint64_t addr, uint32_t size, const void *in, void *out) {
    (void)addr;
    if (stage != 0 || size != 0x100) return 0;
    const float *c = (const float *)in, *v = c + 16;
    if (v[15] != 1.0f || v[3] != 0.0f || v[7] != 0.0f) return 0;
    float v1buf[16];
    const float *v1 = NULL;
    pthread_mutex_lock(&g_lock);  // (the game thread writes the ring)
    for (int i = 0; i < RING && !v1; i++)
        if (g_ring[i].shot.pair)
            for (int k = 0; k < g_ring[i].nsig && k < NSIG; k++)
                if (sig_match(v, g_ring[i].sig[k]) && g_ring[i].view1[k][15] == 1.0f) {
                    memcpy(v1buf, g_ring[i].view1[k], sizeof v1buf), v1 = v1buf;
                    break;
                }
    pthread_mutex_unlock(&g_lock);
    if (!v1) return 0;
    static int layout = -1;  // (1: checked; 0: not as expected - left alone)
    if (layout < 0) {
        float vp[16], ivp[16];
        mat_mul(c + 32, v, vp);
        bool ok_vp = mat_err(vp, c) < 1e-3f, ok_inv = mat_inv(c, ivp) && mat_err(ivp, c + 48) < 1e-2f;
        layout = ok_vp && ok_inv;
        VLOG("stereo pairs: the per-view constants %s (projection x view %s view-projection, its inverse %s)\n",
             layout ? "take eye 1's view" : "don't check out", ok_vp ? "==" : "!=", ok_inv ? "matches" : "doesn't match");
    }
    if (!layout) {  // (back to one eye per frame: both eyes would see the same picture)
        if (vr_pairs) vr_pairs = false, vr_api->set_stereo(0), VLOG("stereo pairs off: one eye per frame instead\n");
        return 0;
    }
    float *o = (float *)out;
    memcpy(o, in, size);
    memcpy(o + 16, v1, 64);
    mat_mul(c + 32, v1, o);
    if (!mat_inv(o, o + 48)) return 0;
    return 1;
}

bool vr_camera_shot(uint64_t present, VrShot *out) {
    pthread_mutex_lock(&g_lock);
    unsigned slot = present % RING;
    bool ok = g_ring[slot].present == present && g_ring[slot].shot.valid;
    if (ok) *out = g_ring[slot].shot;
    if (ok && g_sw.n && g_tov_present && present + 8 > g_tov_present && present < g_tov_present + 8)  // (a sweep: its camera and head)
        out->pose = out->pose1 = g_tov_pose, out->head = g_tov_head;
    pthread_mutex_unlock(&g_lock);
    return ok;
}
