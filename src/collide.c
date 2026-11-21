// The hands meet bodies: other people and Pokémon. In first person the posed hands (body.c: arms - the IK's target -
// or just the hands) stop at the surface of whoever they reach into instead of passing through them; each hand knows
// what it touches (whose body, where, for how long, how fast it moves across it).
//
// Bodies: every skinned skeleton the game poses goes through the palette's maker (body.c palette_maker): the player's is
// posed there, the others come here (vr_collide_record) with their bones (model space), parents, inverse binds,
// palette slots, their place in the world - and the game object they belong to, found from the skeleton update's
// caller (vr_collide_owner):
// - Legends Z-A: the scene node (the update 0x700188e920 is called from 0x7001903ae8 with the node + 0x190 in x21):
//   its name (+0x2b8 / +0x2c0), its components (+0x148..+0x150) - a Pokémon's has one of vtable 0x7003d2a0b0 holding
//   its species (+0x110);
// - Legends: Arceus: the model's owner (the update 0x7002a6ba60 called from 0x70029abfec, the owner at [sp + 8]).
// Those near the player are kept, their shape made from their bones each time they are posed:
// - a Pokémon whose model is known (Z-A: its species -> romfs.c's catalog -> its .trmdl, .trmsh, .trmbf, read once):
//   a capsule per joint fitted to the vertices that joint moves most (their main axis, ends at its 10th / 90th
//   percentiles, the radius their median distance) - carried by the joint as the skinning carries them;
// - other Pokémon (and creatures): a capsule along each bone segment, its radius guessed from the bones (shape_bones);
// - people of the player's rig (the palette slots of body.c's table): a torso (an elliptic capsule from the waist to the
//   neck, as wide as the shoulders), head, arms, legs; people of other rigs as Pokémon without a mesh;
// - not: props of a few bones; whatever stands at the player's own place (the ride Pokémon while riding - its body is
//   the player's then - and anything the player carries).
// A hand's sample points (its middle, its fingers) inside a shape are taken out to its surface (vr_collide_hand).
//
// Each hand's contact (vr_collide_contact: whose body, where, how deep, how long, how fast across it) is kept for what
// a touch will do - petting next.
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
static V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float len(V3 a) { return sqrtf(dot(a, a)); }
static V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.0f / l) : a; }
static V3 at3(const float *f) { return v3(f[0], f[1], f[2]); }
static V3 xform(const float *m, V3 p) {  // (a 4x4 column-major matrix on a point)
    return add(at3(m + 12), add(mul(at3(m), p.x), add(mul(at3(m + 4), p.y), mul(at3(m + 8), p.z))));
}
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
// game memory read through the kernel: a bad address is a failed read, never a crash (for objects not yet trusted)
static bool rd(uint64_t a, void *o, size_t n) {
    if (a < 0x10000) return false;
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static uint64_t rd64(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? v : 0; }

// ---- per game
typedef struct {
    uint64_t title;
    uint64_t owner_lr;  // (the skeleton update's caller: its return address)
    int owner_reg;      // (the owner in this register at the update (adjusted by owner_adj); -1: at [sp + owner_sp])
    int64_t owner_adj;
    int owner_sp;
    uint64_t owner_vt;  // (its vtable)
} CGame;
static const CGame k_cgames[] = {
    {0x0100F43008C44000ull, 0x7001903aecull, 21, -0x190, 0, 0x7003be0d28ull},  // Legends Z-A: the scene node
    {0x01001F5010DFA000ull, 0x70029abff0ull, -1, 0, 8, 0x700417dc80ull},      // Legends: Arceus: the model's owner
};
static const CGame *g_cg;
static bool g_za;
// Z-A's nodes
#define ZA_SPECIES_VT 0x7003d2a0b0ull  // (a Pokémon's component: +0x110 its species)

// The human slots (body.c's table): spine, neck, head, arm_01 L R, arm_02 L R, hand L R, waist, thigh L R, knee L R, foot L R
enum { H_SPINE, H_NECK, H_HEAD, H_ARM1, H_ARM2 = H_ARM1 + 2, H_HAND = H_ARM2 + 2, H_WAIST = H_HAND + 2, H_THIGH, H_KNEE = H_THIGH + 2,
       H_FOOT = H_KNEE + 2, H_N = H_FOOT + 2 };
static int g_hslot[H_N];
static bool g_on = true;    // (LEGENDSVR_COLLIDE=0: the hands go through bodies, as before - a test's A/B)
static bool g_mesh = true;  // (LEGENDSVR_COLLIDE_MESH=0: Pokémon shaped from their bones only - a test's A/B)
static int g_log;           // (LEGENDSVR_COLLIDE_LOG=<presents>: the bodies near and each hand's contact, every that many)

// ---- the shapes: capsules (a to b, radius r; an elliptic one wider along e by k - a torso)
typedef struct { V3 a, b; float r, k; V3 e; int16_t bone; uint8_t part; } Cap;
enum { PART_BODY, PART_HEAD, PART_LIMB };
// a joint's capsule from the mesh: its ends in that joint's frame (the bind's inverse applied), its radius (model units)
typedef struct { int16_t bone; float a[3], b[3], r; } MCap;

// ---- what's known of a skeleton (by its inverse binds - the model's - and bone count): kind, size, shapes
enum { K_NONE, K_HUMAN, K_POKE };
#define NINFO 96
#define MAXB 512
typedef struct {
    const float *inv; int n;
    int kind;
    float reach, height;   // (model units: the farthest bone from the root in the bind pose; the bind's top over its lowest)
    int hb[H_N];           // (people of the player's rig: their slots' bones)
    float hs;              // (... half the shoulders' width)
    float *rad;            // (from the bones: each bone segment's radius - the segment from its parent; 0 none)
    uint8_t *part;
    int species, form;     // (Z-A: its Pokémon, from its node)
    int mesh;              // (0 not asked, 1..3 reading its files, 4 shaped from them, -1 not to be had)
    char path[3][256];     // (its .trmdl, .trmsh, .trmbf)
    MCap *mc; int nmc;
    float fit;             // (the mesh shape's mean distance from its vertices, model units)
    uint64_t used;
} Info;
static Info g_info[NINFO];

// ---- the bodies near the player (written by the palette's makers, read by the player's posing)
#define NBODY 24
#define MAXCAP 200
typedef struct {
    uint64_t sk, present;  // (0: free)
    uint64_t owner;        // (its game object as the update's caller had it; 0 not known)
    uint64_t checked;      // (the owner whose details below were read)
    int kind, info, species;
    char name[48];
    V3 root, lo, hi;       // (world: where it stands; its shapes' bounds)
    float scale;           // (world units per model unit)
    int ncap;
    Cap cap[MAXCAP];
} Body;
static Body g_bodies[NBODY];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile float g_player[3];
static volatile uint64_t g_player_present;

// ---- each hand's contact
typedef struct {
    bool on;              // (touching now)
    uint64_t sk;          // (whose body)
    int kind, part, bone, species;
    V3 point, normal;     // (world: the body's surface where the hand is, its outward normal there)
    float depth;          // (how far the hand was asked into it: world units)
    double since, last;   // (seconds: contact began; last frame in contact)
    float speed;          // (the hand's speed across the surface, world units a second - smoothed)
    V3 prev;
    float push;           // (the shift given the hand this frame)
} Contact;
static Contact g_ct[2];
static pthread_mutex_t g_ct_lock = PTHREAD_MUTEX_INITIALIZER;

// cost (LEGENDSVR_COLLIDE_LOG): time spent recording and pushing, per present
static double g_t_rec, g_t_push;
static float g_nearest = 99;  // (the nearest other body's distance, m - the log)
static int g_n_rec, g_n_calls;

static V3 bind_pos(const float *inv, int bone) {  // (-R^T t of the inverse bind: the bone's place in the bind pose)
    const float *a = inv + bone * 16;
    V3 t = at3(a + 12);
    return mul(v3(dot(at3(a), t), dot(at3(a + 4), t), dot(at3(a + 8), t)), -1.0f);
}
static V3 bind_point(const float *iv, V3 l) {  // (a point in a joint's frame back in the bind: the inverse bind undone)
    V3 q = sub(l, at3(iv + 12));
    return v3(dot(at3(iv), q), dot(at3(iv + 4), q), dot(at3(iv + 8), q));
}

// Pokémon without a mesh: each bone segment a capsule, its radius from the bones alone - a bone's thickness taken from
// how far the bones that branch off its parent sit (a trunk's limbs, a head's ears: at its surface), else from the
// segment's length. (Tuned on 65 of Z-A's Pokémon against their meshes: the vertices' median distance from the shape
// 3.6 cm - from the mesh 1.5 cm; testout/vr-collision/tools/tune.py.)
static void shape_bones(Info *in, const int16_t *par, const int16_t *slots) {
    int n = in->n;
    in->rad = calloc((size_t)n, sizeof(float));
    in->part = calloc((size_t)n, 1);
    static __thread V3 bp[MAXB];
    static __thread int nkid[MAXB];
    for (int i = 0; i < n; i++) bp[i] = bind_pos(in->inv, i), nkid[i] = 0;
    for (int i = 0; i < n; i++) if (par[i] >= 0 && par[i] < n && slots[i] >= 0) nkid[par[i]]++;
    float H = fmaxf(in->height, 0.05f);
    for (int i = 0; i < n; i++) {
        int p = par[i];
        if (p < 0 || p >= n || slots[i] < 0 || slots[p] < 0) continue;
        float L = len(sub(bp[i], bp[p]));
        if (L < 0.012f * H) continue;  // (a joint on top of its parent: the face's, the eyelids')
        float dk[32];
        int nd = 0;
        for (int k = 0; k < n && nd < 32; k++)
            if (par[k] == p && k != i && slots[k] >= 0) dk[nd++] = len(sub(bp[k], bp[p]));
        float r = 0.2f * L;
        if (nd >= 2) {
            for (int a = 1; a < nd; a++) for (int b = a; b > 0 && dk[b] < dk[b - 1]; b--) { float t = dk[b]; dk[b] = dk[b - 1]; dk[b - 1] = t; }
            r = fmaxf(r, 0.6f * dk[nd / 2]);
        }
        in->rad[i] = fminf(fmaxf(r, 0.04f * H), 0.3f * H);
        in->part[i] = nkid[i] == 0 ? PART_LIMB : PART_BODY;
    }
}

// ---- a Pokémon's shape from its mesh: a capsule per joint (see the top)
static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static float seg_dist(V3 p, V3 a, V3 b) {
    V3 ab = sub(b, a);
    float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(p, a), ab) / L2, 0), 1) : 0;
    return len(sub(p, add(a, mul(ab, t))));
}
static void shape_mesh(Info *in, const float *pos, const uint8_t *jnt, const float *wt, uint32_t nv, const int16_t *slots) {
    int sbone[256];
    for (int j = 0; j < 256; j++) sbone[j] = -1;
    for (int b = 0; b < in->n; b++) if (slots[b] >= 0 && slots[b] < 256 && sbone[slots[b]] < 0) sbone[slots[b]] = b;
    uint8_t *dom = malloc(nv);
    int cnt[256] = {0};
    float ylo = 1e9f, yhi = -1e9f;
    for (uint32_t v = 0; v < nv; v++) {
        int k = 0;
        for (int c = 1; c < 4; c++) if (wt[4 * v + c] > wt[4 * v + k]) k = c;
        dom[v] = jnt[4 * v + k], cnt[dom[v]]++;
        ylo = fminf(ylo, pos[3 * v + 1]), yhi = fmaxf(yhi, pos[3 * v + 1]);
    }
    // (the right model? about as tall as its skeleton - between half and three times its joints' height - and its
    // vertices' joints all the skeleton's)
    float mh = yhi - ylo;
    uint32_t lost = 0;
    for (int j = 0; j < 256; j++) if (sbone[j] < 0) lost += (uint32_t)cnt[j];
    if ((in->height > 1e-3f && (mh < 0.5f * in->height || mh > 3.0f * in->height + 0.05f)) || lost > nv / 20) {
        VLOG("collide: #%d's mesh (%.2f high, %u of %u vertices on joints it hasn't) doesn't fit its skeleton (%.2f high): shaped from the bones\n",
             in->species, mh, lost, nv, in->height);
        free(dom), in->mesh = -1;
        return;
    }
    in->mc = calloc(256, sizeof(MCap)), in->nmc = 0;
    float *t = malloc(nv * sizeof(float)), *d = malloc(nv * sizeof(float));
    V3 *pv = malloc(nv * sizeof(V3));
    for (int j = 0; j < 256; j++) {
        if (cnt[j] < 6 || sbone[j] < 0) continue;
        int m = 0;
        V3 c = v3(0, 0, 0);
        for (uint32_t v = 0; v < nv; v++) if (dom[v] == j) pv[m] = at3(pos + 3 * v), c = add(c, pv[m]), m++;
        c = mul(c, 1.0f / (float)m);
        float C[6] = {0};  // (covariance: xx xy xz yy yz zz)
        for (int i = 0; i < m; i++) {
            V3 q = sub(pv[i], c);
            C[0] += q.x * q.x, C[1] += q.x * q.y, C[2] += q.x * q.z, C[3] += q.y * q.y, C[4] += q.y * q.z, C[5] += q.z * q.z;
        }
        V3 u = v3(0.577f, 0.577f, 0.577f);  // (the main axis: power iteration)
        for (int it = 0; it < 40; it++) {
            V3 w = v3(C[0] * u.x + C[1] * u.y + C[2] * u.z, C[1] * u.x + C[3] * u.y + C[4] * u.z, C[2] * u.x + C[4] * u.y + C[5] * u.z);
            if (len(w) < 1e-12f) break;
            u = norm(w);
        }
        for (int i = 0; i < m; i++) t[i] = dot(sub(pv[i], c), u);
        qsort(t, (size_t)m, sizeof(float), cmpf);
        V3 A = add(c, mul(u, t[m / 10])), B = add(c, mul(u, t[m - 1 - m / 10]));
        for (int i = 0; i < m; i++) d[i] = seg_dist(pv[i], A, B);
        qsort(d, (size_t)m, sizeof(float), cmpf);
        float r = d[m / 2], L = len(sub(B, A));
        if (L > 2 * r) A = add(A, mul(u, 0.5f * r)), B = sub(B, mul(u, 0.5f * r));  // (a capsule's ends round past A, B)
        int b = sbone[j];
        const float *iv = in->inv + b * 16;  // (into the joint's frame: the skinning's palette = bone x inverse bind)
        V3 la = xform(iv, A), lb = xform(iv, B);
        in->mc[in->nmc++] = (MCap){(int16_t)b, {la.x, la.y, la.z}, {lb.x, lb.y, lb.z}, r};
    }
    // (how well it fits: the vertices' mean distance from the shape's surface, in the bind)
    double sum = 0;
    int ns = 0;
    for (uint32_t v = 0; v < nv; v += 7) {
        V3 p = at3(pos + 3 * v);
        float best = 1e9f;
        for (int k = 0; k < in->nmc; k++) {
            const MCap *mc = &in->mc[k];
            const float *iv = in->inv + mc->bone * 16;
            best = fminf(best, fabsf(seg_dist(p, bind_point(iv, at3(mc->a)), bind_point(iv, at3(mc->b))) - mc->r));
        }
        sum += best, ns++;
    }
    in->fit = ns ? (float)(sum / ns) : 0;
    free(dom), free(t), free(d), free(pv);
    in->mesh = in->nmc >= 3 ? 4 : -1;
    VLOG("collide: #%d shaped from its mesh: %d capsules from %u vertices, %.1f cm from them on average\n", in->species, in->nmc, nv,
         in->fit * 100);
}

