// The hands meet the world: walls, rocks, trees, fences, tables, the ground. In first person the drawn hands (and so
// the arms' IK target) stop at the world's static, solid geometry instead of passing into it - the game's own collision
// asked through its own queries, near the player only, once a frame on the scene camera's update (a game thread, where
// the game's own camera asks the same world):
// - each hand is a sphere at the grip's middle and a small one at the fingers' tips; the big one is swept from where the
//   hand was drawn last frame to where the controller now puts it - stopped at the first surface, the rest of the move
//   slid along it (twice: a corner) - then the tips swept from there: pushed back as far as they'd go in;
// - the hand rests on the surface: the sweep starts from the drawn hand, which is outside, so a hand held still against
//   a wall finds the same surface each frame - no jitter;
// - a controller far inside (more than LOSE m behind the surface the hand rests on): the hand lets go - it snaps to the
//   controller (through the wall, as Boneworks' hands do) and meets the world again only once the way from your head to
//   it is clear;
// - a touch is felt: a buzz as the hand meets a surface, stronger the faster it came;
// - what counts as the world: the static layers only - not the player, other characters (collide.c has them), triggers,
//   water or grass:
//   - Legends: Arceus: FieldPhysics (the singleton's +0x230 - what the field scripts' FieldPhysics.CastSphereToLayerMask
//     reaches: 0x7002af6354(physics, sphere, &from, &to, layer mask, &result, 1)), under its own lock (+0x128), with the
//     ground layers (FieldPhysics.GetGroundLayersBitField's 0x2e000: 13, 14, 15, 17) - what the player stands on (the
//     terrain and the boulders met in the tests are layer 13; the many layers that a query at the player's place starts
//     inside - 1, 2, 8, 9, 20, 21, 23: areas, triggers - are left out);
//   - Legends Z-A: the physics manager's ray (0x700003a5ac(manager, layer mask, &result, 1 the closest, &flags, q0 from,
//     q1 to) - what the game's own ground and wall rays go through: it builds the query, a filter that meets only those
//     layers, and casts it in the hknp world under the manager's lock (+0x30, the one the world's step holds), with
//     Ground, FieldGimmick and ClimbableWall (1, 6, 26 of system/physics/CollisionLayer/collision_layer_main.trhcl -
//     Lumiose's streets and building walls are Ground; Water 2, NPC 4, SymbolPokemon 5, Spawner 22, the invisible walls
//     (EventWall 13, BattleWall 17, PlayerNpcWall 25) left out); a sphere (2 cm and more) is the game's own sphere cast
//     (0x70000c8110 - see cast()), a thinner one the ray of its middle stopped its radius off the surface it meets.
// Thread safety: both games' query paths take the physics lock the world's step holds (Arceus FieldPhysics +0x128 locked
// by its step 0x7002af25b4 throughout; Z-A the manager's reader-writer lock +0x30: read by the queries, written around
// stepCollide / stepSolve in 0x70011ca7e0) - and the steps are hooked: while one runs no query is asked at all (the
// hands keep last frame's surface), so a query never waits for a step, nor runs on a step's own thread.
// The held Pokémon (collide.c) is kept out of the world the same way (vr_world_cast).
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
static V3 cross3(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.0f / l) : a; }
static V3 at3(const float *f) { return v3(f[0], f[1], f[2]); }
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static bool rd(uint64_t a, void *o, size_t n) {
    if (a < 0x10000) return false;
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static uint64_t rd64(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? v : 0; }

// ---- the game's queries
#define PLA_TITLE 0x01001F5010DFA000ull
#define PLA_PHYS_GOT 0x700427a650ull     // (-> the field singleton; its +0x230 the FieldPhysics)
#define PLA_SPHERE_CAST 0x7002af6354ull  // (x0 physics, x1 the sphere (+0x10 its middle, +0x20 its radius), x2 / x3 -> from / to,
                                         // w4 the layers, x5 the result, w6 1: true on a hit)
#define PLA_GROUND_LAYERS 0x2e000u
#define ZA_PHYS 0x700610a190ull          // (-> the physics manager; ready once the u32 at ZA_PHYS_READY isn't 0)
#define ZA_PHYS_READY 0x700610a400ull
#define ZA_RAY 0x700003a5acull           // (x0 the manager, w1 the layers to meet, x2 the result (0x40), w3 1: the closest, x4 -> 4 flag
                                         // bytes, q0 / q1 from / to: true on a hit)
#define ZA_LAYERS ((1u << 1) | (1u << 6) | (1u << 26))  // (Ground, FieldGimmick, ClimbableWall)
#define ZA_SPHERE_CAST 0x70000c8110ull   // (x0 the manager, x1 -> {centre (16 bytes), radius}, w2 the layers, x3 the results (0x40 each),
                                         // w4 how many fit, w5 1 (as one caller), q0 / q1 from / to: how many it met)
static bool g_za, g_ok;
static int g_on = 1;        // (LEGENDSVR_WORLD=0: the hands pass into the world, as before - a test's A/B)
static int g_log;           // (LEGENDSVR_WORLD_LOG=<presents>: the hands' contacts and the cost, every that many)
static uint32_t g_mask;     // (LEGENDSVR_WORLD_MASK=<hex>: the layers asked - tests)
static int g_probe;         // (LEGENDSVR_WORLD_PROBE=1|2|3: research - what's around now and then: 1 the walls ahead, the ground,
                            // each layer alone once; 2 each layer alone around; 3 slopes and steps around, once)
static int g_fingers = 1;  // (LEGENDSVR_FINGER_IK=0: no surface sampled for the fingers)
static int g_trace;         // (LEGENDSVR_WORLD_TRACE=1: each hand, each frame - tests)
static int g_force_rays;    // (probe 5: the rays a sphere is cast with, whatever its size)
static int g_zacast = 1;    // (Z-A: the game's own sphere cast for spheres of 2 cm and more - LEGENDSVR_WORLD_ZACAST=0: rays instead)
static int g_rays = 5;      // (Z-A, the game's sphere cast off: the rays a sphere is cast with - LEGENDSVR_WORLD_RAYS=1: its middle's only, as
                            // in phase 6; =5 its middle's and 4 around it - a test's A/B, either turns the game's cast off)

static float g_sph[12] __attribute__((aligned(16)));
static float g_q[8] __attribute__((aligned(16)));
static uint8_t g_res[0x200] __attribute__((aligned(16)));
static uint64_t gcall(struct Cpu *c, uint64_t fn, const uint64_t *a, int n) {
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    uint64_t *x = (uint64_t *)c;
    for (int i = 0; i < n; i++) x[i] = a[i];
    vr_api->guest_call(c, fn);
    uint64_t r = x[0];
    memcpy(c, save, sizeof save);
    return r;
}
static uint64_t gcallv(struct Cpu *c, uint64_t fn, const uint64_t *a, int n, const float *q, int nq) {  // (... and q0.. as vec4s)
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    uint64_t *x = (uint64_t *)c;
    for (int i = 0; i < n; i++) x[i] = a[i];
    memcpy((uint8_t *)c + 512, q, (size_t)nq * 16);  // (v0.. after x0..x30, sp, pc and the flags: as collide.c's setters)
    vr_api->guest_call(c, fn);
    uint64_t r = x[0];
    memcpy(c, save, sizeof save);
    return r;
}
static uint64_t pla_physics(void) {
    uint64_t g = rd64(PLA_PHYS_GOT), s = g ? rd64(g) : 0;
    return s ? rd64(s + 0x230) : 0;
}

typedef struct { V3 p, n, c; float f; } Hit;  // (p the surface's point, n its normal, c the sphere's middle there, f the fraction of the way)
static double g_cost, g_cast_max;  // (the queries' time since the last log; the longest one - a wait for the world's lock in it)
static int g_ncast, g_nslow, g_nbusy;  // (g_nbusy: queries not asked - the step under way)
static int g_dumped;
// The world's step holds the lock the queries take (Arceus: FieldPhysics +0x128 for its whole step 0x7002af25b4; Z-A: the
// manager's +0x30 around stepCollide / stepSolve in 0x70011ca7e0): a query asked while it runs would wait for the whole step
// - or, on the step's own thread, never return. The step is hooked: while one runs, nothing is asked (the hands keep the
// surface they rested on last); a query only ever waits for another query.
#define PLA_STEP 0x7002af25b4ull
#define ZA_STEP 0x70011ca7e0ull
static volatile int g_in_step;
static double g_step_t, g_step_max;
static int g_nstep;
static int step_hook(struct Cpu *c, uint64_t addr) {
    __atomic_add_fetch(&g_in_step, 1, __ATOMIC_SEQ_CST);
    double t0 = now_s();
    vr_api->call_original(c, addr);
    double d = now_s() - t0;
    __atomic_sub_fetch(&g_in_step, 1, __ATOMIC_SEQ_CST);
    g_step_t += d, g_nstep++;
    if (d > g_step_max) g_step_max = d;
    return 1;
}
static pthread_mutex_t g_qlk = PTHREAD_MUTEX_INITIALIZER;  // (the buffers below: one query at a time - Z-A's cameras run on several threads)
// a sphere of radius r swept from a to b against the world: 1 it met a surface (h: the first), 0 it didn't, -1 not asked
// (the world's step under way)
static int cast(struct Cpu *c, V3 a, V3 b, float r, uint32_t mask, Hit *h) {
    if (!g_ok) return 0;
    if (__atomic_load_n(&g_in_step, __ATOMIC_SEQ_CST)) { g_nbusy++; return -1; }
    V3 d = sub(b, a);
    float dl = len(d);
    if (dl < 1e-6f) return 0;
    V3 u = mul(d, 1.0f / dl);
    pthread_mutex_lock(&g_qlk);
    double t0 = now_s();
    bool hit = false;
    if (!g_za) {
        uint64_t ph = pla_physics();
        if (!ph) { pthread_mutex_unlock(&g_qlk); return 0; }
        memset(g_sph, 0, sizeof g_sph);
        g_sph[8] = r;
        g_q[0] = a.x, g_q[1] = a.y, g_q[2] = a.z, g_q[3] = 0, g_q[4] = b.x, g_q[5] = b.y, g_q[6] = b.z, g_q[7] = 0;
        memset(g_res, 0, sizeof g_res);
        uint64_t args[7] = {ph, (uint64_t)(uintptr_t)g_sph, (uint64_t)(uintptr_t)g_q, (uint64_t)(uintptr_t)(g_q + 4), mask,
                            (uint64_t)(uintptr_t)g_res, 1};
        hit = gcall(c, PLA_SPHERE_CAST, args, 7) & 1;
        if (hit) {  // (the result: the surface's point +0x00, its normal +0x10, the distance the sphere went +0x20)
            const float *f = (const float *)g_res;
            h->p = v3(f[0], f[1], f[2]), h->n = norm(v3(f[4], f[5], f[6])), h->f = fminf(fmaxf(f[8] / dl, 0), 1);
            if (dot(h->n, h->n) < 0.5f) h->n = mul(u, -1.0f);
        }
    } else {
        uint32_t ready = 0;
        uint64_t pm = rd(ZA_PHYS_READY, &ready, 4) && ready ? rd64(ZA_PHYS) : 0;
        if (!pm) { pthread_mutex_unlock(&g_qlk); return 0; }
        // (the game's own sphere cast - what its character controllers use, 0x70000c8110: the physics manager builds an hknp
        // sphere of radius r and casts it from a to b through hknpWorld::castShape with the layers' filter, under its lock; up to
        // 8 hits of 0x40 bytes - the point +0x00, the normal +0x10, the fraction of the way +0x20 - the nearest taken. Exact,
        // and 60 us a query against 80 for 5 rays (37 for one): spheres of 2 cm and more; thinner ones the middle's ray)
        if (g_zacast && g_force_rays != 1 && r >= 0.02f) {
            static float sph[8] __attribute__((aligned(16)));
            memset(sph, 0, sizeof sph), sph[4] = r;
            float q[8] = {a.x, a.y, a.z, 0, b.x, b.y, b.z, 0};
            memset(g_res, 0, sizeof g_res);
            uint64_t args[6] = {pm, (uint64_t)(uintptr_t)sph, mask, (uint64_t)(uintptr_t)g_res, 8, 1};
            int n = (int)(gcallv(c, ZA_SPHERE_CAST, args, 6, q, 2) & 0xffffffff);
            static int dumped;
            if (g_log && n > 0 && dumped < 6) {
                dumped++;
                for (int i = 0; i < n && i < 3; i++) {
                    const float *f = (const float *)(g_res + 0x40 * i);
                    VLOG("world: zacast %.3f %.3f %.3f -> %.3f %.3f %.3f r %.3f: %d hits; #%d %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.4f %.4f %.4f %.4f | %08x %08x %08x %08x\n",
                         a.x, a.y, a.z, b.x, b.y, b.z, r, n, i, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11],
                         ((uint32_t *)f)[12], ((uint32_t *)f)[13], ((uint32_t *)f)[14], ((uint32_t *)f)[15]);
                }
            }
            float best = 2.0f;
            for (int i = 0; i < n && i < 8; i++) {
                const float *f = (const float *)(g_res + 0x40 * i);
                V3 hn = norm(v3(f[4], f[5], f[6]));
                if (dot(hn, hn) < 0.5f) hn = mul(u, -1.0f);
                if (f[8] < best) best = f[8], h->p = v3(f[0], f[1], f[2]), h->n = hn;
            }
            if (n > 0 && best <= 1.0f) hit = true, h->f = fminf(fmaxf(best, 0), 1);
            goto done;
        }
        // (the sphere: its middle's ray, and - a sphere over 2 cm - g_rays - 1 more around it, 0.7 of the radius out
        // across the way: a thin rail or a post between the middle's rays isn't missed. Each ray's surface taken as a
        // plane: the sphere's middle stops its radius off it along the way it came - the earliest of them)
        V3 e1 = cross3(u, fabsf(u.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0));
        e1 = norm(e1);
        V3 e2 = cross3(u, e1);
        int nr = g_force_rays ? g_force_rays : r >= 0.02f ? g_rays : 1;
        float best = 1e30f;
        for (int k = 0; k < nr; k++) {
            float an = (float)(k - 1) * 6.2831853f / (float)(nr - 1 > 0 ? nr - 1 : 1);
            V3 off = k ? add(mul(e1, 0.7f * r * cosf(an)), mul(e2, 0.7f * r * sinf(an))) : v3(0, 0, 0);
            V3 a2 = add(a, off), e = add(add(b, off), mul(u, r));  // (the ray, on past the end by the radius)
            float q[8] = {a2.x, a2.y, a2.z, 0, e.x, e.y, e.z, 0};
            static uint8_t flags[8] __attribute__((aligned(8)));
            memset(g_res, 0, sizeof g_res), memset(flags, 0, sizeof flags);
            uint64_t args[5] = {pm, mask, (uint64_t)(uintptr_t)g_res, 1, (uint64_t)(uintptr_t)flags};
            if (!(gcallv(c, ZA_RAY, args, 5, q, 2) & 1)) continue;
            const float *f = (const float *)g_res;
            V3 hp = v3(f[0], f[1], f[2]), hn = norm(v3(f[4], f[5], f[6]));
            if (g_dumped < 8 && g_log) {
                g_dumped++;
                VLOG("world: ray %.3f %.3f %.3f -> %.3f %.3f %.3f: result %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.4f %.4f %08x %08x | %016llx %016llx\n",
                     a2.x, a2.y, a2.z, e.x, e.y, e.z, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], ((uint32_t *)g_res)[10],
                     ((uint32_t *)g_res)[11], (unsigned long long)((uint64_t *)g_res)[6], (unsigned long long)((uint64_t *)g_res)[7]);
            }
            if (dot(hn, hn) < 0.5f) hn = mul(u, -1.0f);
            float t;
            if (!k) {  // (the middle: stops its radius off the plane it met, along the way it came - never before the start)
                float hd = dot(sub(hp, a), u), cs = fmaxf(-dot(u, hn), 0.05f);
                t = fmaxf(hd - r / cs, 0);
            } else {   // (one around it: only a surface it comes at - and that the sphere starts clear of)
                float un = dot(u, hn), d0 = dot(sub(a, hp), hn);
                if (un > -0.2f || d0 < 0.5f * r) continue;
                t = fmaxf((r - d0) / un, 0);
            }
            if (t < best) best = t, h->p = hp, h->n = hn;
        }
        if (best < dl) hit = true, h->f = fminf(best / dl, 1.0f);  // (met only past where the sphere ends: a miss)
    }
