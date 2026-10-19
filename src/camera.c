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
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "vrmod.h"


static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static VrViews g_views;
static float g_scale = 1.0f;      // LEGENDSVR_WORLD_SCALE: game units per meter (Legends: Arceus' world is in meters)
static bool g_keep_pitch;          // LEGENDSVR_KEEP_PITCH=1: the game camera's pitch stays (the head adds to it)
static bool g_stereo = true;       // LEGENDSVR_STEREO=0: mono
static bool g_no_head;             // LEGENDSVR_TEST_NOHEAD=1: the head pose is ignored (tests: the simulated headset wobbles)
static float g_test_yaw;           // LEGENDSVR_TEST_YAW=<degrees>: a fixed extra yaw (testing without a headset)
static uint64_t g_test_step;       // LEGENDSVR_TEST_STEP=<present>: 45 degrees more from that present on (latency)
static float g_test_fov;           // LEGENDSVR_TEST_FOV=<degrees>: a vertical field of view instead of the headset's

// The setups by present count, with the view each camera update of that frame wrote (its first column and
// translation: what cbuf_bound finds again in the per-view constants the frame draws with)
#define RING 16
#define NSIG 4
static struct { uint64_t present; VrShot shot; float sig[NSIG][6]; int nsig; } g_ring[RING];
static volatile uint64_t g_drawn = 0;  // the present count of the setup the frame being recorded draws with

typedef struct { float x, y, z; } V3;
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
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
    VrShot s = {.valid = true, .eye = -1, .pose = {{0, 0, 0, 1}, {0, 0, 0}}, .fov = {-0.83f, 0.83f, 0.4663f, -0.4663f}};
    if (v.valid && !g_no_head) {
        if (g_stereo) {
            s.eye = (int)(present & 1);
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
    // the game draws a symmetric frustum: the one around the eye's (the compositor is told this one)
    float hx = fmaxf(-s.fov.l, s.fov.r), hy = fmaxf(s.fov.u, -s.fov.d);
    s.fov = (VrFov){-hx, hx, hy, -hy};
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
    g_ring[slot].present = present;
    g_ring[slot].shot = s;
    g_ring[slot].nsig = 0;
    pthread_mutex_unlock(&g_lock);
    return s;
}

// The guest's registers: x0..x30 are the first 31 64-bit words of struct Cpu (runtime/cpu.h)
#define XREG(c, i) (((uint64_t *)(c))[i])

// The games: the render camera update, and where the eye is in a camera (the field of view and aspect are 0x24 and
// 0x20 bytes before it, the view's columns right after it, in both)
typedef struct { uint64_t title, update, eye_off; const char *name; } Game;
static const Game k_games[] = {
    {0x01001F5010DFA000ull, 0x7002994b70ull, 0x260, "Legends: Arceus 1.1.1"},
    // Legends Z-A (main build id B1F12FD919EAE86A): 0x70018cff60 also computes the projection from the field of
    // view, and serves several cameras a frame (shadows, reflections...) - the scene's is found by its view (below)
    {0x0100F43008C44000ull, 0x70018cff60ull, 0x1c0, "Legends Z-A"},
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

static int render_cam(struct Cpu *c, uint64_t addr) {
    uint64_t self = XREG(c, 0);
    float *cam = (float *)(uintptr_t)(self + g_game->eye_off);
    uint64_t present = vr_present_count;
    bool main = self == g_main;
    VrShot s = {0};
    if (main) {  // (before the update too: Z-A's builds the projection from these)
        s = shot_for(present);
        cam[-0x24 / 4] = 2.0f * atanf(s.fov.u);  // vertical field of view
        cam[-0x20 / 4] = s.fov.r / s.fov.u;      // aspect
    }
    vr_api->call_original(c, addr);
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
    // the base: the game camera, levelled unless asked not to
    V3 Zb = norm(Z), Yb = norm(Y);
    if (!g_keep_pitch) {
        V3 flat = v3(Zb.x, 0, Zb.z);
        if (dot(flat, flat) > 1e-6f) Zb = norm(flat), Yb = v3(0, 1, 0);
    }
    V3 Xb = norm(cross(Yb, Zb));
    Yb = cross(Zb, Xb);
#define TO_WORLD(h) add(add(mul(Xb, (h).x), mul(Yb, (h).y)), mul(Zb, (h).z))
    V3 X = TO_WORLD(qrot(s.pose.q, v3(1, 0, 0)));
    Y = TO_WORLD(qrot(s.pose.q, v3(0, 1, 0)));
    Z = TO_WORLD(qrot(s.pose.q, v3(0, 0, 1)));
    eye = add(eye, mul(TO_WORLD(v3(s.pose.p[0], s.pose.p[1], s.pose.p[2])), g_scale));
#undef TO_WORLD
    cam[0] = eye.x, cam[1] = eye.y, cam[2] = eye.z;
    cam[4] = X.x, cam[8] = X.y, cam[12] = X.z;
    cam[5] = Y.x, cam[9] = Y.y, cam[13] = Y.z;
    cam[6] = Z.x, cam[10] = Z.y, cam[14] = Z.z;
    cam[16] = -dot(X, eye), cam[17] = -dot(Y, eye), cam[18] = -dot(Z, eye);
    {
        pthread_mutex_lock(&g_lock);
        unsigned slot = present % RING;
        if (g_ring[slot].present == present) sig_of(cam, g_ring[slot].sig[g_ring[slot].nsig < NSIG ? g_ring[slot].nsig++ : NSIG - 1]);
        pthread_mutex_unlock(&g_lock);
    }
    cam[-0x24 / 4] = 2.0f * atanf(s.fov.u);
    cam[-0x20 / 4] = s.fov.r / s.fov.u;
    return 1;  // (the game's function already ran)
}

bool vr_camera_install(uint64_t title_id) {
    const char *e;
    if ((e = getenv("LEGENDSVR_WORLD_SCALE"))) g_scale = (float)atof(e);
    if ((e = getenv("LEGENDSVR_KEEP_PITCH"))) g_keep_pitch = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_STEREO"))) g_stereo = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_TEST_NOHEAD"))) g_no_head = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_TEST_YAW"))) g_test_yaw = (float)atof(e);
    if ((e = getenv("LEGENDSVR_TEST_STEP"))) g_test_step = strtoull(e, NULL, 10);
    if ((e = getenv("LEGENDSVR_TEST_FOV"))) g_test_fov = (float)atof(e);
    if ((e = getenv("LEGENDSVR_CAMERA")) && !strcmp(e, "0")) return false;  // cinema mode only
    for (size_t i = 0; i < sizeof k_games / sizeof *k_games; i++)
        if (k_games[i].title == title_id) {
            g_game = &k_games[i];
            vr_api->register_fnhook(g_game->update, render_cam);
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
            if (sig_match(v, g_ring[i].sig[k])) { g_drawn = g_ring[i].present; n_mod++; return; }
    for (int i = 0; i < NCAM; i++)
        if (g_cams[i].obj && sig_match(v, g_cams[i].sig)) { n_cam[i]++; return; }
}

uint64_t vr_camera_drawn(void) { return g_drawn; }

bool vr_camera_shot(uint64_t present, VrShot *out) {
    pthread_mutex_lock(&g_lock);
    unsigned slot = present % RING;
    bool ok = g_ring[slot].present == present && g_ring[slot].shot.valid;
    if (ok) *out = g_ring[slot].shot;
    pthread_mutex_unlock(&g_lock);
    return ok;
}