// one step of reading a Pokémon's model files (Z-A, romfs.c: each is read on a game thread, a frame or more later)
static void mesh_step(Info *in, const int16_t *slots) {
    if (!g_mesh || !g_za || in->kind != K_POKE || in->species <= 0 || in->mesh < 0 || in->mesh >= 4) return;
    size_t n = 0;
    if (in->mesh == 0) {
        char stem[140];
        int st = vr_za_model_stem(in->species, in->form, stem, sizeof stem);
        if (st < 0) { in->mesh = -1; VLOG("collide: #%d form %d not in the catalog: shaped from the bones\n", in->species, in->form); return; }
        if (st == 0) return;
        snprintf(in->path[0], sizeof in->path[0], "%s.trmdl", stem);
        in->mesh = 1;
    }
    if (in->mesh == 1) {
        const uint8_t *d = vr_romfs_get(in->path[0], &n);
        char nm[96];
        if (!d) { if (vr_romfs_failed(in->path[0])) in->mesh = -1, VLOG("collide: %s not read\n", in->path[0]); return; }
        bool ok = vr_trmdl_mesh(d, n, nm, sizeof nm);
        const char *sl = strrchr(in->path[0], '/');
        char dir[160];
        snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - in->path[0] + 1) : 0, in->path[0]);
        if (ok) snprintf(in->path[1], sizeof in->path[1], "%s%s", dir, nm);
        vr_romfs_drop(in->path[0]);
        if (!ok) { in->mesh = -1; VLOG("collide: %s has no mesh named\n", in->path[0]); return; }
        in->mesh = 2;
    }
    if (in->mesh == 2) {
        const uint8_t *d = vr_romfs_get(in->path[1], &n);
        char nm[96];
        if (!d) { if (vr_romfs_failed(in->path[1])) in->mesh = -1, VLOG("collide: %s not read\n", in->path[1]); return; }
        if (!vr_trmsh_buffer(d, n, nm, sizeof nm)) { in->mesh = -1, VLOG("collide: %s has no buffer named\n", in->path[1]); vr_romfs_drop(in->path[1]); return; }
        const char *sl = strrchr(in->path[1], '/');
        char dir[160];
        snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - in->path[1] + 1) : 0, in->path[1]);
        snprintf(in->path[2], sizeof in->path[2], "%s%s", dir, nm);
        in->mesh = 3;
    }
    if (in->mesh == 3) {
        size_t mn = 0;
        const uint8_t *m = vr_romfs_get(in->path[1], &mn), *b = vr_romfs_get(in->path[2], &n);
        if (!m || !b) {
            if (vr_romfs_failed(in->path[1]) || vr_romfs_failed(in->path[2])) in->mesh = -1, VLOG("collide: %s / its buffer not read\n", in->path[1]);
            return;
        }
        float *pos, *wt;
        uint8_t *jnt;
        uint32_t nv;
        if (vr_skin_mesh_mem(m, mn, b, n, &pos, &jnt, &wt, &nv)) shape_mesh(in, pos, jnt, wt, nv, slots), free(pos), free(jnt), free(wt);
        else in->mesh = -1;
        vr_romfs_drop(in->path[1]), vr_romfs_drop(in->path[2]);
        if (in->mesh < 0) VLOG("collide: #%d's mesh not used (%s): shaped from the bones\n", in->species, in->path[1]);
    }
}