done:
    if (hit) h->c = add(a, mul(d, h->f));
    double dt = now_s() - t0;
    g_cost += dt, g_ncast++;
    if (dt > g_cast_max) g_cast_max = dt;
    if (dt > 0.0002) g_nslow++;
    pthread_mutex_unlock(&g_qlk);
    return hit;
}
bool vr_world_cast(struct Cpu *c, const float a[3], const float b[3], float r, float p[3], float n[3], float *f) {
    Hit h;
    if (!g_on || cast(c, at3(a), at3(b), r, g_mask, &h) != 1) return false;
    if (p) p[0] = h.c.x, p[1] = h.c.y, p[2] = h.c.z;
    if (n) n[0] = h.n.x, n[1] = h.n.y, n[2] = h.n.z;
    if (f) *f = h.f;
    return true;
}

// ---- research: which layers are where (LEGENDSVR_WORLD_PROBE)
static void probe(struct Cpu *c, V3 head, float sc, float yaw, V3 feet) {
    static int n;
    char line[1024];
    if (g_probe == 5) {  // (LEGENDSVR_WORLD_PROBE_AT=x,y,z: a hand's sphere (3.5 cm) swept past a thin thing there - toward it from
        // where the player stands, 1 cm apart across (then up) from -25 to +25 cm: which sweeps meet it with the middle's ray
        // only, and with all the rays; once)
        const char *e = getenv("LEGENDSVR_WORLD_PROBE_AT");
        float t[3];
        if (!e || sscanf(e, "%f,%f,%f", &t[0], &t[1], &t[2]) != 3) { g_probe = 0; return; }
        V3 T = at3(t), d = sub(T, feet);
        d.y = 0, d = norm(d);
        V3 side = v3(d.z, 0, -d.x);
        int zc = g_zacast > 0;
        for (int m = 0; m < 6; m++) {  // (across, then up and down: over a rail's top; the game's sphere cast too, when on)
            if (m >= 4 && !zc) break;
            g_force_rays = m < 4 ? (m & 1 ? g_rays : 1) : 5;
            g_zacast = m >= 4;
            V3 off = m < 2 || m == 4 ? side : v3(0, 1, 0);
            int k = snprintf(line, sizeof line, "world rays %d%s past %.2f %.2f %.2f, cm %s: met at (m from the start)", g_force_rays, m >= 4 ? " (the game's sphere cast)" : "", T.x, T.y, T.z, m < 2 || m == 4 ? "across" : "up");
            int nmet = 0;
            for (int i = -25; i <= 25; i++) {
                V3 a = add(sub(T, mul(d, 0.8f * sc)), mul(off, 0.01f * (float)i * sc)), b = add(a, mul(d, 1.1f * sc));
                Hit h;
                int r = cast(c, a, b, 0.035f * sc, g_mask, &h);
                if (r == 1) nmet++, k += snprintf(line + k, sizeof line - k, " %d:%.2f", i, h.f * 1.1f);
            }
            VLOG("%s - %d of 51\n", line, nmet);
        }
        g_force_rays = 0, g_probe = 0, g_zacast = zc;
        return;
    }
    if (g_probe == 6) {  // (heights around: a grid 3 m across, every 0.25 m, the top met by a ray down from 3 m up - where
        // to climb: the tops of rocks, walls, ledges, m over the feet; '.' nothing; rows along the view, nearest last; once)
        V3 f = v3(sinf(yaw), 0, cosf(yaw)), side = v3(f.z, 0, -f.x);
        V3 c0 = add(add(feet, mul(f, 3.0f * sc)), mul(side, 1.5f * sc)), c1 = add(add(feet, mul(f, 3.0f * sc)), mul(side, -1.5f * sc));
        VLOG("world heights around %.2f %.2f %.2f (yaw %.0f; rows 3 m ahead first, every 0.25 m, the first row's ends %.2f %.2f / %.2f %.2f; m over the feet):\n",
             feet.x, feet.y, feet.z, yaw * 57.29578f, c0.x, c0.z, c1.x, c1.z);
        static int R = -1;  // (LEGENDSVR_WORLD_PROBE_R=<cells>: a square that many 0.25 m cells each way instead)
        if (R < 0) R = getenv("LEGENDSVR_WORLD_PROBE_R") ? atoi(getenv("LEGENDSVR_WORLD_PROBE_R")) : 0;
        for (int i = R ? R : 12; i >= (R ? -R : -4); i--) {
            int k = snprintf(line, sizeof line, "world heights %+5.2f:", 0.25f * (float)i);
            for (int j = R ? -R : -6; j <= (R ? R : 6); j++) {
                V3 o = add(add(feet, mul(f, 0.25f * (float)i * sc)), mul(side, -0.25f * (float)j * sc));
                Hit h;
                V3 a = add(o, v3(0, 3.0f * sc, 0));
                if (cast(c, a, sub(a, v3(0, 5.0f * sc, 0)), 0.001f * sc, g_mask, &h) != 1) { k += snprintf(line + k, sizeof line - k, "     ."); continue; }
                k += snprintf(line + k, sizeof line - k, " %5.2f", (h.p.y - feet.y) / sc);
            }
            VLOG("%s\n", line);
        }
        g_probe = 0;
        return;
    }
    if (g_probe == 4) {  // (a ring of rays at three heights over the feet, every 2 degrees, out to 20 m: what's around - a map; once)
        for (int hi = 0; hi < 3; hi++) {
            float hy = hi == 0 ? 0.4f : hi == 1 ? 0.9f : 1.6f;
            V3 o = add(feet, v3(0, hy * sc, 0));
            int k = snprintf(line, sizeof line, "world lidar %.1f m over %.2f %.2f %.2f:", hy, feet.x, feet.y, feet.z);
            for (int d = 0; d < 180; d++) {
                float an = (float)d * 0.0349066f;
                Hit h;
                if (cast(c, o, add(o, mul(v3(sinf(an), 0, cosf(an)), 20.0f * sc)), 0.001f * sc, g_mask, &h) != 1) continue;
                k += snprintf(line + k, sizeof line - k, " %d:%.2f", d * 2, len(sub(h.p, o)) / sc);
                if (k > (int)sizeof line - 40) { VLOG("%s\n", line); k = snprintf(line, sizeof line, "world lidar %.1f m (more):", hy); }
            }
            VLOG("%s\n", line);
        }
        g_probe = 0;
        return;
    }
    if (g_probe == 3) {  // (slopes and steps around: a test's spot to stand at)
        for (int i = -10; i <= 10; i++)
            for (int j = -10; j <= 10; j++) {
                V3 o = add(feet, v3((float)i * sc, 1.5f * sc, (float)j * sc));
                Hit h;
                if (cast(c, o, sub(o, v3(0, 4.0f * sc, 0)), 0.03f * sc, g_mask, &h) != 1) continue;
                float a = acosf(fminf(h.n.y, 1)) * 57.29578f;
                Hit h2;
                V3 o2 = add(o, v3(0.3f * sc, 0, 0));
                float step = cast(c, o2, sub(o2, v3(0, 4.0f * sc, 0)), 0.03f * sc, g_mask, &h2) == 1 ? h2.p.y - h.p.y : 0;
                if ((a > 12 && a < 32) || fabsf(step) > 0.08f * sc)
                    VLOG("world probe ground at %.2f %.2f %.2f: slope %.1f deg (n %+.2f %+.2f %+.2f), %+.2f m 0.3 m along x\n", h.p.x, h.p.y, h.p.z, a, h.n.x, h.n.y, h.n.z, step);
            }
        g_probe = 1;
        return;
    }
    {   // (walls ahead: rays along where the view faces, from beside the feet - a test's spot to stand at)
        V3 f = v3(sinf(yaw), 0, cosf(yaw)), side = v3(f.z, 0, -f.x);
        for (int i = -2; i <= 2; i++) {
            V3 o = add(add(feet, mul(side, 2.0f * (float)i * sc)), v3(0, 1.0f * sc, 0));
            Hit h;
            if (g_probe == 2) {  // (each layer alone, around: what the walls are)
                for (int d = 0; d < 8; d++) {
                    float a = yaw + (float)d * 0.785398f;
                    V3 f2 = v3(sinf(a), 0, cosf(a));
                    char ln[600];
                    int k = snprintf(ln, sizeof ln, "world probe layers %+d m aside, heading +%d:", 2 * i, d * 45);
                    for (int l = 0; l < 32; l++)
                        if (cast(c, o, add(o, mul(f2, 30.0f * sc)), 0.03f * sc, 1u << l, &h) == 1)
                            k += snprintf(ln + k, sizeof ln - k, " L%d %.1fm(%.1f %.1f %.1f n%+.1f%+.1f%+.1f)", l, len(sub(h.c, o)) / sc, h.c.x, h.c.y, h.c.z, h.n.x, h.n.y, h.n.z);
                    VLOG("%s\n", ln);
                }
                continue;
            }
            if (cast(c, o, add(o, mul(f, 40.0f * sc)), 0.03f * sc, g_mask, &h) == 1) {
                V3 st = sub(h.c, mul(f, 0.6f * sc));
                Hit g;
                float gy = cast(c, add(st, v3(0, 1.0f * sc, 0)), sub(st, v3(0, 3.0f * sc, 0)), 0.03f * sc, g_mask, &g) == 1 ? g.c.y - 0.03f * sc : -999;
                VLOG("world probe ahead (yaw %.1f) %+d m aside: a wall %.2f m ahead at %.2f %.2f %.2f, normal %+.2f %+.2f %+.2f - stand at %.2f %.2f %.2f\n",
                     yaw * 57.29578f, 2 * i, len(sub(h.c, o)) / sc, h.c.x, h.c.y, h.c.z, h.n.x, h.n.y, h.n.z, st.x, gy, st.z);
            }
        }
    }
    V3 o = sub(head, v3(0, 0.5f * sc, 0));
    int k = snprintf(line, sizeof line, "world probe from %.2f %.2f %.2f (layers %x), m by heading:", o.x, o.y, o.z, g_mask);
    for (int d = 0; d < 8; d++) {
        Hit h;
        float a = (float)d * 0.785398f;
        int r = cast(c, o, add(o, mul(v3(sinf(a), 0, cosf(a)), 6.0f * sc)), 0.03f * sc, g_mask, &h);
        k += snprintf(line + k, sizeof line - k, " %d:%s", d * 45, r == 1 ? "" : "-");
        if (r == 1) k += snprintf(line + k, sizeof line - k, "%.2f", len(sub(h.c, o)) / sc);
    }
    Hit h;
    if (cast(c, head, sub(head, v3(0, 4 * sc, 0)), 0.03f * sc, g_mask, &h) == 1) k += snprintf(line + k, sizeof line - k, " down:%.2f", len(sub(h.c, head)) / sc);
    VLOG("%s\n", line);
    {   // (a sphere starting in a surface: does the query see it?)
        Hit g;
        if (cast(c, head, sub(head, v3(0, 4 * sc, 0)), 0.001f * sc, g_mask, &g) == 1) {
            float gy = g.c.y;
            for (int i = 0; i < 6; i++) {
                float st = (float)(i - 1) * 0.02f, r = 0.05f;  // (its bottom st under the surface .. over it)
                V3 a = v3(head.x, gy + (r - st) * sc, head.z);
                Hit q;
                int k = cast(c, a, sub(a, v3(0, 0.3f * sc, 0)), r * sc, g_mask, &q);
                VLOG("world probe overlap: a %.2f m sphere starting %+.3f m into the ground, swept 0.3 m down: %s (f %.3f, n %+.2f %+.2f %+.2f)\n", r, st,
                     k == 1 ? "met" : "missed", k == 1 ? q.f : 0, q.n.x, q.n.y, q.n.z);
            }
        }
    }
    if (n++) return;
    static const V3 dirs[3] = {{0, -1, 0}, {0, 0, -1}, {1, 0, 0}};
    for (int dd = 0; dd < 3; dd++) {
        k = snprintf(line, sizeof line, "world probe: layer by layer, dir %+.0f %+.0f %+.0f:", dirs[dd].x, dirs[dd].y, dirs[dd].z);
        for (int l = 0; l < 32; l++)
            if (cast(c, head, add(head, mul(dirs[dd], 8.0f * sc)), 0.05f * sc, 1u << l, &h) == 1)
                k += snprintf(line + k, sizeof line - k, " L%d %.2fm", l, len(sub(h.c, head)) / sc);
        VLOG("%s\n", line);
    }
}

