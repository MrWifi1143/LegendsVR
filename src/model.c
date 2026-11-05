// The game's own ball models (Legends: Arceus: romfs bin/chara/data/item/item_1NN - the Hisuian balls, item_100 the Poke
// Ball ... in the order of their item ids), read from <game>/extracted/romfs: the mesh (.trmsh: shapes, their vertex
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

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = sz > 0 && sz < (64 << 20) ? malloc((size_t)sz) : NULL;
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) free(b), b = NULL;
    fclose(f);
    *n = b ? (size_t)sz : 0;
    return b;
}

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

// A ball's mesh: interleaved position, normal, uv (8 floats a vertex) and 32-bit indices; false: not there / not read
bool vr_ball_mesh(const char *dir, const char *name, float **verts, uint32_t *nv, uint32_t **idx, uint32_t *ni) {
    char p[1200];
    size_t mn = 0, bn = 0;
    snprintf(p, sizeof p, "%s/%s.trmsh", dir, name);
    uint8_t *msh = read_file(p, &mn);
    snprintf(p, sizeof p, "%s/%s.trmbf", dir, name);
    uint8_t *mbf = read_file(p, &bn);
    *verts = NULL, *idx = NULL, *nv = *ni = 0;
    if (!msh || !mbf) { free(msh), free(mbf); return false; }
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
    free(msh), free(mbf);
    if (!ok || !*nv || !*ni) { free(*verts), free(*idx); *verts = NULL, *idx = NULL, *nv = *ni = 0; return false; }
    return true;
}