static int info_of(const float *inv, int n, const int16_t *par, const int16_t *slots, uint64_t present) {
    int free_at = -1, old = 0;
    for (int i = 0; i < NINFO; i++) {
        if (g_info[i].inv == inv && g_info[i].n == n) { g_info[i].used = present; return i; }
        if (!g_info[i].inv && free_at < 0) free_at = i;
        if (g_info[i].used < g_info[old].used) old = i;
    }
    int k = free_at >= 0 ? free_at : old;
    Info *in = &g_info[k];
    free(in->rad), free(in->part), free(in->mc);
    memset(in, 0, sizeof *in);
    in->inv = inv, in->n = n, in->used = present;
    float lo = 1e9f, hi = -1e9f, reach = 0;
    for (int i = 0; i < n; i++) {
        V3 p = bind_pos(inv, i);
        lo = fminf(lo, p.y), hi = fmaxf(hi, p.y), reach = fmaxf(reach, len(p));
    }
    in->height = hi - lo, in->reach = reach;
    // a person of the player's rig: its slots there, the head over the neck over the spine, the arms either side
    int sb[256];
    for (int s = 0; s < 256; s++) sb[s] = -1;
    int nslots = 0;
    for (int i = 0; i < n; i++) if (slots[i] >= 0 && slots[i] < 256) sb[slots[i]] = i, nslots++;
    bool human = n >= 60;
    for (int h = 0; h < H_N && human; h++) {
        int s = g_hslot[h];
        in->hb[h] = s >= 0 && s < 256 ? sb[s] : -1;
        if (in->hb[h] < 0 && h < H_WAIST) human = false;
    }
    if (human) {
        V3 sp = bind_pos(inv, in->hb[H_SPINE]), nk = bind_pos(inv, in->hb[H_NECK]), hd = bind_pos(inv, in->hb[H_HEAD]);
        V3 l = bind_pos(inv, in->hb[H_ARM1]), r = bind_pos(inv, in->hb[H_ARM1 + 1]);
        in->hs = 0.5f * len(sub(l, r));
        human = hd.y > nk.y && nk.y > sp.y && fabsf(l.x + r.x) < 0.2f * in->hs && fabsf(l.x - r.x) > 0.1f && in->height > 1.0f;
    }
    if (nslots >= 16 && in->height > 0.05f) shape_bones(in, par, slots);  // (also a person's, should its node say Pokémon)
    in->kind = human ? K_HUMAN : in->rad ? K_POKE : K_NONE;
    if (in->kind != K_NONE)
        VLOG("collide: skeleton of %d bones (%d skinned) - %s, %.2f high\n", n, nslots, in->kind == K_HUMAN ? "the player's rig" : "a creature",
             in->height);
    return k;
}

