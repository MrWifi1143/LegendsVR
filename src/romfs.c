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
// Legends: Arceus's files (collide.c's Pokemon meshes, outfit.c's clothes - bin/chara/data/pc/<body>/model/<kind>/<m>/... in
// bin/archive/chara/data/pc/<body>/model/<kind>/<m>.gfpak): a loose file of its RomFS, else one inside the archive its
// folder is packed in - bin/pokemon/<pm>/<pm_ff_vv>/... in bin/archive/pokemon/<pm_ff_vv>.gfpak (GFLXPACK: u32 files at
// +0x10, u64 the entries' offset at +0x18 {u16, u16 compression (0 stored, 3..7 Oodle), u32 size, u32 packed, u32, u64
// offset}, u64 their path hashes' at +0x20 - FNV-1a 64 of the whole path; as Legends Studio's gfpak.cpp), decompressed by
// its OodleLZ_Decompress (0x7000004fc0).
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

#include "plat.h"
#include "vrmod.h"

#define OODLE_FN 0x7001a9c9e0ull      // (Legends Z-A 2.0.2)
#define PLA_OODLE_FN 0x7000004fc0ull  // (Legends: Arceus 1.1.1)
#define TITLE_ZA 0x0100F43008C44000ull
#define TITLE_PLA 0x01001F5010DFA000ull
static bool g_pla;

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
typedef int64_t (*PreadFn)(int fd, void *buf, size_t n, int64_t off);  // (off_t is 64-bit in both builds of the recomp)
static PreadFn g_pread;
typedef struct { int fd; uint64_t base, size; char path[1200]; } Src;
static bool src_open(Src *s, const char *rel) {
    s->fd = -1, s->base = 0, s->size = 0;
    static ImageFileFn image_file;
    static bool looked;
    if (!looked) image_file = (ImageFileFn)vr_host_sym("romfs_image_file"), g_pread = (PreadFn)vr_host_sym("pread"), looked = true;
    if (image_file && g_pread && image_file(rel, &s->fd, &s->base, &s->size)) return true;
    s->fd = -1;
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
    if (s->fd >= 0) {  // (the recomp's own pread: on Windows its file descriptors are its C library's)
        for (uint64_t done = 0; done < n;) {
            int64_t r = g_pread(s->fd, d + done, n - done, (int64_t)(s->base + off + done));
            if (r <= 0) { free(d); return NULL; }
            done += (uint64_t)r;
        }
        return d;
    }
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
    vr_api->guest_call(c, g_pla ? PLA_OODLE_FN : OODLE_FN);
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

// Arceus: a file - loose, else out of its folder's archive (see the top)
static Src g_pak;          // (the archive last opened, its entry table)
static char g_pak_name[160];
static uint8_t *g_pak_head;
static uint64_t g_pak_n;
static uint8_t *read_file_pla(struct Cpu *c, const char *path, size_t *outn) {
    uint8_t *d = vr_game_file(path, outn);
    if (d) return d;
    char id[64], arc[160];
    if (!strncmp(path, "bin/chara/data/pc/", 18)) {  // (the player's clothes, outfit.c: bin/chara/data/pc/p1/model/dress/<m>/<file>
        const char *f = strrchr(path, '/');          //  in bin/archive/chara/data/pc/p1/model/dress/<m>.gfpak)
        if (!f || (f - path) + 16 >= (long)sizeof arc) return NULL;
        snprintf(arc, sizeof arc, "bin/archive/%.*s.gfpak", (int)(f - path - 4), path + 4);
    } else {
        const char *s = !strncmp(path, "bin/pokemon/", 12) ? strchr(path + 12, '/') : NULL, *e = s ? strchr(s + 1, '/') : NULL;
        if (!s || !e || e - s - 1 >= (long)sizeof id) return NULL;
        snprintf(id, sizeof id, "%.*s", (int)(e - s - 1), s + 1);
        snprintf(arc, sizeof arc, "bin/archive/pokemon/%s.gfpak", id);
    }
    if (strcmp(arc, g_pak_name)) {
        free(g_pak_head), g_pak_head = NULL, g_pak_name[0] = 0;
        if (!src_open(&g_pak, arc) || g_pak.size < 0x28) return NULL;
        uint8_t *h = src_read(&g_pak, 0, 0x28);
        if (!h || memcmp(h, "GFLXPACK", 8)) { free(h); return NULL; }
        uint32_t nf;
        uint64_t ft, hs;
        memcpy(&nf, h + 0x10, 4), memcpy(&ft, h + 0x18, 8), memcpy(&hs, h + 0x20, 8);
        free(h);
        uint64_t end = ft + (uint64_t)nf * 0x18 > hs + (uint64_t)nf * 8 ? ft + (uint64_t)nf * 0x18 : hs + (uint64_t)nf * 8;
        if (nf > 100000 || end > g_pak.size || !(g_pak_head = src_read(&g_pak, 0, end))) return NULL;
        g_pak_n = end;
        snprintf(g_pak_name, sizeof g_pak_name, "%s", arc);
    }
    uint32_t nf;
    uint64_t ft, hs, want = vr_fnv64(path, strlen(path));
    memcpy(&nf, g_pak_head + 0x10, 4), memcpy(&ft, g_pak_head + 0x18, 8), memcpy(&hs, g_pak_head + 0x20, 8);
    for (uint32_t i = 0; i < nf; i++) {
        uint64_t h;
        memcpy(&h, g_pak_head + hs + 8 * (uint64_t)i, 8);
        if (h != want) continue;
        const uint8_t *r = g_pak_head + ft + 0x18 * (uint64_t)i;
        uint16_t comp;
        uint32_t raw, packed;
        uint64_t off;
        memcpy(&comp, r + 2, 2), memcpy(&raw, r + 4, 4), memcpy(&packed, r + 8, 4), memcpy(&off, r + 0x10, 8);
        if (raw > (64u << 20) || packed > (64u << 20)) return NULL;
        uint8_t *in = src_read(&g_pak, off, packed), *out = NULL;
        if (!in) return NULL;
        if (comp == 0 && packed == raw) out = in, in = NULL, *outn = raw;
        else if (comp >= 3 && comp <= 7 && (out = malloc(raw ? raw : 1))) {
            if (!g_dec) g_dec = calloc(1, 0x80000);
            if (!g_dec || oodle(c, in, packed, out, raw) != (int64_t)raw) free(out), out = NULL;
            else *outn = raw;
        }
        free(in);
        return out;
    }
    return NULL;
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
    return f || (g_state < 0 && vr_api->title_id() != TITLE_PLA);
}

// The camera hook (a game thread, its guest context): one queued file read
static pthread_mutex_t g_load = PTHREAD_MUTEX_INITIALIZER;  // (one game thread reads at a time; the others go on)
static void pump(struct Cpu *c);
void vr_romfs_pump(struct Cpu *c) {
    if (!vr_api->guest_call || vr_api->abi < 4) return;
    uint64_t t = vr_api->title_id();
    if (t != TITLE_ZA && t != TITLE_PLA) return;
    g_pla = t == TITLE_PLA;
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
    uint8_t *d = g_pla ? read_file_pla(c, path, &n) : open_romfs() ? read_file(c, h, &n) : NULL;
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
// Arceus' (bin/pokemon/table/poke_resource_table.trpmcatalog, the same table, its .trmdl paths whole: "bin/pokemon/pm0448/
// pm0448_00_00/mdl/pm0448_00_00.trmdl"): vr_model_stem gives either game's.
int vr_model_stem(int species, int form, char *out, size_t outn) {
    bool pla = vr_api->title_id() == TITLE_PLA;
    const char *const k_cat = pla ? "bin/pokemon/table/poke_resource_table.trpmcatalog" : "ik_pokemon/catalog/catalog/poke_resource_table.trpmcatalog";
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
    snprintf(out, outn, "%s%.*s", pla ? "" : "ik_pokemon/data/", (int)(len - 6), (const char *)d + s + 4);
    return 1;
}
