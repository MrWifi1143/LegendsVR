// Climbing: pull yourself along the world, as in Boneworks or Blade & Sorcery. In first person, on foot: squeeze the
// grip while a hand rests on the world (world.c's touch - a rock, a wall, a ledge, a fence) and that hand anchors where it
// rests; moving the controller then moves the PLAYER the other way - pull down and you go up, pull back and you go toward
// it, push down on a ledge's top and you go over. Two anchored hands work together (their pulls averaged); let go of every
// anchor and the game has its player back - its gravity, its fall, its landing.
// - What moves the player: its own character proxy (Legends: Arceus hkpCharacterProxy, vtable 0x7004187048; Legends Z-A
//   hknpCharacterProxy 0x7003be6218), whose step camera.c's body hook runs: while climbing its velocity (+0xc0) is the
//   climb's move over that step, so the game's own step moves the player and its own collision keeps it out of the world
//   (it slides along what it meets, never through). The move: the anchored controllers' whole miss of their anchors each
//   step, plus their last frame's motion again (the step comes a frame after the frame is set up) - 1:1 in your room's
//   space (a 0.5 m pull moves your view 0.5 m), the miss under a millimetre pulling or holding still; at most VMAX.
// - The game's own physics kept out of it: after the step the proxy is left a velocity up by the gravity the game adds
//   before its next step (Arceus 9.8 / 30 a step, measured as it happens), so the game never sees the player falling -
//   falling, it would land it on ground near under the feet; and a snap down it still makes (Arceus: as the feet pass
//   ~0.35 m over the ground under them, even holding still - a step's height) is undone at the next step. On the ground,
//   or within a few cm of it, a pull up of less than LIFT isn't asked (the game's snap would put it back - a bounce), and
//   the game's own hold on the ground stays under the pull (dragged along a fence, the feet follow the ground). The eyes stay where they are on the body while climbing (camera.c: the game's fall and landing poses
//   move its head on its feet), and the controllers' places are reckoned from them, not the animated head joint.
// - Over a ledge: an anchored hand resting on an up-facing surface is on a ledge's top; once your eyes are over it and the
//   hand pushes down on it, you mantle - up until the feet clear the edge held and the top beyond it, then on over onto it
//   (the ground found there and room for the body checked first) - and the player is the game's again, landing on it.
// - Only on foot: first person, no menu, cutscene, talk or battle, not riding (Arceus' rides - Wyrdeer, Basculegion,
//   Sneasler's wall climb, Braviary's glide - are all rides: body.c's mounted), and a first anchor only with the ground
//   under the feet (not falling, not on a game's own ladder or climb); once climbing, the other hand can take hold in
//   the air, and a hand let go takes hold again within CHAIN s.
// - Pickup wins: a hand on (or just off) a Pokemon or person, or holding one, or a ball, doesn't anchor. The game's L / R
//   don't get an anchoring squeeze (decided at the press, as collide.c does), and the left stick is kept from the game
//   while climbing (the game's walk would fight the pull).
// - Let go at once (every anchor) on a menu, an event or battle, riding, leaving first person, the game moving the player
//   itself (a knockback, a warp, an area change: more than JOLT m it wasn't asked to), the player's body changing, the
//   step not seen for half a second; one hand when the controller is STRETCH m from its anchor (out of arm's reach).
// - Comfort: the drawn hand stays at its anchor (world.c draws it there; the arms' IK reaches it), a buzz as it takes
//   hold; the player's body moves and the eyes ride on it (camera.c), the anchored hand still in your view as you pull.
// - Cost: an anchored hand asks the world nothing; a first anchor asks for the ground once, a mantle 3 queries once.
// Nothing is kept or saved: the player's place is the game's, saved as the game saves it.
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/uio.h>
#include <unistd.h>

#include "vrmod.h"

typedef struct { float x, y, z; } V3;
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float len(V3 a) { return sqrtf(dot(a, a)); }
static V3 at3(const float *f) { return v3(f[0], f[1], f[2]); }
static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static bool rd(uint64_t a, void *o, size_t n) {  // (a read that can't fault: the address may not be the game's)
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}

