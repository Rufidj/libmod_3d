/*
 * libmod_3d_wldmap.c - A .wld map in memory and the readers of its files. See libmod_3d_wldmap.h.
 *
 * DIV Games Studio 2 "mode 8" maps (little endian), written from the file format; no DIV code:
 *   "wld\x1a\x0d\x0a\x01\x00", int32 size of the EDITOR block, editor block (the editor's own copy of the map; it
 *   can be left half processed after a save, so it is not used), then the COMPILED block the DIV runtime renders,
 *   with natural C alignment:
 *     header  "DAT\0", int16 points, regions, walls, flags
 *     point   uint32 type, int32 x, y, int16 path, link                                   (16 bytes)
 *     region  uint32 type, int16 floor, ceil, below, above, int32 floor_tex, ceil_tex,
 *             char eff[9], int16 fade, tag                                                (36 bytes)
 *     wall    uint32 type, int16 p1, p2, front, back, int32 top_tex, mid_tex, bot_tex,
 *             char eff[9], int16 fade, tex_x, tex_y, mass, tag                            (44 bytes)
 *     flag    int32 x, y, number                                                         (12 bytes)
 *     general char title[24], palette[9], int32 scr_tex, back_tex, char back_eff[9], ... (68 bytes)
 *   The compiled block stores y flipped (FIN_GRID - y); flags are stored as in the editor.
 * The map is kept as the file has it (repeated points and walls included): the loader cleans it up when it builds.
 */
#include "libmod_3d_wldmap.h"
#include "libmod_3d_log.h"
#include "libmod_3d_mem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define WLD_FIN_GRID (32768 - 2560)

static int rd16(const unsigned char *b) { return (int16_t)(b[0] | (b[1] << 8)); }
static int rd32(const unsigned char *b) { return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)); }

/* ---- the map ------------------------------------------------------------- */
#define GROW(arr, n, cap, init) do { if ((n) >= (cap)) { (cap) = (cap) ? (cap) * 2 : (init); \
                                     (arr) = G3D_XREALLOC((arr), (size_t)(cap) * sizeof(*(arr))); } } while (0)

G3DWldMap *g3d_wldmap_new(float texel) {
    G3DWldMap *m = (G3DWldMap *)calloc(1, sizeof(G3DWldMap));
    if (m) m->texel = texel > 0 ? texel : 1.0f / 40.0f;
    return m;
}

void g3d_wldmap_free(G3DWldMap *m) {
    if (!m) return;
    for (int i = 0; i < m->nlayer; i++) {
        G3DWldLayer *l = &m->layer[i];
        free(l->vert); free(l->wall); free(l->sector); free(l->flag); free(l->obj);
    }
    free(m->layer);
    free(m->tex);
    free(m);
}

G3DWldLayer *g3d_wldmap_add_layer(G3DWldMap *m, const char *name, float elevation) {
    GROW(m->layer, m->nlayer, m->caplayer, 4);
    G3DWldLayer *l = &m->layer[m->nlayer++];
    memset(l, 0, sizeof(*l));
    if (name) strncpy(l->name, name, sizeof(l->name) - 1);
    l->elevation = elevation;
    return l;
}

int g3d_wldmap_add_vertex(G3DWldLayer *l, double x, double z) {
    GROW(l->vert, l->nvert, l->capvert, 256);
    l->vert[l->nvert].x = x; l->vert[l->nvert].z = z;
    return l->nvert++;
}
int g3d_wldmap_add_sector(G3DWldLayer *l, const G3DWldSector *s) {
    GROW(l->sector, l->nsector, l->capsector, 64);
    l->sector[l->nsector] = *s;
    return l->nsector++;
}
int g3d_wldmap_add_wall(G3DWldLayer *l, const G3DWldWall *w) {
    GROW(l->wall, l->nwall, l->capwall, 256);
    l->wall[l->nwall] = *w;
    return l->nwall++;
}
int g3d_wldmap_add_flag(G3DWldLayer *l, double x, double z, int number) {
    GROW(l->flag, l->nflag, l->capflag, 16);
    l->flag[l->nflag].x = x; l->flag[l->nflag].z = z; l->flag[l->nflag].number = number;
    return l->nflag++;
}