// ---- the hands
#define R_MID 0.035f   // (m: the grip's sphere - the palm and the closed fingers)
#define R_TIP 0.015f   // (m: the fingers' tips)
#define TIP 0.075f     // (m: the tips from the grip's middle, where the controller points)
#define R_ALL (R_MID + 0.5f * TIP)  // (m: one sphere around both, from the middle of the two)
#define CLEAR 0.06f    // (m: ... asked this much bigger: nothing within it, the hand moves that far without another query)
#define SKIN 0.002f    // (m: kept off a surface)
#define LOSE 0.35f     // (m: a controller this far behind the surface the hand rests on - the hand lets go)
#define JUMP 0.6f      // (m: the hand moved this far in a frame - a snap turn, a teleport: taken anew)
enum { W_FREE, W_TOUCH, W_LOST };
typedef struct {
    int mode;
    bool have;
    V3 r;          // (the grip's middle as drawn last frame, world)
    V3 tip;        // (... the tips from it then)
    V3 clr;        // (free: the whole hand's sphere was clear of the world by CLEAR around here - no query while it stays within)
    bool clr_ok;
    V3 want_prev;  // (... where the controller put it then)
    V3 n;          // (touching: the surface's normal)
    double t, since;
    float depth;   // (how far the controller is behind the surface, m)
    int touches;
} WHand;
static WHand g_h[2];
static double g_hands_cost, g_hands_max;
static int g_hands_n, g_lost_n, g_busy_frames;

