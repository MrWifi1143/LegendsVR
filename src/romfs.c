// The game's files (vr_game_file: a path in its RomFS, "bin/..." / "arc/..."): read where the game reads them - the
// romfs.bin image the start screen sets up (the runtime's romfs_image_file: where a file is in it) -, else a loose
// <game>/extracted/romfs/<path> (a source checkout; an old one can be out of date: Z-A's lacked most Kalos Pokemon).
//
// Legends Z-A's files, for the belt's ball models and icons: everything is in its RomFS's arc/data.trpfs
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
#ifndef _WIN32
#include <dlfcn.h>
#include <unistd.h>
#endif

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
static uint8_t *g_dec;           // (Oodle's decoder memory)

typedef struct { uint64_t hash; int state; uint8_t *data; size_t n; char path[160]; } Req;  // (state 0 queued, 1 read, -1 failed, 2 dropped: free)
#define NREQ 256
static Req g_req[NREQ];
static int g_nreq;

// Where rel is: in the romfs.bin image (*fd its descriptor - the runtime's, read with pread -, *base the file's offset)
// or a loose file (*fd -1, path)
typedef bool (*ImageFileFn)(const char *path, int *fd, uint64_t *off, uint64_t *size);
typedef struct { int fd; uint64_t base, size; char path[1200]; } Src;
static bool src_open(Src *s, const char *rel) {
    s->fd = -1, s->base = 0, s->size = 0;
#ifndef _WIN32
    static ImageFileFn image_file;
    static bool looked;
    if (!looked) image_file = (ImageFileFn)dlsym(RTLD_DEFAULT, "romfs_image_file"), looked = true;
    if (image_file && image_file(rel, &s->fd, &s->base, &s->size)) return true;
    s->fd = -1;
#endif
    const char *root = vr_api->abi >= 4 && vr_api->data_root ? vr_api->data_root() : ".";
    snprintf(s->path, sizeof s->path, "%s/extracted/romfs/%s", root && *root ? root : ".", rel);
    FILE *f = fopen(s->path, "rb");
    if (!f) return false;
    fseeko(f, 0, SEEK_END);
    long long n = ftello(f);
    fclose(f);
    s->size = n > 0 ? (uint64_t)n : 0;
    return true;
}
static uint8_t *src_read(const Src *s, uint64_t off, uint64_t n) {
    if (off > s->size || n > s->size - off) return NULL;
    uint8_t *d = malloc(n ? n : 1);
    if (!d) return NULL;
#ifndef _WIN32
    if (s->fd >= 0) {
        for (uint64_t done = 0; done < n;) {
            ssize_t r = pread(s->fd, d + done, n - done, (off_t)(s->base + off + done));
            if (r <= 0) { free(d); return NULL; }
            done += (uint64_t)r;
        }
        return d;
    }
#endif
    FILE *f = fopen(s->path, "rb");
    bool ok = f && !fseeko(f, (off_t)off, SEEK_SET) && fread(d, 1, n, f) == n;
    if (f) fclose(f);
    if (!ok) { free(d); return NULL; }
    return d;
}
uint8_t *vr_game_file(const char *rel, size_t *n) {
    Src s;
    *n = 0;
    if (!src_open(&s, rel) || !s.size || s.size > (64u << 20)) return NULL;
    uint8_t *d = src_read(&s, 0, s.size);
    if (d) *n = (size_t)s.size;
    return d;
}

static Src g_trpfs;

