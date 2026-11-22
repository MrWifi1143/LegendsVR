// The Poke Ball belt (prototype): a ball for each Pokemon in your party around your waist - grab one (squeeze the grip
// near it) and throw it to send that Pokemon out; reach over your dominant hand's shoulder for an empty ball to catch with,
// and while you hold it a flick of that hand's stick sideways picks the next / last kind of ball (no snap turn then). The
// swing presses the game's throw (ZR) as it starts, and what the game throws flies the way your hand went.
//
// What is thrown is the game's own throw wheel (Legends: Arceus): X switches it between Pokemon and items, L / R step it.
// The wheel object comes from its per-frame function (0x700247ca00, x0; class 0x700415d618): +0x5ac 1 Pokemon / 0 items,
// +0x6fc the party slot, +0x6f8 the item. Taking party ball k: Pokemon mode (X if needed), slot k - 1 written, R pressed
// (the game turns the wheel to k itself). The party: the save's party block [[main+0x42BA6B0]+0x200]+0x68, 6 slots of
// 0x178, the count at +0x8d0 (found with PKHeX-made test saves). In Z-A (its wheel not known yet): your hip, as before -
// whatever the game has selected.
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
#include <time.h>

#include "vrmod.h"

#define XREG(c, i) (((uint64_t *)(c))[i])
#define VREG_F(c, n, k) (((float *)((uint8_t *)(c) + 512 + 16 * (n)))[k])  // (struct Cpu: v[0..31] at 512, 16 bytes each)

static bool g_on = true;
static bool g_hooked;
static float g_assist = 10.0f;  // LEGENDSVR_AIM_ASSIST (degrees; 0: the hand's way always)
// LEGENDSVR_THROW_ON=swing: the old trigger (a fast swing ahead throws, the grip still held); the default: letting go of
// the grip with the hand moving throws - the ball leaves your hand when you open it, on your hand's path
static bool g_throw_swing;
static double mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec * 1e-9; }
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

static const struct Wheel {
    uint64_t title, frame_fn, vtable;              // (called each frame with the wheel as x0; its class)
    uint32_t mode_off, poke_off, item_off;         // (mode: 1 Pokemon, 0 items; the selected party slot / item)
    uint64_t save_root;                            // (the party: [[main + save_root] + party_blk] + 0x68, slots of party_slot
    uint32_t party_blk, party_slot, party_count;   //  bytes, the count byte at data + party_count)
} k_wheel[] = {
    {0x01001F5010DFA000ull, 0x700247ca00ull, 0x700415d618ull, 0x5ac, 0x6fc, 0x6f8, 0x42BA6B0, 0x200, 0x178, 0x8d0},
};
static const struct Wheel *g_wh;
static volatile uint64_t g_wheel;  // (the wheel object, kept from its per-frame function)
static bool g_out[6];              // (party slots the belt sent out and hasn't recalled - the game's own state isn't known:
                                   //  sent / recalled with the game's buttons, or come back by itself, it doesn't show here)
static int g_dom = 1;              // LEGENDSVR_DOMINANT_HAND (0 left, 1 right): the shoulder you reach over
enum { BTN_B = 1 << 1, BTN_X = 1 << 2, BTN_L = 1 << 6, BTN_R = 1 << 7, BTN_ZR = 1 << 9, BTN_LEFT = 1 << 12, BTN_UP = 1 << 13,
       BTN_RIGHT = 1 << 14, BTN_DOWN = 1 << 15 };
// Legends Z-A's controls: its party bar (d-pad left / right the Pokemon, up sends it out - beside you, no throw - down
// calls it back), its balls (ZR held: aim, the d-pad steps the kind, released: thrown, B: put away). The bar's owner
// (class 0x7003bd0e60) is caught by its selection step 0x700098d4e0 (x0) - only on input, so the belt presses right /
// left once if it hasn't seen it; the bar (class 0x7003bd3b30) at owner +0x368: +8 the selected slot, +0xc the count.
static bool g_za;
static volatile uint64_t g_za_owner;
static uint64_t g_hold;            // (buttons held for the belt: Z-A's ZR while a ball is in hand)
static uint64_t g_za_ask;          // (the present a right / left was last pressed to catch the bar)

static bool gptr(uint64_t a) { return a >= 0x7000000000ull && a < 0x8000000000ull; }
static uint64_t za_bar(void) {
    uint64_t o = g_za_owner;
    if (!gptr(o) || *(const uint64_t *)(uintptr_t)o != 0x7003bd0e60ull) return 0;
    uint64_t b = *(const uint64_t *)(uintptr_t)(o + 0x368);
    return gptr(b) && *(const uint64_t *)(uintptr_t)b == 0x7003bd3b30ull ? b : 0;
}
static int za_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t o = XREG(c, 0);
    if (gptr(o) && *(const uint64_t *)(uintptr_t)o == 0x7003bd0e60ull) g_za_owner = o;
    return 0;
}
static bool ctl_ready(void) { return g_za ? za_bar() != 0 : g_wheel != 0; }  // (the game's controls known)
static int party_count(void) {  // (0..6; -1 unknown)
    if (g_za) { uint64_t b = za_bar(); uint32_t n = b ? *(const uint32_t *)(uintptr_t)(b + 0xc) : 99; return n <= 6 ? (int)n : -1; }
    if (!g_wh) return -1;
    uint64_t r = *(const uint64_t *)(uintptr_t)(0x7000000000ull + g_wh->save_root);
    if (!gptr(r)) return -1;
    uint64_t b = *(const uint64_t *)(uintptr_t)(r + g_wh->party_blk);
    if (!gptr(b)) return -1;
    int n = *(const uint8_t *)(uintptr_t)(b + 0x68 + g_wh->party_count);
    return n <= 6 ? n : -1;
}
static int wheel_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t o = XREG(c, 0);
    if (gptr(o) && *(const uint64_t *)(uintptr_t)o == g_wh->vtable) g_wheel = o;
    return 0;
}