// the sphere from r toward w: stopped at the surface, the rest slid along it (up to 3 surfaces: a corner); the normal of
// the last surface met. Each sweep starts BACK off the surface the sphere rests on (n0 / the one just met): a query
// starting at the surface itself doesn't see it (the game's queries leave out what a shape starts touching). A query not
// asked (the step began): it stays where it was
#define BACK 0.02f
static V3 sweep(struct Cpu *c, V3 r, V3 w, float rad, float sc, const V3 *n0, V3 *nrm, bool *met) {
    *met = false;
    V3 bo = n0 ? *n0 : v3(0, 0, 0);
    for (int it = 0; it < 3; it++) {
        if (len(sub(w, r)) < 1e-5f) break;
        Hit h;
        V3 a = add(r, mul(bo, BACK * sc)), d = sub(w, a);
        float dl = len(d);
        int k = cast(c, a, w, rad, g_mask, &h);
        if (k < 0) break;
        if (!k) { r = w; break; }
        *met = true, *nrm = h.n, bo = h.n;
        V3 dir = mul(d, 1.0f / dl);
        float back = SKIN * sc / fmaxf(-dot(dir, h.n), 0.05f);  // (kept SKIN off the surface along the way it came)
        r = add(a, mul(dir, fmaxf(h.f * dl - back, 0)));
        V3 rest = sub(w, r);
        w = add(r, sub(rest, mul(h.n, dot(rest, h.n))));  // (what's left of the move, along the surface)
    }
    return r;
}

