// Real Poke Balls in the world (Legends: Arceus 1.1.1): the game's own ball objects - drawn, lit, shadowed - placed
// where the mod wants them (the belt's party balls, the ball in hand), instead of drawn over the image.
//
// The player's throw component keeps one spare ball ready (built by 0x7001a8dc64(spawner, owner, owner ref, params,
// 1), called every frame; the item ball's spawner is the component's +0x2f0, from 0x7001a8c504): state +0 2 = ready,
// the ball = [[spawner+0x1e0]+0x18] - 0x50 (class vtable 0x7004137538). Taking one:
//   launch 0x7001a748b0(ball, {+0 position, +0x10 rotation, +0x30 speeds, +0x40 0.04 0.01 0.444}, 4, 1),
//   release the spawner 0x7001a91e50(spawner) - it builds itself a new spare (no item is used: the count is the
//   throw's, at ZR) -, show it 0x7001a76b84(ball, 1) (what the aim does at ZR; 0 hides).
// Then each step its flight step's velocity setter 0x7002adb28c (from 0x7001a71bf8; x19 = the ball, x1 = the velocity
// on the stack) steers it to its place - the position from the body's transform getter 0x7002adbdc4 - and its life
// counter (the u16 at [ball+0x5f0]+0x1f0, down from 900) is kept full. Research: claude-handoff/vr-kit/inworld.
// The kind: the spawner builds its spare for the item id that leads its params (the wheel's selection; it rebuilds when
// that changes) - while a ball of another kind is wanted, the id is swapped for that call, until the spare is that
// kind (Hisuian ball items: 1710 Poke, 1711 Great, 1712 Ultra, 1713 Feather, 1746 Wing, 1747 Jet, 1748 Heavy,
// 1749 Leaden, 1750 Gigaton, 1771 Origin, 1785 Strange).
// The params are the kind's description, not just its id: the throw component's builder 0x7001a8d454 takes it from
// 0x7001818414(item table, item id) (returning at 0x7001a8d5d8 / 0x7001a8d954) - that call is given our id too.
// Its throw effects (the Jet / Wing / Feather Ball's wind swirl, each kind's own) are one effect object the ball holds
// a reference to at +0x3a0 ([[ball+0x3a0]+0x18] - 0x50): the launch plays it - 0x7001a748b0 calls 0x7002b90b50(effect,
// 1) (from 0x7001a749f0), which creates the kind's emitter set (NintendoWare eft2: 0x70001655dc, e.g. resource 79 for a
// Poke Ball, 85 for a Jet or Feather Ball) and kills the one before. For our balls that call is skipped: they sit on
// the belt, in the hand and in the test row with no effects, and a dropped one falls without. A throw's effects are the
// game's own ball's: it is launched ~0.13 s after the let-go one (ZR), from where that has got to (throw.c), and plays
// them then. (Found with Legends Lua: the eft2 set creation hooked with its caller chain; the flight sound 0x7001a78f9c
// and the model parts 0x7001a74640 aren't it.)
// LEGENDSVR_REALBALL_TEST=<n>[:<item>,<item>...]: n balls side by side 1.2 m before your eyes (a test).
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vrmod.h"

#define XREG(c, i) (((uint64_t *)(c))[i])
#define VREG_F(c, n, k) (((float *)((uint8_t *)(c) + 512 + 16 * (n)))[k])

