// The game's own ball models (Legends: Arceus: romfs bin/chara/data/item/item_1NN - the Hisuian balls, item_100 the Poke
// Ball ... in the order of their item ids), read from its RomFS (romfs.c vr_game_file): the mesh (.trmsh: shapes, their vertex
// layout; .trmbf: the buffers - Trinity FlatBuffers, as Legends Studio's meshio reads them) and the color texture
// (_obj_alb.bntx, BC7 sRGB; draw.c uploads it). Only what drawing needs: positions, normals, the first UVs, indices.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vrmod.h"

typedef struct { const uint8_t *b; size_t n; } Fb;
static uint32_t u32(Fb f, size_t at) { uint32_t v = 0; if (at + 4 <= f.n) memcpy(&v, f.b + at, 4); return v; }
static uint16_t u16(Fb f, size_t at) { uint16_t v = 0; if (at + 2 <= f.n) memcpy(&v, f.b + at, 2); return v; }
static size_t fb_root(Fb f) { return f.n >= 4 ? u32(f, 0) : 0; }
static size_t fb_field(Fb f, size_t t, int i) {  // (0: absent)
    if (!t || t + 4 > f.n) return 0;
    int32_t so;
    memcpy(&so, f.b + t, 4);
    size_t vt = (size_t)((int64_t)t - so);
    if (vt + 4 > f.n) return 0;
    uint16_t vsz = u16(f, vt);
    if ((size_t)(4 + 2 * i) + 2 > vsz) return 0;
    uint16_t o = u16(f, vt + 4 + 2 * (size_t)i);
    return o ? t + o : 0;
}
static size_t fb_deref(Fb f, size_t p) { return p ? p + u32(f, p) : 0; }  // (a table / vector / string field)
static uint32_t fb_scalar(Fb f, size_t t, int i, uint32_t def) { size_t p = fb_field(f, t, i); return p ? u32(f, p) : def; }
static uint32_t fb_vec(Fb f, size_t t, int i, size_t *first) {  // (the count; *first: element 0)
    size_t v = fb_deref(f, fb_field(f, t, i));
    if (!v || v + 4 > f.n) return 0;
    *first = v + 4;
    return u32(f, v);
}
static size_t fb_vec_table(Fb f, size_t first, uint32_t k) { return fb_deref(f, first + 4 * (size_t)k); }

static float half(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? 0.0f : ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}
static void attr(uint32_t fmt, const uint8_t *p, float o[4]) {  // (Trinity vertex formats - meshio.cpp attr_decode)
    o[0] = o[1] = o[2] = o[3] = 0;
    switch (fmt) {
    case 20: for (int i = 0; i < 4; i++) o[i] = p[i] / 255.0f; break;
    case 39: for (int i = 0; i < 4; i++) { uint16_t v; memcpy(&v, p + 2 * i, 2); o[i] = v / 65535.0f; } break;
    case 43: for (int i = 0; i < 4; i++) { uint16_t v; memcpy(&v, p + 2 * i, 2); o[i] = half(v); } break;
    case 48: memcpy(o, p, 8); break;
    case 51: memcpy(o, p, 12); break;
    case 54: memcpy(o, p, 16); break;
    }
}
static int attr_size(uint32_t fmt) {
    switch (fmt) {
    case 20: case 22: return 4;
    case 39: case 41: case 43: case 48: return 8;
    case 51: return 12;
    case 54: return 16;
    default: return 0;
    }
}