static int body_slot(uint64_t sk, uint64_t present) {
    int free_at = -1, old = 0;
    for (int i = 0; i < NBODY; i++) {
        if (g_bodies[i].sk == sk) return i;
        if ((!g_bodies[i].sk || present - g_bodies[i].present > 30) && free_at < 0) free_at = i;
        if (g_bodies[i].present < g_bodies[old].present) old = i;
    }
    return free_at >= 0 ? free_at : old;
}

// The skeleton about to be posed (body.c's hook on the game's skeleton update): its game object, from the caller (0:
// not known). Hot - every skeleton, every frame: nothing read but the caller's registers and stack; checked later.
uint64_t vr_collide_owner(struct Cpu *c) {
    const uint64_t *x = (const uint64_t *)c;
    if (!g_cg || x[30] != g_cg->owner_lr) return 0;
    if (g_cg->owner_reg >= 0) return x[g_cg->owner_reg] + (uint64_t)g_cg->owner_adj;
    uint64_t sp = *(const uint64_t *)((const uint8_t *)c + 256);
    return *(const uint64_t *)(uintptr_t)(sp + (uint64_t)g_cg->owner_sp);
}

// a body's owner looked at (once per owner): Z-A - its name, species; a Pokémon's node makes it one whatever its rig
static void owner_read(Body *b, Info *in) {
    b->checked = b->owner, b->species = 0, b->name[0] = 0;
    if (!b->owner || rd64(b->owner) != g_cg->owner_vt) { b->owner = 0; return; }
    if (!g_za) return;
    uint64_t np = rd64(b->owner + 0x2b8), nl = rd64(b->owner + 0x2c0);
    if (np && nl && nl < sizeof b->name && rd(np, b->name, nl)) b->name[nl] = 0;
    uint64_t cb = rd64(b->owner + 0x148), ce = rd64(b->owner + 0x150), comps[128];
    uint16_t form = 0;
    if (cb && ce > cb && ce - cb <= sizeof comps && rd(cb, comps, ce - cb))
        for (size_t i = 0; i < (ce - cb) / 8; i++) {
            uint32_t sp = 0;
            if (rd64(comps[i]) == ZA_SPECIES_VT && rd(comps[i] + 0x110, &sp, 4) && sp > 0 && sp < 2000)
                b->species = (int)sp, rd(comps[i] + 0x114, &form, 2);
        }
    if (b->species > 0 && in->rad) {
        in->kind = K_POKE;
        if (in->species != b->species) in->species = b->species, in->form = form < 64 ? form : 0, in->mesh = 0;
    }
}