#define RB_SPAWN 0x7001a8dc64ull       // (the throw component's per-frame spare call)
#define RB_SPAWN_ITEM_LR 0x7001a8c508ull
#define RB_SPAWN_POKE_LR 0x7001a8c5c8ull  // (the Pokemon ball's spawner: in Pokemon mode the item one isn't called)
#define RB_ANY 0xffff                     // (a slot's kind: whatever its ball is - a new one a Poke Ball)
#define RB_LAUNCH 0x7001a748b0ull
#define RB_RELEASE 0x7001a91e50ull
#define RB_SHOW 0x7001a76b84ull
#define RB_VEL_SET 0x7002adb28cull
#define RB_VEL_SET_LR 0x7001a71bfcull
#define RB_BODY_XFORM 0x7002adbdc4ull
#define RB_BALL_VT 0x7004137538ull
#define RB_FX_PLAY 0x7002b90b50ull     // (an effect object's play: (effect, 1))
#define RB_FX_PLAY_LR 0x7001a749f4ull  // (... from the launch: the ball's throw effects)
#define RB_MAX 8

static bool g_on, g_belt;  // (on; the belt asks for its balls - not in the test)
static pthread_mutex_t g_lk = PTHREAD_MUTEX_INITIALIZER;
// slots: g_b[i] is the ball for wanted place i (0: none yet); a slot wanted with another kind than its ball lets that
// ball go (hidden; the game ends it when its life runs out) and takes a new one
static struct { uint64_t ball; uint16_t item; float tg[3], vff[3], prev_tg[3]; double prev_t; bool shown, have_prev; } g_b[RB_MAX];
static int g_want;               // (slots considered)
static float g_want_pos[RB_MAX][3];
static uint16_t g_want_item[RB_MAX];  // (0: no ball in this slot)
static bool g_want_vis[RB_MAX];
static uint16_t g_test_item[RB_MAX];
static int g_test;
static __thread uint64_t t_launching;  // (the ball our launch call is launching, on this thread)
static float g_params[0x40];     // (launch params: guest-readable - the plugin's memory is the guest's)
// Let go (vr_realball_release): a slot's ball handed to the game's flight physics - its first step takes the hand's
// velocity, every later one is the game's own (gravity, drag); where it is and how fast, each step, for a throw's
// hand-over to the game's thrown ball (vr_realball_take); hidden after FREE_S seconds (dropped: it lay there that long)
#define RB_FREE 4
#define FREE_S 8.0
static struct { uint64_t ball; float v0[3], pos[3], vel[3], v[3], rest_p[3]; int steps; double t, last; bool have, rest; int tag; } g_free[RB_FREE];
static uint64_t g_hide_q[8];  // (let-go balls to hide at the next spare call)
static int g_nhide;
static void hide_later(uint64_t b) { if (b && g_nhide < 8) g_hide_q[g_nhide++] = b; }  // (under g_lk)
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec * 1e-9; }

static bool gp(uint64_t a) { return a >= 0x7000000000ull && a < 0x8000000000ull; }
static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }

// Where a ball is DRAWN: not at its body's place (the transform getter's) but (0.083, 0.083, 0.083) from it - the ball
// object's +0x620 is always that, every kind, still or moving (found 2026-11-19: a ball steered to the hand's attach
// joint was drawn 14 cm off it, up and aside, as the belt's balls had always been). The balls are placed by that.
#define RB_DRAWN 0x620
static float g_doff[3] = {0.0833f, 0.0833f, 0.0833f};
static void drawn_off(uint64_t ball, const float p[3]) {  // (the offset read again from a ball: kept if it looks right)
    const float *f = (const float *)(uintptr_t)(ball + RB_DRAWN);
    float o[3] = {f[0] - p[0], f[1] - p[1], f[2] - p[2]};
    if (isfinite(o[0]) && isfinite(o[1]) && isfinite(o[2]) && fabsf(o[0]) < 0.2f && fabsf(o[1]) < 0.2f && fabsf(o[2]) < 0.2f)
        memcpy(g_doff, o, sizeof o);
}
void vr_realball_drawn_offset(float off[3]) { memcpy(off, g_doff, sizeof g_doff); }  // (Arceus: drawn = body + this)