// A ball's mesh from its .trmsh and .trmbf bytes: interleaved position, normal, uv (8 floats a vertex) and 32-bit
// indices; false: not read
bool vr_ball_mesh_mem(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **verts, uint32_t *nv, uint32_t **idx, uint32_t *ni) {
    *verts = NULL, *idx = NULL, *nv = *ni = 0;
    if (!msh || !mbf) return false;
    Fb m = {msh, mn}, bf = {mbf, bn};
    size_t sh0 = 0, bu0 = 0;
    uint32_t nsh = fb_vec(m, fb_root(m), 1, &sh0), nbu = fb_vec(bf, fb_root(bf), 1, &bu0);
    size_t capv = 0, capi = 0;
    bool ok = nsh > 0 && nbu >= nsh;
    for (uint32_t s = 0; ok && s < nsh; s++) {
        size_t sh = fb_vec_table(m, sh0, s), bu = fb_vec_table(bf, bu0, s), lay0 = 0, at0 = 0, st0 = 0, ib0 = 0, vb0 = 0;
        uint32_t itype = fb_scalar(m, sh, 2, 1);
        if (fb_vec(m, sh, 3, &lay0) < 1) { ok = false; break; }
        size_t lay = fb_vec_table(m, lay0, 0);
        uint32_t nat = fb_vec(m, lay, 0, &at0), nst = fb_vec(m, lay, 1, &st0);
        uint32_t nib = fb_vec(bf, bu, 0, &ib0), nvb = fb_vec(bf, bu, 1, &vb0);
        if (!nat || !nst || !nib || nvb < nst || nst > 4) { ok = false; break; }
        const uint8_t *stream[4];
        uint32_t stride[4], slen[4], count = UINT32_MAX;
        for (uint32_t k = 0; k < nst; k++) {
            stride[k] = fb_scalar(m, fb_vec_table(m, st0, k), 0, 0);
            size_t d0 = 0;
            slen[k] = fb_vec(bf, fb_vec_table(bf, vb0, k), 0, &d0);
            stream[k] = mbf + d0;
            if (!stride[k] || d0 + slen[k] > bn) { ok = false; break; }
            if (slen[k] / stride[k] < count) count = slen[k] / stride[k];
        }
        if (!ok) break;
        int want[3] = {-1, -1, -1};  // (position, normal, uv0)
        uint32_t af[3], ao[3], as[3];
        for (uint32_t a = 0; a < nat; a++) {
            size_t t = fb_vec_table(m, at0, a);
            uint32_t kind = fb_scalar(m, t, 1, 0), layer = fb_scalar(m, t, 2, 0);
            int w = kind == 1 ? 0 : kind == 2 ? 1 : kind == 6 && layer == 0 ? 2 : -1;
            if (w < 0 || want[w] >= 0) continue;
            want[w] = (int)a, af[w] = fb_scalar(m, t, 3, 0), ao[w] = fb_scalar(m, t, 4, 0), as[w] = fb_scalar(m, t, 0, 0);
            if (as[w] >= nst || ao[w] + (uint32_t)attr_size(af[w]) > stride[as[w]]) { ok = false; break; }
        }
        if (!ok || want[0] < 0) { ok = false; break; }
        size_t i0 = 0;
        uint32_t ilen = fb_vec(bf, fb_vec_table(bf, ib0, 0), 0, &i0);
        int isz = itype == 0 ? 1 : itype == 2 ? 4 : 2;
        if (i0 + ilen > bn) { ok = false; break; }
        uint32_t base = *nv, add = count, addi = ilen / (uint32_t)isz;
        if (*nv + add > capv) capv = (*nv + add) * 2, *verts = realloc(*verts, capv * 8 * sizeof(float));
        if (*ni + addi > capi) capi = (*ni + addi) * 2, *idx = realloc(*idx, capi * sizeof(uint32_t));
        for (uint32_t v = 0; v < count; v++) {
            float *o = *verts + (size_t)(base + v) * 8, t4[4];
            attr(af[0], stream[as[0]] + (size_t)v * stride[as[0]] + ao[0], t4), o[0] = t4[0], o[1] = t4[1], o[2] = t4[2];
            if (want[1] >= 0) attr(af[1], stream[as[1]] + (size_t)v * stride[as[1]] + ao[1], t4); else t4[0] = 0, t4[1] = 1, t4[2] = 0;
            o[3] = t4[0], o[4] = t4[1], o[5] = t4[2];
            if (want[2] >= 0) attr(af[2], stream[as[2]] + (size_t)v * stride[as[2]] + ao[2], t4); else t4[0] = t4[1] = 0;
            o[6] = t4[0], o[7] = t4[1];
        }
        const uint8_t *ib = mbf + i0;
        for (uint32_t i = 0; i < addi; i++) {
            uint32_t x = 0;
            if (isz == 1) x = ib[i];
            else if (isz == 2) { uint16_t y; memcpy(&y, ib + 2 * i, 2); x = y; }
            else memcpy(&x, ib + 4 * i, 4);
            (*idx)[*ni + i] = base + (x < count ? x : 0);
        }
        *nv += add, *ni += addi;
    }
    if (!ok || !*nv || !*ni) { free(*verts), free(*idx); *verts = NULL, *idx = NULL, *nv = *ni = 0; return false; }
    return true;
}
// ... from <dir>/<name>.trmsh / .trmbf (Arceus': dir a path in its RomFS)
bool vr_ball_mesh(const char *dir, const char *name, float **verts, uint32_t *nv, uint32_t **idx, uint32_t *ni) {
    char p[1200];
    size_t mn = 0, bn = 0;
    snprintf(p, sizeof p, "%s/%s.trmsh", dir, name);
    uint8_t *msh = vr_game_file(p, &mn);
    snprintf(p, sizeof p, "%s/%s.trmbf", dir, name);
    uint8_t *mbf = vr_game_file(p, &bn);
    bool ok = vr_ball_mesh_mem(msh, mn, mbf, bn, verts, nv, idx, ni);
    free(msh), free(mbf);
    return ok;
}
// A material file's (.trmtr) first material's color texture: the file name of the texture whose name has "BaseColor"
// (Legends Studio's material.cpp: materials vec 1, each its textures vec 2 of {0 name, 1 file}); false: none
bool vr_material_albedo(const uint8_t *mtr, size_t n, char *out, size_t outn) {
    Fb m = {mtr, n};
    size_t m0 = 0, t0 = 0;
    if (!fb_vec(m, fb_root(m), 1, &m0)) return false;
    size_t mt = fb_vec_table(m, m0, 0);
    uint32_t nt = fb_vec(m, mt, 2, &t0);
    for (uint32_t k = 0; k < nt; k++) {
        size_t t = fb_vec_table(m, t0, k), s0 = fb_deref(m, fb_field(m, t, 0)), s1 = fb_deref(m, fb_field(m, t, 1));
        if (!s0 || !s1) continue;
        uint32_t l0 = u32(m, s0), l1 = u32(m, s1);
        if (s0 + 4 + l0 > n || s1 + 4 + l1 > n || l1 + 1 > outn) continue;
        char name[96];
        snprintf(name, sizeof name, "%.*s", (int)(l0 < 95 ? l0 : 95), (const char *)mtr + s0 + 4);
        if (!strstr(name, "BaseColor")) continue;
        memcpy(out, mtr + s1 + 4, l1), out[l1] = 0;
        return true;
    }
    return false;
}