void vr_collide_player(const float pos[3], uint64_t present) {  // (body.c: where the player's body is - its feet; each pose)
    g_player[0] = pos[0], g_player[1] = pos[1], g_player[2] = pos[2], g_player_present = present;
}

// A skeleton other than the player's being made a palette (body.c palette_maker): kept with its shape if near
void vr_collide_record(uint64_t sk, uint64_t owner, int n, const float *bones, const int16_t *par, const float *inv,
                       const int16_t *slots, const float *wm, uint64_t present) {
    if (!g_on || n <= 0 || n > MAXB || !g_player_present || present - g_player_present > 30) return;
    double t0 = g_log ? now_s() : 0;
    V3 root = at3(wm + 12), me = v3(g_player[0], g_player[1], g_player[2]);
    float sc = len(at3(wm));
    V3 d = sub(root, me);
    float dh = sqrtf(d.x * d.x + d.z * d.z);
    if (dh > 8.0f || fabsf(d.y) > 6.0f || sc < 1e-4f) return;
    pthread_mutex_lock(&g_lock);
    int ii = info_of(inv, n, par, slots, present);
    Info *in = &g_info[ii];
    float reach = in->reach * sc;
    if (in->kind != K_NONE && dh >= 0.35f && dh < g_nearest) g_nearest = dh;
    int bi = -1;
    for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == sk) bi = i;
    // (out of arm's reach - or at the player's own place: the ride Pokémon, something carried)
    if (in->kind == K_NONE || dh - reach > 1.6f || dh < 0.35f) {
        if (bi >= 0) g_bodies[bi].sk = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    bool fresh = bi < 0;
    if (fresh) bi = body_slot(sk, present), memset(&g_bodies[bi], 0, sizeof g_bodies[bi]);
    Body *b = &g_bodies[bi];
    b->sk = sk, b->present = present, b->info = ii, b->root = root, b->scale = sc, b->ncap = 0;
    if (owner && owner != b->checked) b->owner = owner, owner_read(b, in);
    if (b->name[0] && !strcmp(b->name, "Player")) { b->sk = 0; pthread_mutex_unlock(&g_lock); return; }
    b->kind = in->kind;
    if (g_za && b->owner && !b->species) b->kind = K_HUMAN;  // (Z-A: a node without a Pokémon's: a person, whatever its rig)
    mesh_step(in, slots);
    if (fresh)
        VLOG("collide: %s near - skeleton %llx%s%s, %d bones, %.2f m away, %.2f high, species %d\n",
             b->kind == K_HUMAN ? "a person" : b->species ? "a Pokemon" : "a creature", (unsigned long long)sk, b->name[0] ? " " : "", b->name,
             n, dh, in->height * sc, b->species);
#define BW(i) xform(wm, at3(bones + (i) * 16 + 12))
    if (in->kind == K_HUMAN) {
        const int *hb = in->hb;
        float hs = in->hs * sc;
        V3 sp = BW(hb[H_SPINE]), nk = BW(hb[H_NECK]), hd = BW(hb[H_HEAD]);
        V3 wa = hb[H_WAIST] >= 0 ? BW(hb[H_WAIST]) : sp;
        V3 la = BW(hb[H_ARM1]), ra = BW(hb[H_ARM1 + 1]);
        V3 up = norm(sub(nk, wa)), left = norm(sub(la, ra));
        left = norm(sub(left, mul(up, dot(left, up))));
        float rz = 0.62f * hs;  // (the torso: the waist to the neck's base, 1.24 half shoulders deep, 1.9 wide)
        b->cap[b->ncap++] = (Cap){wa, sub(nk, mul(up, 0.3f * rz)), rz, 0.95f / 0.62f, left, (int16_t)hb[H_SPINE], PART_BODY};
        V3 hu = norm(sub(hd, nk));
        float hr = 0.55f * hs;
        V3 hc = add(hd, mul(hu, 0.45f * hr));
        b->cap[b->ncap++] = (Cap){hc, add(hc, mul(hu, 0.25f * hr)), hr, 1, left, (int16_t)hb[H_HEAD], PART_HEAD};
        b->cap[b->ncap++] = (Cap){nk, hd, 0.32f * hs, 1, left, (int16_t)hb[H_NECK], PART_BODY};
        for (int s = 0; s < 2; s++) {
            V3 a1 = BW(hb[H_ARM1 + s]), a2 = BW(hb[H_ARM2 + s]), hn = BW(hb[H_HAND + s]);
            b->cap[b->ncap++] = (Cap){a1, a2, 0.26f * hs, 1, left, (int16_t)hb[H_ARM1 + s], PART_LIMB};
            b->cap[b->ncap++] = (Cap){a2, hn, 0.21f * hs, 1, left, (int16_t)hb[H_ARM2 + s], PART_LIMB};
            b->cap[b->ncap++] = (Cap){hn, add(hn, mul(norm(sub(hn, a2)), 0.45f * hs)), 0.2f * hs, 1, left, (int16_t)hb[H_HAND + s], PART_LIMB};
            if (hb[H_THIGH + s] >= 0 && hb[H_KNEE + s] >= 0 && hb[H_FOOT + s] >= 0) {
                V3 th = BW(hb[H_THIGH + s]), kn = BW(hb[H_KNEE + s]), ft = BW(hb[H_FOOT + s]);
                b->cap[b->ncap++] = (Cap){th, kn, 0.42f * hs, 1, left, (int16_t)hb[H_THIGH + s], PART_LIMB};
                b->cap[b->ncap++] = (Cap){kn, ft, 0.3f * hs, 1, left, (int16_t)hb[H_KNEE + s], PART_LIMB};
            }
        }
    } else if (in->mesh == 4) {
        for (int k = 0; k < in->nmc && b->ncap < MAXCAP; k++) {
            const MCap *mc = &in->mc[k];
            const float *bm = bones + mc->bone * 16;
            V3 A = xform(wm, xform(bm, at3(mc->a))), B = xform(wm, xform(bm, at3(mc->b)));
            b->cap[b->ncap++] = (Cap){A, B, mc->r * sc, 1, v3(1, 0, 0), mc->bone, PART_BODY};
        }
    } else if (in->rad) {
        for (int i = 0; i < n && b->ncap < MAXCAP; i++) {
            float r = in->rad[i];
            if (r <= 0) continue;
            b->cap[b->ncap++] = (Cap){BW(par[i]), BW(i), r * sc, 1, v3(1, 0, 0), (int16_t)i, in->part[i]};
        }
    }
#undef BW
    V3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int k = 0; k < b->ncap; k++) {
        const Cap *c = &b->cap[k];
        float r = c->r * fmaxf(c->k, 1);
        lo = v3(fminf(lo.x, fminf(c->a.x, c->b.x) - r), fminf(lo.y, fminf(c->a.y, c->b.y) - r), fminf(lo.z, fminf(c->a.z, c->b.z) - r));
        hi = v3(fmaxf(hi.x, fmaxf(c->a.x, c->b.x) + r), fmaxf(hi.y, fmaxf(c->a.y, c->b.y) + r), fmaxf(hi.z, fmaxf(c->a.z, c->b.z) + r));
    }
    b->lo = lo, b->hi = hi;
    if (g_log) g_t_rec += now_s() - t0, g_n_rec++;
    pthread_mutex_unlock(&g_lock);
}