typedef struct { float x, y, z; } T3;
static T3 t3(const float *f) { return (T3){f[0], f[1], f[2]}; }
static T3 tsub(T3 a, T3 b) { return (T3){a.x - b.x, a.y - b.y, a.z - b.z}; }
static float tdot(T3 a, T3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float tlen(T3 a) { return sqrtf(tdot(a, a)); }

enum { IDLE, HOLDING, THROWN };
enum { K_GAME, K_POKE, K_BALL };  // (held: whatever the game has selected / a party ball / an empty ball)
static struct {
    int state, kind, slot;
    bool recalled;
    float prev_grip;
    bool stick_armed;
    uint64_t t_state;      // (present it began)
    T3 hist_v[24];         // (the hand's last velocities, world units / s)
    int nh;
    T3 best_v;             // (the swing's fastest, at the throw)
    bool released;         // (thrown by letting go: the pending throw set then)
    float best_speed;      // (meters / s)
    T3 prev_p, last_v;     // (the hand's place and velocity when it last moved - without the runtime's velocity)
    float acc_dt;
    bool have_prev;
    volatile bool belt;    // (the grip at the belt or a ball in hand: its L / R kept from the game)
} g_hand[2];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static T3 g_last_head, g_last_feet, g_last_fwd;  // (research log; realball.c's test placement)
// (the next new ball takes this; id: the throw it is for, used: the last throw a ball took - one ball a throw; exact: the
// let-go ball's velocity vel, handed over)
static struct { bool armed; uint64_t until; T3 dir; float scale; unsigned id, used; T3 hand; bool have_hand; double rel_t; bool exact; T3 vel; } g_pending;
static float g_gain = 2.5f;  // LEGENDSVR_THROW_GAIN: the let-go ball's velocity x this (your hand's speed, in the game's world)

// Presses for the game, one after another (the input thread sends them each headset frame): the wheel's mode, its
// party slot, a step to the next / last kind of ball, the throw
enum { Q_MODE, Q_SLOT, Q_PRESS, Q_HOLD };
static struct { int kind, arg; uint64_t b; int n, gap; } g_q[16];
static int g_qh, g_qt;
static uint64_t g_q_b, g_q_press, g_q_end;  // (the step running: its buttons, held until g_q_press, then none until g_q_end)
static void q_push(int kind, int arg, uint64_t b, int n, int gap) {  // (under g_lock)
    if ((g_qt + 1) % 16 == g_qh) return;
    g_q[g_qt].kind = kind, g_q[g_qt].arg = arg, g_q[g_qt].b = b, g_q[g_qt].n = n, g_q[g_qt].gap = gap;
    g_qt = (g_qt + 1) % 16;
}
void vr_press(uint64_t buttons) {  // (a press of those button bits, through the belt's queue - camera.c's crouch)
    pthread_mutex_lock(&g_lock);
    q_push(Q_PRESS, 0, buttons, 6, 4);
    pthread_mutex_unlock(&g_lock);
}
uint64_t vr_throw_buttons(void) {
    uint64_t now = vr_present_count, out = 0;
    pthread_mutex_lock(&g_lock);
    while (now >= g_q_end && g_qh != g_qt) {
        typeof(g_q[0]) q = g_q[g_qh];
        g_qh = (g_qh + 1) % 16;
        uint64_t w = g_wheel;
        if (q.kind == Q_MODE) {  // (the wheel to Pokemon (1) / items (0): X if it isn't)
            if (g_za || !w || *(const uint32_t *)(uintptr_t)(w + g_wh->mode_off) == (uint32_t)q.arg) continue;
            q.b = BTN_X, q.n = 8, q.gap = 10;
        } else if (q.kind == Q_SLOT) {  // (party slot arg: the one before written, then R - the game turns to it)
            int n = party_count();
            uint64_t zb = g_za ? za_bar() : 0;
            if ((g_za ? !zb : !w) || n <= 0 || q.arg >= n) continue;
            *(volatile uint32_t *)(uintptr_t)(g_za ? zb + 8 : w + g_wh->poke_off) = (uint32_t)((q.arg + n - 1) % n);
            q.b = g_za ? BTN_RIGHT : BTN_R, q.n = 8, q.gap = 8;
        } else if (q.kind == Q_HOLD) {  // (arg 1: q.b held from now; 0: let go)
            g_hold = q.arg ? g_hold | q.b : g_hold & ~q.b;
            continue;
        }
        g_q_b = q.b, g_q_press = now + (uint64_t)q.n, g_q_end = now + (uint64_t)q.n + (uint64_t)q.gap;
    }
    if (now < g_q_press) out = g_q_b;
    out |= g_hold;
    pthread_mutex_unlock(&g_lock);
    return out;
}
// the buttons kept from the game: a hand's L / R (bits 6, 7) while it grips at the belt or holds a ball - the Touch and
// Index controllers' grip is the game's L / R too
// a hand holding a ball (taken at the belt, not thrown yet): camera.c closes its fingers around one
bool vr_throw_holding(int h) { return h >= 0 && h < 2 && g_hand[h].state == HOLDING; }
uint64_t vr_throw_mask(void) { return (g_hand[0].belt ? 1ull << 6 : 0) | (g_hand[1].belt ? 1ull << 7 : 0); }

// A hand's stick sideways (input thread): while that hand holds an empty ball, a flick steps the wheel to the next (R) /
// last (L) kind of ball - true: the stick is the belt's (no snap turn, nothing to the game)
bool vr_throw_stick(int h, float x) {
    if (h < 0 || h > 1 || g_hand[h].state != HOLDING || g_hand[h].kind != K_BALL) return false;
    typeof(g_hand[0]) *s = &g_hand[h];
    if (fabsf(x) < 0.3f) s->stick_armed = true;
    else if (s->stick_armed && fabsf(x) > 0.7f) {
        s->stick_armed = false;
        pthread_mutex_lock(&g_lock);
        q_push(Q_PRESS, 0, g_za ? (x > 0 ? BTN_RIGHT : BTN_LEFT) : x > 0 ? BTN_R : BTN_L, 6, 4);  // (Z-A: the d-pad, aiming)
        pthread_mutex_unlock(&g_lock);
        VLOG("belt: the %s kind of ball (present %llu)\n", x > 0 ? "next" : "last", (unsigned long long)vr_present_count);
        vr_haptic(h, 0.3f, 0.02f);
    }
    return true;
}

// Where the ball in hand h sits (world): in the drawn hand's attach joint (body.c's socket - in the fingers even when the
// arm can't reach your hand), else 3.5 cm ahead of the controller's grip
static void hand_ball(const VrThrowIn *in, int h, float out[3]) {
    float m = in->scale > 0 ? in->scale : 1, rel[3];
    if (vr_body_socket(h, rel, NULL)) {
        for (int i = 0; i < 3; i++)
            out[i] = in->hand[h][i] + (in->hand_rot[h][i] * rel[0] + in->hand_rot[h][3 + i] * rel[1] + in->hand_rot[h][6 + i] * rel[2]) * m;
        return;
    }
    for (int i = 0; i < 3; i++) out[i] = in->hand[h][i] + in->hand_dir[h][i] * 0.035f * m;
}

// The belt's party balls as the game's own (realball.c, belt_balls = real): each slot's place as vr_belt_balls draws
// it (BELT_* in vrmod.h: below the eyes, out, apart from your dominant side) in the game's world, the ball it
// was caught in, hidden while that ball is in your hand
static uint16_t caught_item(int ball);
static uint32_t selected_item(void);
bool vr_party_mon(int k, int *species, int *form, bool *shiny, int *ball);
static void belt_real(const VrThrowIn *in, float m) {
    float fw[3] = {in->forward[0], 0, in->forward[2]}, fl = sqrtf(fw[0] * fw[0] + fw[2] * fw[2]);
    int np = ctl_ready() ? party_count() : -1;
    if (fl < 1e-3f || np < 0) return;
    fw[0] /= fl, fw[2] /= fl;
    float rt[3] = {-fw[2], 0, fw[0]}, sd = g_dom ? 1.0f : -1.0f, pos[7][3];
    uint16_t item[7];
    bool vis[7];
    for (int k = 0; k < 6; k++) {  // (slots 0..5: the party's balls on the belt)
        float th = (BELT_A0 - BELT_STEP * (float)k) * 3.14159265f / 180.0f, cf = cosf(th), cr = sinf(th) * sd;
        float fru[3];
        if (vr_body_belt(k, fru)) {  // (on the body as drawn: the hips' band)
            for (int i = 0; i < 3; i++) pos[k][i] = in->head[i] + (fw[i] * fru[0] + rt[i] * fru[1]) * m;
            pos[k][1] += fru[2] * m;
        } else {
            for (int i = 0; i < 3; i++) pos[k][i] = in->head[i] + (fw[i] * cf + rt[i] * cr) * BELT_R * m * vr_user_size();
            pos[k][1] -= BELT_DROP * m * vr_user_size();
        }
        int sp, fm, ball = 28;
        bool sh;
        item[k] = k < np ? (vr_party_mon(k, &sp, &fm, &sh, &ball) && caught_item(ball) ? caught_item(ball) : 1710) : 0;
        vis[k] = true;
        for (int h = 0; h < 2; h++) if (g_hand[h].state == HOLDING && g_hand[h].kind == K_POKE && g_hand[h].slot == k) vis[k] = false;
    }
    // slot 6: the ball in your hand - a party ball's kind, or the selected one (an empty ball); kept ready, hidden,
    // at your dominant hand while you hold none
    int hh = -1;
    for (int h = 0; h < 2; h++) if (g_hand[h].state == HOLDING && in->hand_valid[h]) hh = h;
    int hp = hh >= 0 ? hh : (g_dom ? 1 : 0);
    uint32_t sel = selected_item();
    item[6] = hh < 0 ? 0xffff  // (nothing held: whatever it is, ready)
              : g_hand[hh].kind == K_POKE ? item[g_hand[hh].slot] : (uint16_t)(sel >= 1710 && sel <= 1785 ? sel : 1710);
    if (!item[6]) item[6] = 1710;
    {   // (a throw waiting for the game's ball - ZR pressed, not launched yet: no new ball for the hand - it would take the
        // spare the game throws)
        pthread_mutex_lock(&g_lock);
        bool waiting = g_pending.armed && g_pending.used != g_pending.id && in->present <= g_pending.until;
        pthread_mutex_unlock(&g_lock);
        if (waiting && hh < 0) item[6] = 0;
    }
    hand_ball(in, hp, pos[6]);  // (in the drawn hand's fingers)
    if (!in->hand_valid[hp])  // (that hand not tracked: kept by you, hidden - not dragged to the world's origin)
        for (int i = 0; i < 3; i++) pos[6][i] = in->head[i] - in->up[i] * 0.5f * m;
    vis[6] = hh >= 0;
    vr_realball_want(7, (const float (*)[3])pos, item, vis);
}

// Each scene camera update (game thread): the hands in the world, their velocity (world units / s), the grips
void vr_throw_update(const VrThrowIn *in) {
    if (!g_on || !g_hooked) return;
    float m = in->scale > 0 ? in->scale : 1;  // (world units per meter)
    g_last_head = t3(in->head), g_last_feet = t3(in->feet), g_last_fwd = t3(in->forward);
    if (!g_za && vr_realball_on()) belt_real(in, m);  // (the belt's party balls: the game's own, at their places)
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
        float us = vr_user_size();  // (your size: the belt's band on you)
        bool at_belt = below > 0.45f * us && below < 0.95f * us && tlen(across) / m < 0.45f * us;
        static int dbg = -1;  // (LEGENDSVR_BELT_DEBUG=1: what the belt sees, every 10th present)
        if (dbg < 0) dbg = getenv("LEGENDSVR_BELT_DEBUG") != NULL;
        if (dbg && in->present % 10 == 0)
            VLOG("belt debug %llu: hand %d below %.2f across %.2f grip %.2f speed %.2f state %d party %d wheel %llx\n",
                 (unsigned long long)in->present, h, below, tlen(across) / m, in->grip[h], tlen(v) / m, s->state, party_count(),
                 (unsigned long long)g_wheel);
        bool grip = in->grip[h] > (s->state == HOLDING ? 0.35f : 0.6f);  // (held: let go only well open - a grip hovering
        // about one line would drop the ball)
        bool grabbed = grip && s->prev_grip <= 0.6f;  // (squeezed now - not a grip held while passing by)
        s->prev_grip = in->grip[h];
        float speed = tlen(v) / m;
        // the party balls: around your waist BELT_DROP below your eyes, BELT_R out, from your dominant side (party 1) across the
        // front to the other (party 6), BELT_STEP degrees apart - one for each Pokemon in the party
        T3 up = t3(in->up), fw = t3(in->forward);
        T3 rt = {fw.y * up.z - fw.z * up.y, fw.z * up.x - fw.x * up.z, fw.x * up.y - fw.y * up.x};  // (right: forward x up)
        float sd = g_dom ? 1.0f : -1.0f;
        int nparty = party_count(), near_slot = -1;
        float best = 0.12f;  // (meters: the hand's grip this close to a ball takes it)
        if (g_za && !za_bar() && in->present > g_za_ask + 600) {  // (Z-A's bar not seen yet: a right and a left catch it)
            g_za_ask = in->present;
            pthread_mutex_lock(&g_lock);
            q_push(Q_PRESS, 0, BTN_RIGHT, 6, 6), q_push(Q_PRESS, 0, BTN_LEFT, 6, 6);
            pthread_mutex_unlock(&g_lock);
        }
        for (int k = 0; k < nparty && ctl_ready(); k++) {
            float th = (BELT_A0 - BELT_STEP * (float)k) * 3.14159265f / 180.0f;
            float dr = BELT_DROP * us, cf = cosf(th) * BELT_R * us, cr = sinf(th) * BELT_R * us * sd;  // (your size: the belt on you)
            float fru[3];
            T3 pp = p;
            if (vr_body_belt(k, fru)) {  // (on the body as drawn: against the hand as drawn - your reach x the arms' scale)
                dr = -fru[2], cf = fru[0], cr = fru[1];
                float as = vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f;
                pp = (T3){in->head[0] + (p.x - in->head[0]) * as, in->head[1] + (p.y - in->head[1]) * as, in->head[2] + (p.z - in->head[2]) * as};
            }
            T3 b = {in->head[0] + (-up.x * dr + fw.x * cf + rt.x * cr) * m, in->head[1] + (-up.y * dr + fw.y * cf + rt.y * cr) * m,
                    in->head[2] + (-up.z * dr + fw.z * cf + rt.z * cr) * m};
            float d = tlen(tsub(pp, b)) / m;
            if (d < best) best = d, near_slot = k;
        }
        // over the shoulder (the dominant hand): behind your head's plane, from 0.25 m below the eyes to 0.35 m above
        float back = -tdot(rel, fw) / m, side = tdot(rel, rt) / m * sd;
        bool at_shoulder = h == g_dom && ctl_ready() && back > 0.0f && below < 0.25f && below > -0.35f && side > -0.1f && side < 0.4f;
        s->belt = ((at_belt || near_slot >= 0 || at_shoulder) && in->grip[h] > 0.2f) || s->state != IDLE;
        switch (s->state) {
        case IDLE: {
            if (!grabbed) break;
            // a ball you let go of, lying (or rolling) within reach of your hand: picked up again - what it was
            float pp[3] = {p.x, p.y, p.z};
            static float pick_r = -1;  // (LEGENDSVR_PICK_R: meters - your hand's reach for a dropped ball)
            if (pick_r < 0) pick_r = getenv("LEGENDSVR_PICK_R") ? (float)atof(getenv("LEGENDSVR_PICK_R")) : 0.25f;
            int tag = !g_za && vr_realball_on() ? vr_realball_pick(pp, pick_r * m * us) : -1;
            if (tag >= 0) {
                s->state = HOLDING, s->kind = tag >> 8, s->slot = tag & 0xff, s->t_state = in->present, s->stick_armed = false;
                pthread_mutex_lock(&g_lock);
                if (s->kind == K_POKE) q_push(Q_MODE, 1, 0, 0, 0), q_push(Q_SLOT, s->slot, 0, 0, 0);
                else if (s->kind == K_BALL) q_push(Q_MODE, 0, 0, 0, 0);
                pthread_mutex_unlock(&g_lock);
                vr_haptic(h, 0.5f, 0.04f);
                VLOG("belt: %s hand picked up the ball it let go of (%s)\n", h ? "right" : "left", s->kind == K_POKE ? "a party ball" : "an empty ball");
                break;
            }
            if (near_slot >= 0) {  // (a party ball: the wheel to that Pokemon)
                s->state = HOLDING, s->kind = K_POKE, s->slot = near_slot, s->t_state = in->present;
                pthread_mutex_lock(&g_lock);
                q_push(Q_MODE, 1, 0, 0, 0), q_push(Q_SLOT, near_slot, 0, 0, 0);
                pthread_mutex_unlock(&g_lock);
                vr_haptic(h, 0.5f, 0.04f);
                VLOG("belt: %s hand took party ball %d\n", h ? "right" : "left", near_slot + 1);
            } else if (at_shoulder) {  // (an empty ball: the wheel to items - Z-A: ZR held, aiming, its picker open)
                s->state = HOLDING, s->kind = K_BALL, s->t_state = in->present, s->stick_armed = false;
                pthread_mutex_lock(&g_lock);
                if (g_za) q_push(Q_HOLD, 1, BTN_ZR, 0, 0);
                else q_push(Q_MODE, 0, 0, 0, 0);
                pthread_mutex_unlock(&g_lock);
                vr_haptic(h, 0.5f, 0.04f);
                VLOG("belt: %s hand took an empty ball from over the shoulder (present %llu)\n", h ? "right" : "left", (unsigned long long)in->present);
            } else if (at_belt && nparty < 0) {  // (no party known here: the hip, whatever the game has selected)
                s->state = HOLDING, s->kind = K_GAME, s->t_state = in->present;
                vr_haptic(h, 0.5f, 0.04f);
                VLOG("belt: %s hand took a ball\n", h ? "right" : "left");
            }
            break;
        }
        case HOLDING: {
            // the hand's fastest of the last ~0.1 s (6 updates): what a throw takes - a release comes as the hand slows
            float recent = 0;
            T3 recent_v = v;
            for (int k = 0; k < s->nh && k < 6; k++) {
                float sp = tlen(s->hist_v[k]) / m;
                if (sp > recent) recent = sp, recent_v = s->hist_v[k];
            }
            bool release_throw = !g_throw_swing && !grip && recent > 1.2f;
            // a real ball in hand (belt_balls = real, Arceus): let go, it leaves your hand with its velocity and the game's
            // physics flies it - dropped, it falls; thrown, the game's own ball takes over from it (launch_hook)
            bool real = !g_za && vr_realball_on() && !g_throw_swing;
            // (let go slowly where it came from - the belt, over the shoulder: put back, not dropped)
            bool home = !release_throw && (at_belt || near_slot >= 0 || at_shoulder);
            if (real && !grip && !home) {
                T3 rv = recent > 0.3f ? recent_v : v;
                float vg[3] = {rv.x * g_gain, rv.y * g_gain, rv.z * g_gain};
                vr_realball_release(6, vg, s->kind << 8 | (s->kind == K_POKE ? s->slot : 0));
                if (!release_throw) {  // (dropped: no throw - the ball falls where you let it go)
                    s->state = THROWN, s->released = true, s->t_state = in->present;
                    vr_haptic(h, 0.25f, 0.03f);  // (a light one: it left your hand)
                    VLOG("belt: let go at %.1f m/s - dropped\n", recent);
                    break;
                }
            }
            if (!grip && !release_throw && (g_throw_swing ? speed < 1.0f : true)) {
                if (g_za && s->kind == K_BALL) {  // (Z-A: the aim given up - B, ZR let go)
                    pthread_mutex_lock(&g_lock);
                    q_push(Q_PRESS, 0, BTN_B, 6, 4), q_push(Q_HOLD, 0, BTN_ZR, 0, 0);
                    pthread_mutex_unlock(&g_lock);
                }
                s->state = IDLE;
                VLOG("belt: put back\n");
                break;
            }
            if (grip && s->kind == K_POKE && in->trigger[h] > 0.6f) {  // (grip held: let go, it was thrown above)
                // the recall: a party ball pointed ahead, the trigger held, a flick of the wrist back - its tip turning up
                // and toward you fast (as Half-Life: Alyx's gravity gloves pull) - ZR with that Pokemon out calls it back
                if (in->avel_valid[h]) {
                    T3 w = t3(in->hand_avel[h]), d = t3(in->hand_dir[h]);
                    T3 tip = {w.y * d.z - w.z * d.y, w.z * d.x - w.x * d.z, w.x * d.y - w.y * d.x};  // (the tip's way: w x d)
                    float wl = tlen(w);
                    if (wl > 6.0f && tdot(tip, up) > 0.5f * wl && tdot(d, fw) > 0.2f) {
                        if (g_out[s->slot]) {
                            pthread_mutex_lock(&g_lock);
                            q_push(Q_PRESS, 0, g_za ? BTN_DOWN : BTN_ZR, 6, 0);  // (Z-A: down calls it back)
                            pthread_mutex_unlock(&g_lock);
                            g_out[s->slot] = false;
                            s->state = THROWN, s->recalled = true, s->t_state = in->present;  // (no ball to steer: only waits)
                            vr_haptic(h, 0.8f, 0.12f);
                            VLOG("belt: party Pokemon %d called back\n", s->slot + 1);
                        } else if (in->present > s->t_state + 30) {
                            s->t_state = in->present;
                            vr_haptic(h, 0.2f, 0.03f);
                            VLOG("belt: party Pokemon %d isn't out (as far as the belt knows)\n", s->slot + 1);
                        }
                    }
                }
                break;  // (the trigger held: no throw)
            }
            // the throw: the grip let go with the hand moving (or LEGENDSVR_THROW_ON=swing: fast and forward) - the game's
            // throw starts now (its ball leaves ~0.13 s later: launch_hook puts it where it has got to on your hand's path)
            if (release_throw || (g_throw_swing && speed > 1.8f && tdot(v, t3(in->forward)) > 0)) {
                if (s->kind == K_POKE) g_out[s->slot] = true;
                s->state = THROWN, s->t_state = in->present;
                pthread_mutex_lock(&g_lock);
                if (g_za && s->kind == K_POKE) q_push(Q_PRESS, 0, BTN_UP, 6, 0);  // (Z-A: up sends it out, beside you)
                else if (g_za && s->kind == K_BALL) q_push(Q_HOLD, 0, BTN_ZR, 0, 0);  // (Z-A: ZR let go throws)
                else q_push(Q_PRESS, 0, BTN_ZR, 6, 0);
                g_pending.id++;
                if (release_throw && !(g_za && s->kind == K_POKE)) {  // (taken at the release, not after it)
                    float l = tlen(recent_v);
                    g_pending.armed = true, g_pending.until = in->present + 45;
                    g_pending.dir = (T3){recent_v.x / l, recent_v.y / l, recent_v.z / l};
                    g_pending.scale = fminf(fmaxf(recent / 4.0f, 0.5f), 1.5f);
                    float bp[3];  // (the ball leaves from where it's drawn: the hand's socket)
                    hand_ball(in, h, bp);
                    g_pending.hand = t3(bp), g_pending.have_hand = true, g_pending.rel_t = mono_s(), g_pending.exact = false;
                    s->released = true;
                    VLOG("belt: let go at %.1f m/s - thrown from your hand\n", recent);
                }
                pthread_mutex_unlock(&g_lock);
                vr_haptic(h, 0.9f, 0.08f);
                s->best_speed = 0;
            }
            break;
        }
        case THROWN: {
            if (s->recalled) { if (in->present > s->t_state + 30) s->state = IDLE, s->recalled = false; break; }
            if (s->released) { if (in->present > s->t_state + 45) s->state = IDLE, s->released = false; break; }  // (all set at the release)
            // the fastest of the swing so far (the last ~0.2 s) - what the ball takes when the game lets it go
            for (int k = 0; k < s->nh && k < 12; k++) {
                float sp = tlen(s->hist_v[k]) / m;
                if (sp > s->best_speed) s->best_speed = sp, s->best_v = s->hist_v[k];
            }
            pthread_mutex_lock(&g_lock);
            float l = tlen(s->best_v);
            if (l > 0 && g_pending.used != g_pending.id && !(g_za && s->kind == K_POKE)) {  // (until a ball took it; Z-A's
                // Pokemon come out beside you - nothing thrown)
                g_pending.armed = true, g_pending.until = in->present + 45;
                g_pending.dir = (T3){s->best_v.x / l, s->best_v.y / l, s->best_v.z / l};
                g_pending.scale = fminf(fmaxf(s->best_speed / 4.0f, 0.6f), 1.4f);
                float bp[3];  // (where the ball in the hand is now: it starts there - Z-A)
                hand_ball(in, h, bp);
                g_pending.hand = t3(bp), g_pending.have_hand = true;
            }
            pthread_mutex_unlock(&g_lock);
            if (in->present > s->t_state + 45) s->state = IDLE;
            break;
        }
        }
    }
}

