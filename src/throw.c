// The Poke Ball belt (prototype, Legends: Arceus): reach to your hip, squeeze the grip - a ball in your hand - and throw
// it: the swing presses the game's throw (ZR) as it starts, and the ball the game throws flies the way your hand went.
//
// The game throws toward where the camera looks, its ball leaving ~0.13 s after ZR. A thrown object's flight step
// (f_7001a7191c) reads its velocity each update through 0x7002adbce0 (called from 0x7001a71b98), slows it (drag) and
// lifts it, and sets it back: the first velocity it reads of a new ball is replaced by the hand's - its direction at
// the swing's fastest moment, the game's speed scaled by how hard you threw - and the game's physics carries on from there
// (checked with a Lua hook: turned 90 degrees, every later step followed). Which ball or Pokemon: the one the game has
// selected (the d-pad, as ever).
//
// Legends Z-A throws the same way (ZR), but its ball is moved by the game itself (the physics bodies only follow it): a
// thrown ball's step f_70026bf1e0(projectile) (called from 0x700055e430) moves it by the velocity at projectile+0x50
// (m/s, y up; gravity 15 at +0x60) - the first step of a new projectile takes the hand's the same way (checked with a
// Lua hook: turned 90 degrees, the ball followed; found by its motion, claude-handoff/vr-kit/ballscan).
//
// LEGENDSVR_BELT=0: off. Test: LEGENDSVR_TEST_THROW=<present> (made-up right hand: to the hip, grip, a swing ahead and to
// the right; camera.c).
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "vrmod.h"

#define XREG(c, i) (((uint64_t *)(c))[i])
#define VREG_F(c, n, k) (((float *)((uint8_t *)(c) + 512 + 16 * (n)))[k])  // (struct Cpu: v[0..31] at 512, 16 bytes each)

static bool g_on = true;
static bool g_hooked;
static float g_assist = 20.0f;  // LEGENDSVR_AIM_ASSIST (degrees; 0: the hand's way always)
// where the game's throw velocity is: Arceus reads it through a getter (v0 after the call), Z-A's ball step keeps it in
// the projectile (x0 + vel_off, before the step)
static const struct BeltGame {
    uint64_t title, fn, from;
    uint32_t vel_off;  // (0: the getter's v0)
    const char *name;
} k_belt[] = {
    {0x01001F5010DFA000ull, 0x7002adbce0ull, 0x7001a71b9cull, 0, "Legends: Arceus 1.1.1"},
    {0x0100F43008C44000ull, 0x70026bf1e0ull, 0x700055e430ull, 0x50, "Legends Z-A"},
};
static const struct BeltGame *g_bg;