// ---- the push: a point (world) inside a capsule -> its surface, the normal there; returns how deep (0: outside)
static float cap_out(const Cap *c, V3 p, float pr, V3 *out, V3 *nrm) {
    V3 ab = sub(c->b, c->a);
    float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(p, c->a), ab) / L2, 0), 1) : 0;
    V3 q = add(c->a, mul(ab, t)), dq = sub(p, q);
    float r = c->r + pr;
    if (c->k != 1) {  // (elliptic: the offset squeezed along e so the ellipse is a circle, pushed there, stretched back)
        float de = dot(dq, c->e);
        V3 s = add(sub(dq, mul(c->e, de)), mul(c->e, de / c->k));
        float l = len(s);
        if (l >= r) return 0;
        V3 u = l > 1e-5f ? mul(s, 1.0f / l) : norm(cross(ab, c->e));
        V3 o = mul(u, r);
        float oe = dot(o, c->e);
        o = add(sub(o, mul(c->e, oe)), mul(c->e, oe * c->k));
        *out = add(q, o);
        *nrm = norm(add(sub(u, mul(c->e, dot(u, c->e))), mul(c->e, dot(u, c->e) / c->k)));
        return len(sub(*out, p));
    }
    float l = len(dq);
    if (l >= r) return 0;
    V3 u = l > 1e-5f ? mul(dq, 1.0f / l) : v3(0, 1, 0);
    *out = add(q, mul(u, r)), *nrm = u;
    return r - l;
}