bool vr_realball_on(void) { return g_on && g_belt; }  // (the belt's balls are real)
bool vr_realball_is(uint64_t ball) {  // (one of ours - the belt's throw takes no notice of them)
    if (!g_on || !ball) return false;  // (g_on: the test's balls count too)
    bool r = false;
    pthread_mutex_lock(&g_lk);
    for (int i = 0; i < RB_MAX; i++) r |= g_b[i].ball == ball;
    for (int i = 0; i < RB_FREE; i++) r |= g_free[i].ball == ball;
    pthread_mutex_unlock(&g_lk);
    return r;
}
// the slot's ball let go with velocity v (world units / s): off its place, to the game's physics (true: there was one)
bool vr_realball_release(int slot, const float v[3], int tag) {
    if (!g_on || slot < 0 || slot >= RB_MAX) return false;
    pthread_mutex_lock(&g_lk);
    uint64_t b = g_b[slot].ball;
    int k = -1;
    for (int i = 0; b && i < RB_FREE; i++) if (!g_free[i].ball || k < 0 || g_free[i].t < g_free[k].t) k = i;
    if (b && k >= 0) {
        if (g_free[k].ball && g_free[k].t > 0) hide_later(g_free[k].ball);  // (all four in use: the oldest hidden, not lost)
        g_free[k].ball = b, memcpy(g_free[k].v0, v, 12), g_free[k].steps = 0, g_free[k].t = now_s(), g_free[k].have = false, g_free[k].tag = tag;
        g_b[slot].ball = 0;  // (the slot takes a new ball)
    }
    pthread_mutex_unlock(&g_lk);
    if (b) VLOG("realball: let go - %.1f %.1f %.1f\n", v[0], v[1], v[2]);
    return b && k >= 0;
}
// a let-go ball lying (or rolling) within r of p picked up again: hidden, its tag back (-1: none there) - the hand holds it
int vr_realball_pick(const float p[3], float r) {
    int tag = -1;
    pthread_mutex_lock(&g_lk);
    for (int i = 0; i < RB_FREE && tag < 0; i++) {
        if (!g_free[i].ball || !g_free[i].have || g_free[i].t < 0) continue;
        float dx = g_free[i].pos[0] + g_doff[0] - p[0], dy = g_free[i].pos[1] + g_doff[1] - p[1], dz = g_free[i].pos[2] + g_doff[2] - p[2];
        float sp = fabsf(g_free[i].vel[0]) + fabsf(g_free[i].vel[1]) + fabsf(g_free[i].vel[2]);
        if (dx * dx + dy * dy + dz * dz < r * r && sp < 3.0f) tag = g_free[i].tag, hide_later(g_free[i].ball), g_free[i].t = -1e9;
    }
    pthread_mutex_unlock(&g_lk);
    return tag;
}
// a let-go ball's place and velocity now, and it hidden (the game's own thrown ball takes over from there)
bool vr_realball_take(float pos[3], float vel[3]) {
    bool ok = false;
    pthread_mutex_lock(&g_lk);
    int k = -1;
    for (int i = 0; i < RB_FREE; i++)  // (the newest flying one - not one lying where it was dropped)
        if (g_free[i].ball && g_free[i].have && !g_free[i].rest && (k < 0 || g_free[i].t > g_free[k].t)) k = i;
    if (k >= 0 && now_s() - g_free[k].t < 1.0) {
        memcpy(pos, g_free[k].pos, 12), memcpy(vel, g_free[k].vel, 12), ok = true;
        hide_later(g_free[k].ball), g_free[k].t = -1e9;  // (hidden at the next spare call, then let go for good)
    }
    pthread_mutex_unlock(&g_lk);
    return ok;
}
// item[i]: 0 no ball in slot i, 0xffff whatever kind its ball is
void vr_realball_want(int n, const float (*pos)[3], const uint16_t *item, const bool *visible) {
    if (n > RB_MAX) n = RB_MAX;
    pthread_mutex_lock(&g_lk);
    for (int i = 0; i < n; i++) memcpy(g_want_pos[i], pos[i], 12), g_want_item[i] = item ? item[i] : 1710, g_want_vis[i] = visible ? visible[i] : true;
    g_want = n;
    pthread_mutex_unlock(&g_lk);
}
static int need_slot(void) {  // (under g_lk: the first wanted slot without its ball)
    for (int i = 0; i < g_want; i++) if (g_want_item[i] && !g_b[i].ball) return i;
    return -1;
}