#define GRIP_ON 0.6f   // (a squeeze: the grip past this - collide.c's)
#define GRIP_OFF 0.35f // (let go: under this)
#define PRESS_WIN 0.25 // (s: a squeeze takes hold if the hand comes to rest on the world within this of it)
#define CHAIN 0.6      // (s: a hand let go takes hold again in the air within this of the last anchor's end)
#define VMAX 3.0f      // (m/s: the player's climbing speed at most)
#define TAU 0.0f       // (s: the pull's time constant - 0: the whole miss each step (1:1, measured stable: the view and the hand
                       // are a step behind at most); 0.05 left 3 cm of miss pulling and a wobble after)
#define STRETCH 0.6f   // (m: the controller this far from its anchor (the arm's scale) - out of reach: that hand lets go)
#define JOLT 0.35f     // (m: the player moved this much in a frame that the climb didn't ask for (a snap down undone aside) - the game's: let go)
#define LEDGE_NY 0.75f // (an anchor's surface facing up this much (41 degrees): a ledge's top)
#define OVER 0.3f      // (m: a mantle ends this far past the anchor, onto the top)
#define V_UP 1.6f      // (m/s: a mantle's rise)
#define V_OVER 1.4f    // (m/s: ... and its way over)
#define LIFT 0.07f     // (m: on the ground, the pull up this much before it lifts the player - over the game's snap to it)
#define MANTLE_MAX 1.6 // (s: a mantle that hasn't got there by then gives up: the game's again)

typedef struct { bool on; V3 a, at, n; double t0; float feet0; } Anchor;  // (a: drawn there; at: the controller where it took hold
// (climbing's reach) - kept there: a controller pressed into the wall at the squeeze isn't pushed back out of it, no jump)
static Anchor g_an[2];
static pthread_mutex_t g_lk = PTHREAD_MUTEX_INITIALIZER;  // (the camera update's wishes <-> the player's step)
static V3 g_disp;              // (world units: the move waiting for the player's next step)
static volatile int g_active;  // (anchored or mantling: the player's steps take the climb's velocity)
static volatile int g_zero;    // (just let go: the next step's velocity zeroed - the game's fall from rest)
static V3 g_applied;           // (moves given to steps since the last camera update)
static int g_mantle;           // (0 none, 1 rising, 2 over)
static V3 g_mt;                // (the mantle's end: the feet on the top)
static float g_mt_up;          // (... the height its rise goes to)
static float g_mt_best;        // (going over: the nearest it came, and when it last came nearer)
static double g_mt_prog, g_mt_fail_t;  // (... and when a mantle was last refused)
static double g_mt_t0, g_mt_t1, g_last_end, g_step_t;
static uint64_t g_pbody;       // (the player's body when the climb began)
static float g_grip_prev[2];
static double g_press[2], g_press_used[2], g_press_said[2];
static volatile bool g_keep[2];  // (input.c: that hand's L / R kept from the game)
static volatile bool g_can;      // (the last camera update: climbing allowed)
static bool g_on = true;         // (LEGENDSVR_CLIMB=0: no climbing - a test's A/B)
static int g_trace;              // (LEGENDSVR_CLIMB_TRACE=1: each step of the player while climbing - tests)
static int g_log;                // (LEGENDSVR_CLIMB_LOG=<presents>: the climb's state every that many)
static float g_step_dt;          // (the last step's dt, s)
static float g_bite;             // (m/s: the game's gravity added to the player's velocity between its steps (Arceus 0.327 - 9.8 / 30,
                                 // whatever the step's dt), measured)
