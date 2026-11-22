// The outfit the player is wearing - the save's dress-up as the game keeps it live - and its body-shaped parts' meshes
// (the lower, upper and one-piece clothes): body.c sizes the belt band from their vertices round the hips.
//
// Legends Z-A: the save's dress-up is a static registration in main's data ({u64 id, its type 0x7003d5a888, the object});
// the object (its +0x10 points back at the slot) holds at +0x18 the 13 worn parts' variants - FNV-1a 64 hashes of names
// like "p1_drs0001_00_trenchcoat_normal_r00_c00" - in the order base acc bag eyw ftw glv hdw hrs lgw drs face lwb upb (as
// the recomp's Link Play dress-up work found it, 2026-11-16). The slot moves from run to run: found by its type, once.
// A body-shaped part's variant is named in its .ccdatam (ik_chara/savm_pc/p2_<kind>/p2_<kind>.ccdatam: for each variant
// its .ccdata, then its name; only the p2_ - female - names: the male's are the same with p1_, its .ccdata the p1_ one),
// the .ccdata names its model (../../model_pc/<item>/<item id>.trmdl), the model its mesh, the mesh its buffer.
//
// Legends: Arceus: the save's dress-up data (x0 of 0x700101b7c0 when the field player asks it for slot 11 - its caller
// 0x7001c5a268; the recomp's Arceus multiplayer work, 2026-11-18) holds at +0x68 the 12 worn items - FNV-1a 64 of names in
// bin/chara/table/dressup_table_p1.bin / _p2.bin ("p1_drs0008_00_casual_original": body, kind + number, variant, item,
// colour). The model is the name's first four parts: bin/chara/data/pc/<body>/model/<dress | tops | bottoms>/<model>/
// <model>.trmdl, packed in bin/archive/chara/data/pc/<body>/model/<kind's folder>/<model>.gfpak (romfs.c reads it).
//
// All read through romfs.c (a file a frame, on a game thread); asked for again whenever the worn items change.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

#include "vrmod.h"

#define TITLE_ZA 0x0100F43008C44000ull
#define TITLE_PLA 0x01001F5010DFA000ull
#define ZA_DRESS_TYPE 0x7003d5a888ull
#define PLA_SAVE_DRESS 0x700101b7c0ull
#define PLA_SAVE_DRESS_LR 0x7001c5a268ull
#define FNV_EMPTY 0xcbf29ce484222645ull

static bool g_on, g_pla;
static volatile uint64_t g_pla_dress;  // (Arceus: the save's dress-up data)

static bool rd(uint64_t a, void *o, size_t n) {  // (a read that can't fault)
    if (a < 0x10000) return false;
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static uint64_t fnv(const char *s) { return vr_fnv64(s, strlen(s)); }

static int save_dress_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t x0 = ((uint64_t *)c)[0], lr = ((uint64_t *)c)[30];
    if (lr == PLA_SAVE_DRESS_LR && x0 > 0x10000 && g_pla_dress != x0) {
        g_pla_dress = x0;
        VLOG("outfit: the save's dress-up %llx\n", (unsigned long long)x0);
    }
    return 0;
}

// Z-A: the save dress-up's registration slot, looked up by its type in main's data (a 36 MB scan; once, and again at most
// every 5 s while it isn't found - 6 times at most: another game build has it elsewhere)
static uint64_t za_slot(void) {
    static uint64_t slot, tried;
    static int tries;
    uint64_t t = 0;
    if (slot && rd(slot + 8, &t, 8) && t == ZA_DRESS_TYPE) return slot;
    slot = 0;
    if (tries >= 6 || (tried && vr_present_count - tried < 300)) return 0;
    tried = vr_present_count ? vr_present_count : 1;
    if (++tries == 6) VLOG("outfit: the save's dress-up not found in this game build - the belt goes by the skeleton\n");
    static uint64_t buf[1 << 14];
    for (uint64_t a = 0x7003e00000ull; a < 0x700617b000ull && !slot; a += sizeof buf) {
        if (!rd(a, buf, sizeof buf)) continue;
        for (size_t k = 1; k + 1 < sizeof buf / 8 && !slot; k++) {
            if (buf[k] != ZA_DRESS_TYPE) continue;
            uint64_t back = 0;
            if (rd(buf[k + 1] + 0x10, &back, 8) && back == a + (k - 1) * 8) slot = back;
        }
    }
    if (slot) VLOG("outfit: the save's dress-up registration %llx\n", (unsigned long long)slot);
    return slot;
}