// ---- the ground under the feet (body.c's standing stance): asked once per spot a foot plants or steps on, kept
// (the world doesn't move) - a sphere from KNEE over the spot down to KNEE under it; the surface's height right under
// the spot (its plane through the point met) and its normal. body.c asks from its own thread (vr_world_ground: what's known,
// else the spot queued); the queries run here, on the game thread, a few a frame.
#define NGR 16
#define KNEE 0.6f
typedef struct { float x, z, y0, gy, n[3]; int state; uint64_t used; } GSpot;  // (state 0 free, 1 queued, 2 found, 3 nothing there)
static GSpot g_gr[NGR];
static pthread_mutex_t g_grlk = PTHREAD_MUTEX_INITIALIZER;
static int g_gr_n;  // (queries asked for the feet since the last log)
int vr_world_ground(const float p[3], float *gy, float n[3]) {
    if (!g_ok || !g_on) return -1;
    pthread_mutex_lock(&g_grlk);
    int k = -1, lru = 0;
    for (int i = 0; i < NGR; i++) {
        GSpot *s = &g_gr[i];
        if (s->state && fabsf(s->x - p[0]) < 0.01f && fabsf(s->z - p[2]) < 0.01f && fabsf(s->y0 - p[1]) < 0.3f) { k = i; break; }
        if (g_gr[i].used < g_gr[lru].used || (g_gr[lru].state && !g_gr[i].state)) lru = i;
    }
    int r = 0;
    if (k < 0) g_gr[lru] = (GSpot){p[0], p[2], p[1], 0, {0, 1, 0}, 1, vr_present_count};
    else {
        GSpot *s = &g_gr[k];
        s->used = vr_present_count;
        if (s->state == 2) *gy = s->gy, memcpy(n, s->n, 12), r = 1;
        else if (s->state == 3) r = -1;
    }
    pthread_mutex_unlock(&g_grlk);
    return r;
}
static void ground_service(struct Cpu *c, float sc) {
    GSpot q[4];
    int idx[4], nq = 0;
    pthread_mutex_lock(&g_grlk);
    for (int i = 0; i < NGR && nq < 4; i++) if (g_gr[i].state == 1) q[nq] = g_gr[i], idx[nq++] = i;
    pthread_mutex_unlock(&g_grlk);
    for (int k = 0; k < nq; k++) {
        Hit h;
        V3 a = v3(q[k].x, q[k].y0 + KNEE * sc, q[k].z), b = v3(q[k].x, q[k].y0 - KNEE * sc, q[k].z);
        int r = cast(c, a, b, 0.005f * sc, g_mask, &h);  // (thin: right under the spot - a step's edge isn't the surface beside it)
        if (r < 0) continue;
        g_gr_n++;
        float gy = 0;
        V3 n = v3(0, 1, 0);
        if (r == 1 && h.n.y > 0.2f) {  // (the plane met, right under the spot)
            gy = h.p.y;
            if (h.n.y > 0.866f) n = h.n, gy = h.p.y - (n.x * (q[k].x - h.p.x) + n.z * (q[k].z - h.p.z)) / n.y;  // (a slope a foot stands on)
            if (fabsf(gy - h.p.y) > 0.05f * sc) gy = h.p.y;  // (an edge, a steep face: level, at the point met)
        }
        pthread_mutex_lock(&g_grlk);
        GSpot *s = &g_gr[idx[k]];
        if (s->state == 1 && s->x == q[k].x && s->z == q[k].z) s->gy = gy, s->n[0] = n.x, s->n[1] = n.y, s->n[2] = n.z, s->state = r == 1 && h.n.y > 0.2f ? 2 : 3;
        pthread_mutex_unlock(&g_grlk);
    }
}