int g3d_wldmap_add_object(G3DWldLayer *l, const G3DWldObject *o) {
    GROW(l->obj, l->nobj, l->capobj, 8);
    l->obj[l->nobj] = *o;
    l->obj[l->nobj].name[sizeof(o->name) - 1] = 0; l->obj[l->nobj].path[sizeof(o->path) - 1] = 0;
    l->obj[l->nobj].text[sizeof(o->text) - 1] = 0;
    return l->nobj++;
}
int g3d_wldmap_remove_object(G3DWldLayer *l, int i) {
    if (!l || i < 0 || i >= l->nobj) return 0;
    memmove(&l->obj[i], &l->obj[i + 1], (size_t)(l->nobj - i - 1) * sizeof(G3DWldObject));
    l->nobj--;
    return 1;
}

/* ---- DIV Games Studio 2 -------------------------------------------------- */
static G3DWldMap *read_div(const unsigned char *b, long size, float scale) {
    long p = 12 + (long)rd32(b + 8);
    if (p < 12 || p + 12 > size || memcmp(b + p, "DAT", 3)) { g3d_log(G3D_LOG_ERROR, "wld: compiled block not found\n"); return NULL; }
    int np = rd16(b + p + 4), nr = rd16(b + p + 6), nw = rd16(b + p + 8), nf = rd16(b + p + 10);
    p += 12;
    if (np < 0 || nr < 0 || nw < 0 || nf < 0 || p + (long)np * 16 + (long)nr * 36 + (long)nw * 44 + (long)nf * 12 + 68 > size) {
        g3d_log(G3D_LOG_ERROR, "wld: truncated file\n"); return NULL;
    }
    if (scale <= 0) scale = 1.0f / 40.0f;
    G3DWldMap *m = g3d_wldmap_new(scale);       /* a DIV texel is one map unit */
    if (!m) return NULL;
    G3DWldLayer *l = g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
    for (int i = 0; i < np; i++, p += 16)
        g3d_wldmap_add_vertex(l, rd32(b + p + 4) * (double)scale, (WLD_FIN_GRID - rd32(b + p + 8)) * (double)scale);
    for (int i = 0; i < nr; i++, p += 36) {
        G3DWldSector s;
        memset(&s, 0, sizeof(s));
        s.floor_h = (float)(rd16(b + p + 4) * (double)scale);
        s.ceil_h = (float)(rd16(b + p + 6) * (double)scale);
        s.floor_tex = rd32(b + p + 12); s.ceil_tex = rd32(b + p + 16);
        s.tag = rd16(b + p + 32);
        g3d_wldmap_add_sector(l, &s);
    }
    for (int i = 0; i < nw; i++, p += 44) {
        G3DWldWall w;
        memset(&w, 0, sizeof(w));
        w.v0 = rd16(b + p + 4); w.v1 = rd16(b + p + 6);
        w.front = rd16(b + p + 8); w.back = rd16(b + p + 10);
        if (w.front >= nr) w.front = -1;
        if (w.back >= nr) w.back = -1;
        if (w.front < 0) w.front = -1;
        if (w.back < 0) w.back = -1;
        w.top = rd32(b + p + 12); w.mid = rd32(b + p + 16); w.bot = rd32(b + p + 20);
        w.tex_x = (float)rd16(b + p + 36); w.tex_y = (float)rd16(b + p + 38);
        w.tag = rd16(b + p + 42);
        g3d_wldmap_add_wall(l, &w);
    }
    for (int i = 0; i < nf; i++, p += 12)
        g3d_wldmap_add_flag(l, rd32(b + p) * (double)scale, rd32(b + p + 4) * (double)scale, rd32(b + p + 8));
    memcpy(m->title, b + p, 24); m->title[24 < sizeof(m->title) ? 24 : sizeof(m->title) - 1] = 0;
    m->sky = rd32(b + p + 40);
    return m;
}