// The worn items now (Z-A 13 part variants, Arceus 12 items); 0: not known
static int worn(uint64_t h[13]) {
    if (g_pla) {
        uint64_t d = g_pla_dress;
        return d && rd(d + 0x68, h, 96) ? 12 : 0;
    }
    uint64_t slot = za_slot(), o = 0, back = 0;
    if (!slot || !rd(slot + 0x10, &o, 8) || !rd(o + 0x10, &back, 8) || back != slot || !rd(o + 0x18, h, 104)) return 0;
    static uint64_t base;
    if (!base) base = fnv("p0_base");
    return h[0] == base ? 13 : 0;  // (one body: p0_base)
}

// ---- the parts' files
typedef struct {
    uint64_t hash;
    int st;            // (0 the name, 1 the .ccdata (Z-A), 2 the model, 3 the mesh, 4 the buffer, 5 read, -1 not used)
    char kind[4];      // (Z-A drs / lwb / upb; Arceus drs / tps / btm)
    char name[96];     // (its variant / item)
    char ccd[160], mdl[160], msh[160], mbf[160];
    float *pos, *wt;
    uint8_t *jnt, *tag;
    uint32_t nv;
} Part;
#define NPART 12
static struct {
    uint64_t sig;  // (the worn items' hash: 0 none yet)
    Part p[NPART];
    int np;
    bool ready, named;
    uint64_t gen;
    float *pos, *wt;  // (all the parts' vertices together, once all are read)
    uint8_t *jnt, *tag;
    uint32_t nv;
    char desc[256];
} g;

static void part_free(Part *p) { free(p->pos), free(p->wt), free(p->jnt), free(p->tag), p->pos = p->wt = NULL, p->jnt = p->tag = NULL, p->nv = 0; }

static void dir_join(char *out, size_t n, const char *of, const char *rel) {  // (rel against of's folder, "../" resolved)
    char b[320];
    const char *sl = strrchr(of, '/');
    snprintf(b, sizeof b, "%.*s%s", sl ? (int)(sl - of + 1) : 0, of, rel);
    char *seg[32];
    int ns = 0;
    for (char *s = strtok(b, "/"); s && ns < 32; s = strtok(NULL, "/")) {
        if (!strcmp(s, "..")) { if (ns) ns--; }
        else if (strcmp(s, ".")) seg[ns++] = s;
    }
    size_t w = 0;
    out[0] = 0;
    for (int i = 0; i < ns && w < n; i++) w += (size_t)snprintf(out + w, n - w, "%s%s", i ? "/" : "", seg[i]);
}

// the printable runs (4 or more) of a file in turn: f(s, len, prev, prevlen, u) - FlatBuffers' strings, as Studio's strings_in
typedef bool (*StrFn)(const char *s, size_t n, const char *prev, size_t pn, void *u);
static void strings_of(const uint8_t *d, size_t n, StrFn f, void *u) {
    const char *prev = "";
    size_t pn = 0;
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && d[j] >= 0x20 && d[j] < 0x7f) j++;
        if (j - i >= 4) {
            if (f((const char *)d + i, j - i, prev, pn, u)) return;
            prev = (const char *)d + i, pn = j - i;
        }
        i = j + 1;
    }
}
static uint64_t fnvn(const char *s, size_t n) { return vr_fnv64(s, n); }