typedef struct { float x, y, z; } T3;
static T3 t3(const float *f) { return (T3){f[0], f[1], f[2]}; }
static T3 tsub(T3 a, T3 b) { return (T3){a.x - b.x, a.y - b.y, a.z - b.z}; }
static float tdot(T3 a, T3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float tlen(T3 a) { return sqrtf(tdot(a, a)); }

enum { IDLE, HOLDING, THROWN };
static struct {
    int state;
    uint64_t t_state;      // (present it began)
    T3 hist_v[24];         // (the hand's last velocities, world units / s)
    int nh;
    T3 best_v;             // (the swing's fastest, at the throw)
    float best_speed;      // (meters / s)
    T3 prev_p, last_v;     // (the hand's place and velocity when it last moved - without the runtime's velocity)
    float acc_dt;
    bool have_prev;
    volatile bool belt;    // (the grip at the belt or a ball in hand: its L / R kept from the game)
} g_hand[2];
static volatile uint64_t g_press_until;   // (ZR held until this present)
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static T3 g_last_head, g_last_feet;  // (research log)
static struct { bool armed; uint64_t until; T3 dir; float scale; unsigned id, used; T3 hand; bool have_hand; } g_pending;  // (the next new ball
// takes this; id: the throw it is for, used: the last throw a ball took - one ball a throw)

uint64_t vr_throw_buttons(void) { return vr_present_count < g_press_until ? 1ull << 9 : 0; }  // (bit 9: ZR)
// the buttons kept from the game: a hand's L / R (bits 6, 7) while it grips at the belt or holds a ball - the Touch and
// Index controllers' grip is the game's L / R too
// a hand holding a ball (taken at the belt, not thrown yet): camera.c closes its fingers around one
bool vr_throw_holding(int h) { return h >= 0 && h < 2 && g_hand[h].state == HOLDING; }
uint64_t vr_throw_mask(void) { return (g_hand[0].belt ? 1ull << 6 : 0) | (g_hand[1].belt ? 1ull << 7 : 0); }

// Each scene camera update (game thread): the hands in the world, their velocity (world units / s), the grips
void vr_throw_update(const VrThrowIn *in) {
    if (!g_on || !g_hooked) return;
    float m = in->scale > 0 ? in->scale : 1;  // (world units per meter)
    g_last_head = t3(in->head), g_last_feet = t3(in->feet);
    for (int h = 0; h < 2; h++) {
        typeof(g_hand[0]) *s = &g_hand[h];
        if (!in->hand_valid[h]) { s->state = IDLE, s->have_prev = false, s->acc_dt = 0; continue; }
        T3 p = t3(in->hand[h]), v = t3(in->hand_vel[h]);
        if (!in->vel_valid[h]) {  // (no velocity from the runtime: from the places - over the time since the hand last moved:
            // the game can update more often than the headset reports hands)
            s->acc_dt += in->dt;
            bool moved = !s->have_prev || p.x != s->prev_p.x || p.y != s->prev_p.y || p.z != s->prev_p.z;
            if (moved && s->have_prev && s->acc_dt > 0)
                s->last_v = (T3){(p.x - s->prev_p.x) / s->acc_dt, (p.y - s->prev_p.y) / s->acc_dt, (p.z - s->prev_p.z) / s->acc_dt};
            if (moved) s->acc_dt = 0;
            v = s->have_prev ? s->last_v : (T3){0, 0, 0};
        }
        if (!s->have_prev || p.x != s->prev_p.x || p.y != s->prev_p.y || p.z != s->prev_p.z) s->prev_p = p;
        s->have_prev = true;
        memmove(s->hist_v + 1, s->hist_v, sizeof s->hist_v - sizeof *s->hist_v);
        s->hist_v[0] = v;
        if (s->nh < 24) s->nh++;
        // the belt: at your hip - 0.45..0.95 m below your eyes, within 0.45 m of you across
        T3 rel = tsub(p, t3(in->head));
        float below = -tdot(rel, t3(in->up)) / m;
        T3 across = {rel.x - in->up[0] * tdot(rel, t3(in->up)), rel.y - in->up[1] * tdot(rel, t3(in->up)), rel.z - in->up[2] * tdot(rel, t3(in->up))};
        bool at_belt = below > 0.45f && below < 0.95f && tlen(across) / m < 0.45f;
        static int dbg = -1;  // (LEGENDSVR_BELT_DEBUG=1: what the belt sees, every 10th present)
        if (dbg < 0) dbg = getenv("LEGENDSVR_BELT_DEBUG") != NULL;
        if (dbg && in->present % 10 == 0)
            VLOG("belt debug %llu: hand %d below %.2f across %.2f grip %.2f speed %.2f state %d\n", (unsigned long long)in->present, h,
                 below, tlen(across) / m, in->grip[h], tlen(v) / m, s->state);
        bool grip = in->grip[h] > 0.6f;
        float speed = tlen(v) / m;
        s->belt = (at_belt && in->grip[h] > 0.2f) || s->state != IDLE;
        switch (s->state) {
        case IDLE:
            if (at_belt && grip) {
                s->state = HOLDING, s->t_state = in->present;
                vr_haptic(h, 0.5f, 0.04f);
                VLOG("belt: %s hand took a ball\n", h ? "right" : "left");
            }
            break;
        case HOLDING:
            if (!grip && speed < 1.0f) { s->state = IDLE; VLOG("belt: put back\n"); break; }
            // the swing: fast and forward - the game's throw starts now (its ball leaves ~0.13 s later)
            if (speed > 1.8f && tdot(v, t3(in->forward)) > 0) {
                s->state = THROWN, s->t_state = in->present;
                g_press_until = in->present + 6;
                pthread_mutex_lock(&g_lock);
                g_pending.id++;
                pthread_mutex_unlock(&g_lock);
                vr_haptic(h, 0.9f, 0.08f);
                s->best_speed = 0;
            }
            break;
        case THROWN: {
            // the fastest of the swing so far (the last ~0.2 s) - what the ball takes when the game lets it go
            for (int k = 0; k < s->nh && k < 12; k++) {
                float sp = tlen(s->hist_v[k]) / m;
                if (sp > s->best_speed) s->best_speed = sp, s->best_v = s->hist_v[k];
            }
            pthread_mutex_lock(&g_lock);
            float l = tlen(s->best_v);
            if (l > 0 && g_pending.used != g_pending.id) {  // (until a ball took it)
                g_pending.armed = true, g_pending.until = in->present + 45;
                g_pending.dir = (T3){s->best_v.x / l, s->best_v.y / l, s->best_v.z / l};
                g_pending.scale = fminf(fmaxf(s->best_speed / 4.0f, 0.6f), 1.4f);
                g_pending.hand = p, g_pending.have_hand = true;  // (where the hand is now: the ball starts there - Z-A)
            }
            pthread_mutex_unlock(&g_lock);
            if (in->present > s->t_state + 45) s->state = IDLE;
            break;
        }
        }
    }
}

// A new thrown object's velocity (game's, world units / s) - while a throw is pending, the hand's
static bool take_throw(uint64_t o, float *gv) {
    // (new: not seen in the last 10 presents - a ball still flying from before isn't, a pooled one at an old address is)
    static uint64_t seen[16], seen_at[16];
    uint64_t now = vr_present_count;
    bool fresh = true, done = false;
    int slot = -1;
    for (int i = 0; i < 16; i++) {
        if (seen[i] == o) { fresh = now > seen_at[i] + 10; slot = i; break; }
        if (slot < 0 || seen_at[i] < seen_at[slot]) slot = i;
    }
    seen[slot] = o, seen_at[slot] = now;
    pthread_mutex_lock(&g_lock);
    if (fresh && g_pending.armed && vr_present_count <= g_pending.until) {
        float gx = gv[0], gy = gv[1], gz = gv[2];
        float gl = sqrtf(gx * gx + gy * gy + gz * gz), sp = gl * g_pending.scale;
        T3 d = g_pending.dir;
        // aim assist: a swing within LEGENDSVR_AIM_ASSIST degrees of where the game aims (its lock on a Pokemon with ZL,
        // or the view) takes the game's direction - its aim is what catching is tuned for
        float cosang = gl > 0 ? (d.x * gx + d.y * gy + d.z * gz) / gl : -1;
        bool assisted = g_assist > 0 && cosang > cosf(g_assist * 3.14159265f / 180.0f);
        if (assisted) d = (T3){gx / gl, gy / gl, gz / gl};
        gv[0] = d.x * sp, gv[1] = d.y * sp, gv[2] = d.z * sp;
        VLOG("belt: thrown - the game's %.1f %.1f %.1f, %s %.1f %.1f %.1f (x%.2f, %.0f degrees off)\n", gx, gy, gz,
             assisted ? "its aim (assisted)" : "the hand's way", gv[0], gv[1], gv[2], g_pending.scale,
             acosf(fminf(fmaxf(cosang, -1.0f), 1.0f)) * 57.29578f);
        g_pending.armed = false, g_pending.used = g_pending.id;
        done = true;
    }
    pthread_mutex_unlock(&g_lock);
    return done;
}

// Arceus: the flight step's velocity read - the game's function first, then its result (v0) replaced
static int vel_get_hook(struct Cpu *c, uint64_t addr) {
    if (XREG(c, 30) != g_bg->from) return 0;
    uint64_t o = XREG(c, 0);
    vr_api->call_original(c, addr);
    float v[3] = {VREG_F(c, 0, 0), VREG_F(c, 0, 1), VREG_F(c, 0, 2)};
    if (take_throw(o, v)) VREG_F(c, 0, 0) = v[0], VREG_F(c, 0, 1) = v[1], VREG_F(c, 0, 2) = v[2];
    return 1;  // (the game's function already ran)
}

// Z-A: the ball's step - the projectile's velocity replaced before the step uses it. The step adds gravity to the
// velocity, then moves the ball by velocity x dt (s0) - it keeps no position of its own (+0xb0 is where it started): to
// start the ball at the hand, its first step's velocity also carries (hand - start) / dt, taken out again at the next
static int vel_obj_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (XREG(c, 30) != g_bg->from) return 0;
    uint64_t o = XREG(c, 0);
    if (o <= 0x10000) return 0;
    float *v = (float *)(uintptr_t)(o + g_bg->vel_off);
    static uint64_t moved;  // (the projectile whose first step carried the hand offset)
    static float after[3];  // (its velocity from then on, without the offset)
    if (o == moved) {
        moved = 0;
        float g = *(const float *)(uintptr_t)(o + 0x60), dt = VREG_F(c, 0, 0);
        if (dt > 0 && dt < 0.1f) v[0] = after[0], v[1] = after[1] - g * dt, v[2] = after[2];
        return 0;
    }
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!(l > 1.0f && l < 200.0f)) return 0;  // (a ball at rest / not ours)
    if (!take_throw(o, v)) return 0;
    float dt = VREG_F(c, 0, 0);
    const float *st = (const float *)(uintptr_t)(o + 0xb0);
    pthread_mutex_lock(&g_lock);
    T3 hp = g_pending.hand;
    bool have = g_pending.have_hand;
    g_pending.have_hand = false;
    pthread_mutex_unlock(&g_lock);
    T3 off = {hp.x - st[0], hp.y - st[1], hp.z - st[2]};
    if (have && dt > 0 && dt < 0.1f && tlen(off) < 1.5f) {  // (far: something's off - the game's start kept)
        memcpy(after, v, sizeof after);
        v[0] += off.x / dt, v[1] += off.y / dt, v[2] += off.z / dt;
        moved = o;
        VLOG("belt: the ball starts at your hand (%.2f m from the game's)\n", tlen(off));
    } else VLOG("belt: the ball starts where the game has it (hand %s %.2f %.2f %.2f, the game's %.2f %.2f %.2f, head %.2f %.2f %.2f, feet %.2f %.2f %.2f, dt %.4f)\n",
                have ? "at" : "unknown", hp.x, hp.y, hp.z, st[0], st[1], st[2], g_last_head.x, g_last_head.y, g_last_head.z, g_last_feet.x, g_last_feet.y, g_last_feet.z, dt);
    return 0;  // (the step runs, with the hand's velocity)
}

void vr_throw_install(uint64_t title_id) {
    const char *e = getenv("LEGENDSVR_BELT");
    if (e && !strcmp(e, "0")) g_on = false;
    if ((e = getenv("LEGENDSVR_AIM_ASSIST"))) g_assist = (float)atof(e);
    if (!g_on) return;
    for (size_t i = 0; i < sizeof k_belt / sizeof *k_belt; i++)
        if (k_belt[i].title == title_id) g_bg = &k_belt[i];
    if (!g_bg) return;
    vr_api->register_fnhook(g_bg->fn, g_bg->vel_off ? vel_obj_hook : vel_get_hook);
    g_hooked = true;
    VLOG("belt: reach to your hip and squeeze the grip for a ball, throw it\n");
}