static bool g_left_v;            // (a velocity left after the last step - its y, on that body)
static float g_left_vy;
static uint64_t g_left_o;
static V3 g_left_p;              // (... and where that step left the player)
static volatile int g_undone;    // (the game's snaps undone - the log)
static int g_nsteps, g_nq;       // (steps given a climb velocity, queries asked - since the last log)
static double g_cost, g_cost_max, g_body_cost;
static V3 g_feet_prev;
static bool g_feet_have;
static double g_miss, g_miss_max;  // (the controllers' miss of their anchors, room meters: sum, most - the log)
static int g_miss_n;
static float g_tau = TAU;        // (LEGENDSVR_CLIMB_TAU=<s>: the pull's time constant - 0: all of the miss each frame)
static bool g_predict = true;    // (LEGENDSVR_CLIMB_PREDICT=0: no frame of the controllers' motion ahead - a test's A/B)
static V3 g_rel[2];              // (each anchored controller's drawn grip from the feet, last frame)
static bool g_rel_ok[2];
static volatile bool g_stand;    // (climbing from the ground and still on it - the game's own grounding is left alone: dragged
static float g_stand_y;          // along a fence on a slope, its snaps follow the ground; lifted clear of it, they're undone)
static float g_rise;             // (m: the player's height gained since the first anchor - the log)

static bool any_on(void) { return g_an[0].on || g_an[1].on; }

static void end_all(const char *why, bool mantled) {
    if (!any_on() && !g_mantle) return;
    pthread_mutex_lock(&g_lk);
    g_an[0].on = g_an[1].on = false;
    g_mantle = 0, g_disp = v3(0, 0, 0), g_active = 0, g_zero = 1;
    pthread_mutex_unlock(&g_lk);
    g_keep[0] = g_keep[1] = false;
    g_last_end = now_s();
    VLOG("climb: %s - the game has the player again (%.2f m climbed)\n", why, g_rise);
    if (mantled) vr_haptic(0, 0.25f, 0.04f), vr_haptic(1, 0.25f, 0.04f);
}
static void end_hand(int h, const char *why) {
    if (!g_an[h].on) return;
    pthread_mutex_lock(&g_lk);
    g_an[h].on = false;
    pthread_mutex_unlock(&g_lk);
    VLOG("climb: hand %d lets go - %s\n", h, why);
    if (!any_on() && !g_mantle) {
        pthread_mutex_lock(&g_lk);
        g_disp = v3(0, 0, 0), g_active = 0, g_zero = 1;
        pthread_mutex_unlock(&g_lk);
        g_last_end = now_s();
        VLOG("climb: no hand holds - the game has the player again (%.2f m climbed)\n", g_rise);
    }
}

// world.c, per hand at each camera update: that hand anchored - drawn there (world), its surface's normal; no queries
bool vr_climb_anchor(int h, float p[3], float n[3]) {
    if (h < 0 || h > 1 || !g_an[h].on) return false;
    p[0] = g_an[h].a.x, p[1] = g_an[h].a.y, p[2] = g_an[h].a.z;
    n[0] = g_an[h].n.x, n[1] = g_an[h].n.y, n[2] = g_an[h].n.z;
    return true;
}
bool vr_climbing(void) { return g_active != 0; }

// the ground under the feet: a short sphere cast down (one query)
static bool grounded(struct Cpu *c, V3 feet) {
    float a[3] = {feet.x, feet.y + 0.45f, feet.z}, b[3] = {feet.x, feet.y - 0.30f, feet.z}, p[3];
    g_nq++;
    return vr_world_cast(c, a, b, 0.12f, p, NULL, NULL) && p[1] - 0.12f > feet.y - 0.30f;
}
// a mantle onto the top under anchor an: where the feet end up (the ground there, room above it) - tried OVER, then nearer and
// further on (a narrow top, a sloped one); false: none (why: the last reason)
static const char *g_mt_why;
static bool mantle_find(struct Cpu *c, const Anchor *an, V3 feet, V3 *out) {
    V3 d = v3(an->a.x - feet.x, 0, an->a.z - feet.z);
    float dl = len(d);
    if (dl < 0.05f) d = v3(-an->n.x, 0, -an->n.z), dl = len(d);
    if (dl < 1e-3f) { g_mt_why = "no way over"; return false; }
    d = mul(d, 1.0f / dl);
    static const float over[3] = {OVER, 0.18f, 0.45f};
    for (int k = 0; k < 3; k++) {
        V3 t = add(an->a, mul(d, over[k]));
        float a[3] = {t.x, an->a.y + 0.8f, t.z}, b[3] = {t.x, an->a.y - 0.6f, t.z}, p[3], n[3];
        g_nq++;
        if (!vr_world_cast(c, a, b, 0.12f, p, n, NULL)) { g_mt_why = "no top there"; continue; }
        if (n[1] < 0.5f) { g_mt_why = "the top too steep"; continue; }
        float gy = p[1] - 0.12f;
        if (gy < feet.y - 0.2f) { g_mt_why = "nothing up there"; continue; }
        if (gy > an->a.y + 0.3f) { g_mt_why = "the rock goes on up beyond the edge"; continue; }  // (climb on)
        float u0[3] = {t.x, gy + 0.5f, t.z}, u1[3] = {t.x, gy + 1.5f, t.z};
        g_nq++;
        if (vr_world_cast(c, u0, u1, 0.25f, NULL, NULL, NULL)) { g_mt_why = "no room to stand"; continue; }
        *out = v3(t.x, gy, t.z);
        return true;
    }
    return false;
}