static bool g_hand_start = true;  // (Arceus: the ball brought to the hand - LEGENDSVR_HAND_START=0: off)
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
        if (g_pending.exact) {  // (the let-go ball's own velocity, as the game's physics had it: one ball on, no assist)
            gv[0] = g_pending.vel.x, gv[1] = g_pending.vel.y, gv[2] = g_pending.vel.z;
            VLOG("belt: thrown - the let-go ball's velocity %.1f %.1f %.1f\n", gv[0], gv[1], gv[2]);
            g_pending.armed = false, g_pending.used = g_pending.id;
            pthread_mutex_unlock(&g_lock);
            return true;
        }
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

// Arceus: the thrown ball's launch 0x7001a748b0(ball, params, ...) - the throw component (0x7001a8ed4c) hands its spare
// ball (one kept ready per kind, built by 0x7001a8dc64 each frame) {+0 position, +0x10 rotation, +0x20 velocity, ...}:
// while a belt throw is pending, the position is the hand's - the ball starts there
#define PLA_LAUNCH 0x7001a748b0ull
static int launch_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (getenv("LEGENDSVR_BELT_DEBUG") && g_pending.armed) VLOG("belt: a launch from %llx\n", (unsigned long long)XREG(c, 30));
    // (the throw's own launches only: an item ball's, and a party Pokemon's ball - the send-out, from 0x70019d1fc8)
    if (!gptr(XREG(c, 1)) || (XREG(c, 30) != 0x7001a8ed50ull && XREG(c, 30) != 0x70019d1fccull)) return 0;
    float *p = (float *)(uintptr_t)XREG(c, 1);
    pthread_mutex_lock(&g_lock);
    bool use = g_pending.armed && g_pending.have_hand && vr_present_count <= g_pending.until;
    T3 hp = g_pending.hand, dir = g_pending.dir;
    double rel = g_pending.rel_t;
    float scale = g_pending.scale;
    if (use) g_pending.have_hand = false;
    pthread_mutex_unlock(&g_lock);
    if (!use) return 0;
    float fp[3], fv[3];
    if (vr_realball_take(fp, fv)) {  // (the let-go ball: the game's ball goes on from where it has got to, as fast)
        pthread_mutex_lock(&g_lock);
        g_pending.vel = (T3){fv[0], fv[1], fv[2]}, g_pending.exact = true;
        pthread_mutex_unlock(&g_lock);
        VLOG("belt: the game's ball takes over from the let-go one at %.2f %.2f %.2f (%.2f m from the game's)\n", fp[0], fp[1], fp[2],
             sqrtf((fp[0] - p[0]) * (fp[0] - p[0]) + (fp[1] - p[1]) * (fp[1] - p[1]) + (fp[2] - p[2]) * (fp[2] - p[2])));
        p[0] = fp[0], p[1] = fp[1], p[2] = fp[2];
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    g_pending.exact = false;
    pthread_mutex_unlock(&g_lock);
    if (rel > 0) {  // (thrown by letting go: where the ball has got to on its way since - the game launches it ~0.13 s late)
        float gs = sqrtf(p[8] * p[8] + p[9] * p[9] + p[10] * p[10]) * scale, dt = fminf((float)(mono_s() - rel), 0.4f);
        hp.x += dir.x * gs * dt, hp.y += dir.y * gs * dt - 0.5f * 9.8f * dt * dt, hp.z += dir.z * gs * dt;
    }
    float dof[3];  // (the launch takes the body's place: the ball is drawn this far from it - drawn at the hand's socket)
    vr_realball_drawn_offset(dof);
    hp.x -= dof[0], hp.y -= dof[1], hp.z -= dof[2];
    T3 off = {hp.x - p[0], hp.y - p[1], hp.z - p[2]};
    if (tlen(off) > 6.0f) { VLOG("belt: the ball starts where the game has it (the hand %.2f m away)\n", tlen(off)); return 0; }
    p[0] = hp.x, p[1] = hp.y, p[2] = hp.z;
    VLOG("belt: the ball starts at your hand (%.2f m from the game's)\n", tlen(off));
    return 0;  // (the launch runs with it)
}