static void call(struct Cpu *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
    XREG(c, 0) = x0, XREG(c, 1) = x1, XREG(c, 2) = x2, XREG(c, 3) = x3;
    vr_api->guest_call(c, fn);
}

// the throw component's spare call (a game thread): after the game's, a ready spare is ours when one more is wanted
static int spawn_hook(struct Cpu *c, uint64_t addr) {
    if (XREG(c, 30) != RB_SPAWN_ITEM_LR && XREG(c, 30) != RB_SPAWN_POKE_LR) return 0;
    bool item_sp = XREG(c, 30) == RB_SPAWN_ITEM_LR;  // (the Pokemon one: only shown / hidden / gone kept up)
    uint64_t sp = XREG(c, 0), prm = XREG(c, 3);
    pthread_mutex_lock(&g_lk);
    int need = need_slot();
    uint16_t want_item = need >= 0 ? g_want_item[need] : 0;
    if (want_item == RB_ANY) want_item = 1710;
    pthread_mutex_unlock(&g_lk);
    uint16_t game_item = gp(prm) ? *(uint16_t *)(uintptr_t)prm : 0;
    bool swapped = item_sp && want_item && gp(prm) && game_item != want_item;
    if (swapped) *(uint16_t *)(uintptr_t)prm = want_item;  // (this call builds the kind we want)
    vr_api->call_original(c, addr);
    if (swapped) *(uint16_t *)(uintptr_t)prm = game_item;
    if (g_test) {  // (the test placement: n balls side by side, 1.2 m before your eyes, 0.2 m below them - set once)
        float h[3], f[3];
        static bool placed;
        if (!placed && vr_throw_head(h, f)) {
            float fl = sqrtf(f[0] * f[0] + f[2] * f[2]), pos[RB_MAX][3];
            if (fl > 0.1f) {
                for (int i = 0; i < g_test && i < RB_MAX; i++) {
                    float side = 0.35f * ((float)i - (float)(g_test - 1) / 2);
                    pos[i][0] = h[0] + f[0] / fl * 1.2f - f[2] / fl * side, pos[i][1] = h[1] - 0.2f, pos[i][2] = h[2] + f[2] / fl * 1.2f + f[0] / fl * side;
                }
                uint16_t it[RB_MAX];
                for (int i = 0; i < RB_MAX; i++) it[i] = g_test_item[i] ? g_test_item[i] : 1710;
                vr_realball_want(g_test, (const float (*)[3])pos, it, NULL);
                placed = true;
            }
        }
    }
    uint64_t act[2 * RB_MAX + RB_FREE + 8];  // (show / hide calls to make: ball, 1 / 0)
    int nact = 0;
    pthread_mutex_lock(&g_lk);
    for (int i = 0; i < g_nhide && nact < 2 * RB_MAX + RB_FREE; i++) act[nact++] = g_hide_q[i] << 1;
    g_nhide = 0;
    for (int i = 0; i < RB_FREE; i++) {  // (let-go balls: gone, or their time up - hidden, the game ends them)
        if (!g_free[i].ball) continue;
        if (!gp(g_free[i].ball) || rd64(g_free[i].ball) != RB_BALL_VT) { g_free[i].ball = 0; continue; }
        if (now_s() - g_free[i].t > FREE_S) act[nact++] = g_free[i].ball << 1, g_free[i].ball = 0;
        else if (getenv("LEGENDSVR_BELT_DEBUG") && now_s() - g_free[i].t < 1.5) {
            uint64_t b = g_free[i].ball, life = rd64(b + 0x5f0);
            VLOG("realball: let-go %llx state %u %u %u life %u\n", (unsigned long long)b, *(const uint32_t *)(uintptr_t)(b + 0x5f8),
                 *(const uint32_t *)(uintptr_t)(b + 0x5fc), *(const uint32_t *)(uintptr_t)(b + 0x618), gp(life) ? *(const uint16_t *)(uintptr_t)(life + 0x1f0) : 0);
        }
    }
    for (int i = 0; i < RB_MAX; i++) {
        if (!g_b[i].ball) continue;
        if (!gp(g_b[i].ball) || rd64(g_b[i].ball) != RB_BALL_VT) {
            VLOG("realball: slot %d's ball gone (its first word now %llx, state %u)\n", i, (unsigned long long)rd64(g_b[i].ball), *(const uint32_t *)(uintptr_t)(g_b[i].ball + 0x5f8));
            g_b[i].ball = 0;
            continue;
        }
        bool keep = i < g_want && g_want_item[i] && (g_want_item[i] == g_b[i].item || g_want_item[i] == RB_ANY);
        if (!keep) {  // (not wanted / another kind: let go, hidden)
            if (g_b[i].shown) act[nact++] = g_b[i].ball << 1;
            g_b[i].ball = 0;
            continue;
        }
        memcpy(g_b[i].tg, g_want_pos[i], 12);
        if (g_want_vis[i] != g_b[i].shown) act[nact++] = g_b[i].ball << 1 | (g_want_vis[i] ? 1 : 0), g_b[i].shown = g_want_vis[i];
    }
    need = need_slot();
    float tg[3];
    if (need >= 0) memcpy(tg, g_want_pos[need], 12), want_item = g_want_item[need] == RB_ANY ? 1710 : g_want_item[need];
    bool vis_new = need >= 0 && g_want_vis[need];
    pthread_mutex_unlock(&g_lk);
    if (nact) {
        uint8_t sv[1024];
        memcpy(sv, c, sizeof sv);
        for (int k = 0; k < nact; k++) {
            call(c, RB_SHOW, act[k] >> 1, act[k] & 1, 0, 0);
            if (getenv("LEGENDSVR_BELT_DEBUG")) VLOG("realball: %s %llx (from %s)\n", act[k] & 1 ? "shown" : "hidden", (unsigned long long)(act[k] >> 1), item_sp ? "item" : "pokemon");
        }
        memcpy(c, sv, sizeof sv);
    }
    if (!item_sp || need < 0 || !gp(sp) || *(const uint32_t *)(uintptr_t)sp != 2) return 1;
    if (*(const uint16_t *)(uintptr_t)(sp + 0x20) != want_item) return 1;  // (not rebuilt as that kind yet)
    uint64_t ref = rd64(sp + 0x1e0), m = gp(ref) ? rd64(ref + 0x18) : 0, ball = m > 0x50 ? m - 0x50 : 0;
    if (!gp(ball) || rd64(ball) != RB_BALL_VT) return 1;
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    memset(g_params, 0, sizeof g_params);
    g_params[0] = tg[0], g_params[1] = tg[1], g_params[2] = tg[2], g_params[7] = 1;  // (+0 position, +0x10 rotation 0 0 0 1)
    g_params[12] = 1, g_params[13] = 1, g_params[16] = 0.04f, g_params[17] = 0.01f, g_params[18] = 0.444f;
    t_launching = ball;  // (its throw effects left out: fx_hook)
    call(c, RB_LAUNCH, ball, (uint64_t)(uintptr_t)g_params, 4, 1);
    t_launching = 0;
    call(c, RB_RELEASE, sp, 0, 0, 0);
    if (vis_new) call(c, RB_SHOW, ball, 1, 0, 0);
    memcpy(c, save, sizeof save);
    pthread_mutex_lock(&g_lk);
    g_b[need].ball = ball, g_b[need].item = want_item, g_b[need].shown = vis_new, g_b[need].have_prev = false;
    memcpy(g_b[need].tg, tg, 12), memset(g_b[need].vff, 0, 12);
    pthread_mutex_unlock(&g_lk);
    VLOG("realball: slot %d: ball %llx (item %u) at %.2f %.2f %.2f%s\n", need, (unsigned long long)ball, want_item, tg[0], tg[1], tg[2], vis_new ? "" : " (hidden)");
    return 1;
}