// ---- BC7 decoding (all eight modes; as Legends Studio's texture.cpp): the paint streak's color comes from the icon
typedef struct { const uint8_t *b; int pos; } Bits;
static uint32_t bits_get(Bits *r, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++, r->pos++) v |= (uint32_t)((r->b[r->pos >> 3] >> (r->pos & 7)) & 1) << i;
    return v;
}
static const uint16_t part2[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
    0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};

static const uint8_t part3[64][16] = {
    {0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2},{0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1},{0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1},{0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2},{0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2},{0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1},{0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1},
    {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2},{0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2},{0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2},{0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2},
    {0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2},{0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2},{0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2},{0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0},
    {0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2},{0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0},{0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2},{0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1},
    {0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2},{0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1},{0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2},{0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0},
    {0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0},{0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2},{0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0},{0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1},
    {0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2},{0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2},{0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1},{0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1},
    {0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2},{0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1},{0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2},{0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0},
    {0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0},{0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0},{0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0},{0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1},
    {0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1},{0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2},{0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1},{0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2},
    {0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1},{0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1},{0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1},{0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1},
    {0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2},{0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1},{0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2},{0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2},
    {0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2},{0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2},{0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2},{0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2},
    {0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2},{0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2},{0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2},{0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2},
    {0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1},{0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2},{0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2},{0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0}};