/* ---- the format with layers (version 2) ------------------------------------
 *
 *   "wld\x1a\x0d\x0a\x02\x00", then blocks. A block: 4 letters, uint32 size of its data, the data. A reader skips
 *   the blocks it does not know. Everything little endian; float = IEEE 32 bits, double = IEEE 64 bits.
 *
 *   A LIST of records: uint32 count, uint32 size of a record, the records. A reader takes the fields it knows from
 *   the start of each record and skips the rest; the fields a short record lacks are 0. So a field is only ever
 *   added at the end of a record, and 0 must mean "as before".
 *
 *   INFO  list of 1: float texel (metres per texel), int32 sky, char title[32], char fpg[128] (the graphics: a file
 *         next to the map, for the editor; empty = whatever the game gives)
 *   CAPA  a layer, itself made of blocks:
 *         HEAD  list of 1: char name[32], float elevation
 *         VERT  list: double x, z
 *         SECT  list: float floor_h, ceil_h, int32 floor_tex, ceil_tex, tag, float slab, int32 slab_tex, move,
 *               float move_to, move_speed, move_wait, int32 liquid, float liquid_h, bright, int32 slope,
 *               float slope_dir, floor_to, ceil_to (a ramp), int32 key (G3D_WLD_KEY_*)
 *         WALL  list: int32 v0, v1, front, back, top, mid, bot, float tex_x, tex_y, int32 tag, flags, btop, bmid, bbot,
 *               float btex_x, btex_y (the graphics seen from the back), scale_x, scale_y, bscale_x, bscale_y
 *         FLAG  list: double x, z, int32 number
 *         OBJS  list: int32 kind, double x, z, float y, yaw, pitch, roll, sx, sy, sz, r, g, b, p0, p1, int32 tag, flags,
 *               char name[32], char path[128], int32 action, target, char text[64] (the objects: G3DWldObject)
 *   TEXS  list: int32 code, kind, first, count, float fps, alpha, char path[128] (the textures of the map)
 */
#define WLD2_MAGIC "wld\x1a\x0d\x0a\x02\x00"
#define REC_INFO 168
#define REC_HEAD 36
#define REC_VERT 16
#define REC_SECT 76
#define REC_WALL 80
#define REC_TEXS 152
#define REC_FLAG 20
#define REC_OBJS 308
#define WLD_MAX_COUNT (1 << 24)

