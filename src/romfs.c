// Legends Z-A's files, for the belt's ball models and icons: everything is in <game>/extracted/romfs/arc/data.trpfs
// (packs, mostly Oodle-compressed) indexed by data.trpfd - as the recomp's --extract-shaders reads them (runtime/
// oodle_server.c): data.trpfd {0 [u64 file hash (FNV-1a 64 of its path)], 1 [pack name], 2 [{0 u64 pack index}]};
// data.trpfs "ONEPACK\0", u64 offset of {0 [u64 FNV-1a of a pack name], 1 [u64 offset]}; a pack (TRPAK) {0 [u64 hash],
// 1 [{1 i8 compression (-1 stored, 3..7 Oodle), 3 u64 size, 4 [u8 data]}]}. Decompressed by the game's own
// OodleLZ_Decompress (Z-A 2.0.2: 0x7001a9c9e0), called on a game thread from a hook (vr_romfs_pump) - Oodle can't be
// shipped; the player's game does it.
//
// Requests come from any thread (draw.c, the render thread): vr_romfs_get(path) - the file once it's read (NULL until
// then; asked for the first time, it's queued); the camera hook reads one queued file a frame.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vrmod.h"

#define OODLE_FN 0x7001a9c9e0ull  // (Legends Z-A 2.0.2)

typedef struct { const uint8_t *p; size_t n; } Fb;
static uint32_t f32u(Fb b, size_t o) { uint32_t v = 0; if (o + 4 <= b.n) memcpy(&v, b.p + o, 4); return v; }
static uint64_t f64u(Fb b, size_t o) { uint64_t v = 0; if (o + 8 <= b.n) memcpy(&v, b.p + o, 8); return v; }
static size_t froot(Fb b) { return f32u(b, 0); }
static size_t ffield(Fb b, size_t t, int id) {
    if (t + 4 > b.n) return 0;
    int32_t so;
    memcpy(&so, b.p + t, 4);
    size_t vt = (size_t)((int64_t)t - so);
    if (vt + 4 > b.n) return 0;
    uint16_t vs, fo = 0;
    memcpy(&vs, b.p + vt, 2);
    if (4 + 2 * (size_t)id + 2 > vs || vt + 4 + 2 * (size_t)id + 2 > b.n) return 0;
    memcpy(&fo, b.p + vt + 4 + 2 * id, 2);
    return fo ? t + fo : 0;
}
static size_t fderef(Fb b, size_t at) { return at ? at + f32u(b, at) : 0; }
static size_t fvec(Fb b, size_t t, int id, uint32_t *count) {
    size_t v = fderef(b, ffield(b, t, id));
    *count = v ? f32u(b, v) : 0;
    return v + 4;
}
uint64_t vr_fnv64(const char *s, size_t n) {
    uint64_t h = 0xcbf29ce484222645ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 0x100000001b3ull;
    return h;
}

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_state;              // (0 not opened, 1 open, -1 not there)
static uint8_t *g_fd;            // data.trpfd
static Fb g_fdb;
static uint8_t *g_tab;           // data.trpfs's pack table
static Fb g_tb;
static uint64_t g_toff;
static char g_trpfs[1200];
static uint8_t *g_dec;           // (Oodle's decoder memory)

typedef struct { uint64_t hash; int state; uint8_t *data; size_t n; char path[160]; } Req;  // (state 0 queued, 1 read, -1 failed)
static Req g_req[64];
static int g_nreq;

static uint8_t *read_range(const char *path, uint64_t off, uint64_t n) {
    FILE *f = fopen(path, "rb");
    uint8_t *d = f ? malloc(n ? n : 1) : NULL;
    bool ok = d && !fseeko(f, (off_t)off, SEEK_SET) && fread(d, 1, n, f) == n;
    if (f) fclose(f);
    if (!ok) { free(d); return NULL; }
    return d;
}