static void climb_frame(struct Cpu *c, const VrBody *b, const float want[2][3], const bool ok[2], const float rest[2][3],
                        const bool touch[2], const float tn[2][3], bool busy);
// world.c at the end of each camera update's hands (the scene camera's update: queries allowed unless busy): the grips,
// anchors, the pull - want: where each controller puts its drawn grip (world; ok: a controller)
void vr_climb_frame(struct Cpu *c, const VrBody *b, const float want[2][3], const bool ok[2], const float rest[2][3],
                    const bool touch[2], const float tn[2][3], bool busy) {
    static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last;
    if (!g_on || vr_present_count == last || pthread_mutex_trylock(&lk)) return;
    last = vr_present_count;
    climb_frame(c, b, want, ok, rest, touch, tn, busy);
    pthread_mutex_unlock(&lk);
}
static void climb_frame(struct Cpu *c, const VrBody *b, const float want[2][3], const bool ok[2], const float rest[2][3],
                        const bool touch[2], const float tn[2][3], bool busy) {
    double t0 = now_s(), t = t0;
    static double tl;
    float dt = tl > 0 ? (float)fmin(t - tl, 0.1) : 0;
    tl = t;
    uint64_t body = vr_player_body();
    bool battle = vr_collide_in_battle(), mounted = vr_body_mounted(), event = vr_in_event(), menu = vr_menu_is_open();
    bool can = b->valid && b->first && body && !event && !menu && !mounted && !battle;
    g_can = can;
    V3 feet = at3(b->feet);
    // (the game moved the player itself - more than the climb asked of its steps)
    if (g_feet_have && (any_on() || g_mantle)) {
        pthread_mutex_lock(&g_lk);
        V3 ap = g_applied;
        g_applied = v3(0, 0, 0);
        pthread_mutex_unlock(&g_lk);
        V3 moved = sub(feet, g_feet_prev), extra = sub(moved, ap);
        g_rise += moved.y;
        if (len(extra) > JOLT) {
            char w[128];
            snprintf(w, sizeof w, "the game moved the player %.2f m itself (%+.2f %+.2f %+.2f)", len(extra), extra.x, extra.y, extra.z);
            end_all(w, false);
        }
    } else {
        pthread_mutex_lock(&g_lk);
        g_applied = v3(0, 0, 0);
        pthread_mutex_unlock(&g_lk);
    }
    g_feet_prev = feet, g_feet_have = b->valid;
    if (!can && (any_on() || g_mantle))
        end_all(!b->first ? "out of first person" : menu ? "a menu" : event ? "an event or a battle" : mounted ? "riding" : battle ? "a battle" : "the player's body not known", false);
    if ((any_on() || g_mantle) && body != g_pbody) end_all("the player's body changed (an area change?)", false);
    if ((any_on() || g_mantle) && g_step_t > 0 && t - g_step_t > 0.5 && t - fmax(g_an[0].t0, g_an[1].t0) > 0.5) end_all("the player's step not seen for half a second", false);
    // the grips: a squeeze, a let go
    for (int h = 0; h < 2; h++) {
        float g = b->fingers[h].grip;
        if (g > GRIP_ON && g_grip_prev[h] <= GRIP_ON) g_press[h] = t;
        g_grip_prev[h] = g;
        Anchor *A = &g_an[h];
        if (A->on) {
            if (g < GRIP_OFF) { end_hand(h, "the grip let go"); g_keep[h] = false; continue; }
            if (!ok[h]) { end_hand(h, "no controller"); continue; }
            float far = len(sub(at3(want[h]), A->at)) / (b->scale > 1e-4f ? b->scale : 1.0f);
            if (far > STRETCH && !g_mantle) { end_hand(h, "out of reach"), vr_haptic(h, 0.2f, 0.03f); continue; }
            continue;
        }
        if (g < GRIP_OFF) g_keep[h] = false;
        if (g_press[h] > g_press_used[h] && t - g_press[h] > PRESS_WIN && g_press[h] > g_press_said[h]) {  // (a squeeze that took nothing)
            g_press_said[h] = g_press[h];
            if (g_log) VLOG("climb: hand %d's squeeze took nothing - %s\n", h, !can ? "not now (a menu, an event, riding...)" : !ok[h] ? "no controller" :
                            g_mantle ? "mantling" : "not resting on the world");
        }
        if (!can || g <= GRIP_ON || g_press[h] <= g_press_used[h] || t - g_press[h] > PRESS_WIN || !ok[h] || g_mantle) continue;
        if (vr_collide_busy(h) || vr_throw_holding(h)) {  // (a Pokemon or person under the hand, held, or a ball: pickup's)
            g_press_used[h] = g_press[h];
            if (g_log) VLOG("climb: hand %d's squeeze is picking up's - %s\n", h, vr_throw_holding(h) ? "a ball in it" : "a body under it, or held");
            continue;
        }
        if (!touch[h] || busy) continue;  // (not resting on the world yet: within the press's window)
        g_press_used[h] = g_press[h];
        bool chain = any_on() || t - g_last_end < CHAIN;
        if (!chain && !grounded(c, feet)) {
            VLOG("climb: hand %d squeezes on the world - the player isn't on the ground (falling, or the game's own climb): not taken\n", h);
            continue;
        }
        pthread_mutex_lock(&g_lk);
        A->on = true, A->a = at3(rest[h]), A->at = at3(want[h]), A->n = at3(tn[h]), A->t0 = t, A->feet0 = feet.y;
        if (!g_active) g_disp = v3(0, 0, 0), g_applied = v3(0, 0, 0), g_rise = 0;
        g_active = 1, g_zero = 0, g_pbody = body;
        if (!chain) g_stand = true, g_stand_y = feet.y;  // (from the ground: standing on it)
        pthread_mutex_unlock(&g_lk);
        g_keep[h] = true;
        if (g_step_t <= 0) g_step_t = t;
        vr_haptic(h, 0.4f, 0.05f);
        VLOG("climb: hand %d takes hold at %.3f %.3f %.3f (normal %+.2f %+.2f %+.2f%s)%s\n", h, A->a.x, A->a.y, A->a.z, A->n.x, A->n.y, A->n.z,
             A->n.y > LEDGE_NY ? ": a ledge's top" : "", chain ? " - climbing on" : " - from the ground");
    }
    // the pull: the player moved so the controllers come back to their anchors - their drawn grips' miss, averaged
    V3 D = v3(0, 0, 0);
    if (g_mantle) {
        float up = g_mt_up - feet.y;  // (rising: the feet over the top held and the one landed on, both)
        if (g_mantle == 1) {
            if (up <= 0.02f || t - g_mt_t1 > 0.9) g_mantle = 2, g_mt_t1 = g_mt_prog = t, g_mt_best = 1e9f;
            else D = v3(0, fminf(up, V_UP * dt), 0);
        }
        if (g_mantle == 2) {
            V3 o = v3(g_mt.x - feet.x, 0, g_mt.z - feet.z);
            float ol = len(o), st = V_OVER * dt;
            if (ol < g_mt_best - 0.002f) g_mt_best = ol, g_mt_prog = t;
            if (ol < 0.06f) end_all("mantled onto the top", true);
            else if (t - g_mt_prog > 0.2 && feet.y > g_mt.y - 0.05f) end_all("mantled onto the top (on it, short of the spot aimed at)", true);
            else if (t - g_mt_t0 > MANTLE_MAX) end_all("the mantle didn't get there", false);
            else D = add(mul(o, ol > st ? st / ol : 1.0f), v3(0, fmaxf(fminf(g_mt.y + 0.04f - feet.y, V_UP * dt), 0), 0));
        }
    } else if (any_on()) {
        V3 E = v3(0, 0, 0);
        int n = 0;
        for (int h = 0; h < 2; h++) if (g_an[h].on && ok[h]) E = add(E, sub(g_an[h].at, at3(want[h]))), n++;
        if (n) E = mul(E, 1.0f / (float)n);
        // (the miss in your room's meters - the controller from where its hand is held: the log's drift)
        float rm = (b->scale > 1e-4f ? b->scale : 1.0f) * (vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f), e = len(E) / rm;
        g_miss += e, g_miss_n++;
        if (e > g_miss_max) g_miss_max = e;
        float k = g_tau > 0 ? (dt > 0 ? 1.0f - expf(-dt / g_tau) : 0) : 1.0f;
        D = mul(E, k);
        // (and the controllers' move since the last frame - relative to the player - again: the step comes after this frame is
        // set up, so without it the view trails a moving controller by a frame of its motion)
        V3 dr = v3(0, 0, 0);
        int nr = 0;
        for (int h = 0; h < 2; h++) {
            V3 rel = sub(at3(want[h]), feet);
            if (g_an[h].on && ok[h] && g_rel_ok[h]) dr = add(dr, sub(rel, g_rel[h])), nr++;
        }
        if (nr && g_predict) D = sub(D, mul(dr, 1.0f / (float)nr));
        // (on the ground - or within the few cm the game snaps the feet back down to it from: a lift less than LIFT would be
        // pulled back down, and the next frame's pull up again - a bounce: held until the pull is clear of it, then all at once)
        if (g_stand && D.y > 0) {
            if (E.y < LIFT) D.y = 0;
            else g_stand = false;  // (lifted off: the climb's alone from this step)
        }
        float lim = VMAX * dt;
        if (len(D) > lim && len(D) > 0) D = mul(D, lim / len(D));
        // over a ledge: the eyes over an up-facing anchor's surface, its hand pushing down on it
        for (int h = 0; h < 2 && !busy; h++) {
            const Anchor *A = &g_an[h];
            if (!A->on || A->n.y < LEDGE_NY || !ok[h] || t - g_mt_fail_t < 0.3) continue;  // (refused lately: not asked again yet)
            float top = A->a.y - 0.035f;
            if (b->head[1] < top + 0.05f || want[h][1] > A->at.y - 0.04f) continue;
            V3 mt;
            if (mantle_find(c, A, feet, &mt)) {
                g_mantle = 1, g_mt = mt, g_mt_t0 = g_mt_t1 = t, g_stand = false;  // (the climb's alone from here: up and over)
                g_mt_up = fmaxf(mt.y, top) + 0.05f;  // (over the edge held - a wall's top, a bench's back - not only up to where it lands)
                VLOG("climb: over the ledge - mantling onto %.3f %.3f %.3f (the feet %.2f m up, %.2f m over)\n", mt.x, mt.y, mt.z, mt.y - feet.y,
                     len(v3(mt.x - feet.x, 0, mt.z - feet.z)));
                vr_haptic(h, 0.3f, 0.04f);
                D = v3(0, 0, 0);
                break;
            } else {
                g_mt_fail_t = t;
                static double said;
                if (t - said > 1.0) said = t, VLOG("climb: over a ledge - not onto it: %s - climbing on\n", g_mt_why ? g_mt_why : "?");
            }
        }
    }
    for (int h = 0; h < 2; h++) g_rel_ok[h] = g_an[h].on && ok[h], g_rel[h] = sub(at3(want[h]), feet);
    if (any_on() || g_mantle) {
        pthread_mutex_lock(&g_lk);
        g_disp = D;
        pthread_mutex_unlock(&g_lk);
    }
    double d = now_s() - t0;
    g_cost += d;
    if (d > g_cost_max) g_cost_max = d;
    if (g_log && vr_present_count % (uint64_t)g_log == 0) {
        VLOG("climb: present %llu - %s%s%s, feet %.3f %.3f %.3f (%+.3f m), the pull %+.4f %+.4f %+.4f, the controllers' miss %.4f m (max %.4f; room m, "
             "scale %.3f x arms %.3f), %d steps (dt %.4f), %d queries, %.1f us a frame (max %.1f), the steps %.1f us, %d snaps undone; can %d\n",
             (unsigned long long)vr_present_count, g_an[0].on ? "L" : "-", g_an[1].on ? "R" : "-",
             g_mantle == 1 ? " mantle: up" : g_mantle == 2 ? " mantle: over" : "", feet.x, feet.y, feet.z, g_rise, D.x, D.y, D.z,
             g_miss_n ? g_miss / g_miss_n : 0, g_miss_max, b->scale, vr_arm_scale_now(), g_nsteps, g_step_dt,
             g_nq, g_cost / g_log * 1e6, g_cost_max * 1e6, g_body_cost / g_log * 1e6, g_undone, can);
        g_nsteps = g_nq = g_undone = 0, g_cost = g_cost_max = g_body_cost = 0, g_miss = g_miss_max = 0, g_miss_n = 0;
    }
}