// a ball's launch playing its throw effects (0x7002b90b50(effect, 1) for the effect object behind [ball+0x3a0], from
// 0x7001a749f0; x19 = the ball): not for ours - placed on the belt, in the hand or in the test row they'd trail, sparkle
// and swirl where they sit. A throw's effects are the game's own ball's: it takes over from the let-go one (throw.c)
static int fx_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (XREG(c, 30) != RB_FX_PLAY_LR) return 0;
    uint64_t ball = XREG(c, 19);
    if (!ball || (ball != t_launching && !vr_realball_is(ball))) return 0;
    XREG(c, 0) = 0;
    return 1;  // (not played)
}

// the throw component's params builder asking for the selected item's ball description: ours while we want a kind
#define RB_ITEM_DESC 0x7001818414ull
static int desc_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (XREG(c, 30) != 0x7001a8d5d8ull && XREG(c, 30) != 0x7001a8d954ull) return 0;
    pthread_mutex_lock(&g_lk);
    int need = need_slot();
    uint16_t want = need >= 0 ? g_want_item[need] : 0;
    pthread_mutex_unlock(&g_lk);
    if (want == RB_ANY) want = 1710;
    if (want) XREG(c, 1) = want;
    return 0;
}

// a ball's hit (0x7001a79070(event, ball) - it landed / touched something: state 3, then the game ends it): not ours -
// a belt ball brushing your body or your Pokemon stays a belt ball
#define RB_HIT 0x7001a79070ull
static int hit_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    return vr_realball_is(XREG(c, 1)) ? 1 : 0;  // (1: the game's function skipped)
}