// Z-A: the variant in its kind's .ccdatam (the p2_ names; a p1_ hash matches the same name with p1_)
typedef struct { Part *p; const char *ccdatam; bool found; } ZaFind;
static bool za_find(const char *s, size_t n, const char *prev, size_t pn, void *u) {
    ZaFind *f = u;
    if (n < 8 || n >= sizeof f->p->name || memcmp(s, "p2_", 3) || pn < 8 || memcmp(prev + pn - 7, ".ccdata", 7)) return false;
    char nm[96];
    memcpy(nm, s, n), nm[n] = 0;
    bool p1 = false;
    if (fnvn(nm, n) != f->p->hash) {
        nm[1] = '1';
        if (fnvn(nm, n) != f->p->hash) return false;
        p1 = true;
    }
    snprintf(f->p->name, sizeof f->p->name, "%s", nm);
    char rel[160];
    snprintf(rel, sizeof rel, "%.*s", (int)(pn < sizeof rel ? pn : sizeof rel - 1), prev);
    if (p1)  // (the male's .ccdata: its folder and file named p1_)
        for (char *q = rel; (q = strstr(q, "p2_")); q += 3) q[1] = '1';
    dir_join(f->p->ccd, sizeof f->p->ccd, f->ccdatam, rel);
    f->found = true;
    return true;
}
static bool za_model(const char *s, size_t n, const char *prev, size_t pn, void *u) {
    (void)prev, (void)pn;
    Part *p = u;
    if (n < 7 || n >= 150 || memcmp(s + n - 6, ".trmdl", 6)) return false;
    char rel[160];
    memcpy(rel, s, n), rel[n] = 0;
    if (!strstr(rel, "/model_pc/")) return false;  // (not the shared body, model_pc_base)
    dir_join(p->mdl, sizeof p->mdl, p->ccd, rel);
    return true;
}
// Arceus: the items in the dress-up tables (every part's name in one pass of each)
static bool pla_find(const char *s, size_t n, const char *prev, size_t pn, void *u) {
    (void)prev, (void)pn, (void)u;
    if (n < 8 || n >= sizeof g.p[0].name || s[0] != 'p' || (s[1] != '1' && s[1] != '2') || s[2] != '_') return false;
    uint64_t h = fnvn(s, n);
    for (int k = 0; k < g.np; k++)
        if (g.p[k].hash == h && !g.p[k].name[0]) memcpy(g.p[k].name, s, n), g.p[k].name[n] = 0;
    return false;
}
// (false: the tables not read yet; then each part's name known - its kind; anything but clothes - dress, tops, bottoms -
// left out)
static bool pla_names(void) {
    static const char *const tab[2] = {"bin/chara/table/dressup_table_p1.bin", "bin/chara/table/dressup_table_p2.bin"};
    size_t n[2] = {0, 0};
    const uint8_t *d[2] = {vr_romfs_get(tab[0], &n[0]), vr_romfs_get(tab[1], &n[1])};
    if (!d[0] || !d[1]) {
        if (vr_romfs_failed(tab[0]) || vr_romfs_failed(tab[1])) { for (int k = 0; k < g.np; k++) g.p[k].st = -1; return true; }
        return false;
    }
    for (int t = 0; t < 2; t++) strings_of(d[t], n[t], pla_find, NULL);
    for (int k = 0; k < g.np; k++) {
        Part *p = &g.p[k];
        snprintf(p->kind, sizeof p->kind, "%.3s", p->name[0] ? p->name + 3 : "");
        if (!p->name[0] || (strcmp(p->kind, "drs") && strcmp(p->kind, "tps") && strcmp(p->kind, "btm"))) p->st = -1;
    }
    return true;
}