// camera.c's body hook, the player's proxy just before the game steps it: while climbing its velocity (+0xc0) is the
// climb's move over the step - what the game's integration then moves it by, against the world
bool vr_climb_body(struct Cpu *c, uint64_t o) {
    if (!g_on || o <= 0x10000) return false;
    if (!g_active && !g_zero) return false;
    double t0 = now_s();
    float dt = 0;
    uint64_t si = c ? *(const uint64_t *)((const uint8_t *)c + 8) : 0;  // (x1: the step's info - its dt at +0x8)
    float f = 0;
    static int si_ok;  // (the step's info read safely once - a dt there: read directly from then on, in the same memory; 0 not
    static uint64_t si_hi;  // known, -1 not one)
    if (si > 0x10000 && si_ok == 1 && si >> 32 == si_hi) f = *(const float *)(uintptr_t)(si + 8);
    else if (si > 0x10000 && si_ok >= 0 && rd(si + 8, &f, 4) && !si_ok) si_ok = f > 0.0005f && f < 0.1f ? 1 : -1, si_hi = si >> 32;
    if (f > 0.0005f && f < 0.1f) dt = f;
    static double tl;
    if (dt <= 0) dt = tl > 0 ? (float)fmin(fmax(t0 - tl, 0.004), 0.05) : 1.0f / 60;
    tl = t0;
    g_step_dt = dt;
    float *v = (float *)(uintptr_t)(o + 0xc0);
    if (g_left_v && g_left_o == o) {  // (the game's own gravity since the velocity left after the last step: its bite a frame)
        float bite = g_left_vy - v[1];
        if (bite > 0.05f && bite < 1.0f) g_bite = g_bite > 0 ? 0.8f * g_bite + 0.2f * bite : bite;
    }
    if (g_trace) {
        const float *p = (const float *)(uintptr_t)(o + 0x90);
        VLOG("climb trace %llu step: at %.3f %.3f %.3f, the game's velocity %+.3f %+.3f %+.3f, dt %.4f, bite %.3f, thread %d\n", (unsigned long long)vr_present_count,
             p[0], p[1], p[2], v[0], v[1], v[2], dt, g_bite, (int)gettid());
    }
    pthread_mutex_lock(&g_lk);
    if (!g_active) {  // (just let go: the game's from rest - its fall begins from here)
        if (g_zero) v[0] = v[1] = v[2] = 0, g_zero = 0;
        pthread_mutex_unlock(&g_lk);
        return false;
    }
    // (put down or up by the game since the last step - its snap to the ground under the feet (a step height, ~0.4 m, down)
    // that fires as the feet pass a height over it even holding still, or onto a surface beside them (a step up onto the
    // rock): undone, the player held where the climb had it. A bigger move, or one across, is the game's own: a knockback, a
    // warp - the camera update lets go then)
    float *p = (float *)(uintptr_t)(o + 0x90);
    if (g_left_v && g_left_o == o && !g_stand) {
        V3 j = sub(v3(p[0], p[1], p[2]), g_left_p);
        if (fabsf(j.y) > 0.02f && fabsf(j.y) < 0.7f && sqrtf(j.x * j.x + j.z * j.z) < 0.3f) {
            p[0] = g_left_p.x, p[1] = g_left_p.y, p[2] = g_left_p.z;
            g_undone++;
            VLOG("climb: the game put the player %s %.3f m (%+.3f %+.3f across) between its steps - undone\n", j.y < 0 ? "down" : "up", fabsf(j.y), j.x, j.z);
        }
    }
    g_left_v = false;
    V3 D = g_disp;
    g_disp = v3(0, 0, 0);  // (taken: a second step before the next camera update holds still)
    g_applied = add(g_applied, D);
    pthread_mutex_unlock(&g_lk);
    // (standing: the game's own pull down kept under ours - its gravity, its hold on the ground - so the feet follow the ground
    // as the hands drag the player along; lifted, the climb's alone)
    v[0] = D.x / dt, v[2] = D.z / dt, v[1] = (g_stand ? fminf(v[1], 0) : 0) + D.y / dt;
    g_step_t = t0, g_nsteps++;
    g_body_cost += now_s() - t0;
    return true;
}
// ... and after it: the velocity left for the game's next look - up by the gravity it adds before then, so it sees the player
// neither falling nor rising: falling, with ground within ~20 cm under the feet, the game lands it - puts it down on that
// ground at once (a 20 cm drop mid-climb, seen in Arceus) - and its fall's pose and speed build up
void vr_climb_after(uint64_t o) {
    if (o <= 0x10000 || !g_active || g_stand) { g_left_v = false; return; }  // (standing: the game's to see as it is)
    float *v = (float *)(uintptr_t)(o + 0xc0);
    v[0] = v[2] = 0, v[1] = g_bite > 0 ? g_bite : 0.33f;
    const float *p = (const float *)(uintptr_t)(o + 0x90);
    g_left_v = true, g_left_o = o, g_left_vy = v[1], g_left_p = v3(p[0], p[1], p[2]);
}