// ---- the arms (body.c): the upper arm and the forearm as spheres swept along them - from the shoulder to the elbow
// and from the wrist (both outside the world: the body, the hand's own stop) back to it - toward the elbow as drawn and
// toward where it would be with nothing in the way (ef: so a surface that turned the elbow away is still met while it's
// there - no flip-flop). What they meet is kept per arm as planes (a point, its normal: ARM_KEEP s since last met, while
// the arm is near), which body.c's swivel keeps the elbow and forearm out of. Nothing near: a sphere ARM_CLEAR bigger over
// each way once, then no query while the arm stays within ARM_CLEAR of it; within ARM_STILL of its last sweep: none either.
#define NPL 6
#define ARM_CLEAR 0.06f  // (m)
#define ARM_KEEP 0.6     // (s)
#define ARM_STILL 0.03f  // (m: an arm within this of where it was last swept asks nothing - the planes met then still hold)
typedef struct { V3 p, n; double t; } Plane;
static struct {
    Plane pl[NPL];
    int n;
    bool clr, last_ok;
    V3 cs, ce, cw, cf;  // (the arm as it was found clear by ARM_CLEAR)
    V3 ls, le, lw, lf;  // (... as last asked)
} g_arm[2];
static pthread_mutex_t g_plk = PTHREAD_MUTEX_INITIALIZER;
static int g_arm_q, g_arm_hits;  // (queries for the arms, planes met - since the last log)
static void add_plane(int a, V3 p, V3 n, double t, float sc) {
    pthread_mutex_lock(&g_plk);
    int k = -1, old = 0;
    for (int i = 0; i < g_arm[a].n; i++) {
        Plane *q = &g_arm[a].pl[i];
        if (dot(q->n, n) > 0.95f && fabsf(dot(sub(p, q->p), n)) < 0.02f * sc && len(sub(p, q->p)) < 0.3f * sc) { k = i; break; }
        if (q->t < g_arm[a].pl[old].t) old = i;
    }
    if (k < 0) k = g_arm[a].n < NPL ? g_arm[a].n++ : old;
    g_arm[a].pl[k] = (Plane){p, n, t};
    pthread_mutex_unlock(&g_plk);
    g_arm_hits++;
}
int vr_world_arm_planes(int a, float (*p)[3], float (*n)[3], int max) {
    if (a < 0 || a > 1 || !g_on || !g_ok) return 0;
    pthread_mutex_lock(&g_plk);
    int k = 0;
    for (int i = 0; i < g_arm[a].n && k < max; i++, k++) {
        const Plane *q = &g_arm[a].pl[i];
        p[k][0] = q->p.x, p[k][1] = q->p.y, p[k][2] = q->p.z, n[k][0] = q->n.x, n[k][1] = q->n.y, n[k][2] = q->n.z;
    }
    pthread_mutex_unlock(&g_plk);
    return k;
}
static bool near_all(V3 a, V3 b, V3 c, V3 d, V3 a0, V3 b0, V3 c0, V3 d0, float m) {
    return len(sub(a, a0)) < m && len(sub(b, b0)) < m && len(sub(c, c0)) < m && len(sub(d, d0)) < m;
}
static void arm_service(struct Cpu *c, float sc, double t) {
    for (int a = 0; a < 2; a++) {
        VrArmPose ap;
        bool ok = vr_body_arm_pose(a, &ap) && vr_present_count - ap.present < 4;
        pthread_mutex_lock(&g_plk);
        int k = 0;
        for (int i = 0; i < g_arm[a].n; i++) {  // (old or far from the arm: dropped)
            Plane *q = &g_arm[a].pl[i];
            if (!ok || t - q->t > ARM_KEEP || len(sub(q->p, at3(ap.e))) > 0.8f * sc) continue;
            g_arm[a].pl[k++] = *q;
        }
        g_arm[a].n = k;
        pthread_mutex_unlock(&g_plk);
        if (!ok) { g_arm[a].clr = g_arm[a].last_ok = false; continue; }
        V3 S = at3(ap.s), E = at3(ap.e), W = at3(ap.w), F = at3(ap.ef);
        if (g_arm[a].last_ok && near_all(S, E, W, F, g_arm[a].ls, g_arm[a].le, g_arm[a].lw, g_arm[a].lf, ARM_STILL * sc)) {
            pthread_mutex_lock(&g_plk);  // (within ARM_STILL of where it was last swept: what it met then is still there)
            for (int i = 0; i < g_arm[a].n; i++) g_arm[a].pl[i].t = t;
            pthread_mutex_unlock(&g_plk);
            continue;
        }
        if (g_arm[a].clr && near_all(S, E, W, F, g_arm[a].cs, g_arm[a].ce, g_arm[a].cw, g_arm[a].cf, ARM_CLEAR * sc)) continue;
        Hit h;
        bool two = len(sub(E, F)) > 0.05f * sc;
        int r1 = cast(c, S, F, ap.ru + ARM_CLEAR * sc, g_mask, &h), r2 = r1 < 0 ? -1 : cast(c, W, F, ap.rf + ARM_CLEAR * sc, g_mask, &h);
        int r3 = two && r2 >= 0 ? cast(c, S, E, ap.ru + ARM_CLEAR * sc, g_mask, &h) : 0, r4 = two && r3 >= 0 ? cast(c, W, E, ap.rf + ARM_CLEAR * sc, g_mask, &h) : 0;
        g_arm_q += 2 + 2 * two;
        if (r1 < 0 || r2 < 0 || r3 < 0 || r4 < 0) continue;  // (the world's step began: next frame)
        if (g_trace) VLOG("world trace %llu arm %d: shoulder %.3f %.3f %.3f elbow %.3f %.3f %.3f wrist %.3f %.3f %.3f free elbow %.3f %.3f %.3f (r %.3f / %.3f): %d %d %d %d\n",
                          (unsigned long long)vr_present_count, a, S.x, S.y, S.z, E.x, E.y, E.z, W.x, W.y, W.z, F.x, F.y, F.z, ap.ru, ap.rf, r1, r2, r3, r4);
        g_arm[a].ls = S, g_arm[a].le = E, g_arm[a].lw = W, g_arm[a].lf = F, g_arm[a].last_ok = true;
        if (!r1 && !r2 && !r3 && !r4) {
            g_arm[a].clr = true, g_arm[a].cs = S, g_arm[a].ce = E, g_arm[a].cw = W, g_arm[a].cf = F;
            continue;
        }
        g_arm[a].clr = false;
        // (something within ARM_CLEAR: the arm's own spheres - what they meet kept)
        const V3 from[4] = {S, W, S, W}, to[4] = {F, F, E, E};
        const float rad[4] = {ap.ru, ap.rf, ap.ru, ap.rf};
        for (int i = 0; i < (two ? 4 : 2); i++) {
            int r = cast(c, from[i], to[i], rad[i], g_mask, &h);
            g_arm_q++;
            if (r < 0) break;
            // (only a surface that faces the shoulder - the arm's root, always in the open: a ray started behind a wall (a
            // wrist through it) meets its far side, facing away)
            if (r == 1 && dot(sub(S, h.p), h.n) > 0.02f * sc) add_plane(a, h.p, h.n, t, sc);
            if (g_trace && r == 1) VLOG("world trace arm %d sweep %d meets %.3f %.3f %.3f normal %+.2f %+.2f %+.2f (f %.2f)\n", a, i, h.p.x, h.p.y, h.p.z, h.n.x, h.n.y, h.n.z, h.f);
        }
    }
}

// The surface under a resting or anchored hand, for its fingers (body.c's finger grip): when a hand comes to rest on the
// world (or moves 1.5 cm on it), a few thin rays once (asked nothing more while it stays) - in the surface's frame (D into
// it, F the fingers along it): three down under the fingers, three back from past the fingertips at three depths (a ledge's
// or a rail's far face), one up from under (a rail's underside), one on from behind the palm (its near face, for the thumb);
// each surface point met with its normal, and the rest point's own. The fingers take the nearest point's plane at each spot
#define SURF_MAX 12
typedef struct { int n; V3 p[SURF_MAX], nn[SURF_MAX], at, nat; double t; int rays; } WSurf;
static WSurf g_surf[2];
static int g_surf_q;  // (rays asked for the fingers since the last log)
static void surf_sample(struct Cpu *c, int hd, V3 got, V3 n, V3 fz, float sc, double t) {
    WSurf *S = &g_surf[hd];
    if (S->n && len(sub(got, S->at)) < 0.015f * sc && dot(n, S->nat) > 0.9f) return;  // (still where it was sampled)
    if (S->n && t - S->t < 0.1) return;
    V3 D = mul(n, -1.0f), F = sub(mul(fz, -1.0f), mul(n, dot(mul(fz, -1.0f), n)));
    if (len(F) < 0.2f) F = cross3(n, fabsf(n.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0));
    F = norm(F);
    V3 K = add(got, mul(F, 0.04f * sc));  // (the knuckles)
    V3 from[8], to[8];
    int k = 0;
    for (int i = 0; i < 3; i++) {  // (down under the fingers)
        V3 a = add(add(K, mul(F, (0.035f * (float)i) * sc)), mul(D, -0.03f * sc));
        from[k] = a, to[k++] = add(a, mul(D, 0.12f * sc));
    }
    for (int i = 0; i < 3; i++) {  // (back from past the tips: a far face)
        static const float y[3] = {0.02f, 0.045f, 0.075f};
        V3 a = add(add(K, mul(F, 0.14f * sc)), mul(D, (y[i] + 0.035f) * sc));
        from[k] = a, to[k++] = add(a, mul(F, -0.16f * sc));
    }
    {   // (up from under: an underside)
        V3 a = add(add(K, mul(F, 0.03f * sc)), mul(D, 0.14f * sc));
        from[k] = a, to[k++] = add(a, mul(D, -0.10f * sc));
    }
    {   // (on from behind the palm: a near face)
        V3 a = add(add(got, mul(F, -0.09f * sc)), mul(D, 0.07f * sc));
        from[k] = a, to[k++] = add(a, mul(F, 0.13f * sc));
    }
    WSurf o = {0};
    o.p[o.n] = add(got, mul(D, R_MID * sc)), o.nn[o.n++] = n;  // (where it rests)
    for (int i = 0; i < k; i++) {
        Hit h;
        int r = cast(c, from[i], to[i], 0.004f * sc, g_mask, &h);
        g_surf_q++, o.rays++;
        if (r < 0) return;  // (the world's step began: next frame)
        V3 u = norm(sub(to[i], from[i]));
        if (r == 1 && dot(h.n, u) < -0.2f && dot(sub(from[i], h.p), h.n) > 0) o.p[o.n] = h.p, o.nn[o.n++] = h.n;  // (a face it came at)
        if (g_trace && r == 1) VLOG("world trace surf hand %d ray %d meets %.3f %.3f %.3f normal %+.2f %+.2f %+.2f\n", hd, i, h.p.x, h.p.y, h.p.z, h.n.x, h.n.y, h.n.z);
    }
    o.at = got, o.nat = n, o.t = t;
    pthread_mutex_lock(&g_plk);
    *S = o;
    pthread_mutex_unlock(&g_plk);
}
int vr_world_hand_surface(int h, float (*p)[3], float (*n)[3], int max) {
    if (h < 0 || h > 1 || !g_on || !g_ok) return 0;
    pthread_mutex_lock(&g_plk);
    int k = 0;
    for (int i = 0; i < g_surf[h].n && k < max; i++, k++) {
        p[k][0] = g_surf[h].p[i].x, p[k][1] = g_surf[h].p[i].y, p[k][2] = g_surf[h].p[i].z;
        n[k][0] = g_surf[h].nn[i].x, n[k][1] = g_surf[h].nn[i].y, n[k][2] = g_surf[h].nn[i].z;
    }
    pthread_mutex_unlock(&g_plk);
    return k;
}