// one step of a part's files (false: nothing more this frame)
static bool part_step(Part *p) {
    size_t n = 0;
    const uint8_t *d;
    switch (p->st) {
    case 0:
        if (g_pla) {  // (the names: pla_names, for all the parts at once)
            if (!p->name[0]) return false;
            // (the model: the name's first four parts - p1_drs0008_00_casual of p1_drs0008_00_casual_original)
            char m[40];
            int us = 0;
            size_t k = 0;
            for (; p->name[k] && k < sizeof m - 1; k++) { if (p->name[k] == '_' && ++us == 4) break; m[k] = p->name[k]; }
            m[k] = 0;
            const char *dir = !strncmp(p->kind, "drs", 3) ? "dress" : !strncmp(p->kind, "tps", 3) ? "tops" : "bottoms";
            snprintf(p->mdl, sizeof p->mdl, "bin/chara/data/pc/%.2s/model/%s/%s/%s.trmdl", p->name, dir, m, m);
            p->st = 2;
            return true;
        } else {
            char cm[96];
            snprintf(cm, sizeof cm, "ik_chara/savm_pc/p2_%s/p2_%s.ccdatam", p->kind, p->kind);
            if (!(d = vr_romfs_get(cm, &n))) { if (vr_romfs_failed(cm)) p->st = -1; return false; }
            ZaFind f = {p, cm, false};
            strings_of(d, n, za_find, &f);
            if (!f.found) { p->st = -1; VLOG("outfit: %s %016llx not in %s\n", p->kind, (unsigned long long)p->hash, cm); return false; }
            if (strstr(p->name, "9999")) { p->st = -1; return false; }  // (none worn)
            p->st = 1;
            return true;
        }
    case 1:
        if (!(d = vr_romfs_get(p->ccd, &n))) { if (vr_romfs_failed(p->ccd)) p->st = -1, VLOG("outfit: %s not read\n", p->ccd); return false; }
        strings_of(d, n, za_model, p);
        vr_romfs_drop(p->ccd);
        if (!p->mdl[0]) { p->st = -1; VLOG("outfit: %s names no model\n", p->ccd); return false; }
        p->st = 2;
        return true;
    case 2: {
        if (!(d = vr_romfs_get(p->mdl, &n))) { if (vr_romfs_failed(p->mdl)) p->st = -1, VLOG("outfit: %s not read\n", p->mdl); return false; }
        char nm[96];
        bool ok = vr_trmdl_mesh(d, n, nm, sizeof nm);
        vr_romfs_drop(p->mdl);
        if (!ok) { p->st = -1; VLOG("outfit: %s names no mesh\n", p->mdl); return false; }
        dir_join(p->msh, sizeof p->msh, p->mdl, nm);
        p->st = 3;
        return true;
    }
    case 3: {
        if (!(d = vr_romfs_get(p->msh, &n))) { if (vr_romfs_failed(p->msh)) p->st = -1, VLOG("outfit: %s not read\n", p->msh); return false; }
        char nm[96];
        if (!vr_trmsh_buffer(d, n, nm, sizeof nm)) { p->st = -1, vr_romfs_drop(p->msh); VLOG("outfit: %s names no buffer\n", p->msh); return false; }
        dir_join(p->mbf, sizeof p->mbf, p->msh, nm);
        p->st = 4;
        return true;
    }
    case 4: {
        size_t mn = 0;
        const uint8_t *m = vr_romfs_get(p->msh, &mn), *b = vr_romfs_get(p->mbf, &n);
        if (!m || !b) {
            if (vr_romfs_failed(p->msh) || vr_romfs_failed(p->mbf)) p->st = -1, VLOG("outfit: %s / its buffer not read\n", p->msh);
            return false;
        }
        p->st = vr_skin_mesh_tagged(m, mn, b, n, &p->pos, &p->jnt, &p->wt, &p->tag, &p->nv) ? 5 : -1;
        vr_romfs_drop(p->msh), vr_romfs_drop(p->mbf);
        if (p->st < 0) VLOG("outfit: %s has no skinned vertices\n", p->msh);
        return false;
    }
    }
    return false;
}