static bool open_romfs(void) {
    if (g_state) return g_state > 0;
    g_state = -1;
    const char *root = vr_api->abi >= 4 && vr_api->data_root ? vr_api->data_root() : ".";
    char fdp[1200];
    snprintf(fdp, sizeof fdp, "%s/extracted/romfs/arc/data.trpfd", root && *root ? root : ".");
    snprintf(g_trpfs, sizeof g_trpfs, "%s/extracted/romfs/arc/data.trpfs", root && *root ? root : ".");
    FILE *f = fopen(fdp, "rb");
    if (!f) { VLOG("romfs: no %s (the belt's Z-A models and icons not drawn)\n", fdp); return false; }
    fseeko(f, 0, SEEK_END);
    long long fdn = ftello(f);
    fclose(f);
    g_fd = fdn > 0 ? read_range(fdp, 0, (uint64_t)fdn) : NULL;
    uint8_t *head = read_range(g_trpfs, 0, 16);
    f = fopen(g_trpfs, "rb");
    long long total = 0;
    if (f) fseeko(f, 0, SEEK_END), total = ftello(f), fclose(f);
    if (!g_fd || !head || memcmp(head, "ONEPACK", 7)) { free(head); VLOG("romfs: data.trpfd / data.trpfs not readable\n"); return false; }
    memcpy(&g_toff, head + 8, 8);
    free(head);
    g_tab = g_toff < (uint64_t)total ? read_range(g_trpfs, g_toff, (uint64_t)total - g_toff) : NULL;
    if (!g_tab) return false;
    g_fdb = (Fb){g_fd, (size_t)fdn}, g_tb = (Fb){g_tab, (size_t)((uint64_t)total - g_toff)};
    g_dec = calloc(1, 0x80000);
    g_state = 1;
    VLOG("romfs: data.trpfd read (%lld bytes)\n", fdn);
    return true;
}

// The game's OodleLZ_Decompress from a hook's guest context (its registers and stack put back after)
static int64_t oodle(struct Cpu *c, const uint8_t *in, uint64_t n, uint8_t *out, uint64_t raw) {
    uint8_t save[1024];
    memcpy(save, c, sizeof save);  // (x0..x30, sp and the rest up to the vector registers, v0..v31)
    uint64_t *x = (uint64_t *)c, sp = *(uint64_t *)((uint8_t *)c + 256);
    uint64_t nsp = (sp - 0x40) & ~15ull;
    *(uint64_t *)((uint8_t *)c + 256) = nsp;
    uint64_t *st = (uint64_t *)(uintptr_t)nsp;
    st[0] = 0, st[1] = 0, st[2] = 0, st[3] = (uint64_t)(uintptr_t)g_dec, st[4] = 0x80000, st[5] = 3;
    x[0] = (uint64_t)(uintptr_t)in, x[1] = n, x[2] = (uint64_t)(uintptr_t)out, x[3] = raw;
    x[4] = 1, x[5] = 0, x[6] = 0, x[7] = 0;
    vr_api->guest_call(c, OODLE_FN);
    int64_t r = (int64_t)x[0];
    memcpy(c, save, sizeof save);
    return r;
}