void vr_world_hands(struct Cpu *c, VrBody *b) {
    static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last;
    if (!g_ok || !g_on || !b->valid || !b->first || vr_in_event()) {
        g_h[0].have = g_h[1].have = false;
        static const float z[2][3];
        static const bool no[2];
        vr_climb_frame(c, b, z, no, z, no, z, true);  // (climbing ends: out of first person, an event)
        return;
    }
    if (vr_present_count == last || pthread_mutex_trylock(&lk)) return;
    last = vr_present_count;
    double t0 = now_s(), t = t0;
    float sc = b->scale > 1e-4f ? b->scale : 1.0f, as = vr_arm_scale_now() > 0.1f ? vr_arm_scale_now() : 1.0f;
    V3 you = at3(b->head_joint);
    if (dot(you, you) == 0) you = sub(at3(b->head), at3(b->lean));
    V3 head = at3(b->head);
    bool busy = __atomic_load_n(&g_in_step, __ATOMIC_SEQ_CST) != 0;  // (the world's step under way: last frame's surfaces)
    if (busy) g_busy_frames++;
    static long probe_from = -1;  // (LEGENDSVR_WORLD_PROBE_FROM=<present>: not before then - an area change first)
    if (probe_from < 0) probe_from = getenv("LEGENDSVR_WORLD_PROBE_FROM") ? atol(getenv("LEGENDSVR_WORLD_PROBE_FROM")) : 0;
    if (g_probe && !busy && vr_present_count % 300 == 0 && (long)vr_present_count >= probe_from) probe(c, head, sc, b->yaw, at3(b->feet));
    if (!busy) ground_service(c, sc);
    float cw[2][3] = {{0}}, crest[2][3] = {{0}}, ctn[2][3] = {{0}};  // (climbing: each controller's drawn grip, its rest, its surface)
    bool cok[2] = {false, false}, ctouch[2] = {false, false};
    for (int hd = 0; hd < 2; hd++) {
        WHand *H = &g_h[hd];
        if (!b->hand_valid[hd]) { H->have = false; continue; }
        V3 hand = at3(b->hand[hd]), fz = at3(b->hand_rot[hd] + 6);
        V3 want = add(you, mul(sub(hand, you), as));  // (the drawn grip: body.c reaches for it there - the arms' scale)
        V3 tipd = mul(norm(fz), -TIP * sc);           // (the fingers: where the controller points)
        float dt = H->have ? (float)(t - H->t) : 0;
        V3 got = want, n = v3(0, 1, 0);
        bool met = false;
        {   // (climbing's: the same reach, from the eyes' place on the body (camera.c keeps it still while climbing), not the head
            // joint as the game animates it - its fall and landing poses would move the controllers' places with them)
            V3 hw = sub(head, at3(b->lean)), cwant = add(hw, mul(sub(hand, hw), as));
            cok[hd] = true, cw[hd][0] = cwant.x, cw[hd][1] = cwant.y, cw[hd][2] = cwant.z;
        }
        float ap[3], an[3];
        if (vr_climb_anchor(hd, ap, an)) {  // (anchored - climb.c: drawn where it took hold, no queries)
            got = at3(ap), n = at3(an);
            H->mode = W_TOUCH, H->n = n, H->depth = dot(sub(got, want), n) / sc, H->clr_ok = false;
            H->r = got, H->tip = tipd, H->want_prev = want, H->t = t, H->have = true;
            V3 s = mul(sub(got, want), 1.0f / as);
            for (int k = 0; k < 3; k++) b->hand[hd][k] += (&s.x)[k];
            if (b->wrist_valid[hd]) for (int k = 0; k < 3; k++) b->wrist[hd][k] += (&s.x)[k];
            continue;
        }
        if (busy) {  // (no queries: kept out of the surface it rests on)
            if (H->have && H->mode == W_TOUCH) {
                float in = dot(sub(H->r, want), H->n);
                if (in > 0) got = add(want, mul(H->n, in)), met = true, n = H->n;
            }
        } else {
            Hit h;
            if (!H->have || len(sub(want, H->want_prev)) > JUMP * sc) {  // (taken anew: in the world if the way from the head is clear)
                H->have = true, H->r = want, H->tip = tipd, H->clr_ok = false;
                H->mode = cast(c, head, want, R_MID * sc, g_mask, &h) == 1 ? W_LOST : W_FREE;
            }
            if (H->mode == W_LOST) {  // (let go: through the world, until the way from the head is clear)
                if (cast(c, head, want, R_MID * sc, g_mask, &h) == 0) H->mode = W_FREE, VLOG("world: hand %d back out of the world\n", hd);
            } else if (H->mode == W_TOUCH && len(sub(want, H->want_prev)) < 0.002f * sc && len(sub(tipd, H->tip)) < 0.002f * sc) {
                got = H->r, n = H->n, met = true;  // (resting, the controller still: where it rests - no query)
            } else if (H->mode == W_FREE && H->clr_ok && len(sub(add(want, mul(tipd, 0.5f)), H->clr)) < CLEAR * sc) {
                // (still within the space found clear: no query)
            } else if (H->mode == W_FREE && cast(c, H->clr_ok ? H->clr : add(H->r, mul(H->tip, 0.5f)), add(want, mul(tipd, 0.5f)),
                                                 (R_ALL + CLEAR) * sc, g_mask, &h) == 0) {
                H->clr = add(want, mul(tipd, 0.5f)), H->clr_ok = true;  // (nothing near the whole hand's way, by CLEAR: as the controller has it)
            } else {
                H->clr_ok = false;
                got = sweep(c, H->r, want, R_MID * sc, sc, H->mode == W_TOUCH ? &H->n : NULL, &n, &met);
                // (the fingers' tips, from the grip's middle as it now is: pushed back as far as they'd go in)
                V3 nt;
                bool mt = false;
                V3 tw = add(got, tipd), tg = sweep(c, got, tw, R_TIP * sc, sc, met ? &n : NULL, &nt, &mt);
                if (mt) {
                    float in = dot(sub(tg, tw), nt);
                    if (in > 0) got = add(got, mul(nt, in)), met = true, n = nt;
                }
            }
            if (H->mode == W_LOST) got = want, met = false;
        }
        float depth = met ? dot(sub(got, want), n) / sc : 0;
        if (H->mode != W_FREE || met) H->clr_ok = false;
        if (met && depth > LOSE) {  // (too far in: the hand lets go and snaps to the controller)
            H->mode = W_LOST, got = want, met = false, g_lost_n++;
            VLOG("world: hand %d let go - the controller %.2f m behind the surface (normal %+.2f %+.2f %+.2f): snapped to it\n", hd, depth, n.x, n.y, n.z);
            vr_haptic(hd, 0.25f, 0.04f);
        } else if (H->mode != W_LOST) {
            if (met && H->mode != W_TOUCH) {  // (a touch: felt, by how fast it came)
                float sp = dt > 1e-4f && dt < 0.2f ? len(sub(want, H->want_prev)) / (dt * sc) : 0;
                float amp = fminf(0.12f + 0.22f * sp, 0.9f), sec = fminf(0.015f + 0.012f * sp, 0.06f);
                vr_haptic(hd, amp, sec);
                H->since = t, H->touches++;
                if (g_log) VLOG("world: hand %d touches at %.3f %.3f %.3f, normal %+.2f %+.2f %+.2f, %.2f m/s - a buzz %.2f for %.0f ms\n", hd,
                                got.x, got.y, got.z, n.x, n.y, n.z, sp, amp, sec * 1000);
            }
            H->mode = met ? W_TOUCH : W_FREE;
            H->depth = depth;
            if (met) H->n = n;
        }
        if (g_trace) VLOG("world trace %llu hand %d: %s want %.3f %.3f %.3f (controller %.3f %.3f %.3f) from %.3f %.3f %.3f -> %.3f %.3f %.3f, met %d n %+.2f %+.2f %+.2f\n",
                          (unsigned long long)vr_present_count, hd, H->mode == W_TOUCH ? "touch" : H->mode == W_LOST ? "lost" : "free", want.x, want.y, want.z,
                          hand.x, hand.y, hand.z, H->r.x, H->r.y, H->r.z, got.x, got.y, got.z, met, n.x, n.y, n.z);
        H->r = got, H->tip = tipd, H->want_prev = want, H->t = t, H->have = true;
        if (g_fingers && !busy) {  // (the fingers' surface: sampled at rest, dropped once the hand is 5 cm off it)
            if (H->mode == W_TOUCH) surf_sample(c, hd, got, H->n, fz, sc, t);
            else if (g_surf[hd].n && len(sub(got, g_surf[hd].at)) > 0.05f * sc) { pthread_mutex_lock(&g_plk); g_surf[hd].n = 0; pthread_mutex_unlock(&g_plk); }
        }
        if (H->mode == W_TOUCH) {  // (where it rests)
            ctouch[hd] = true, crest[hd][0] = got.x, crest[hd][1] = got.y, crest[hd][2] = got.z, ctn[hd][0] = n.x, ctn[hd][1] = n.y, ctn[hd][2] = n.z;
        }
        V3 s = mul(sub(got, want), 1.0f / as);  // (the controller's place moved so the drawn grip is where it stopped)
        if (len(s) > 1e-6f) {
            for (int k = 0; k < 3; k++) b->hand[hd][k] += (&s.x)[k];
            if (b->wrist_valid[hd]) for (int k = 0; k < 3; k++) b->wrist[hd][k] += (&s.x)[k];
        }
    }
    if (!busy) arm_service(c, sc, t);
    vr_climb_frame(c, b, (const float (*)[3])cw, cok, (const float (*)[3])crest, ctouch, (const float (*)[3])ctn, busy);  // (climbing: the grips, the anchors, the pull)
    double dt = now_s() - t0;
    g_hands_cost += dt, g_hands_n++;
    if (dt > g_hands_max) g_hands_max = dt;
    if (g_log && vr_present_count % (uint64_t)g_log == 0) {
        int n = g_hands_n ? g_hands_n : 1;
        VLOG("world: present %llu - hands %s / %s (%.3f / %.3f m in), %.1f queries a frame, %.1f us a frame (max %.1f; the longest query %.1f us, %d over "
             "0.2 ms), %d frames in the world's step (no queries; %d queries not asked), %d for the feet, %d steps %.2f ms (max %.2f), %d let go; "
             "arms: %d queries, %d surfaces met, planes kept %d / %d; fingers: %d rays, surface points %d / %d\n",
             (unsigned long long)vr_present_count, g_h[0].mode == W_TOUCH ? "touch" : g_h[0].mode == W_LOST ? "lost" : "free",
             g_h[1].mode == W_TOUCH ? "touch" : g_h[1].mode == W_LOST ? "lost" : "free", g_h[0].depth, g_h[1].depth,
             (double)g_ncast / n, g_hands_cost / n * 1e6, g_hands_max * 1e6, g_cast_max * 1e6, g_nslow, g_busy_frames, g_nbusy, g_gr_n,
             g_nstep, g_nstep ? g_step_t / g_nstep * 1e3 : 0, g_step_max * 1e3, g_lost_n, g_arm_q, g_arm_hits, g_arm[0].n, g_arm[1].n, g_surf_q, g_surf[0].n, g_surf[1].n);
        g_arm_q = g_arm_hits = g_surf_q = 0;
        g_hands_cost = g_hands_max = 0, g_hands_n = 0, g_ncast = 0, g_cost = 0, g_cast_max = 0, g_nslow = 0, g_busy_frames = 0, g_nbusy = 0, g_gr_n = 0;
        g_step_t = g_step_max = 0, g_nstep = 0;
    }
    pthread_mutex_unlock(&lk);
}
bool vr_world_touch(int h, float n[3], float *depth) {  // (that hand rests on the world: its normal, how far the controller is in)
    if (h < 0 || h > 1 || g_h[h].mode != W_TOUCH || !g_h[h].have) return false;
    if (n) n[0] = g_h[h].n.x, n[1] = g_h[h].n.y, n[2] = g_h[h].n.z;
    if (depth) *depth = g_h[h].depth;
    return true;
}