// a ball's flight step setting its velocity: ours steered to their places, kept alive
static int vel_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    if (XREG(c, 30) != RB_VEL_SET_LR || !gp(XREG(c, 1))) return 0;
    uint64_t ball = XREG(c, 19);
    float tg[3], vff[3];
    int k = -1;
    pthread_mutex_lock(&g_lk);
    for (int i = 0; i < RB_MAX; i++)
        if (ball && g_b[i].ball == ball) {  // (its place's speed: when the place moved, over the time since it last moved)
            k = i, memcpy(tg, g_b[i].tg, 12);
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            double now = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9, dt = now - g_b[i].prev_t;
            bool moved = !g_b[i].have_prev || memcmp(tg, g_b[i].prev_tg, 12);
            if (moved) {
                if (g_b[i].have_prev && dt > 0.004 && dt < 0.1)
                    for (int a = 0; a < 3; a++) g_b[i].vff[a] = (tg[a] - g_b[i].prev_tg[a]) / (float)dt;
                else memset(g_b[i].vff, 0, 12);
                float vl = sqrtf(g_b[i].vff[0] * g_b[i].vff[0] + g_b[i].vff[1] * g_b[i].vff[1] + g_b[i].vff[2] * g_b[i].vff[2]);
                if (vl > 30.0f) memset(g_b[i].vff, 0, 12);  // (a jump - a warp, a recenter: not a speed)
                memcpy(g_b[i].prev_tg, tg, 12), g_b[i].prev_t = now, g_b[i].have_prev = true;
            } else if (dt > 0.1) memset(g_b[i].vff, 0, 12);  // (it stopped)
            memcpy(vff, g_b[i].vff, 12);
        }
    pthread_mutex_unlock(&g_lk);
    if (k < 0) {  // (a let-go ball: its first step the hand's velocity, then the game's physics)
        int f = -1;
        pthread_mutex_lock(&g_lk);
        for (int i = 0; ball && i < RB_FREE; i++) if (g_free[i].ball == ball) f = i;
        float v0[3];
        int steps = 0;
        if (f >= 0) memcpy(v0, g_free[f].v0, 12), steps = g_free[f].steps++;
        pthread_mutex_unlock(&g_lk);
        if (f < 0) return 0;
        // its flight is the mod's: plain physics - gravity from the hand's velocity, a bounce off the ground (the
        // player's feet' height), rolling to a stop - given to the game's step as its velocity (the game's own flight
        // steers a thrown ball and lifts it: dropped at rest, one drifted 0.8 m/s sideways), its life kept up (once not
        // the spare any more, the game cut it to 10 frames)
        float *q = (float *)(uintptr_t)XREG(c, 1);
        uint64_t life = rd64(ball + 0x5f0);
        if (gp(life)) *(uint16_t *)(uintptr_t)(life + 0x1f0) = 900;
        uint8_t save[1024];
        memcpy(save, c, sizeof save);
        vr_api->guest_call(c, RB_BODY_XFORM);
        float p[3] = {VREG_F(c, 0, 0), VREG_F(c, 0, 1), VREG_F(c, 0, 2)};
        memcpy(c, save, sizeof save);
        if (!isfinite(p[0])) return 0;
        double now = now_s();
        drawn_off(ball, p);
        // (on the ground: the ball as drawn - its middle (body + the offset) a radius over the player's feet' height)
        float ground = vr_throw_feet_y() - g_doff[1], r = 0.055f, v[3];
        pthread_mutex_lock(&g_lk);
        if (g_free[f].ball != ball) { pthread_mutex_unlock(&g_lk); return 0; }
        if (steps == 0) memcpy(g_free[f].v, v0, 12), g_free[f].last = now, g_free[f].rest = false;
        float dt = (float)fmin(fmax(now - g_free[f].last, 0.004), 0.05);
        g_free[f].last = now;
        memcpy(v, g_free[f].v, 12);
        if (steps > 0 && !g_free[f].rest) v[1] -= 9.8f * dt;
        if (isfinite(ground) && p[1] <= ground + r && v[1] < 0) {  // (on the ground: a bounce, or rolling to a stop)
            if (v[1] < -1.5f) v[1] = -v[1] * 0.35f, v[0] *= 0.7f, v[2] *= 0.7f;
            else v[1] = 0, v[0] *= 0.9f, v[2] *= 0.9f;
            if (fabsf(v[0]) + fabsf(v[2]) < 0.05f && v[1] == 0)  // (hidden FREE_S after it came to rest; held where it stopped)
                v[0] = v[2] = 0, g_free[f].rest = true, g_free[f].t = now, memcpy(g_free[f].rest_p, p, 12);
        }
        if (g_free[f].rest) v[0] = v[1] = v[2] = 0;
        memcpy(g_free[f].v, v, 12);
        memcpy(q, v, 12);
        if (g_free[f].rest)  // (at rest: held at its place - the game's step and ours don't quite agree on its gravity: it crept up)
            for (int i = 0; i < 3; i++) q[i] = (g_free[f].rest_p[i] - p[i]) / dt * 0.3f;
        q[1] += 9.8f * dt;  // (the game's step adds its own gravity, over its step's time, after this: taken back - the fall is the mod's)
        memcpy(g_free[f].pos, p, 12), memcpy(g_free[f].vel, v, 12), g_free[f].have = true;
        pthread_mutex_unlock(&g_lk);
        // (no spin)
        uint64_t body = XREG(c, 0);
        if (gp(body) && *(const uint32_t *)(uintptr_t)(body + 0x7c) == 2) memset((void *)(uintptr_t)(body + 0x400), 0, 16), *(uint8_t *)(uintptr_t)(body + 0x3f0) = 1;
        if (getenv("LEGENDSVR_BELT_DEBUG") && steps % 6 == 0)
            VLOG("realball: let-go ball step %d at %.2f %.2f %.2f, velocity %.2f %.2f %.2f\n", steps, p[0], p[1], p[2], q[0], q[1], q[2]);
        return 0;
    }
    uint64_t life = rd64(ball + 0x5f0);
    if (gp(life)) *(uint16_t *)(uintptr_t)(life + 0x1f0) = 900;
    float *q = (float *)(uintptr_t)XREG(c, 1);
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    vr_api->guest_call(c, RB_BODY_XFORM);  // (x0: the body, as the setter got it)
    float p[3] = {VREG_F(c, 0, 0), VREG_F(c, 0, 1), VREG_F(c, 0, 2)};
    memcpy(c, save, sizeof save);
    if (!(isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]))) return 0;
    uint64_t body = XREG(c, 0);  // (no spin: its angular velocity queued 0, as the body's setter 0x7002adb238 queues it)
    if (gp(body) && *(const uint32_t *)(uintptr_t)(body + 0x7c) == 2) {
        memset((void *)(uintptr_t)(body + 0x400), 0, 16);
        *(uint8_t *)(uintptr_t)(body + 0x3f0) = 1;
    }
    const float dt = 1.0f / 60, k_gain = 0.3f;
    drawn_off(ball, p);
    for (int i = 0; i < 3; i++) p[i] += g_doff[i];  // (the place it's drawn at is steered to the target)
    for (int i = 0; i < 3; i++) q[i] = vff[i] + (tg[i] - p[i]) / dt * k_gain + (i == 1 ? 9.8f * dt : 0);
    static uint64_t logged;  // (LEGENDSVR_SOCKET_LOG: the ball in hand (slot 6) - where it is from where it's wanted)
    if (k == 6 && getenv("LEGENDSVR_SOCKET_LOG") && vr_present_count >= logged + 120)
        logged = vr_present_count, VLOG("realball: the hand's ball at %.3f %.3f %.3f, %.3f m from its place\n", p[0], p[1], p[2],
                                        sqrtf((tg[0] - p[0]) * (tg[0] - p[0]) + (tg[1] - p[1]) * (tg[1] - p[1]) + (tg[2] - p[2]) * (tg[2] - p[2])));
    return 0;  // (the setter runs with it)
}