// One hand (0 left, 1 right): its sample points (world: n of them, each with a radius) - the shift (world) that takes
// them all out of every body near, and the contact noted (touching: pushed out, or resting within TOUCH of a surface)
#define TOUCH 0.012f  // (world units: a hand this near a surface touches it - held still on it, it's resting there)
bool vr_collide_hand(int h, const float (*pts)[3], const float *rads, int npts, float shift[3]) {
    shift[0] = shift[1] = shift[2] = 0;
    if (!g_on || h < 0 || h > 1) return false;
    double t0 = g_log ? now_s() : 0;
    V3 s = v3(0, 0, 0), cpoint = v3(0, 0, 0), cn = v3(0, 1, 0);
    float cdepth = 0, cbest = -1;
    uint64_t csk = 0;
    int ckind = 0, cpart = 0, cbone = -1, cspecies = 0;
    pthread_mutex_lock(&g_lock);
    uint64_t pc = vr_present_count;
    for (int it = 0; it < 3; it++) {
        float best = 0;  // (the deepest sample: how far past TOUCH it is inside)
        V3 bmove = v3(0, 0, 0);
        for (int bi = 0; bi < NBODY; bi++) {
            const Body *b = &g_bodies[bi];
            if (!b->sk || pc - b->present > 4 || !b->ncap) continue;
            for (int k = 0; k < npts; k++) {
                V3 p = add(at3(pts[k]), s);
                float m = rads[k] + TOUCH;
                if (p.x < b->lo.x - m || p.y < b->lo.y - m || p.z < b->lo.z - m || p.x > b->hi.x + m || p.y > b->hi.y + m || p.z > b->hi.z + m) continue;
                for (int ci = 0; ci < b->ncap; ci++) {
                    V3 o, nrm;
                    float dep = cap_out(&b->cap[ci], p, m, &o, &nrm);
                    if (dep <= 0) continue;
                    if (it == 0 && dep > cbest) {  // (the contact: the deepest)
                        cbest = dep, csk = b->sk, ckind = b->kind, cpart = b->cap[ci].part, cbone = b->cap[ci].bone, cn = nrm, cspecies = b->species;
                        cpoint = sub(o, mul(nrm, m));
                    }
                    if (dep - TOUCH > best) best = dep - TOUCH, bmove = mul(nrm, dep - TOUCH);
                }
            }
        }
        if (it == 0) cdepth = best;
        if (best <= 1e-5f) break;
        s = add(s, bmove);
    }
    shift[0] = s.x, shift[1] = s.y, shift[2] = s.z;
    double t = now_s();
    pthread_mutex_lock(&g_ct_lock);
    Contact *c = &g_ct[h];
    bool on = csk != 0;
    if (on) {
        if (!c->on || c->sk != csk) {
            c->since = t, c->prev = cpoint, c->speed = 0;
            vr_haptic(h, 0.15f, 0.02f);  // (a touch: felt)
        }
        float dt = (float)(t - c->last);
        if (c->on && dt > 1e-4f && dt < 0.2f) {
            V3 mv = sub(cpoint, c->prev);
            mv = sub(mv, mul(cn, dot(mv, cn)));  // (across the surface)
            c->speed += (len(mv) / dt - c->speed) * fminf(dt / 0.15f, 1.0f);
        }
        c->on = true, c->sk = csk, c->kind = ckind, c->part = cpart, c->bone = cbone, c->point = cpoint, c->normal = cn, c->species = cspecies;
        c->depth = cdepth, c->last = t, c->prev = cpoint, c->push = len(s);
    } else if (c->on && t - c->last > 0.12f) c->on = false;  // (a frame or two off the surface: still the same touch)
    pthread_mutex_unlock(&g_ct_lock);
    pthread_mutex_unlock(&g_lock);
    if (g_log) g_t_push += now_s() - t0, g_n_calls++;
    return on;
}