static const uint8_t anchor2[64] = {15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
                                    15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15};
static const uint8_t anchor3a[64] = {3,3,15,15,8,3,15,15,8,8,6,6,6,5,3,3,3,3,8,15,3,3,6,10,5,8,8,6,8,5,15,15,
                                     8,15,3,5,6,10,8,15,15,3,15,5,15,15,15,15,3,15,5,5,5,8,5,10,5,10,8,13,15,12,3,3};
static const uint8_t anchor3b[64] = {15,8,8,3,15,15,3,8,15,15,15,15,15,15,15,8,15,8,15,3,15,8,15,8,3,15,6,10,15,15,10,8,
                                     15,3,15,10,10,8,9,10,6,15,8,15,3,6,6,8,15,3,15,15,15,15,15,15,15,15,15,15,3,15,15,8};

static const uint8_t w2[4] = {0, 21, 43, 64}, w3[8] = {0, 9, 18, 27, 37, 46, 55, 64},
                     w4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

static int interp(int a, int b, int idx, int bits) {
    const uint8_t *w = bits == 2 ? w2 : bits == 3 ? w3 : w4;
    return (a * (64 - w[idx]) + b * w[idx] + 32) >> 6;
}
void vr_bc7_block(const uint8_t *src, uint8_t out[64]) {
    Bits r = {src, 0};
    int mode = 0;
    while (mode < 8 && !bits_get(&r, 1)) mode++;
    if (mode == 8) { memset(out, 0, 64); return; }
    static const int ns[8] = {3, 2, 3, 2, 1, 1, 1, 2}, pb[8] = {4, 6, 6, 6, 0, 0, 0, 6}, cb[8] = {4, 6, 5, 7, 5, 7, 7, 5},
                     ab[8] = {0, 0, 0, 0, 6, 8, 7, 5}, epb[8] = {1, 0, 0, 1, 0, 0, 1, 1}, spb[8] = {0, 1, 0, 0, 0, 0, 0, 0},
                     ib[8] = {3, 3, 2, 2, 2, 2, 4, 2}, ib2[8] = {0, 0, 0, 0, 3, 2, 0, 0};
    int part = (int)bits_get(&r, pb[mode]), rot = mode == 4 || mode == 5 ? (int)bits_get(&r, 2) : 0, isel = mode == 4 ? (int)bits_get(&r, 1) : 0;
    int n = ns[mode];
    int ep[6][4] = {{0}};
    for (int c = 0; c < 3; c++)
        for (int e = 0; e < n * 2; e++) ep[e][c] = (int)bits_get(&r, cb[mode]);
    for (int e = 0; e < n * 2; e++) ep[e][3] = ab[mode] ? (int)bits_get(&r, ab[mode]) : 255;
    int cbits = cb[mode], abits = ab[mode];
    if (epb[mode]) {
        for (int e = 0; e < n * 2; e++) {
            int p = (int)bits_get(&r, 1);
            for (int c = 0; c < 4; c++) ep[e][c] = ep[e][c] << 1 | p;
        }
        cbits++, abits = abits ? abits + 1 : 0;
    } else if (spb[mode]) {
        for (int s = 0; s < n; s++) {
            int p = (int)bits_get(&r, 1);
            for (int e = s * 2; e < s * 2 + 2; e++)
                for (int c = 0; c < 4; c++) ep[e][c] = ep[e][c] << 1 | p;
        }
        cbits++, abits = abits ? abits + 1 : 0;
    }
    for (int e = 0; e < n * 2; e++) {
        for (int c = 0; c < 3; c++) ep[e][c] = (ep[e][c] << (8 - cbits)) | (ep[e][c] >> (2 * cbits - 8));
        if (abits) ep[e][3] = (ep[e][3] << (8 - abits)) | (ep[e][3] >> (2 * abits - 8));
    }
    int idx[16], idx2[16] = {0}, b1 = ib[mode], b2 = ib2[mode];
    for (int p = 0; p < 16; p++) {
        bool a = p == 0 || (n == 2 && p == anchor2[part]) || (n == 3 && (p == anchor3a[part] || p == anchor3b[part]));
        idx[p] = (int)bits_get(&r, a ? b1 - 1 : b1);
    }
    if (b2)
        for (int p = 0; p < 16; p++) idx2[p] = (int)bits_get(&r, p == 0 ? b2 - 1 : b2);
    for (int p = 0; p < 16; p++) {
        int s = n == 1 ? 0 : n == 2 ? (part2[part] >> p) & 1 : part3[part][p];
        const int *e0 = ep[s * 2], *e1 = ep[s * 2 + 1];
        int px[4];
        if (b2) {
            int ci = isel ? idx2[p] : idx[p], ai = isel ? idx[p] : idx2[p], cbi = isel ? b2 : b1, abi = isel ? b1 : b2;
            for (int c = 0; c < 3; c++) px[c] = interp(e0[c], e1[c], ci, cbi);
            px[3] = interp(e0[3], e1[3], ai, abi);
        } else
            for (int c = 0; c < 4; c++) px[c] = interp(e0[c], e1[c], idx[p], b1);
        if (rot) { int t = px[3]; px[3] = px[rot - 1]; px[rot - 1] = t; }
        for (int c = 0; c < 4; c++) out[p * 4 + c] = (uint8_t)px[c];
    }
}