static uint32_t ru32(const unsigned char *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static float    rf32(const unsigned char *b) { uint32_t u = ru32(b); float f; memcpy(&f, &u, 4); return f; }
static double   rf64(const unsigned char *b) { uint64_t u = (uint64_t)ru32(b) | ((uint64_t)ru32(b + 4) << 32); double d; memcpy(&d, &u, 8); return d; }

typedef struct { const unsigned char *b; long n, p; } Rd;

/* the next block of r: its tag and its data. 0 at the end (or if the block does not fit: a broken file) */
static int rd_block(Rd *r, char tag[5], Rd *body) {
    if (r->p + 8 > r->n) return 0;
    memcpy(tag, r->b + r->p, 4); tag[4] = 0;
    uint32_t size = ru32(r->b + r->p + 4);
    if ((uint64_t)size > (uint64_t)(r->n - r->p - 8)) { g3d_log(G3D_LOG_ERROR, "wld: block %s is cut short\n", tag); return -1; }
    body->b = r->b + r->p + 8; body->n = (long)size; body->p = 0;
    r->p += 8 + (long)size;
    return 1;
}

/* a list: calls fn for each record with a copy of it in rec (known bytes, the rest 0). 0 if it does not fit */
static int rd_list(const Rd *body, int known, void (*fn)(void *ctx, const unsigned char *rec), void *ctx) {
    if (body->n < 8) return 0;
    uint32_t count = ru32(body->b), rsize = ru32(body->b + 4);
    if (count > WLD_MAX_COUNT || (count && rsize == 0) || (uint64_t)count * rsize > (uint64_t)(body->n - 8)) return 0;
    unsigned char rec[512];                                  /* longer than any record known */
    for (uint32_t i = 0; i < count; i++) {
        memset(rec, 0, sizeof(rec));
        memcpy(rec, body->b + 8 + (size_t)i * rsize, (size_t)(rsize < (uint32_t)known ? rsize : (uint32_t)known));
        fn(ctx, rec);
    }
    return 1;
}

static void rec_info(void *ctx, const unsigned char *r) {
    G3DWldMap *m = (G3DWldMap *)ctx;
    float t = rf32(r);
    if (t > 0 && isfinite(t)) m->texel = t;
    m->sky = (int)ru32(r + 4);
    memcpy(m->title, r + 8, 32); m->title[sizeof(m->title) - 1] = 0;
    memcpy(m->fpg, r + 40, 128); m->fpg[sizeof(m->fpg) - 1] = 0;
}
static void rec_head(void *ctx, const unsigned char *r) {
    G3DWldLayer *l = (G3DWldLayer *)ctx;
    memcpy(l->name, r, 32); l->name[sizeof(l->name) - 1] = 0;
    l->elevation = rf32(r + 32);
}
static void rec_vert(void *ctx, const unsigned char *r) { g3d_wldmap_add_vertex((G3DWldLayer *)ctx, rf64(r), rf64(r + 8)); }
static void rec_sect(void *ctx, const unsigned char *r) {
    G3DWldSector s; memset(&s, 0, sizeof(s));
    s.floor_h = rf32(r); s.ceil_h = rf32(r + 4);
    s.floor_tex = (int)ru32(r + 8); s.ceil_tex = (int)ru32(r + 12); s.tag = (int)ru32(r + 16);
    s.slab = rf32(r + 20); s.slab_tex = (int)ru32(r + 24);
    s.move = (int)ru32(r + 28); s.move_to = rf32(r + 32); s.move_speed = rf32(r + 36); s.move_wait = rf32(r + 40);
    if (!isfinite(s.move_to) || fabsf(s.move_to) > 1.0e6f) s.move_to = s.floor_h;
    if (!isfinite(s.move_speed) || s.move_speed < 0 || s.move_speed > 1000) s.move_speed = 0;
    if (!isfinite(s.move_wait) || s.move_wait < 0 || s.move_wait > 1.0e6f) s.move_wait = 0;
    if ((s.move & G3D_WLD_MOVE_KIND) > G3D_WLD_MOVE_SLIDE) s.move = 0;
    s.liquid = (int)ru32(r + 44); s.liquid_h = rf32(r + 48); s.bright = rf32(r + 52);
    if (!isfinite(s.bright) || s.bright < 0 || s.bright > 1) s.bright = 0;
    s.slope = (int)ru32(r + 56) & (G3D_WLD_SLOPE_FLOOR | G3D_WLD_SLOPE_CEIL);
    s.slope_dir = rf32(r + 60); s.floor_to = rf32(r + 64); s.ceil_to = rf32(r + 68);
    s.key = (int)ru32(r + 72) & (G3D_WLD_KEY_BLUE | G3D_WLD_KEY_YELLOW | G3D_WLD_KEY_RED);
    if (!isfinite(s.slope_dir) || fabsf(s.slope_dir) > 1.0e6f) s.slope_dir = 0;
    if (!isfinite(s.floor_to) || fabsf(s.floor_to) > 1.0e6f) { s.floor_to = s.floor_h; s.slope &= ~G3D_WLD_SLOPE_FLOOR; }
    if (!isfinite(s.ceil_to) || fabsf(s.ceil_to) > 1.0e6f) { s.ceil_to = s.ceil_h; s.slope &= ~G3D_WLD_SLOPE_CEIL; }
    if (s.liquid < 0 || s.liquid > G3D_WLD_LIQUIDS || !isfinite(s.liquid_h) || fabsf(s.liquid_h) > 1.0e6f) { s.liquid = 0; s.liquid_h = 0; }
    g3d_wldmap_add_sector((G3DWldLayer *)ctx, &s);
}
static void rec_wall(void *ctx, const unsigned char *r) {
    G3DWldWall w;
    w.v0 = (int)ru32(r); w.v1 = (int)ru32(r + 4); w.front = (int)ru32(r + 8); w.back = (int)ru32(r + 12);
    w.top = (int)ru32(r + 16); w.mid = (int)ru32(r + 20); w.bot = (int)ru32(r + 24);
    w.tex_x = rf32(r + 28); w.tex_y = rf32(r + 32); w.tag = (int)ru32(r + 36); w.flags = (int)ru32(r + 40);
    w.btop = (int)ru32(r + 44); w.bmid = (int)ru32(r + 48); w.bbot = (int)ru32(r + 52);
    w.btex_x = rf32(r + 56); w.btex_y = rf32(r + 60);
    if (!isfinite(w.btex_x) || fabsf(w.btex_x) > 1.0e6f) w.btex_x = 0;
    if (!isfinite(w.btex_y) || fabsf(w.btex_y) > 1.0e6f) w.btex_y = 0;
    w.scale_x = rf32(r + 64); w.scale_y = rf32(r + 68); w.bscale_x = rf32(r + 72); w.bscale_y = rf32(r + 76);
    float *sc[4] = { &w.scale_x, &w.scale_y, &w.bscale_x, &w.bscale_y };
    for (int k = 0; k < 4; k++) if (!isfinite(*sc[k]) || *sc[k] < 0 || *sc[k] > 1000) *sc[k] = 0;
    g3d_wldmap_add_wall((G3DWldLayer *)ctx, &w);
}
static void rec_texs(void *ctx, const unsigned char *r) {
    G3DWldTex t;
    t.code = (int)ru32(r); t.kind = (int)ru32(r + 4); t.first = (int)ru32(r + 8); t.count = (int)ru32(r + 12);
    t.fps = rf32(r + 16); t.alpha = rf32(r + 20);
    memcpy(t.path, r + 24, 128); t.path[sizeof(t.path) - 1] = 0;
    if (!isfinite(t.fps) || t.fps < 0) t.fps = 0;
    if (!isfinite(t.alpha) || t.alpha < 0 || t.alpha > 1) t.alpha = 0;
    if (t.count < 0 || t.count > 1024) t.count = 0;
    g3d_wldmap_set_tex((G3DWldMap *)ctx, &t);
}
static void rec_flag(void *ctx, const unsigned char *r) { g3d_wldmap_add_flag((G3DWldLayer *)ctx, rf64(r), rf64(r + 8), (int)ru32(r + 16)); }
static void rec_objs(void *ctx, const unsigned char *r) {
    G3DWldObject o; memset(&o, 0, sizeof(o));
    o.kind = (int)ru32(r); o.x = rf64(r + 4); o.z = rf64(r + 12);
    float *f[13] = { &o.y, &o.yaw, &o.pitch, &o.roll, &o.sx, &o.sy, &o.sz, &o.r, &o.g, &o.b, &o.p0, &o.p1, NULL };
    for (int k = 0; f[k]; k++) *f[k] = rf32(r + 20 + 4 * k);
    o.tag = (int)ru32(r + 68); o.flags = (int)ru32(r + 72);
    memcpy(o.name, r + 76, 32); memcpy(o.path, r + 108, 128);
    o.action = (int)ru32(r + 236); o.target = (int)ru32(r + 240); memcpy(o.text, r + 244, 64);
    g3d_wldmap_add_object((G3DWldLayer *)ctx, &o);
}

static int read_layer(G3DWldMap *m, Rd *body) {
    G3DWldLayer *l = g3d_wldmap_add_layer(m, NULL, 0.0f);
    char tag[5]; Rd b; int k, ok = 1;
    while (ok && (k = rd_block(body, tag, &b)) != 0) {
        if (k < 0) return 0;
        if      (!strcmp(tag, "HEAD")) ok = rd_list(&b, REC_HEAD, rec_head, l);
        else if (!strcmp(tag, "VERT")) ok = rd_list(&b, REC_VERT, rec_vert, l);
        else if (!strcmp(tag, "SECT")) ok = rd_list(&b, REC_SECT, rec_sect, l);
        else if (!strcmp(tag, "WALL")) ok = rd_list(&b, REC_WALL, rec_wall, l);
        else if (!strcmp(tag, "FLAG")) ok = rd_list(&b, REC_FLAG, rec_flag, l);
        else if (!strcmp(tag, "OBJS")) ok = rd_list(&b, REC_OBJS, rec_objs, l);
        if (!ok) g3d_log(G3D_LOG_ERROR, "wld: block %s of a layer is broken\n", tag);
    }
    if (!ok) return 0;
    /* a number that is not a number: a broken file */
    for (int i = 0; i < l->nvert; i++)
        if (!isfinite(l->vert[i].x) || !isfinite(l->vert[i].z)) ok = 0;
    for (int i = 0; i < l->nsector; i++)
        if (!isfinite(l->sector[i].floor_h) || !isfinite(l->sector[i].ceil_h) || !isfinite(l->sector[i].slab)) ok = 0;
    for (int i = 0; i < l->nflag; i++)
        if (!isfinite(l->flag[i].x) || !isfinite(l->flag[i].z)) ok = 0;
    for (int i = 0; i < l->nobj; i++) {
        const G3DWldObject *o = &l->obj[i];
        const float f[12] = { o->y, o->yaw, o->pitch, o->roll, o->sx, o->sy, o->sz, o->r, o->g, o->b, o->p0, o->p1 };
        if (!isfinite(o->x) || !isfinite(o->z)) ok = 0;
        for (int k = 0; k < 12; k++) if (!isfinite(f[k])) ok = 0;
    }
    if (!isfinite(l->elevation)) ok = 0;
    if (!ok) { g3d_log(G3D_LOG_ERROR, "wld: a layer holds a value that is not a number\n"); return 0; }
    /* a side that names no sector of the layer is the void */
    for (int i = 0; i < l->nwall; i++) {
        G3DWldWall *w = &l->wall[i];
        if (w->front < 0 || w->front >= l->nsector) w->front = -1;
        if (w->back < 0 || w->back >= l->nsector) w->back = -1;
    }
    return 1;
}

static G3DWldMap *read_v2(const unsigned char *buf, long size) {
    G3DWldMap *m = g3d_wldmap_new(0);
    if (!m) return NULL;
    Rd r = { buf, size, 8 }, b;
    char tag[5]; int k, ok = 1;
    while (ok && (k = rd_block(&r, tag, &b)) != 0) {
        if (k < 0) { ok = 0; break; }
        if      (!strcmp(tag, "INFO")) { ok = rd_list(&b, REC_INFO, rec_info, m); if (!ok) g3d_log(G3D_LOG_ERROR, "wld: block INFO is broken\n"); }
        else if (!strcmp(tag, "CAPA")) ok = read_layer(m, &b);
        else if (!strcmp(tag, "TEXS")) { ok = rd_list(&b, REC_TEXS, rec_texs, m); if (!ok) g3d_log(G3D_LOG_ERROR, "wld: block TEXS is broken\n"); }
    }
    if (!ok) { g3d_wldmap_free(m); return NULL; }
    return m;
}

/* ---- writing ---------------------------------------------------------------- */
typedef struct { unsigned char *b; long n, cap; } Wr;

static void w_bytes(Wr *w, const void *p, long n) {
    if (w->n + n > w->cap) { while (w->n + n > w->cap) w->cap = w->cap ? w->cap * 2 : 4096; w->b = G3D_XREALLOC(w->b, (size_t)w->cap); }
    memcpy(w->b + w->n, p, (size_t)n); w->n += n;
}
static void w_u32(Wr *w, uint32_t u) { unsigned char c[4] = { (unsigned char)u, (unsigned char)(u >> 8), (unsigned char)(u >> 16), (unsigned char)(u >> 24) }; w_bytes(w, c, 4); }
static void w_i32(Wr *w, int v) { w_u32(w, (uint32_t)v); }
static void w_f32(Wr *w, float f) { uint32_t u; memcpy(&u, &f, 4); w_u32(w, u); }
static void w_f64(Wr *w, double d) { uint64_t u; memcpy(&u, &d, 8); w_u32(w, (uint32_t)u); w_u32(w, (uint32_t)(u >> 32)); }
static void w_str(Wr *w, const char *s, int n) { char t[256]; memset(t, 0, sizeof(t)); if (s && n > 0 && n <= (int)sizeof(t)) strncpy(t, s, (size_t)n - 1); w_bytes(w, t, n); }

/* a block: begin returns where its size goes, end writes it */
static long w_begin(Wr *w, const char *tag) { w_bytes(w, tag, 4); long at = w->n; w_u32(w, 0); return at; }
static void w_end(Wr *w, long at) {
    uint32_t u = (uint32_t)(w->n - at - 4);
    w->b[at] = (unsigned char)u; w->b[at + 1] = (unsigned char)(u >> 8); w->b[at + 2] = (unsigned char)(u >> 16); w->b[at + 3] = (unsigned char)(u >> 24);
}
static long w_list(Wr *w, const char *tag, int count, int rsize) { long at = w_begin(w, tag); w_u32(w, (uint32_t)count); w_u32(w, (uint32_t)rsize); return at; }

int g3d_wldmap_write(const G3DWldMap *m, unsigned char **out, long *out_size) {
    if (!m || !out || !out_size) return 0;
    Wr w; memset(&w, 0, sizeof(w));
    w_bytes(&w, WLD2_MAGIC, 8);
    long at = w_list(&w, "INFO", 1, REC_INFO);
    w_f32(&w, m->texel); w_i32(&w, m->sky); w_str(&w, m->title, 32); w_str(&w, m->fpg, 128);
    w_end(&w, at);
    for (int li = 0; li < m->nlayer; li++) {
        const G3DWldLayer *l = &m->layer[li];
        long capa = w_begin(&w, "CAPA");
        at = w_list(&w, "HEAD", 1, REC_HEAD); w_str(&w, l->name, 32); w_f32(&w, l->elevation); w_end(&w, at);
        at = w_list(&w, "VERT", l->nvert, REC_VERT);
        for (int i = 0; i < l->nvert; i++) { w_f64(&w, l->vert[i].x); w_f64(&w, l->vert[i].z); }
        w_end(&w, at);
        at = w_list(&w, "SECT", l->nsector, REC_SECT);
        for (int i = 0; i < l->nsector; i++) {
            const G3DWldSector *s = &l->sector[i];
            w_f32(&w, s->floor_h); w_f32(&w, s->ceil_h); w_i32(&w, s->floor_tex); w_i32(&w, s->ceil_tex); w_i32(&w, s->tag);
            w_f32(&w, s->slab); w_i32(&w, s->slab_tex);
            w_i32(&w, s->move); w_f32(&w, s->move_to); w_f32(&w, s->move_speed); w_f32(&w, s->move_wait);
            w_i32(&w, s->liquid); w_f32(&w, s->liquid_h); w_f32(&w, s->bright);
            w_i32(&w, s->slope); w_f32(&w, s->slope_dir); w_f32(&w, s->floor_to); w_f32(&w, s->ceil_to);
            w_i32(&w, s->key);
        }
        w_end(&w, at);
        at = w_list(&w, "WALL", l->nwall, REC_WALL);
        for (int i = 0; i < l->nwall; i++) {
            const G3DWldWall *x = &l->wall[i];
            w_i32(&w, x->v0); w_i32(&w, x->v1); w_i32(&w, x->front); w_i32(&w, x->back);
            w_i32(&w, x->top); w_i32(&w, x->mid); w_i32(&w, x->bot); w_f32(&w, x->tex_x); w_f32(&w, x->tex_y); w_i32(&w, x->tag);
            w_i32(&w, x->flags); w_i32(&w, x->btop); w_i32(&w, x->bmid); w_i32(&w, x->bbot);
            w_f32(&w, x->btex_x); w_f32(&w, x->btex_y);
            w_f32(&w, x->scale_x); w_f32(&w, x->scale_y); w_f32(&w, x->bscale_x); w_f32(&w, x->bscale_y);
        }
        w_end(&w, at);
        at = w_list(&w, "FLAG", l->nflag, REC_FLAG);
        for (int i = 0; i < l->nflag; i++) { w_f64(&w, l->flag[i].x); w_f64(&w, l->flag[i].z); w_i32(&w, l->flag[i].number); }
        w_end(&w, at);
        if (l->nobj) {
            at = w_list(&w, "OBJS", l->nobj, REC_OBJS);
            for (int i = 0; i < l->nobj; i++) {
                const G3DWldObject *o = &l->obj[i];
                w_i32(&w, o->kind); w_f64(&w, o->x); w_f64(&w, o->z);
                const float f[12] = { o->y, o->yaw, o->pitch, o->roll, o->sx, o->sy, o->sz, o->r, o->g, o->b, o->p0, o->p1 };
                for (int k = 0; k < 12; k++) w_f32(&w, f[k]);
                w_i32(&w, o->tag); w_i32(&w, o->flags); w_str(&w, o->name, 32); w_str(&w, o->path, 128);
                w_i32(&w, o->action); w_i32(&w, o->target); w_str(&w, o->text, 64);
            }
            w_end(&w, at);
        }
        w_end(&w, capa);
    }
    if (m->ntex) {
        at = w_list(&w, "TEXS", m->ntex, REC_TEXS);
        for (int i = 0; i < m->ntex; i++) {
            const G3DWldTex *t = &m->tex[i];
            w_i32(&w, t->code); w_i32(&w, t->kind); w_i32(&w, t->first); w_i32(&w, t->count);
            w_f32(&w, t->fps); w_f32(&w, t->alpha); w_str(&w, t->path, 128);
        }
        w_end(&w, at);
    }
    *out = w.b; *out_size = w.n;
    return 1;
}

int g3d_wldmap_save(const G3DWldMap *m, const char *path) {
    if (!path) return 0;
    unsigned char *buf; long size;
    if (!g3d_wldmap_write(m, &buf, &size)) return 0;
    /* to a temporary file first: a failure half way never leaves the map broken */
    size_t pl = strlen(path);
    char *tmp = (char *)malloc(pl + 5);
    memcpy(tmp, path, pl); memcpy(tmp + pl, ".tmp", 5);
    FILE *fp = fopen(tmp, "wb");
    int ok = fp && fwrite(buf, 1, (size_t)size, fp) == (size_t)size;
    if (fp && fclose(fp) != 0) ok = 0;
    free(buf);
    if (ok) {
#ifdef _WIN32
        remove(path);                                   /* rename does not replace a file on Windows */
#endif
        ok = rename(tmp, path) == 0;
    }
    if (!ok) { remove(tmp); g3d_log(G3D_LOG_ERROR, "wld save failed: %s\n", path); }
    free(tmp);
    return ok;
}

G3DWldMap *g3d_wldmap_read(const unsigned char *b, long size, float scale) {
    if (!b || size < 12 || memcmp(b, "wld\x1a\x0d\x0a", 6)) { g3d_log(G3D_LOG_ERROR, "wld: not a .wld file\n"); return NULL; }
    if (b[6] == 1) return read_div(b, size, scale);
    if (b[6] == 2) return read_v2(b, size);
    g3d_log(G3D_LOG_ERROR, "wld: version %d of the format is not known\n", b[6]);
    return NULL;
}

G3DWldMap *g3d_wldmap_load(const char *path, float scale) {
    if (!path) return NULL;
    FILE *fp = fopen(path, "rb");
    if (!fp) { g3d_log(G3D_LOG_ERROR, "wld open failed: %s\n", path); return NULL; }
    fseek(fp, 0, SEEK_END); long size = ftell(fp); fseek(fp, 0, SEEK_SET);
    unsigned char *buf = (unsigned char *)malloc((size_t)(size > 0 ? size : 1));
    if (!buf || size <= 0 || fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp); free(buf); g3d_log(G3D_LOG_ERROR, "wld read failed: %s\n", path); return NULL;
    }
    fclose(fp);
    G3DWldMap *m = g3d_wldmap_read(buf, size, scale);
    free(buf);
    if (m) {                                                    /* the folder of the file: the textures are relative to it */
        const char *a = strrchr(path, '/'), *b = strrchr(path, '\\');
        if (b > a) a = b;
        size_t n = a ? (size_t)(a - path + 1) : 0;
        if (n < sizeof(m->dir)) { memcpy(m->dir, path, n); m->dir[n] = 0; }
    }
    return m;
}

/* ---- the textures of the map ---- */
const G3DWldTex *g3d_wldmap_find_tex(const G3DWldMap *m, int code) {
    if (!m) return NULL;
    for (int i = 0; i < m->ntex; i++) if (m->tex[i].code == code) return &m->tex[i];
    return NULL;
}

int g3d_wldmap_set_tex(G3DWldMap *m, const G3DWldTex *t) {
    if (!m || !t) return 0;
    for (int i = 0; i < m->ntex; i++) if (m->tex[i].code == t->code) { m->tex[i] = *t; return 1; }
    GROW(m->tex, m->ntex, m->captex, 8);
    m->tex[m->ntex++] = *t;
    return 1;
}

int g3d_wldmap_remove_tex(G3DWldMap *m, int code) {
    if (!m) return 0;
    for (int i = 0; i < m->ntex; i++)
        if (m->tex[i].code == code) { memmove(&m->tex[i], &m->tex[i + 1], (size_t)(m->ntex - i - 1) * sizeof(G3DWldTex)); m->ntex--; return 1; }
    return 0;
}