bool vr_collide_contact(int h, VrContact *out) {
    if (h < 0 || h > 1) return false;
    pthread_mutex_lock(&g_ct_lock);
    Contact *c = &g_ct[h];
    bool ok = c->on;
    if (ok) {
        out->sk = c->sk, out->kind = c->kind, out->part = c->part, out->bone = c->bone;
        out->point[0] = c->point.x, out->point[1] = c->point.y, out->point[2] = c->point.z;
        out->normal[0] = c->normal.x, out->normal[1] = c->normal.y, out->normal[2] = c->normal.z;
        out->depth = c->depth, out->seconds = (float)(c->last - c->since), out->speed = c->speed, out->push = c->push;
    }
    pthread_mutex_unlock(&g_ct_lock);
    return ok;
}

// Once a present (body.c, the player's pose): the log
void vr_collide_frame(uint64_t present) {
    if (!g_log || present % (uint64_t)g_log) return;
    pthread_mutex_lock(&g_lock);
    int nb = 0;
    for (int i = 0; i < NBODY; i++) {
        const Body *b = &g_bodies[i];
        if (!b->sk || present - b->present > 4) continue;
        nb++;
        const Info *in = &g_info[b->info];
        V3 d = sub(b->root, v3(g_player[0], g_player[1], g_player[2]));
        VLOG("collide: body %llx %s %s #%d, %d shapes (%s %d), at %.2f m (%+.2f %+.2f %+.2f)\n", (unsigned long long)b->sk,
             b->kind == K_HUMAN ? "person" : b->species ? "pokemon" : "creature", b->name[0] ? b->name : "-", b->species, b->ncap,
             in->kind == K_HUMAN ? "rig" : in->mesh == 4 ? "mesh" : "bones", in->mesh, len(d), d.x, d.y, d.z);
    }
    VLOG("collide: %d bodies near; cost: record %.1f us a frame (%d records), push %.1f us (%d calls); the nearest other body %.1f m away\n", nb,
         g_t_rec * 1e6 / g_log, g_n_rec, g_t_push * 1e6 / g_log, g_n_calls, g_nearest);
    g_t_rec = g_t_push = 0, g_n_rec = g_n_calls = 0, g_nearest = 99;
    pthread_mutex_unlock(&g_lock);
    for (int h = 0; h < 2; h++) {
        VrContact c;
        if (vr_collide_contact(h, &c))
            VLOG("collide: hand %d touches %llx (%s, %s, bone %d) at %.3f %.3f %.3f, normal %+.2f %+.2f %+.2f, asked %.1f cm in, pushed %.1f cm, "
                 "%.2f s, %.2f m/s across\n", h, (unsigned long long)c.sk, c.kind == K_HUMAN ? "person" : "pokemon",
                 c.part == PART_HEAD ? "head" : c.part == PART_LIMB ? "limb" : "body", c.bone, c.point[0], c.point[1], c.point[2], c.normal[0],
                 c.normal[1], c.normal[2], c.depth * 100, c.push * 100, c.seconds, c.speed);
    }
}

void vr_collide_install(uint64_t title_id, const int *human_slots) {
    const char *e;
    if ((e = getenv("LEGENDSVR_COLLIDE"))) g_on = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_COLLIDE_MESH"))) g_mesh = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_COLLIDE_LOG"))) g_log = atoi(e) > 0 ? atoi(e) : 0;
    memcpy(g_hslot, human_slots, sizeof g_hslot);
    for (size_t i = 0; i < sizeof k_cgames / sizeof *k_cgames; i++)
        if (k_cgames[i].title == title_id) g_cg = &k_cgames[i];
    g_za = title_id == 0x0100F43008C44000ull;
    VLOG("collide: the hands %s\n", g_on ? "stop at people and Pokemon" : "go through bodies (LEGENDSVR_COLLIDE=0)");
}