void vr_realball_install(uint64_t title_id) {
    if (title_id != 0x01001F5010DFA000ull || !vr_api->guest_call || vr_api->abi < 4) return;
    const char *e = getenv("LEGENDSVR_REALBALL_TEST"), *bb = getenv("LEGENDSVR_BELT_BALLS");
    g_test = e ? atoi(e) : 0;
    bool belt = !(bb && !strcmp(bb, "drawn"));  // (the default since 2026-11-05: the ball in hand is let go to the game's physics)
    const char *it = e ? strchr(e, ':') : NULL;
    for (int i = 0; it && i < RB_MAX; i++) { g_test_item[i] = (uint16_t)atoi(it + 1); it = strchr(it + 1, ','); }
    if (!g_test && !belt) return;  // (belt_balls = real: the belt's party balls; or the test)
    g_on = true, g_belt = belt && !g_test;
    vr_api->register_fnhook(RB_SPAWN, spawn_hook);
    vr_api->register_fnhook(RB_VEL_SET, vel_hook);
    vr_api->register_fnhook(RB_ITEM_DESC, desc_hook);
    vr_api->register_fnhook(RB_HIT, hit_hook);
    vr_api->register_fnhook(RB_FX_PLAY, fx_hook);
    if (g_test) VLOG("realball: on (test: %d balls)\n", g_test);
    else VLOG("realball: on - the belt's party balls are the game's own\n");
}