void vr_world_install(uint64_t title_id) {
    const char *e;
    g_za = title_id != PLA_TITLE;
    if ((e = getenv("LEGENDSVR_WORLD"))) g_on = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_WORLD_LOG"))) g_log = atoi(e);
    if ((e = getenv("LEGENDSVR_WORLD_PROBE"))) g_probe = atoi(e);
    if ((e = getenv("LEGENDSVR_WORLD_TRACE"))) g_trace = atoi(e);
    if ((e = getenv("LEGENDSVR_FINGER_IK"))) g_fingers = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_WORLD_RAYS"))) g_rays = atoi(e) >= 1 && atoi(e) <= 9 ? atoi(e) : 5;
    g_zacast = (e = getenv("LEGENDSVR_WORLD_ZACAST")) ? atoi(e) != 0 : !getenv("LEGENDSVR_WORLD_RAYS");
    g_mask = g_za ? ZA_LAYERS : PLA_GROUND_LAYERS;
    if ((e = getenv("LEGENDSVR_WORLD_MASK"))) g_mask = (uint32_t)strtoul(e, NULL, 16);
    g_ok = true;
    if (vr_api->register_fnhook && vr_api->call_original) vr_api->register_fnhook(g_za ? ZA_STEP : PLA_STEP, step_hook);
    else g_ok = false;
    VLOG("world: the hands meet the world%s (layers %x)\n", !g_on ? " - off (LEGENDSVR_WORLD=0)" : !g_ok ? " - not in this game yet" : "", g_mask);
}