// Arceus: the flight step's velocity read - the game's function first, then its result (v0) replaced
static int vel_get_hook(struct Cpu *c, uint64_t addr) {
    if (XREG(c, 30) != g_bg->from || vr_realball_is(XREG(c, 19))) return 0;  // (x19: the flight step's ball)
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

// A party slot's Pokemon (Arceus' party block holds them as the Switch stores them: PA8, encrypted - blocks of 0x58
// shuffled by (EC >> 13) & 31 and XORed with an LCRNG seeded with the EC; PKHeX's PokeCrypto, as pkm_link.c)
static const uint8_t k_pos[32 * 4] = {
    0, 1, 2, 3, 0, 1, 3, 2, 0, 2, 1, 3, 0, 3, 1, 2, 0, 2, 3, 1, 0, 3, 2, 1, 1, 0, 2, 3, 1, 0, 3, 2,
    2, 0, 1, 3, 3, 0, 1, 2, 2, 0, 3, 1, 3, 0, 2, 1, 1, 2, 0, 3, 1, 3, 0, 2, 2, 1, 0, 3, 3, 1, 0, 2,
    2, 3, 0, 1, 3, 2, 0, 1, 1, 2, 3, 0, 1, 3, 2, 0, 2, 1, 3, 0, 3, 1, 2, 0, 2, 3, 1, 0, 3, 2, 1, 0,
    0, 1, 2, 3, 0, 1, 3, 2, 0, 2, 1, 3, 0, 3, 1, 2, 0, 2, 3, 1, 0, 3, 2, 1, 1, 0, 2, 3, 1, 0, 3, 2};
// Z-A's party: the save block 0x3AA1A9AD (the save's block list [[main+0x610A670]+0x30] +8..+0x10: 0x20-byte entries
// {u32 key, u32, u64 data, u64 size}; LiveHeX's save block pointer), kept XORed in memory (PKHeX's SCXorShift32, seeded
// with the key): a type byte (4), u32 length, then 6 slots of 0x1E0 - each a PA9 (0x50-byte blocks, 0x148 checksummed)
static uint32_t xs_adv(uint32_t k) { k ^= k << 2; k ^= k >> 15; k ^= k << 13; return k; }
static bool za_party_raw(int k, uint8_t d[0x148]) {
    uint64_t r = *(const uint64_t *)(uintptr_t)(0x7000000000ull + 0x610A670);
    uint64_t b = gptr(r) ? *(const uint64_t *)(uintptr_t)(r + 0x30) : 0;
    if (!gptr(b)) return false;
    uint64_t v0 = *(const uint64_t *)(uintptr_t)(b + 8), v1 = *(const uint64_t *)(uintptr_t)(b + 16);
    if (!gptr(v0) || v1 < v0 || v1 - v0 > 0x100000) return false;
    uint64_t data = 0, size = 0;
    for (uint64_t e = v0; e + 0x20 <= v1; e += 0x20)
        if (*(const uint32_t *)(uintptr_t)e == 0x3AA1A9ADu) data = *(const uint64_t *)(uintptr_t)(e + 8), size = *(const uint64_t *)(uintptr_t)(e + 16);
    size_t at = 5 + (size_t)k * 0x1E0;
    if (!gptr(data) || at + 0x148 > size) return false;
    uint32_t st = 0x3AA1A9ADu, c = 0;
    for (int i = __builtin_popcount(0x3AA1A9ADu); i > 0; i--) st = xs_adv(st);
    for (size_t i = 0; i < at; i++) {  // (the stream from the block's start: a byte at a time, 4 a state)
        if (c == 3) st = xs_adv(st), c = 0;
        else c++;
    }
    const uint8_t *src = (const uint8_t *)(uintptr_t)(data + at);
    for (size_t i = 0; i < 0x148; i++) {
        d[i] = src[i] ^ (uint8_t)(st >> (8 * c));
        if (c == 3) st = xs_adv(st), c = 0;
        else c++;
    }
    return true;
}
bool vr_party_mon(int k, int *species, int *form, bool *shiny, int *ball) {
    if (g_za) {
        uint8_t d[0x168], t[4 * 0x50];
        if (k < 0 || k >= 6 || k >= party_count() || !za_party_raw(k, d)) return false;
        uint32_t ec = (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24, seed = ec;
        for (int i = 8; i + 1 < 0x148; i += 2) {
            seed = 0x41C64E6Du * seed + 0x6073u;
            d[i] ^= (uint8_t)(seed >> 16), d[i + 1] ^= (uint8_t)(seed >> 24);
        }
        memcpy(t, d + 8, sizeof t);
        uint32_t sv = (ec >> 13) & 31;
        for (int i = 0; i < 4; i++) memcpy(d + 8 + i * 0x50, t + k_pos[sv * 4 + i] * 0x50, 0x50);
        uint16_t sum = 0;
        for (int i = 8; i < 0x148; i += 2) sum = (uint16_t)(sum + (d[i] | d[i + 1] << 8));
        if (sum != (uint16_t)(d[6] | d[7] << 8)) return false;
        *species = d[8] | d[9] << 8, *form = d[0x24], *ball = d[0x124];
        uint32_t pid = (uint32_t)d[0x1c] | (uint32_t)d[0x1d] << 8 | (uint32_t)d[0x1e] << 16 | (uint32_t)d[0x1f] << 24;
        *shiny = ((uint32_t)(d[0x0c] | d[0x0d] << 8) ^ (uint32_t)(d[0x0e] | d[0x0f] << 8) ^ (pid >> 16) ^ (pid & 0xffff)) < 16;
        return *species > 0 && *species < 1100;
    }
    if (!g_wh || k < 0 || k >= 6 || k >= party_count()) return false;
    uint64_t r = *(const uint64_t *)(uintptr_t)(0x7000000000ull + g_wh->save_root);
    uint64_t b = gptr(r) ? *(const uint64_t *)(uintptr_t)(r + g_wh->party_blk) : 0;
    if (!gptr(b)) return false;
    uint8_t d[0x168], t[4 * 0x58];
    memcpy(d, (const void *)(uintptr_t)(b + 0x68 + (uint64_t)k * g_wh->party_slot), sizeof d);
    uint32_t ec = (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24, seed = ec;
    for (int i = 8; i + 1 < 0x168; i += 2) {
        seed = 0x41C64E6Du * seed + 0x6073u;
        d[i] ^= (uint8_t)(seed >> 16), d[i + 1] ^= (uint8_t)(seed >> 24);
    }
    memcpy(t, d + 8, sizeof t);
    uint32_t sv = (ec >> 13) & 31;
    for (int i = 0; i < 4; i++) memcpy(d + 8 + i * 0x58, t + k_pos[sv * 4 + i] * 0x58, 0x58);
    uint16_t sum = 0;
    for (int i = 8; i < 0x168; i += 2) sum = (uint16_t)(sum + (d[i] | d[i + 1] << 8));
    if (sum != (uint16_t)(d[6] | d[7] << 8)) return false;
    *species = d[8] | d[9] << 8;
    *form = d[0x24];
    uint32_t pid = (uint32_t)d[0x1c] | (uint32_t)d[0x1d] << 8 | (uint32_t)d[0x1e] << 16 | (uint32_t)d[0x1f] << 24;
    uint32_t tid = (uint32_t)(d[0x0c] | d[0x0d] << 8), sid = (uint32_t)(d[0x0e] | d[0x0f] << 8);
    *shiny = (tid ^ sid ^ (pid >> 16) ^ (pid & 0xffff)) < 16;
    *ball = d[0x137];  // (the ball it was caught in: PKHeX's Ball - Arceus' 27 Strange, 28..36 Poke .. Gigaton, 37 Origin)
    return *species > 0 && *species < 1100;
}

// ---- what draw.c draws: the party balls on the belt and a ball in each hand that holds one (local space, meters)
static void kind_color(uint32_t item, float c[3]) {  // (Legends: Arceus' balls by item id; others grey)
    static const struct { uint16_t id; float r, g, b; } k[] = {
        {1710, 0.62f, 0.12f, 0.04f}, {1711, 0.08f, 0.22f, 0.62f}, {1712, 0.75f, 0.6f, 0.05f}, {1713, 0.45f, 0.7f, 0.85f},
        {1746, 0.1f, 0.4f, 0.8f}, {1747, 0.05f, 0.7f, 0.75f}, {1748, 0.35f, 0.35f, 0.38f}, {1749, 0.25f, 0.25f, 0.3f},
        {1750, 0.12f, 0.12f, 0.15f}, {1771, 0.85f, 0.72f, 0.35f}, {1785, 0.5f, 0.18f, 0.6f}};
    c[0] = c[1] = c[2] = 0.55f;
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (k[i].id == item) c[0] = k[i].r, c[1] = k[i].g, c[2] = k[i].b;
}
static int caught_model(int ball) {  // (a Pokemon's ball -> its model; -1 none - Z-A's: 10 + its number)
    if (g_za) return ball >= 1 && ball <= 27 ? 10 + ball : -1;
    return !g_wh ? -1 : ball >= 28 && ball <= 36 ? ball - 28 : ball == 27 ? 9 : -1;
}
static uint16_t caught_item(int ball) {  // (Arceus: a Pokemon's ball (PA8 28..37, 27) -> its item id; 0 none)
    static const uint16_t ids[] = {1710, 1711, 1712, 1713, 1746, 1747, 1748, 1749, 1750, 1771};
    return ball >= 28 && ball <= 37 ? ids[ball - 28] : ball == 27 ? 1785 : 0;
}
static int ball_model(uint32_t item) {  // (Arceus' ball items -> their model item_100 + k; -1 none)
    static const uint16_t ids[] = {1710, 1711, 1712, 1713, 1746, 1747, 1748, 1749, 1750, 1785};
    for (int k = 0; k < 10; k++)
        if (ids[k] == item) return g_wh ? k : -1;
    return -1;
}
static uint32_t selected_item(void) {  // (the wheel's item: its visible ring +0x664 - 12-byte entries: index, count<<16|id)
    uint64_t w = g_wheel;
    if (!w || !g_wh) return 0;
    uint32_t sel = *(const uint32_t *)(uintptr_t)(w + g_wh->item_off);
    for (int i = 0; i < 5; i++) {
        const uint32_t *e = (const uint32_t *)(uintptr_t)(w + 0x664 + 12 * i);
        if (e[0] == sel && (e[1] & 0xffff)) return e[1] & 0xffff;
    }
    return 0;
}
// Z-A's picked ball (the aim's picker, ZR held: Left / Right; kept when it closes): the item id in a singleton's +0x40,
// [0x700610db60] while the u32 at 0x700610dc00 is set (2.0.2: written by 0x70002bb7dc from the picker's item list
// +0x50 at its index +0x4c) -> its ball number (1..16 the item ids, the Apricorns 492..499 17..24, Dream 25, Beast 26);
// 0 none
static int za_selected_ball(void) {
    if (!*(const uint32_t *)(uintptr_t)0x700610dc00ull) return 0;
    uint64_t o = *(const uint64_t *)(uintptr_t)0x700610db60ull;
    if (!gptr(o)) return 0;
    uint32_t item = *(const uint32_t *)(uintptr_t)(o + 0x40);
    if (item >= 1 && item <= 16) return (int)item;
    if (item >= 492 && item <= 499) return (int)item - 492 + 17;
    return item == 576 ? 25 : item == 851 ? 26 : 0;
}
static void qrot3(const float q[4], const float v[3], float o[3]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    o[0] = v[0] + w * tx + (y * tz - z * ty), o[1] = v[1] + w * ty + (z * tx - x * tz), o[2] = v[2] + w * tz + (x * ty - y * tx);
}
bool vr_throw_dominant_right(void) { return g_dom != 0; }
// (the closest two segments a..b, c..d come: 3-vectors)
static float seg_seg_dist(const float *a, const float *b, const float *c, const float *d) {
    float d1[3], d2[3], r[3];
    for (int i = 0; i < 3; i++) d1[i] = b[i] - a[i], d2[i] = d[i] - c[i], r[i] = a[i] - c[i];
    float A = d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2], E = d2[0] * d2[0] + d2[1] * d2[1] + d2[2] * d2[2];
    float F = d2[0] * r[0] + d2[1] * r[1] + d2[2] * r[2], C = d1[0] * r[0] + d1[1] * r[1] + d1[2] * r[2], Bd = d1[0] * d2[0] + d1[1] * d2[1] + d1[2] * d2[2];
    float den = A * E - Bd * Bd, sv = 0, tv = 0;
    if (A > 1e-9f && E > 1e-9f) {
        sv = den > 1e-9f ? fminf(fmaxf((Bd * F - C * E) / den, 0), 1) : 0;
        tv = (Bd * sv + F) / E;
        if (tv < 0) tv = 0, sv = fminf(fmaxf(-C / A, 0), 1);
        else if (tv > 1) tv = 1, sv = fminf(fmaxf((Bd - C) / A, 0), 1);
    }
    float q = 0;
    for (int i = 0; i < 3; i++) { float x = a[i] + d1[i] * sv - c[i] - d2[i] * tv; q += x * x; }
    return sqrtf(q);
}
int vr_belt_balls(const VrShot *s, VrBall *out, int max) {
    if (!g_on || !g_hooked) return 0;
    int n = 0;
    // (the head's level forward, its right; the belt as in vr_throw_update - BELT_* in vrmod.h)
    float f0[3] = {0, 0, -1}, fw[3];
    qrot3(s->head.q, f0, fw);
    fw[1] = 0;
    float fl = sqrtf(fw[0] * fw[0] + fw[2] * fw[2]);
    if (fl < 1e-3f) return 0;
    fw[0] /= fl, fw[2] /= fl;
    float rt[3] = {-fw[2], 0, fw[0]}, sd = g_dom ? 1.0f : -1.0f;  // (forward x up)
    int np = ctl_ready() && !(vr_realball_on() && !g_za) ? party_count() : -1;  // (real balls: the game draws them)
    for (int k = 0; k < np && n < max; k++) {
        bool taken = false;
        for (int h = 0; h < 2; h++) taken |= g_hand[h].state == HOLDING && g_hand[h].kind == K_POKE && g_hand[h].slot == k;
        if (taken) continue;  // (in your hand: drawn there)
        float th = (BELT_A0 - BELT_STEP * (float)k) * 3.14159265f / 180.0f, cf = cosf(th), cr = sinf(th) * sd;
        VrBall *b = &out[n++];
        float fru[3];
        if (vr_body_belt(k, fru)) {  // (on the body as drawn: the hips' band)
            for (int i = 0; i < 3; i++) b->face[i] = fw[i] * cf + rt[i] * cr, b->p[i] = s->head.p[i] + fw[i] * fru[0] + rt[i] * fru[1];
            b->p[1] += fru[2];
        } else {
            for (int i = 0; i < 3; i++) b->face[i] = fw[i] * cf + rt[i] * cr, b->p[i] = s->head.p[i] + b->face[i] * BELT_R * vr_user_size();
            b->p[1] -= BELT_DROP * vr_user_size();
        }
        b->up[0] = 0, b->up[1] = 1, b->up[2] = 0;
        {   // (turned so its back - the paint's side - faces your head: its button away from you)
            float dx = b->p[0] - s->head.p[0], dz = b->p[2] - s->head.p[2], dl = sqrtf(dx * dx + dz * dz);
            if (dl > 1e-3f) b->face[0] = dx / dl, b->face[1] = 0, b->face[2] = dz / dl;
        }
        if (!vr_belt_in_scene) {  // (an arm of yours between your eye and it: hidden - it's on your hip, behind your arm;
            // drawn in the scene the game's depth does it, to the pixel)
            bool hid = false;
            float A[2][4][3];
            bool have = true;
            for (int h = 0; h < 2 && have; h++)
                for (int i = 0; i < 4 && have; i++) {
                    float fru2[3];
                    if (!vr_body_belt_arm(h, i, fru2)) { have = false; break; }
                    for (int j = 0; j < 3; j++) A[h][i][j] = s->head.p[j] + fw[j] * fru2[0] + rt[j] * fru2[1];
                    A[h][i][1] += fru2[2];
                }
            static const float rad[3] = {0.055f, 0.045f, 0.045f};  // (upper arm, forearm, hand)
            for (int h = 0; have && h < 2 && !hid; h++)
                for (int sg = 0; sg < 3 && !hid; sg++)
                    hid = seg_seg_dist(s->pose.p, b->p, A[h][sg], A[h][sg + 1]) < rad[sg];
            if (hid) { n--; continue; }
        }
        kind_color(1710, b->top);
        b->highlight = 0;
        b->species = 0;
        bool sh;
        int ball = 28;
        if (vr_party_mon(k, &b->species, &b->form, &sh, &ball)) b->shiny = sh;
        b->model = caught_model(ball);  // (the ball it was caught in)
        if (b->model < 0) b->model = g_za ? 14 : ball_model(1710);  // (Z-A: its Poke Ball, ob0204)
        b->r = b->model >= 0 ? 0.035f : 0.03f;
        for (int h = 0; h < 2; h++) {  // (a free hand close enough to take it: it lights up)
            if (!s->hand_ok[h] || g_hand[h].state != IDLE) continue;
            float dx = s->hand[h].p[0] - b->p[0], dy = s->hand[h].p[1] - b->p[1], dz = s->hand[h].p[2] - b->p[2];
            if (dx * dx + dy * dy + dz * dz < 0.12f * 0.12f) b->highlight = 1;
        }
    }
    for (int h = 0; h < 2 && n < max; h++) {  // (a ball in hand: in the palm, its button ahead)
        if (g_hand[h].state != HOLDING || !s->hand_ok[h] || (vr_realball_on() && !g_za)) continue;
        VrBall *b = &out[n++];
        // (in the drawn hand's attach joint - body.c's socket, from the controller - else 3.5 cm ahead of the grip)
        float off[3] = {0, 0, -0.035f}, o[3], fwd[3] = {0, 0, -1}, upv[3] = {0, 1, 0}, k = 0;
        bool sock = vr_body_socket(h, off, &k);
        qrot3(s->hand[h].q, off, o);
        qrot3(s->hand[h].q, fwd, b->face);
        qrot3(s->hand[h].q, upv, b->up);
        for (int i = 0; i < 3; i++) b->p[i] = s->hand[h].p[i] + o[i];
        uint32_t item = g_hand[h].kind == K_BALL ? selected_item() : 1710;
        int zb = g_za && g_hand[h].kind == K_BALL ? za_selected_ball() : 0;
        b->model = g_za ? (zb ? 10 + zb : 14) : ball_model(item);  // (Z-A: the picker's ball, else its Poke Ball)
        b->species = 0;
        bool sh;
        int ball = 28;
        if (g_hand[h].kind == K_POKE && vr_party_mon(g_hand[h].slot, &b->species, &b->form, &sh, &ball)) b->shiny = sh, b->model = caught_model(ball);
        if (b->model < 0 && g_hand[h].kind != K_BALL) b->model = g_za ? 14 : ball_model(1710);
        b->r = b->model >= 0 ? 0.05f : 0.037f;
        // (in the hand's socket: the size the game's own ball is in that hand - a radius of 3.8 cm for Z-A's balls,
        // 5.3 for Arceus', in the model's units - so the fingers closed around it show past it)
        if (sock && k > 0.3f && k < 3.0f) b->r = (g_za ? 0.038f : 0.053f) * k;
        kind_color(item, b->top);
        b->highlight = 0;
    }
    return n;
}

void vr_throw_install(uint64_t title_id) {
    const char *e = getenv("LEGENDSVR_BELT");
    if (e && !strcmp(e, "0")) g_on = false;
    if ((e = getenv("LEGENDSVR_AIM_ASSIST"))) g_assist = (float)atof(e);
    if ((e = getenv("LEGENDSVR_THROW_ON"))) g_throw_swing = !strcmp(e, "swing");
    if ((e = getenv("LEGENDSVR_THROW_GAIN"))) g_gain = (float)atof(e);
    if ((e = getenv("LEGENDSVR_HAND_START"))) g_hand_start = atoi(e) != 0;
    if (!g_on) return;
    for (size_t i = 0; i < sizeof k_belt / sizeof *k_belt; i++)
        if (k_belt[i].title == title_id) g_bg = &k_belt[i];
    if (!g_bg) return;
    vr_api->register_fnhook(g_bg->fn, g_bg->vel_off ? vel_obj_hook : vel_get_hook);
    if (!g_bg->vel_off && g_hand_start) vr_api->register_fnhook(PLA_LAUNCH, launch_hook);
    g_hooked = true;
    if ((e = getenv("LEGENDSVR_DOMINANT_HAND"))) g_dom = strcmp(e, "left") != 0;
    for (size_t i = 0; i < sizeof k_wheel / sizeof *k_wheel; i++)
        if (k_wheel[i].title == title_id) g_wh = &k_wheel[i];
    g_za = title_id == 0x0100F43008C44000ull;
    if (g_za) vr_api->register_fnhook(0x700098d4e0ull, za_hook);
    if (g_wh || g_za) {
        if (g_wh) vr_api->register_fnhook(g_wh->frame_fn, wheel_hook);
        VLOG("belt: your party's balls around your waist, an empty ball over your %s shoulder (its stick picks the kind)\n",
             g_dom ? "right" : "left");
    } else VLOG("belt: reach to your hip and squeeze the grip for a ball, throw it\n");
}

// The head's last place in the game's world and where it looks (level) - false before the first camera update
float vr_throw_feet_y(void) { return g_last_feet.y; }  // (the ground a let-go ball lands on: the player's feet' height)
bool vr_throw_head(float head[3], float fwd[3]) {
    if (g_last_head.x == 0 && g_last_head.y == 0 && g_last_head.z == 0) return false;
    head[0] = g_last_head.x, head[1] = g_last_head.y, head[2] = g_last_head.z;
    fwd[0] = g_last_fwd.x, fwd[1] = g_last_fwd.y, fwd[2] = g_last_fwd.z;
    return true;
}