static uint8_t *read_file(struct Cpu *c, uint64_t hash, size_t *outn) {
    uint32_t nh, nn, ni;
    size_t fh = fvec(g_fdb, froot(g_fdb), 0, &nh), names = fvec(g_fdb, froot(g_fdb), 1, &nn), info = fvec(g_fdb, froot(g_fdb), 2, &ni);
    uint32_t i = 0;
    for (; i < nh; i++) if (f64u(g_fdb, fh + 8 * (size_t)i) == hash) break;
    if (i == nh || i >= ni) return NULL;
    uint64_t pk = f64u(g_fdb, ffield(g_fdb, fderef(g_fdb, info + 4 * (size_t)i), 0));
    if (pk >= nn) return NULL;
    size_t s = fderef(g_fdb, names + 4 * (size_t)pk);
    uint32_t len = f32u(g_fdb, s);
    uint64_t want = vr_fnv64((const char *)g_fd + s + 4, len);
    uint32_t th, to;
    size_t tht = fvec(g_tb, froot(g_tb), 0, &th), tot = fvec(g_tb, froot(g_tb), 1, &to);
    uint64_t off = 0, end = g_toff;
    bool found = false;
    for (uint32_t k = 0; k < th && k < to; k++) if (f64u(g_tb, tht + 8 * (size_t)k) == want) off = f64u(g_tb, tot + 8 * (size_t)k), found = true;
    if (!found) return NULL;
    for (uint32_t k = 0; k < to; k++) { uint64_t o = f64u(g_tb, tot + 8 * (size_t)k); if (o > off && o < end) end = o; }
    if (end - off > (512u << 20)) return NULL;
    uint8_t *pkd = read_range(g_trpfs, off, end - off), *out = NULL;
    if (!pkd) return NULL;
    Fb p = {pkd, (size_t)(end - off)};
    uint32_t nph, npf;
    size_t ph = fvec(p, froot(p), 0, &nph), pf = fvec(p, froot(p), 1, &npf);
    for (uint32_t k = 0; k < nph && k < npf; k++) {
        if (f64u(p, ph + 8 * (size_t)k) != hash) continue;
        size_t e = fderef(p, pf + 4 * (size_t)k), co = ffield(p, e, 1), so = ffield(p, e, 3);
        uint32_t dn;
        size_t dd = fvec(p, e, 4, &dn);
        if (!e || dd + dn > p.n) break;
        int8_t comp = co ? (int8_t)pkd[co] : -1;
        uint64_t raw = so ? f64u(p, so) : dn;
        if (comp == -1) out = malloc(dn ? dn : 1), memcpy(out, pkd + dd, dn), *outn = dn;
        else if (comp >= 3 && comp <= 7 && raw < (64u << 20) && (out = malloc(raw ? raw : 1))) {
            int64_t r = oodle(c, pkd + dd, dn, out, raw);
            if (r != (int64_t)raw) free(out), out = NULL;
            else *outn = raw;
        }
        break;
    }
    free(pkd);
    return out;
}

// A file of Z-A's romfs: its bytes once read (kept; *n its size), NULL until then (queued when first asked) / if not there
const uint8_t *vr_romfs_get(const char *path, size_t *n) {
    uint64_t h = vr_fnv64(path, strlen(path));
    const uint8_t *r = NULL;
    pthread_mutex_lock(&g_lock);
    int i = 0;
    for (; i < g_nreq; i++) if (g_req[i].hash == h) break;
    if (i == g_nreq && g_nreq < 64) {
        g_req[i].hash = h, g_req[i].state = 0, g_req[i].data = NULL;
        snprintf(g_req[i].path, sizeof g_req[i].path, "%s", path);
        g_nreq++;
    }
    if (i < g_nreq && g_req[i].state == 1) r = g_req[i].data, *n = g_req[i].n;
    pthread_mutex_unlock(&g_lock);
    return r;
}
bool vr_romfs_failed(const char *path) {
    uint64_t h = vr_fnv64(path, strlen(path));
    bool f = false;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nreq; i++) if (g_req[i].hash == h) f = g_req[i].state < 0;
    pthread_mutex_unlock(&g_lock);
    return f || g_state < 0;
}

// The camera hook (a game thread, its guest context): one queued file read
static pthread_mutex_t g_load = PTHREAD_MUTEX_INITIALIZER;  // (one game thread reads at a time; the others go on)
static void pump(struct Cpu *c);
void vr_romfs_pump(struct Cpu *c) {
    if (!vr_api->guest_call || vr_api->abi < 4 || vr_api->title_id() != 0x0100F43008C44000ull) return;
    if (pthread_mutex_trylock(&g_load)) return;
    pump(c);
    pthread_mutex_unlock(&g_load);
}
static void pump(struct Cpu *c) {
    pthread_mutex_lock(&g_lock);
    int i = 0;
    for (; i < g_nreq; i++) if (g_req[i].state == 0) break;
    bool any = i < g_nreq;
    uint64_t h = any ? g_req[i].hash : 0;
    char path[160];
    if (any) memcpy(path, g_req[i].path, sizeof path);
    pthread_mutex_unlock(&g_lock);
    if (!any) return;
    size_t n = 0;
    uint8_t *d = open_romfs() ? read_file(c, h, &n) : NULL;
    if (!d) VLOG("romfs: %s not read\n", path);
    pthread_mutex_lock(&g_lock);
    for (int k = 0; k < g_nreq; k++)
        if (g_req[k].hash == h) g_req[k].data = d, g_req[k].n = n, g_req[k].state = d ? 1 : -1;
    pthread_mutex_unlock(&g_lock);
}