// (g_state stays 0 while it's being opened - reading data.trpfd takes a while: other threads asking whether a file
// failed meanwhile were told yes, and gave up on it - collide.c's meshes, 2026-11-21)
static bool open_romfs(void) {
    if (g_state) return g_state > 0;
    Src fd;
    if (!src_open(&fd, "arc/data.trpfd") || !src_open(&g_trpfs, "arc/data.trpfs")) {
        VLOG("romfs: no arc/data.trpfd / data.trpfs (the belt's Z-A models and icons not drawn)\n");
        g_state = -1;
        return false;
    }
    g_fd = src_read(&fd, 0, fd.size);
    uint8_t *head = src_read(&g_trpfs, 0, 16);
    if (!g_fd || !head || memcmp(head, "ONEPACK", 7)) { free(head); VLOG("romfs: data.trpfd / data.trpfs not readable\n"); g_state = -1; return false; }
    memcpy(&g_toff, head + 8, 8);
    free(head);
    uint64_t total = g_trpfs.size;
    g_tab = g_toff < total ? src_read(&g_trpfs, g_toff, total - g_toff) : NULL;
    if (!g_tab) { g_state = -1; return false; }
    g_fdb = (Fb){g_fd, (size_t)fd.size}, g_tb = (Fb){g_tab, (size_t)(total - g_toff)};
    g_dec = calloc(1, 0x80000);
    g_state = 1;
    VLOG("romfs: data.trpfd read (%llu bytes, from %s)\n", (unsigned long long)fd.size, fd.fd >= 0 ? "romfs.bin" : "the romfs folder");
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
    uint8_t *pkd = src_read(&g_trpfs, off, end - off), *out = NULL;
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
    if (i == g_nreq)  // (a slot of a dropped file: reused)
        for (int k = 0; k < g_nreq; k++) if (g_req[k].state == 2) { i = k; break; }
    if (i == g_nreq && g_nreq < NREQ) g_nreq++;
    if (i < g_nreq && g_req[i].hash != h) {
        g_req[i].hash = h, g_req[i].state = 0, g_req[i].data = NULL;
        snprintf(g_req[i].path, sizeof g_req[i].path, "%s", path);
    }
    if (i < g_nreq && g_req[i].state == 1) r = g_req[i].data, *n = g_req[i].n;
    pthread_mutex_unlock(&g_lock);
    return r;
}
// A file read once and no longer needed (collide.c: a mesh after its shape is made): its bytes freed - asked for again,
// it's read again
void vr_romfs_drop(const char *path) {
    uint64_t h = vr_fnv64(path, strlen(path));
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nreq; i++)
        if (g_req[i].hash == h && g_req[i].state == 1) free(g_req[i].data), g_req[i].data = NULL, g_req[i].n = 0, g_req[i].state = 2, g_req[i].hash = 0;
    pthread_mutex_unlock(&g_lock);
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

// Z-A's model folder of a Pokemon: its catalog (ik_pokemon/catalog/catalog/poke_resource_table.trpmcatalog: root vec 1
// of {0 {0 u16 species, 1 u16 form, 2 u8 gender / variant}, 1 its .trmdl, under ik_pokemon/data/}) - Z-A keeps many
// in folders of its own numbers (Fletchling 661: pm0753, Scatterbug 664: pm0706), as Legends Studio reads it.
// *out: "ik_pokemon/data/pm0753/pm0753_00_00/pm0753_00_00" (the .trmdl's path, no extension). 1: there; 0: the catalog
// not read yet (asked again later); -1: not catalogued / no catalog
int vr_za_model_stem(int species, int form, char *out, size_t outn) {
    static const char *const k_cat = "ik_pokemon/catalog/catalog/poke_resource_table.trpmcatalog";
    size_t n = 0;
    const uint8_t *d = vr_romfs_get(k_cat, &n);
    if (!d) return vr_romfs_failed(k_cat) ? -1 : 0;
    Fb b = {d, n};
    uint32_t cnt;
    size_t v = fvec(b, froot(b), 1, &cnt);
    int best = -1, best_score = 0;  // (its form, gender / variant 0 first; else the species' first form)
    for (uint32_t i = 0; i < cnt; i++) {
        size_t e = fderef(b, v + 4 * (size_t)i), k = fderef(b, ffield(b, e, 0));
        if (!e || !k) continue;
        size_t fs = ffield(b, k, 0), ff = ffield(b, k, 1), fg = ffield(b, k, 2);
        int sp = fs ? (int)(f32u(b, fs) & 0xffff) : 0, fm = ff ? (int)(f32u(b, ff) & 0xffff) : 0, g = fg && fg < n ? d[fg] : 0;
        if (sp != species) continue;
        int score = (fm == form ? 4 : fm == 0 ? 2 : 1) + (g == 0);
        if (score > best_score) best_score = score, best = (int)i;
    }
    if (best < 0) return -1;
    size_t e = fderef(b, v + 4 * (size_t)best), s = fderef(b, ffield(b, e, 1));
    uint32_t len = s ? f32u(b, s) : 0;
    if (!s || s + 4 + len > n || len < 7 || memcmp(d + s + 4 + len - 6, ".trmdl", 6)) return -1;
    snprintf(out, outn, "ik_pokemon/data/%.*s", (int)(len - 6), (const char *)d + s + 4);
    return 1;
}