// The color an icon shows most (BC7 blocks in rows, w x h pixels): its pixels' colors binned coarsely - the background
// (transparent), the outline (near black) and highlights (near white) left out, a saturated color counting a little more
// - the fullest bin's average (sRGB 0..1); false: nothing left to count
bool vr_icon_color(const uint8_t *blocks, uint32_t w, uint32_t h, float out[3]) {
    static float sum[4096][3], cnt[4096];
    memset(sum, 0, sizeof sum), memset(cnt, 0, sizeof cnt);
    uint8_t px[64];
    for (uint32_t by = 0; by < h / 4; by++)
        for (uint32_t bx = 0; bx < w / 4; bx++) {
            vr_bc7_block(blocks + ((size_t)by * (w / 4) + bx) * 16, px);
            for (int p = 0; p < 16; p++) {
                const uint8_t *c = px + 4 * p;
                if (c[3] < 160) continue;
                int mx = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
                int mn = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : (c[1] < c[2] ? c[1] : c[2]);
                float v = mx / 255.0f, sat = mx ? (float)(mx - mn) / mx : 0;
                if (v < 0.22f || (v > 0.88f && sat < 0.12f)) continue;
                int bin = (c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4);
                float wgt = 1.0f + sat;
                cnt[bin] += wgt, sum[bin][0] += c[0] * wgt, sum[bin][1] += c[1] * wgt, sum[bin][2] += c[2] * wgt;
            }
        }
    int best = -1;
    for (int i = 0; i < 4096; i++) {  // (a bin with its neighbors: shades of one color together)
        if (!cnt[i]) continue;
        if (best < 0 || cnt[i] > cnt[best]) best = i;
    }
    if (best < 0) return false;
    // (the neighbors of the fullest bin join it - one color's shades split across bins)
    float s[3] = {0, 0, 0}, n = 0;
    int r0 = best >> 8, g0 = (best >> 4) & 15, b0 = best & 15;
    for (int dr = -1; dr <= 1; dr++)
        for (int dg = -1; dg <= 1; dg++)
            for (int db = -1; db <= 1; db++) {
                int r = r0 + dr, g = g0 + dg, b = b0 + db;
                if (r < 0 || g < 0 || b < 0 || r > 15 || g > 15 || b > 15) continue;
                int i = r << 8 | g << 4 | b;
                n += cnt[i], s[0] += sum[i][0], s[1] += sum[i][1], s[2] += sum[i][2];
            }
    for (int k = 0; k < 3; k++) out[k] = s[k] / n / 255.0f;
    return true;
}