// input.c: the game's L / R kept from it - a squeeze that takes hold of the world (decided at the press, as picking up's
// is), and an anchored hand's; the left stick kept from it while climbing
uint64_t vr_climb_mask(uint64_t buttons) {
    static bool was[2], keep[2];
    uint64_t m = 0;
    for (int h = 0; h < 2; h++) {
        bool down = buttons >> (6 + h) & 1;
        if (down && !was[h]) keep[h] = g_on && g_can && vr_world_touch(h, NULL, NULL) && !vr_collide_busy(h);
        if (!down) keep[h] = false;
        was[h] = down;
        if (keep[h] || g_keep[h] || g_an[h].on) m |= 1ull << (6 + h);
    }
    return m;
}
bool vr_climb_stick(void) { return g_active != 0; }

void vr_climb_install(uint64_t title_id) {
    const char *e;
    (void)title_id;
    if ((e = getenv("LEGENDSVR_CLIMB"))) g_on = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_CLIMB_LOG"))) g_log = atoi(e);
    if ((e = getenv("LEGENDSVR_CLIMB_TRACE"))) g_trace = atoi(e);
    if ((e = getenv("LEGENDSVR_CLIMB_TAU"))) g_tau = (float)atof(e);
    if ((e = getenv("LEGENDSVR_CLIMB_PREDICT"))) g_predict = atoi(e) != 0;
    VLOG("climb: %s\n", g_on ? "grip the world to pull yourself along it" : "off (LEGENDSVR_CLIMB=0)");
}