// The worn body-shaped parts' vertices, as modelled (the bind pose, model space): positions (3 floats), their 4 joints
// (palette slots) and weights. *gen: changes with the outfit (and each time they are read). false: not known / not read yet
// / none of them readable (the belt then goes by the skeleton). Called from body.c's palette hook (one thread at a time).
bool vr_outfit_mesh(uint64_t *gen, const float **pos, const uint8_t **jnt, const float **wt, const uint8_t **tag, uint32_t *nv,
                    const char **desc) {
    if (!g_on) return false;
    uint64_t h[13];
    int nw = worn(h);
    if (!nw) return false;
    // (the body-shaped items: Z-A drs 9, lwb 11, upb 12; Arceus: all 12, told by their names)
    static const int za_slot_of[3] = {9, 11, 12};
    int ns = g_pla ? 12 : 3;
    uint64_t sig = 0x9e3779b97f4a7c15ull;
    for (int k = 0; k < ns; k++) sig = (sig ^ h[g_pla ? k : za_slot_of[k]]) * 0x100000001b3ull;
    if (sig != g.sig) {
        for (int k = 0; k < g.np; k++) part_free(&g.p[k]);
        free(g.pos), free(g.jnt), free(g.wt), free(g.tag), g.pos = g.wt = NULL, g.jnt = g.tag = NULL, g.nv = 0;
        memset(g.p, 0, sizeof g.p), g.np = 0, g.ready = g.named = false, g.sig = sig, g.desc[0] = 0;
        static const char *const za_kind[3] = {"drs", "lwb", "upb"};
        for (int k = 0; k < ns; k++) {
            uint64_t x = h[g_pla ? k : za_slot_of[k]];
            if (!x || x == FNV_EMPTY) continue;
            Part *p = &g.p[g.np++];
            p->hash = x;
            snprintf(p->kind, sizeof p->kind, "%s", g_pla ? "" : za_kind[k]);
        }
        VLOG("outfit: the worn items changed (%d to look at): their meshes asked for\n", g.np);
    }
    if (!g.ready) {
        if (g_pla && !g.named) {
            if (!pla_names()) return false;
            g.named = true;
        }
        bool busy = false;
        for (int k = 0; k < g.np; k++) {
            Part *p = &g.p[k];
            for (int i = 0; i < 6 && p->st >= 0 && p->st < 5; i++) {
                if (!part_step(p)) break;
            }
            busy |= p->st >= 0 && p->st < 5;
        }
        if (busy) return false;
        uint32_t tot = 0;
        size_t w = 0;
        for (int k = 0; k < g.np; k++) if (g.p[k].st == 5) tot += g.p[k].nv;
        g.ready = true, g.gen++;
        if (!tot) { VLOG("outfit: no body-shaped part's mesh read (%d asked for): the belt goes by the skeleton\n", g.np); return false; }
        g.pos = malloc((size_t)tot * 12), g.jnt = malloc((size_t)tot * 4), g.wt = malloc((size_t)tot * 16), g.tag = malloc(tot);
        int sbase = 0;  // (the parts' shapes numbered on from each other)
        for (int k = 0; k < g.np; k++) {
            Part *p = &g.p[k];
            if (p->st != 5) continue;
            memcpy(g.pos + 3 * (size_t)g.nv, p->pos, (size_t)p->nv * 12), memcpy(g.jnt + 4 * (size_t)g.nv, p->jnt, (size_t)p->nv * 4);
            memcpy(g.wt + 4 * (size_t)g.nv, p->wt, (size_t)p->nv * 16);
            int top = 0;
            for (uint32_t v = 0; v < p->nv; v++) {
                int sh = sbase + (p->tag[v] & VR_TAG_SHAPE);
                g.tag[g.nv + v] = (uint8_t)((p->tag[v] & ~VR_TAG_SHAPE) | (sh < VR_TAG_SHAPE ? sh : VR_TAG_SHAPE));
                if ((p->tag[v] & VR_TAG_SHAPE) > top) top = p->tag[v] & VR_TAG_SHAPE;
            }
            sbase += top + 1;
            g.nv += p->nv;
            w += (size_t)snprintf(g.desc + w, w < sizeof g.desc ? sizeof g.desc - w : 0, "%s%s (%u)", w ? ", " : "", p->name, p->nv);
            part_free(p);
        }
        VLOG("outfit: worn %s - %u vertices\n", g.desc, g.nv);
    }
    if (!g.nv) return false;
    *gen = g.gen, *pos = g.pos, *jnt = g.jnt, *wt = g.wt, *tag = g.tag, *nv = g.nv, *desc = g.desc;
    return true;
}

void vr_outfit_install(uint64_t title_id) {
    if (title_id != TITLE_ZA && title_id != TITLE_PLA) return;
    const char *e = getenv("LEGENDSVR_BELT_MESH");  // (test: 0 - the belt by the skeleton alone, as before)
    if (e && atoi(e) == 0) { VLOG("outfit: not read (LEGENDSVR_BELT_MESH=0): the belt goes by the skeleton\n"); return; }
    g_pla = title_id == TITLE_PLA, g_on = true;
    if (g_pla) vr_api->register_fnhook(PLA_SAVE_DRESS, save_dress_hook);
}