// ---- skinned meshes (collide.c: a Pokémon's shape from its own mesh)
// a .trmdl's first mesh (LOD 0) file name, a .trmsh's buffer file name: field `field` of the root (a vector of tables
// whose field 0 is the name, or a string); false: not there
bool vr_trmdl_mesh(const uint8_t *mdl, size_t n, char *out, size_t outn) {
    Fb m = {mdl, n};
    size_t first = 0;
    if (!mdl || fb_vec(m, fb_root(m), 1, &first) < 1) return false;
    size_t t = fb_vec_table(m, first, 0), s = fb_deref(m, fb_field(m, t, 0));
    uint32_t l = s ? u32(m, s) : 0;
    if (!s || !l || s + 4 + l > n || l >= outn) return false;
    memcpy(out, mdl + s + 4, l), out[l] = 0;
    return true;
}
bool vr_trmsh_buffer(const uint8_t *msh, size_t n, char *out, size_t outn) {
    Fb m = {msh, n};
    size_t s = msh ? fb_deref(m, fb_field(m, fb_root(m), 2)) : 0;
    uint32_t l = s ? u32(m, s) : 0;
    if (!s || !l || s + 4 + l > n || l >= outn) return false;
    memcpy(out, msh + s + 4, l), out[l] = 0;
    return true;
}
// Every shape's vertices: positions (3 floats), the 4 joints (palette slots) and their 4 weights - malloc'd; false: none
// (and, with tag, each vertex's shape: bits 0-5 its index (to 63), bit 6 a belt's by its name - "belt", "band", "obi",
// "sash" -, bit 7 one hidden by others - "hide_" -; VR_TAG_* in vrmod.h)
bool vr_skin_mesh_mem(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **pos, uint8_t **jnt, float **wt, uint32_t *nv) {
    return vr_skin_mesh_tagged(msh, mn, mbf, bn, pos, jnt, wt, NULL, nv);
}
static uint8_t shape_tag(Fb m, size_t sh) {
    size_t s = fb_deref(m, fb_field(m, sh, 0));
    uint32_t l = s ? u32(m, s) : 0;
    char nm[96];
    if (!s || !l || s + 4 + l > m.n) return 0;
    if (l >= sizeof nm) l = sizeof nm - 1;
    memcpy(nm, m.b + s + 4, l), nm[l] = 0;
    for (char *c = nm; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
    if (strstr(nm, "hide_")) return VR_TAG_HIDDEN;
    return strstr(nm, "belt") || strstr(nm, "band") || strstr(nm, "obi") || strstr(nm, "sash") ? VR_TAG_BELT : 0;
}
bool vr_skin_mesh_tagged(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **pos, uint8_t **jnt, float **wt, uint8_t **tag,
                         uint32_t *nv) {
    *pos = NULL, *jnt = NULL, *wt = NULL, *nv = 0;
    if (tag) *tag = NULL;
    if (!msh || !mbf) return false;
    Fb m = {msh, mn}, bf = {mbf, bn};
    size_t sh0 = 0, bu0 = 0;
    uint32_t nsh = fb_vec(m, fb_root(m), 1, &sh0), nbu = fb_vec(bf, fb_root(bf), 1, &bu0), cap = 0;
    for (uint32_t s = 0; s < nsh && s < nbu; s++) {
        size_t sh = fb_vec_table(m, sh0, s), bu = fb_vec_table(bf, bu0, s), lay0 = 0, at0 = 0, st0 = 0, vb0 = 0;
        if (fb_vec(m, sh, 3, &lay0) < 1) continue;
        size_t lay = fb_vec_table(m, lay0, 0);
        uint32_t nat = fb_vec(m, lay, 0, &at0), nst = fb_vec(m, lay, 1, &st0), nvb = fb_vec(bf, bu, 1, &vb0);
        if (!nat || !nst || nvb < nst || nst > 4) continue;
        const uint8_t *stream[4];
        uint32_t stride[4], count = UINT32_MAX;
        bool ok = true;
        for (uint32_t k = 0; k < nst && ok; k++) {
            stride[k] = fb_scalar(m, fb_vec_table(m, st0, k), 0, 0);
            size_t d0 = 0;
            uint32_t sl = fb_vec(bf, fb_vec_table(bf, vb0, k), 0, &d0);
            stream[k] = mbf + d0;
            if (!stride[k] || d0 + sl > bn) ok = false;
            else if (sl / stride[k] < count) count = sl / stride[k];
        }
        int want[3] = {-1, -1, -1};  // (position, blend indices, blend weights)
        uint32_t af[3] = {0}, ao[3] = {0}, as[3] = {0};
        for (uint32_t a = 0; a < nat && ok; a++) {
            size_t t = fb_vec_table(m, at0, a);
            uint32_t kind = fb_scalar(m, t, 1, 0), layer = fb_scalar(m, t, 2, 0);
            int w = kind == 1 ? 0 : kind == 7 ? 1 : kind == 8 ? 2 : -1;
            if (w < 0 || layer != 0 || want[w] >= 0) continue;
            want[w] = (int)a, af[w] = fb_scalar(m, t, 3, 0), ao[w] = fb_scalar(m, t, 4, 0), as[w] = fb_scalar(m, t, 0, 0);
            if (as[w] >= nst || ao[w] + (uint32_t)(attr_size(af[w]) ? attr_size(af[w]) : 99) > stride[as[w]]) ok = false;
        }
        if (!ok || want[0] < 0 || want[1] < 0 || want[2] < 0 || count == UINT32_MAX || !count) continue;
        if (*nv + count > cap) {
            cap = (*nv + count) * 2;
            *pos = realloc(*pos, (size_t)cap * 12), *jnt = realloc(*jnt, (size_t)cap * 4), *wt = realloc(*wt, (size_t)cap * 16);
            if (tag) *tag = realloc(*tag, cap);
        }
        if (tag) memset(*tag + *nv, shape_tag(m, sh) | (s < VR_TAG_SHAPE ? s : VR_TAG_SHAPE), count);
        for (uint32_t v = 0; v < count; v++) {
            float t4[4];
            uint32_t i = *nv + v;
            attr(af[0], stream[as[0]] + (size_t)v * stride[as[0]] + ao[0], t4);
            memcpy(*pos + 3 * (size_t)i, t4, 12);
            const uint8_t *jp = stream[as[1]] + (size_t)v * stride[as[1]] + ao[1];
            for (int c = 0; c < 4; c++) {
                uint16_t j16;
                if (af[1] == 41 || af[1] == 39) memcpy(&j16, jp + 2 * c, 2); else j16 = jp[c];
                (*jnt)[4 * (size_t)i + c] = (uint8_t)(j16 > 255 ? 255 : j16);
            }
            attr(af[2], stream[as[2]] + (size_t)v * stride[as[2]] + ao[2], t4);
            memcpy(*wt + 4 * (size_t)i, t4, 16);
        }
        *nv += count;
    }
    if (!*nv) {
        free(*pos), free(*jnt), free(*wt), *pos = NULL, *jnt = NULL, *wt = NULL;
        if (tag) free(*tag), *tag = NULL;
        return false;
    }
    return true;
}
