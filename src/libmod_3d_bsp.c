/*
 * libmod_3d_bsp.c - Maps of Quake and Half-Life as models of the engine. See libmod_3d_bsp.h.
 *
 * Quake's units: 1 unit = 1/32 m by default, as Doom's. Its space is (x, y, z) with z up; here it is (-x, z, y), the
 * plan as Doom's (not mirrored: in the engine +x is to the left looking along +z).
 *
 * A face of the map is a convex polygon (its edges) on a plane, with a texture placed by two vectors (texinfo): it is
 * cut into a fan of triangles. Faces of the sky are not drawn (the sky of the engine is seen through them); liquids
 * (textures starting with '*') go to a model of their own; textures "trigger", "clip", "skip" and the brush models of
 * trigger entities are left out.
 */
#include "libmod_3d_bsp.h"
#include "libmod_3d_log.h"
#include "libmod_3d_handle.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_light.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_physics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

/* ---- the files -------------------------------------------------------------------------------------------------- */
typedef struct { char name[64]; const unsigned char *p; long size; } QFile;
struct G3DBsp {
    unsigned char **buf; int nbuf;
    QFile *file; int nfile;                 /* paks first, loose files after (searched from the end) */
    unsigned char pal[768]; int has_pal;
    char (*maps)[64]; int nmaps;
};

static int32_t rd32(const unsigned char *b) { return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)); }
static int rd16(const unsigned char *b) { return (int16_t)(b[0] | (b[1] << 8)); }
static int ru16(const unsigned char *b) { return b[0] | (b[1] << 8); }
static float rf32(const unsigned char *b) { uint32_t u = (uint32_t)rd32(b); float f; memcpy(&f, &u, 4); return f; }

static unsigned char *read_all(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = sz > 0 ? (unsigned char *)malloc((size_t)sz) : NULL;
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    *n = sz;
    return b;
}
static void keep(G3DBsp *b, unsigned char *p) {
    b->buf = (unsigned char **)realloc(b->buf, (size_t)(b->nbuf + 1) * sizeof(*b->buf));
    b->buf[b->nbuf++] = p;
}
static void lower(char *d, const char *s, size_t n) {
    size_t i;
    for (i = 0; s[i] && i + 1 < n; i++) d[i] = (char)tolower((unsigned char)s[i]);
    d[i] = 0;
}
static void add_file(G3DBsp *b, const char *name, const unsigned char *p, long size) {
    b->file = (QFile *)realloc(b->file, (size_t)(b->nfile + 1) * sizeof(QFile));
    QFile *f = &b->file[b->nfile++];
    lower(f->name, name, sizeof(f->name));
    f->p = p; f->size = size;
}
static const QFile *find(const G3DBsp *b, const char *name) {
    char lo[64]; lower(lo, name, sizeof(lo));
    for (int k = b->nfile - 1; k >= 0; k--) if (!strcmp(b->file[k].name, lo)) return &b->file[k];
    return NULL;
}
static int ends_with(const char *s, const char *ext) {
    size_t n = strlen(s), e = strlen(ext);
    if (n < e) return 0;
    for (size_t i = 0; i < e; i++) if (tolower((unsigned char)s[n - e + i]) != tolower((unsigned char)ext[i])) return 0;
    return 1;
}
static int is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }

static int add_pak(G3DBsp *b, const char *path) {
    long n;
    unsigned char *p = read_all(path, &n);
    if (!p) { g3d_log(G3D_LOG_ERROR, "bsp: cannot read %s\n", path); return 0; }
    if (n < 12 || memcmp(p, "PACK", 4)) { g3d_log(G3D_LOG_ERROR, "bsp: not a PAK: %s\n", path); free(p); return 0; }
    keep(b, p);
    int32_t dir = rd32(p + 4), len = rd32(p + 8);
    if (dir < 12 || len < 0 || (long)dir + len > n) { g3d_log(G3D_LOG_ERROR, "bsp: broken PAK: %s\n", path); return 0; }
    for (int i = 0; i < len / 64; i++) {
        const unsigned char *e = p + dir + i * 64;
        char nm[57]; memcpy(nm, e, 56); nm[56] = 0;
        int32_t pos = rd32(e + 56), sz = rd32(e + 60);
        if (pos < 0 || sz < 0 || (long)pos + sz > n) continue;
        add_file(b, nm, p + pos, sz);
    }
    return 1;
}
static void add_loose(G3DBsp *b, const char *full, const char *as) {
    long sz;
    unsigned char *p = read_all(full, &sz);
    if (!p) return;
    keep(b, p);
    add_file(b, as, p, sz);
}
static int cmp_str(const void *a, const void *c) { return strcmp((const char *)a, (const char *)c); }
/* a folder: its .pak files (in order: pak0, pak1...), its .bsp and palette.lmp, and those of maps/ and gfx/ */
static void add_folder(G3DBsp *b, const char *dir) {
    char (*paks)[256] = NULL; int np = 0;
    const char *sub[3] = { "", "maps/", "gfx/" };
    for (int k = 0; k < 3; k++) {
        char d[1024]; snprintf(d, sizeof(d), "%s/%s", dir, sub[k]);
        DIR *dd = opendir(d);
        if (!dd) continue;
        struct dirent *de;
        while ((de = readdir(dd))) {
            const char *n = de->d_name;
            if (k == 0 && ends_with(n, ".pak")) {
                paks = (char (*)[256])realloc(paks, (size_t)(np + 1) * 256);
                snprintf(paks[np++], 256, "%s", n);
            }
        }
        closedir(dd);
    }
    qsort(paks, (size_t)np, 256, cmp_str);
    for (int i = 0; i < np; i++) { char f[1024]; snprintf(f, sizeof(f), "%s/%s", dir, paks[i]); add_pak(b, f); }
    free(paks);
    for (int k = 0; k < 3; k++) {
        char d[1024]; snprintf(d, sizeof(d), "%s/%s", dir, sub[k]);
        DIR *dd = opendir(d);
        if (!dd) continue;
        struct dirent *de;
        while ((de = readdir(dd))) {
            const char *n = de->d_name;
            if (!ends_with(n, ".bsp") && !(strlen(n) == 11 && ends_with(n, "palette.lmp"))) continue;
            char full[1300]; snprintf(full, sizeof(full), "%s%s", d, n);
            char as[64]; snprintf(as, sizeof(as), "%s%.50s", ends_with(n, ".bsp") ? "maps/" : "gfx/", n);
            add_loose(b, full, as);
        }
        closedir(dd);
    }
}

G3DBsp *g3d_bsp_open(const char *data) {
    if (!data || !data[0]) return NULL;
    G3DBsp *b = (G3DBsp *)calloc(1, sizeof(G3DBsp));
    if (!b) return NULL;
    if (is_dir(data)) add_folder(b, data);
    else {
        char dir[1024]; snprintf(dir, sizeof(dir), "%s", data);
        char *s = strrchr(dir, '/'), *bs = strrchr(dir, '\\');
        if (bs > s) s = bs;
        if (s) *s = 0; else snprintf(dir, sizeof(dir), ".");
        if (ends_with(data, ".pak")) { if (!add_pak(b, data)) { g3d_bsp_close(b); return NULL; } }
        else add_folder(b, dir);                            /* a .bsp: the paks and palette next to it */
        if (ends_with(data, ".pak")) {                      /* the palette of the other paks of its folder */
            if (!find(b, "gfx/palette.lmp")) add_folder(b, dir);
        }
    }
    const QFile *pal = find(b, "gfx/palette.lmp");
    if (pal && pal->size >= 768) { memcpy(b->pal, pal->p, 768); b->has_pal = 1; }
    else {
        for (int i = 0; i < 256; i++) b->pal[i * 3] = b->pal[i * 3 + 1] = b->pal[i * 3 + 2] = (unsigned char)i;
        g3d_log(G3D_LOG_WARN, "bsp: no gfx/palette.lmp (pak0.pak) for %s: grey shades\n", data);
    }
    for (int i = 0; i < b->nfile; i++) {
        const char *n = b->file[i].name;
        if (strncmp(n, "maps/", 5) || !ends_with(n, ".bsp")) continue;
        char nm[64]; snprintf(nm, sizeof(nm), "%s", n + 5);
        nm[strlen(nm) - 4] = 0;
        if (!strncmp(nm, "b_", 2)) continue;                    /* the boxes of the items: no levels */
        int dup = 0;
        for (int k = 0; k < b->nmaps; k++) if (!strcmp(b->maps[k], nm)) dup = 1;
        if (dup) continue;
        b->maps = (char (*)[64])realloc(b->maps, (size_t)(b->nmaps + 1) * 64);
        memcpy(b->maps[b->nmaps++], nm, 64);
    }
    g3d_log(G3D_LOG_INFO, "bsp: %s: %d maps%s\n", data, b->nmaps, b->has_pal ? "" : " (no palette)");
    return b;
}

void g3d_bsp_close(G3DBsp *b) {
    if (!b) return;
    for (int i = 0; i < b->nbuf; i++) free(b->buf[i]);
    free(b->buf); free(b->file); free(b->maps);
    free(b);
}
int g3d_bsp_has_palette(const G3DBsp *b) { return b && b->has_pal; }
int g3d_bsp_map_count(const G3DBsp *b) { return b ? b->nmaps : 0; }
const char *g3d_bsp_map_name(const G3DBsp *b, int i) { return b && i >= 0 && i < b->nmaps ? b->maps[i] : ""; }

/* ---- the map ---------------------------------------------------------------------------------------------------- */
enum { L_ENT, L_PLANE, L_TEX, L_VERT, L_VIS, L_NODE, L_TINFO, L_FACE, L_LIGHT, L_CLIP, L_LEAF, L_MARK, L_EDGE, L_SEDGE, L_MODEL };

/* the bytes of map `name` (in the maps of the data, or a file) */
static const unsigned char *map_bytes(const G3DBsp *b, const char *name, long *n, unsigned char **owned) {
    *owned = NULL;
    char nm[96];
    if (!strchr(name, '/') && !strchr(name, '\\')) {
        snprintf(nm, sizeof(nm), "maps/%s%s", name, ends_with(name, ".bsp") ? "" : ".bsp");
        const QFile *f = find(b, nm);
        if (f) { *n = f->size; return f->p; }
    }
    unsigned char *p = read_all(name, n);
    *owned = p;
    if (!p && b) {                                              /* "dir/e1m1.bsp" that was read as a loose map */
        const char *s = strrchr(name, '/');
        if (s) { snprintf(nm, sizeof(nm), "maps/%s", s + 1); const QFile *f = find(b, nm); if (f) { *n = f->size; return f->p; } }
    }
    return p;
}

/* the entities: { "key" "value" ... } */
static char *next_token(const char **s) {
    const char *p = *s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p) { *s = p; return NULL; }
    if (*p == '{' || *p == '}') { char *t = (char *)malloc(2); t[0] = *p; t[1] = 0; *s = p + 1; return t; }
    if (*p == '"') {
        const char *e = strchr(p + 1, '"');
        if (!e) e = p + strlen(p);
        size_t l = (size_t)(e - p - 1);
        char *t = (char *)malloc(l + 1); memcpy(t, p + 1, l); t[l] = 0;
        *s = *e ? e + 1 : e;
        return t;
    }
    const char *e = p;
    while (*e && !isspace((unsigned char)*e)) e++;
    size_t l = (size_t)(e - p);
    char *t = (char *)malloc(l + 1); memcpy(t, p, l); t[l] = 0;
    *s = e;
    return t;
}
static void parse_entities(G3DBspMap *m, const char *text, double sc) {
    const char *s = text;
    char *t;
    while ((t = next_token(&s))) {
        if (strcmp(t, "{")) { free(t); continue; }
        free(t);
        m->ent = (G3DBspEntity *)realloc(m->ent, (size_t)(m->nent + 1) * sizeof(G3DBspEntity));
        G3DBspEntity *e = &m->ent[m->nent++];
        memset(e, 0, sizeof(*e));
        while ((t = next_token(&s))) {
            if (!strcmp(t, "}")) { free(t); break; }
            char *v = next_token(&s);
            if (!v) { free(t); break; }
            e->kv = (G3DBspPair *)realloc(e->kv, (size_t)(e->n + 1) * sizeof(G3DBspPair));
            snprintf(e->kv[e->n].key, sizeof(e->kv[e->n].key), "%s", t);
            e->kv[e->n].value = v;
            e->n++;
            free(t);
        }
        double x = 0, y = 0, z = 0;
        const char *o = g3d_bsp_entity_value(e, "origin");
        if (o[0]) sscanf(o, "%lf %lf %lf", &x, &y, &z);
        e->pos[0] = (float)(-x * sc); e->pos[1] = (float)(z * sc); e->pos[2] = (float)(y * sc);
        double a = atof(g3d_bsp_entity_value(e, "angle"));
        /* Quake: 0 = +x, 90 = +y; the engine: 0 = +z, 90 = +x. (cos a, sin a) -> (-cos a, sin a) */
        e->yaw = (float)(atan2(-cos(a * 3.14159265358979323846 / 180.0), sin(a * 3.14159265358979323846 / 180.0)) * 180.0 / 3.14159265358979323846);
    }
}
const char *g3d_bsp_entity_value(const G3DBspEntity *e, const char *key) {
    if (!e || !key) return "";
    for (int i = 0; i < e->n; i++) if (!strcmp(e->kv[i].key, key)) return e->kv[i].value;
    return "";
}

typedef struct { const unsigned char *p; int32_t ofs, len; } Lump;
typedef struct {                                       /* a loaded file: what the images need again */
    const unsigned char *data; long size; int version;
    Lump l[15];
} BspFile;

static int texture_kind(const char *name) {
    if (!strncmp(name, "sky", 3)) return G3D_BSP_SKY;
    if (name[0] == '*' || name[0] == '!') return G3D_BSP_LIQUID;   /* '!' : Half-Life's water */
    return G3D_BSP_SOLID;
}
static int texture_skipped(const char *name) {
    char lo[16]; lower(lo, name, sizeof(lo));
    return !strcmp(lo, "trigger") || !strcmp(lo, "clip") || !strcmp(lo, "skip") || !strcmp(lo, "aaatrigger") ||
           !strcmp(lo, "null") || !strcmp(lo, "hint") || !strcmp(lo, "origin");
}
/* the miptex of texture t: its name, size and pixels (NULL if it is not in the file: Half-Life's external WADs) */
static const unsigned char *miptex(const BspFile *f, int t, char name[16], int *w, int *h) {
    const Lump *L = &f->l[L_TEX];
    name[0] = 0; *w = *h = 0;
    if (L->len < 4) return NULL;
    int nt = rd32(f->data + L->ofs);
    if (t < 0 || t >= nt || 4 + (t + 1) * 4 > L->len) return NULL;
    int32_t o = rd32(f->data + L->ofs + 4 + t * 4);
    if (o < 0 || o + 40 > L->len) return NULL;
    const unsigned char *mt = f->data + L->ofs + o;
    memcpy(name, mt, 16); name[15] = 0;
    *w = rd32(mt + 16); *h = rd32(mt + 20);
    int32_t m0 = rd32(mt + 24);
    if (*w <= 0 || *h <= 0 || *w > 4096 || *h > 4096 || m0 <= 0 || o + m0 + (long)*w * *h > L->len) return NULL;
    return mt + m0;
}

/* the file of map `name` and its lumps; 0 if there is none or it is not a BSP of version 29 or 30 */
static int open_file(const G3DBsp *b, const char *name, BspFile *f, unsigned char **owned) {
    long n;
    const unsigned char *p = map_bytes(b, name, &n, owned);
    if (!p) { g3d_log(G3D_LOG_ERROR, "bsp: there is no map %s\n", name); return 0; }
    int ver = n >= 4 ? rd32(p) : 0;
    if ((ver != 29 && ver != 30) || n < 4 + 15 * 8) {
        g3d_log(G3D_LOG_ERROR, "bsp: %s is not a map of Quake (29) or Half-Life (30): version %d\n", name, ver);
        return 0;
    }
    f->data = p; f->size = n; f->version = ver;
    for (int i = 0; i < 15; i++) {
        f->l[i].ofs = rd32(p + 4 + i * 8); f->l[i].len = rd32(p + 8 + i * 8);
        if (f->l[i].ofs < 0 || f->l[i].len < 0 || (long)f->l[i].ofs + f->l[i].len > n) {
            g3d_log(G3D_LOG_ERROR, "bsp: %s is broken (lump %d)\n", name, i);
            return 0;
        }
        f->l[i].p = p + f->l[i].ofs;
    }
    return 1;
}

/* ---- what moves ------------------------------------------------------------------------------------------------- */
static int mover_kind(const char *cl) {
    if (!strcmp(cl, "func_door")) return G3D_BSP_DOOR;
    if (!strcmp(cl, "func_door_secret")) return G3D_BSP_SECRET;
    if (!strcmp(cl, "func_plat")) return G3D_BSP_PLAT;
    if (!strcmp(cl, "func_button")) return G3D_BSP_BUTTON;
    if (!strcmp(cl, "trigger_teleport")) return G3D_BSP_TELEPORT;
    if (!strcmp(cl, "trigger_once") || !strcmp(cl, "trigger_multiple")) return G3D_BSP_TRIGGER;
    return 0;
}
/* the box of brush model k in Quake's units, from its vertices (those of all its faces, drawn or not) */
static int model_bounds(const BspFile *f, int k, float q0[3], float q1[3]) {
    int nface = f->l[L_FACE].len / 20, nvert = f->l[L_VERT].len / 12, nedge = f->l[L_EDGE].len / 4, nsedge = f->l[L_SEDGE].len / 4;
    const unsigned char *md = f->l[L_MODEL].p + k * 64;
    int first = rd32(md + 56), num = rd32(md + 60), any = 0;
    for (int fi = first; fi < first + num && fi < nface; fi++) {
        if (fi < 0) continue;
        const unsigned char *fc = f->l[L_FACE].p + fi * 20;
        int fe = rd32(fc + 4), ne = rd16(fc + 8);
        if (fe < 0 || ne < 0 || fe + ne > nsedge) continue;
        for (int e = 0; e < ne; e++) {
            int se = rd32(f->l[L_SEDGE].p + (fe + e) * 4), ei = se < 0 ? -se : se;
            if (ei >= nedge) continue;
            int vi = ru16(f->l[L_EDGE].p + ei * 4 + (se < 0 ? 2 : 0));
            if (vi >= nvert) continue;
            for (int c = 0; c < 3; c++) {
                float v = rf32(f->l[L_VERT].p + vi * 12 + c * 4);
                if (!any || v < q0[c]) q0[c] = v;
                if (!any || v > q1[c]) q1[c] = v;
            }
            any = 1;
        }
    }
    if (!any) {                                             /* no faces: the box of the lump */
        for (int c = 0; c < 3; c++) { q0[c] = rf32(md + c * 4); q1[c] = rf32(md + 12 + c * 4); }
        any = q1[0] > q0[0];
    }
    return any;
}
static void to_engine(const double q[3], double sc, float o[3]) { o[0] = (float)(-q[0] * sc); o[1] = (float)(q[2] * sc); o[2] = (float)(q[1] * sc); }
static double key_num(const G3DBspEntity *e, const char *k, double dflt) { const char *v = g3d_bsp_entity_value(e, k); return v[0] ? atof(v) : dflt; }
/* how it moves, as Quake's doors.qc, plats.qc and buttons.qc */
static void mover_make(G3DBspMover *mv, const G3DBspEntity *e, int kind, const float q0[3], const float q1[3], double sc) {
    memset(mv, 0, sizeof(*mv));
    mv->kind = kind;
    mv->mn[0] = (float)(-q1[0] * sc); mv->mx[0] = (float)(-q0[0] * sc);
    mv->mn[1] = (float)(q0[2] * sc);  mv->mx[1] = (float)(q1[2] * sc);
    mv->mn[2] = (float)(q0[1] * sc);  mv->mx[2] = (float)(q1[1] * sc);
    double size[3] = { q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2] };
    double ang = key_num(e, "angle", 0.0), a = ang * 3.14159265358979323846 / 180.0;
    double dir[3] = { cos(a), sin(a), 0.0 };
    if (ang == -1) { dir[0] = dir[1] = 0; dir[2] = 1; }
    else if (ang == -2) { dir[0] = dir[1] = 0; dir[2] = -1; }
    int flags = (int)key_num(e, "spawnflags", 0);
    double q[3];
    switch (kind) {
        case G3D_BSP_DOOR: case G3D_BSP_BUTTON: {
            double lip = key_num(e, "lip", kind == G3D_BSP_DOOR ? 8 : 4);
            double d = fabs(dir[0] * size[0] + dir[1] * size[1] + dir[2] * size[2]) - lip;
            if (d < 0) d = 0;
            for (int c = 0; c < 3; c++) q[c] = dir[c] * d;
            to_engine(q, sc, mv->seg[0]); mv->nseg = 1;
            mv->speed = (float)(key_num(e, "speed", kind == G3D_BSP_DOOR ? 100 : 40) * sc);
            mv->wait = (float)key_num(e, "wait", kind == G3D_BSP_DOOR ? 3 : 1);
            if (kind == G3D_BSP_DOOR && (flags & 1))            /* START_OPEN: it rests open, closes when used */
                for (int c = 0; c < 3; c++) { mv->base[c] = mv->seg[0][c]; mv->seg[0][c] = -mv->seg[0][c]; }
            break;
        }
        case G3D_BSP_SECRET: {                                   /* aside (or down), then back along its angle */
            double fw[3] = { cos(a), sin(a), 0 }, rt[3] = { sin(a), -cos(a), 0 }, up[3] = { 0, 0, 1 };
            int down = (flags & 4) != 0;
            double side = (flags & 2) ? -1.0 : 1.0;
            const double *w = down ? up : rt;
            double tw = key_num(e, "t_width", fabs(w[0] * size[0] + w[1] * size[1] + w[2] * size[2]));
            double tl = key_num(e, "t_length", fabs(fw[0] * size[0] + fw[1] * size[1]));
            for (int c = 0; c < 3; c++) q[c] = down ? -up[c] * tw : rt[c] * tw * side;
            to_engine(q, sc, mv->seg[0]);
            for (int c = 0; c < 3; c++) q[c] = fw[c] * tl;
            to_engine(q, sc, mv->seg[1]); mv->nseg = 2;
            mv->speed = (float)(key_num(e, "speed", 50) * sc);
            mv->wait = (float)key_num(e, "wait", 5);
            if (flags & 1) mv->wait = -1;                        /* OPEN_ONCE */
            break;
        }
        case G3D_BSP_PLAT: {                                     /* drawn up; it rests down */
            double h = key_num(e, "height", size[2] - 8);
            if (h < 0) h = 0;
            mv->base[1] = (float)(-h * sc); mv->seg[0][1] = (float)(h * sc); mv->nseg = 1;
            mv->speed = (float)(key_num(e, "speed", 150) * sc);
            mv->wait = 3;
            break;
        }
        default:                                                 /* triggers: once (-1) or again after wait */
            mv->wait = !strcmp(g3d_bsp_entity_value(e, "classname"), "trigger_once") ? -1.0f : (float)key_num(e, "wait", 0.2);
            break;
    }
    if (mv->speed <= 0) mv->speed = (float)(100 * sc);
}
/* doors that touch (not DONT_LINK, 4) open together: the group is the first of them */
static void link_doors(G3DBspMap *m) {
    for (int i = 0; i < m->nmov; i++) {
        G3DBspMover *a = &m->mov[i];
        if (a->kind != G3D_BSP_DOOR || ((int)key_num(&m->ent[a->ent], "spawnflags", 0) & 4)) continue;
        for (int j = 0; j < i; j++) {
            G3DBspMover *b = &m->mov[j];
            if (b->kind != G3D_BSP_DOOR || ((int)key_num(&m->ent[b->ent], "spawnflags", 0) & 4)) continue;
            int touch = 1;
            for (int c = 0; c < 3; c++) if (a->mn[c] > b->mx[c] + 0.01f || b->mn[c] > a->mx[c] + 0.01f) touch = 0;
            if (!touch) continue;
            int ga = a->group, gb = b->group, g = ga < gb ? ga : gb;
            for (int k = 0; k <= i; k++) if (m->mov[k].group == ga || m->mov[k].group == gb) m->mov[k].group = g;
        }
    }
}

static G3DBspMap *load_map(const G3DBsp *b, const char *name, double scale, BspFile *f, unsigned char **owned) {
    if (!open_file(b, name, f, owned)) return NULL;
    double sc = scale > 0 ? scale : 1.0 / 32.0;
    G3DBspMap *m = (G3DBspMap *)calloc(1, sizeof(G3DBspMap));
    m->scale = sc; m->sky = -1;
    {
        char *txt = (char *)malloc((size_t)f->l[L_ENT].len + 1);
        memcpy(txt, f->l[L_ENT].p, (size_t)f->l[L_ENT].len); txt[f->l[L_ENT].len] = 0;
        parse_entities(m, txt, sc);
        free(txt);
    }
    m->ntex = f->l[L_TEX].len >= 4 ? rd32(f->l[L_TEX].p) : 0;
    if (m->ntex < 0 || m->ntex > 65536) m->ntex = 0;

    int nplane = f->l[L_PLANE].len / 20, nvert = f->l[L_VERT].len / 12, ntinfo = f->l[L_TINFO].len / 40;
    int nface = f->l[L_FACE].len / 20, nedge = f->l[L_EDGE].len / 4, nsedge = f->l[L_SEDGE].len / 4, nmodel = f->l[L_MODEL].len / 64;
    /* which brush models are drawn: the world, and those of entities that are not triggers; those that move are
       movers, each with its own parts */
    unsigned char *drawn = (unsigned char *)calloc((size_t)(nmodel ? nmodel : 1), 1);
    int *own = (int *)malloc((size_t)(nmodel ? nmodel : 1) * sizeof(int));
    for (int i = 0; i < nmodel; i++) own[i] = -1;
    if (nmodel) drawn[0] = 1;
    for (int i = 0; i < m->nent; i++) {
        const char *mo = g3d_bsp_entity_value(&m->ent[i], "model");
        if (mo[0] != '*') continue;
        int k = atoi(mo + 1);
        if (k <= 0 || k >= nmodel) continue;
        const char *cl = g3d_bsp_entity_value(&m->ent[i], "classname");
        drawn[k] = strncmp(cl, "trigger_", 8) != 0;
        int kind = mover_kind(cl);
        if (!kind) continue;
        m->mov = (G3DBspMover *)realloc(m->mov, (size_t)(m->nmov + 1) * sizeof(G3DBspMover));
        G3DBspMover *mv = &m->mov[m->nmov];
        float q0[3], q1[3];
        if (!model_bounds(f, k, q0, q1)) continue;
        mover_make(mv, &m->ent[i], kind, q0, q1, sc);
        mv->ent = i; mv->model = k; mv->group = m->nmov;
        own[k] = m->nmov++;
    }
    link_doors(m);
    /* the triangles, by texture */
    int *slot = (int *)malloc((size_t)(m->ntex ? m->ntex : 1) * sizeof(int));
    for (int i = 0; i < m->ntex; i++) slot[i] = -1;
    int *cap = NULL;
    for (int mi = 0; mi < nmodel; mi++) {
        if (!drawn[mi]) continue;
        int mover = own[mi];
        const unsigned char *md = f->l[L_MODEL].p + mi * 64;
        int first = rd32(md + 56), num = rd32(md + 60);
        for (int fi = first; fi < first + num && fi < nface; fi++) {
            if (fi < 0) continue;
            const unsigned char *fc = f->l[L_FACE].p + fi * 20;
            int plane = ru16(fc), side = rd16(fc + 2), fe = rd32(fc + 4), ne = rd16(fc + 8), ti = ru16(fc + 10);
            if (plane >= nplane || ti >= ntinfo || ne < 3 || fe < 0 || fe + ne > nsedge) continue;
            const unsigned char *tf = f->l[L_TINFO].p + ti * 40;
            int tex = rd32(tf + 32);
            if (tex < 0 || tex >= m->ntex) continue;
            char tn[16]; int tw, th;
            miptex(f, tex, tn, &tw, &th);
            if (texture_skipped(tn) || tw <= 0 || th <= 0) continue;
            int kind = texture_kind(tn);
            if (kind == G3D_BSP_SKY) { if (m->sky < 0) m->sky = tex; continue; }
            float sv[4], tv[4];
            for (int k = 0; k < 4; k++) { sv[k] = rf32(tf + k * 4); tv[k] = rf32(tf + 16 + k * 4); }
            const unsigned char *pl = f->l[L_PLANE].p + plane * 20;
            float nx = rf32(pl), ny = rf32(pl + 4), nz = rf32(pl + 8);
            if (side) { nx = -nx; ny = -ny; nz = -nz; }
            int s = mover < 0 ? slot[tex] : -1;
            if (mover >= 0) for (int q = m->npart - 1; q >= 0 && m->part[q].mover == mover; q--) if (m->part[q].tex == tex) { s = q; break; }
            if (s < 0) {
                s = m->npart++;
                if (mover < 0) slot[tex] = s;
                m->part = (G3DBspPart *)realloc(m->part, (size_t)m->npart * sizeof(G3DBspPart));
                cap = (int *)realloc(cap, (size_t)m->npart * sizeof(int));
                m->part[s].tex = tex; m->part[s].kind = kind; m->part[s].v = NULL; m->part[s].n = 0; cap[s] = 0;
                m->part[s].mover = mover;
            }
            G3DBspPart *pt = &m->part[s];
            if (pt->n + (ne - 2) * 3 > cap[s]) {
                cap[s] = (pt->n + (ne - 2) * 3) * 2;
                pt->v = (G3DVertex *)realloc(pt->v, (size_t)cap[s] * sizeof(G3DVertex));
            }
            G3DVertex poly[64];
            int np = 0;
            for (int k = 0; k < ne && np < 64; k++) {
                int se = rd32(f->l[L_SEDGE].p + (fe + k) * 4);
                int ei = se < 0 ? -se : se;
                if (ei >= nedge) { np = 0; break; }
                int vi = ru16(f->l[L_EDGE].p + ei * 4 + (se < 0 ? 2 : 0));
                if (vi >= nvert) { np = 0; break; }
                const unsigned char *vp = f->l[L_VERT].p + vi * 12;
                float x = rf32(vp), y = rf32(vp + 4), z = rf32(vp + 8);
                G3DVertex *o = &poly[np++];
                o->position[0] = (float)(-x * sc); o->position[1] = (float)(z * sc); o->position[2] = (float)(y * sc);
                o->normal[0] = -nx; o->normal[1] = nz; o->normal[2] = ny;
                o->texcoord[0] = (x * sv[0] + y * sv[1] + z * sv[2] + sv[3]) / (float)tw;
                o->texcoord[1] = (x * tv[0] + y * tv[1] + z * tv[2] + tv[3]) / (float)th;
            }
            for (int k = 1; k + 1 < np; k++) {                  /* a fan */
                pt->v[pt->n++] = poly[0]; pt->v[pt->n++] = poly[k + 1]; pt->v[pt->n++] = poly[k];
            }
        }
    }
    free(slot); free(cap); free(drawn); free(own);
    return m;
}

G3DBspMap *g3d_bsp_map(const G3DBsp *b, const char *name, double scale) {
    if (!name) return NULL;
    BspFile f; unsigned char *owned;
    G3DBspMap *m = load_map(b, name, scale, &f, &owned);
    free(owned);
    return m;
}

void g3d_bsp_map_free(G3DBspMap *m) {
    if (!m) return;
    for (int i = 0; i < m->npart; i++) free(m->part[i].v);
    for (int i = 0; i < m->nent; i++) { for (int k = 0; k < m->ent[i].n; k++) free(m->ent[i].kv[k].value); free(m->ent[i].kv); }
    free(m->part); free(m->ent); free(m->mov);
    free(m);
}

/* the RGBA of texture t of file f */
static unsigned char *image_of(const G3DBsp *b, const BspFile *f, int t, int *width, int *height, char name[16]) {
    int w, h;
    const unsigned char *px = miptex(f, t, name, &w, &h);
    if (!px) return NULL;
    const unsigned char *pal = b ? b->pal : NULL;
    unsigned char grey[768];
    if (f->version == 30) {                                     /* Half-Life: its palette after its four mip levels */
        long after = (long)w * h + (long)(w / 2) * (h / 2) + (long)(w / 4) * (h / 4) + (long)(w / 8) * (h / 8);
        const unsigned char *pp = px + after;
        if (pp + 2 + 768 <= f->data + f->size && ru16(pp) == 256) pal = pp + 2;
    }
    if (!pal) { for (int i = 0; i < 256; i++) grey[i * 3] = grey[i * 3 + 1] = grey[i * 3 + 2] = (unsigned char)i; pal = grey; }
    int sky = texture_kind(name) == G3D_BSP_SKY && w == 2 * h;
    int ow = sky ? w / 2 : w;
    unsigned char *img = (unsigned char *)malloc((size_t)ow * h * 4);
    if (!img) return NULL;
    int holes = name[0] == '{';                                  /* masked textures: the last colour is a hole */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < ow; x++) {
            int c = px[y * w + x];
            if (sky && c == 0) c = px[y * w + ow + x];          /* the back (right half) under the clouds (left) */
            unsigned char *o = img + ((size_t)y * ow + x) * 4;
            o[0] = pal[c * 3]; o[1] = pal[c * 3 + 1]; o[2] = pal[c * 3 + 2];
            o[3] = holes && c == 255 ? 0 : 255;
        }
    *width = ow; *height = h;
    return img;
}

unsigned char *g3d_bsp_image(const G3DBsp *b, const char *map, int t, int *width, int *height, char name[16]) {
    BspFile f; unsigned char *owned;
    if (!map || !open_file(b, map, &f, &owned)) { free(owned); return NULL; }
    unsigned char *img = image_of(b, &f, t, width, height, name);
    free(owned);
    return img;
}

/* ---- loaded in the engine ------------------------------------------------------------------------------------------- */
static struct {
    G3DBspMap *map;
    G3DModel *liquids;
    void *sky;
    float k;                        /* strength of its lights, 0 = off */
    float *light; int nlight;       /* x, y, z, range, intensity, r, g, b */
    G3DModel **mmodel;              /* the model of each mover (NULL: a trigger) */
} g_bsp;

static G3DModel *make_model(G3DBspPart **parts, int np, void **textures, const char *name) {
    if (np <= 0) return NULL;
    G3DMesh *meshes = (G3DMesh *)calloc((size_t)np, sizeof(G3DMesh));
    void **tx = (void **)calloc((size_t)np, sizeof(void *));
    int nout = 0;
    for (int i = 0; i < np; i++) {
        G3DBspPart *p = parts[i];
        if (p->n < 3) continue;
        uint32_t *idx = (uint32_t *)malloc((size_t)p->n * sizeof(uint32_t));
        for (int k = 0; k < p->n; k++) idx[k] = (uint32_t)k;
        char mname[32]; snprintf(mname, sizeof(mname), "bsp_%d", p->tex);
        G3DMesh *mesh = g3d_mesh_create(mname, p->v, (uint32_t)p->n, idx, (uint32_t)p->n);
        free(idx);
        if (!mesh) continue;
        meshes[nout] = *mesh; g3d_handle_del(mesh); free(mesh);
        g3d_mesh_calculate_bounds(&meshes[nout]);
        g3d_mesh_upload_gpu(&meshes[nout]);
        tx[nout] = textures[i];
        nout++;
    }
    if (!nout) { free(meshes); free(tx); return NULL; }
    G3DModel *model = (G3DModel *)calloc(1, sizeof(G3DModel));
    g3d_handle_add(G3D_HT_G3DModel, model);
    model->meshes = meshes;
    model->mesh_count = (uint32_t)nout;
    model->mesh_textures = tx;
    model->albedo_texture = tx[0];
    strncpy(model->filepath, name, sizeof(model->filepath) - 1);
    g3d_model_calculate_bounds(model);
    return model;
}

static void *upload(const char *name, unsigned char *img, int w, int h) {
    if (!img) return NULL;
    G3DTexture *t = g3d_texture_create_from_data(name, (uint32_t)w, (uint32_t)h, 4, img);
    free(img);
    if (t) g3d_texture_upload_gpu(t);
    return t;
}

G3DModel *g3d_bsp_load(G3DBsp *b, const char *name, double scale) {
    if (!name) return NULL;
    BspFile f; unsigned char *owned;
    G3DBspMap *m = load_map(b, name, scale, &f, &owned);
    if (!m) { free(owned); return NULL; }
    void **tex = (void **)calloc((size_t)(m->ntex ? m->ntex : 1), sizeof(void *));
    G3DBspPart **solid = (G3DBspPart **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(*solid));
    G3DBspPart **liq = (G3DBspPart **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(*liq));
    void **ts = (void **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(void *));
    void **tl = (void **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(void *));
    int ns = 0, nl = 0;
    for (int i = 0; i < m->npart; i++) {
        int t = m->part[i].tex, w, h; char tn[16];
        if (!tex[t]) { unsigned char *img = image_of(b, &f, t, &w, &h, tn); char nm[40]; snprintf(nm, sizeof(nm), "bsp:%s", tn); tex[t] = upload(nm, img, w, h); }
        if (m->part[i].mover >= 0) continue;
        if (m->part[i].kind == G3D_BSP_LIQUID) { liq[nl] = &m->part[i]; tl[nl++] = tex[t]; }
        else { solid[ns] = &m->part[i]; ts[ns++] = tex[t]; }
    }
    G3DModel *model = make_model(solid, ns, ts, name);
    g3d_bsp_movers_clear();
    free(g_bsp.mmodel);
    g_bsp.mmodel = (G3DModel **)calloc((size_t)(m->nmov ? m->nmov : 1), sizeof(G3DModel *));
    for (int k = 0; k < m->nmov; k++) {                     /* each door, platform or button: a model of its own */
        int n = 0;
        for (int i = 0; i < m->npart; i++)
            if (m->part[i].mover == k) { solid[n] = &m->part[i]; ts[n++] = tex[m->part[i].tex]; }
        char nm[64]; snprintf(nm, sizeof(nm), "%s*%d", name, m->mov[k].model);
        g_bsp.mmodel[k] = make_model(solid, n, ts, nm);
    }
    if (g_bsp.map) g3d_bsp_map_free(g_bsp.map);
    g_bsp.liquids = make_model(liq, nl, tl, "liquids");
    g_bsp.sky = NULL;
    if (m->sky >= 0) { int w, h; char tn[16]; unsigned char *img = image_of(b, &f, m->sky, &w, &h, tn); g_bsp.sky = upload("bsp:sky", img, w, h); }
    free(solid); free(liq); free(ts); free(tl); free(tex); free(owned);
    /* the lights: "light*" entities, their "light" value (300) the reach in units */
    free(g_bsp.light); g_bsp.light = NULL; g_bsp.nlight = 0;
    for (int i = 0; i < m->nent; i++) {
        const G3DBspEntity *e = &m->ent[i];
        if (strncmp(g3d_bsp_entity_value(e, "classname"), "light", 5)) continue;
        const char *lv = g3d_bsp_entity_value(e, "light");
        double v = lv[0] ? atof(lv) : 300.0;
        if (v <= 0) continue;
        float r = 1.0f, g = 0.92f, bl = 0.8f;
        const char *col = g3d_bsp_entity_value(e, "_color");
        if (col[0]) {
            float c[3] = { 1, 1, 1 };
            if (sscanf(col, "%f %f %f", &c[0], &c[1], &c[2]) == 3) {
                float mx = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
                if (mx > 0) { r = c[0] / mx; g = c[1] / mx; bl = c[2] / mx; }
            }
        }
        g_bsp.light = (float *)realloc(g_bsp.light, (size_t)(g_bsp.nlight + 1) * 8 * sizeof(float));
        float *L = g_bsp.light + g_bsp.nlight++ * 8;
        L[0] = e->pos[0]; L[1] = e->pos[1]; L[2] = e->pos[2];
        L[3] = (float)(v * m->scale); L[4] = (float)(v / 300.0);
        L[5] = r; L[6] = g; L[7] = bl;
    }
    g_bsp.map = m;
    int tris = 0;
    for (int i = 0; i < m->npart; i++) tris += m->part[i].n / 3;
    g3d_log(G3D_LOG_INFO, "BSP loaded: %s (%d textures, %d triangles, %d entities, %d lights, %d movers%s)\n", name, m->ntex, tris,
            m->nent, g_bsp.nlight, m->nmov, g_bsp.liquids ? ", liquids" : "");
    return model;
}

G3DModel *g3d_bsp_liquids(void) { return g_bsp.liquids; }
void *g3d_bsp_sky_texture(void) { return g_bsp.sky; }
int g3d_bsp_entity_count(void) { return g_bsp.map ? g_bsp.map->nent : 0; }
const G3DBspEntity *g3d_bsp_entity(int i) { return g_bsp.map && i >= 0 && i < g_bsp.map->nent ? &g_bsp.map->ent[i] : NULL; }
int g3d_bsp_entity_find(const char *classname, int from) {
    if (!g_bsp.map || !classname) return -1;
    for (int i = from < 0 ? 0 : from; i < g_bsp.map->nent; i++)
        if (!strcmp(g3d_bsp_entity_value(&g_bsp.map->ent[i], "classname"), classname)) return i;
    return -1;
}
void g3d_bsp_set_lights(float strength) { g_bsp.k = strength < 0 ? 0 : strength; }
int g3d_bsp_light_count(void) { return g_bsp.nlight; }

#define BSP_LIGHT_VIEW 60.0f
void g3d_bsp_frame_lights(Vec3 cam) {
    if (g_bsp.k <= 0.0f) return;
    for (int i = 0; i < g_bsp.nlight; i++) {
        const float *L = g_bsp.light + i * 8;
        float dx = L[0] - cam.x, dy = L[1] - cam.y, dz = L[2] - cam.z;
        if (dx * dx + dy * dy + dz * dz > (BSP_LIGHT_VIEW + L[3]) * (BSP_LIGHT_VIEW + L[3])) continue;
        G3DFrameLight *fl = g3d_frame_light_add();
        if (!fl) return;
        fl->type = G3D_LIGHT_TYPE_POINT; fl->lid = -1;
        fl->pos = vec3_make(L[0], L[1], L[2]); fl->dir = vec3_make(0, -1, 0);
        fl->col[0] = L[5]; fl->col[1] = L[6]; fl->col[2] = L[7];
        fl->intensity = g_bsp.k * L[4]; fl->range = L[3]; fl->cone = 0.0f;
    }
}

/* ---- what moves, in the engine ------------------------------------------------------------------------------------ */
typedef struct {
    int entity, box;
    double p, len;                  /* how far along its path; its length */
    int state;                      /* 0 at rest, 1 opening, 2 open, 3 closing */
    double timer;
    int named, touch, held, armed, used;
    unsigned inside;                /* characters inside (a trigger) */
    float tmn[3], tmx[3];           /* where it is touched (a door: its group's, 60 units round) */
} BMov;
static BMov *g_bm; static int g_nbm;
#define BSP_COUNTERS 4096
static int g_count[BSP_COUNTERS];   /* how many times each trigger_counter was used */

#define BSP_U(n) ((float)((n) * g_bsp.map->scale))
static void bm_offset(const G3DBspMover *mv, double p, float o[3]) {
    for (int c = 0; c < 3; c++) o[c] = mv->base[c];
    for (int s = 0; s < mv->nseg && p > 0; s++) {
        double l = sqrt(mv->seg[s][0] * mv->seg[s][0] + mv->seg[s][1] * mv->seg[s][1] + mv->seg[s][2] * mv->seg[s][2]);
        double t = l > 0 ? (p < l ? p / l : 1.0) : 1.0;
        for (int c = 0; c < 3; c++) o[c] += (float)(mv->seg[s][c] * t);
        p -= l;
    }
}
static void bm_box(const G3DBspMover *mv, double p, float mn[3], float mx[3]) {
    float o[3]; bm_offset(mv, p, o);
    for (int c = 0; c < 3; c++) { mn[c] = mv->mn[c] + o[c]; mx[c] = mv->mx[c] + o[c]; }
}
static void bm_place(int i) {
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    BMov *b = &g_bm[i];
    float o[3], mn[3], mx[3];
    bm_offset(mv, b->p, o); bm_box(mv, b->p, mn, mx);
    if (b->entity >= 0) g3d_entity_impl_set_position(b->entity, o[0], o[1], o[2]);
    if (b->box >= 0) g3d_collider_set_box(b->box, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
}
/* is a character in the box grown by g (its radius too); standing: with its feet on the top of it */
static int chars_in(const float mn[3], const float mx[3], float g, int standing, int *who) {
    for (int id = 1; id < g3d_char_max(); id++) {
        float x, y, z, r, h;
        if (!g3d_char_info(id, &x, &y, &z, &r, &h)) continue;
        if (x + r < mn[0] - g || x - r > mx[0] + g || z + r < mn[2] - g || z - r > mx[2] + g) continue;
        if (standing ? fabsf(y - mx[1]) < 0.25f : (y + h > mn[1] - g && y < mx[1] + g)) { if (who) *who = id; return 1; }
    }
    return 0;
}

int g3d_bsp_movers_spawn(int scene) {
    g3d_bsp_movers_clear();
    if (!g_bsp.map || !g3d_scene_impl_get(scene)) return 0;
    const G3DBspMap *m = g_bsp.map;
    g_bm = (BMov *)calloc((size_t)(m->nmov ? m->nmov : 1), sizeof(BMov));
    memset(g_count, 0, sizeof(g_count));
    g_nbm = m->nmov;
    int made = 0;
    for (int i = 0; i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        const G3DBspEntity *e = &m->ent[mv->ent];
        BMov *b = &g_bm[i];
        b->entity = b->box = -1; b->armed = 1;
        b->named = g3d_bsp_entity_value(e, "targetname")[0] != 0;
        for (int s = 0; s < mv->nseg; s++)
            b->len += sqrt(mv->seg[s][0] * mv->seg[s][0] + mv->seg[s][1] * mv->seg[s][1] + mv->seg[s][2] * mv->seg[s][2]);
        memcpy(b->tmn, mv->mn, sizeof(b->tmn)); memcpy(b->tmx, mv->mx, sizeof(b->tmx));
        if (mv->kind == G3D_BSP_TRIGGER || mv->kind == G3D_BSP_TELEPORT) {
            b->touch = !((int)key_num(e, "spawnflags", 0) & 1) || mv->kind == G3D_BSP_TELEPORT;
            continue;
        }
        if (mv->kind == G3D_BSP_PLAT && b->named) { b->held = 1; b->p = b->len; b->state = 2; }   /* up until used */
        if (g_bsp.mmodel && g_bsp.mmodel[i]) {
            b->entity = g3d_model_spawn(scene, g_bsp.mmodel[i], 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            made++;
        }
        float mn[3], mx[3]; bm_box(mv, b->p, mn, mx);
        b->box = g3d_collider_add_box(mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
        bm_place(i);
    }
    /* doors open to whoever comes within 60 units of their group, unless something else opens them */
    for (int i = 0; i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        if (mv->kind != G3D_BSP_DOOR || mv->group != i) continue;
        int named = 0, shot = 0;
        float mn[3], mx[3];
        memcpy(mn, mv->mn, sizeof(mn)); memcpy(mx, mv->mx, sizeof(mx));
        for (int k = i; k < m->nmov; k++) {
            if (m->mov[k].group != i) continue;
            named |= g_bm[k].named;
            shot |= key_num(&m->ent[m->mov[k].ent], "health", 0) > 0;
            for (int c = 0; c < 3; c++) { if (m->mov[k].mn[c] < mn[c]) mn[c] = m->mov[k].mn[c]; if (m->mov[k].mx[c] > mx[c]) mx[c] = m->mov[k].mx[c]; }
        }
        float g = shot ? BSP_U(4) : BSP_U(60), gy = shot ? BSP_U(4) : BSP_U(8);
        for (int c = 0; c < 3; c++) { mn[c] -= c == 1 ? gy : g; mx[c] += c == 1 ? gy : g; }
        g_bm[i].touch = !named || shot;                 /* shot ones: touched, as there is nothing to shoot with */
        memcpy(g_bm[i].tmn, mn, sizeof(mn)); memcpy(g_bm[i].tmx, mx, sizeof(mx));
    }
    for (int i = 0; i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        if (mv->kind == G3D_BSP_BUTTON || mv->kind == G3D_BSP_SECRET) g_bm[i].touch = mv->kind == G3D_BSP_BUTTON || !g_bm[i].named;
    }
    g3d_log(G3D_LOG_INFO, "BSP: %d movers, %d triggers\n", made, m->nmov - made);
    return made;
}

void g3d_bsp_movers_clear(void) {
    for (int i = 0; i < g_nbm; i++) {
        if (g_bm[i].entity >= 0) g3d_entity_impl_destroy(g_bm[i].entity);
        if (g_bm[i].box >= 0) g3d_collider_remove_box(g_bm[i].box);
    }
    free(g_bm); g_bm = NULL; g_nbm = 0;
}
int g3d_bsp_mover_count(void) { return g_nbm; }
int g3d_bsp_mover_state(int i) { return i >= 0 && i < g_nbm ? g_bm[i].state : -1; }

static void fire(const char *name, int depth);
static void fire_of(int ent, int depth) {          /* what entity ent targets */
    const G3DBspEntity *e = &g_bsp.map->ent[ent];
    const char *t = g3d_bsp_entity_value(e, "target");
    if (t[0]) fire(t, depth + 1);
    const char *msg = g3d_bsp_entity_value(e, "message");
    if (msg[0]) g3d_log(G3D_LOG_INFO, "bsp: %s\n", msg);
}
/* opens mover i (and its group): from rest, or keeps it open */
static void use(int i, int depth) {
    const G3DBspMap *m = g_bsp.map;
    const G3DBspMover *mv = &m->mov[i];
    if (mv->kind == G3D_BSP_TRIGGER) { fire_of(mv->ent, depth); return; }
    if (mv->kind == G3D_BSP_TELEPORT) { g_bm[i].used = 1; return; }
    if (mv->kind == G3D_BSP_PLAT) {
        BMov *b = &g_bm[i];
        if (b->held) { b->held = 0; b->state = 3; }             /* down, and from then on a platform */
        else if (b->state == 0 || b->state == 3) b->state = 1;
        return;
    }
    int g = mv->kind == G3D_BSP_DOOR ? mv->group : i;
    int toggle = mv->kind == G3D_BSP_DOOR && ((int)key_num(&m->ent[m->mov[g].ent], "spawnflags", 0) & 32);
    int opened = 0;
    for (int k = mv->kind == G3D_BSP_DOOR ? g : i; k < m->nmov; k++) {
        if (k != i && (mv->kind != G3D_BSP_DOOR || m->mov[k].kind != G3D_BSP_DOOR || m->mov[k].group != g)) continue;
        BMov *b = &g_bm[k];
        if (toggle && (b->state == 1 || b->state == 2)) { b->state = 3; continue; }
        if (b->state == 0 || b->state == 3) { b->state = 1; opened = 1; }
        else if (b->state == 2) b->timer = m->mov[k].wait;
        if (mv->kind != G3D_BSP_DOOR) break;
    }
    if (opened) fire_of(mv->ent, depth);                        /* a door or button fires its target as it opens */
}
static void fire(const char *name, int depth) {
    if (!name || !name[0] || depth > 16 || !g_bsp.map) return;
    const G3DBspMap *m = g_bsp.map;
    for (int i = 0; i < m->nmov; i++)
        if (!strcmp(g3d_bsp_entity_value(&m->ent[m->mov[i].ent], "targetname"), name)) use(i, depth);
    for (int i = 0; i < m->nent; i++) {                         /* relays and counters: no brushes */
        const G3DBspEntity *e = &m->ent[i];
        if (strcmp(g3d_bsp_entity_value(e, "targetname"), name)) continue;
        const char *cl = g3d_bsp_entity_value(e, "classname");
        if (!strcmp(cl, "trigger_relay")) fire_of(i, depth);
        else if (!strcmp(cl, "trigger_counter") && i < BSP_COUNTERS) {
            int need = (int)key_num(e, "count", 2);
            if (++g_count[i] == need) fire_of(i, depth);
        }
    }
}
int g3d_bsp_fire(const char *targetname) {
    if (!g_bsp.map || !g_bm || !targetname) return 0;
    int n = 0;
    for (int i = 0; i < g_bsp.map->nmov; i++)
        if (!strcmp(g3d_bsp_entity_value(&g_bsp.map->ent[g_bsp.map->mov[i].ent], "targetname"), targetname)) n++;
    fire(targetname, 0);
    return n;
}

static void teleport(int i, int who) {
    const G3DBspMap *m = g_bsp.map;
    const char *t = g3d_bsp_entity_value(&m->ent[m->mov[i].ent], "target");
    for (int k = 0; k < m->nent; k++)
        if (!strcmp(g3d_bsp_entity_value(&m->ent[k], "targetname"), t)) {
            const float *p = m->ent[k].pos;
            g3d_char_set_position(who, p[0], p[1] - BSP_U(24) + 0.05f, p[2]);   /* its feet: 24 units under */
            return;
        }
}

void g3d_bsp_frame_movers(double seconds) {
    static double last = -1.0;
    double dt = last < 0 ? 0.0 : seconds - last;
    last = seconds;
    if (dt < 0) dt = 0; if (dt > 0.1) dt = 0.1;
    if (!g_bm || !g_bsp.map) return;
    const G3DBspMap *m = g_bsp.map;
    for (int i = 0; i < g_nbm && i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        BMov *b = &g_bm[i];
        float mn[3], mx[3];
        if (mv->kind == G3D_BSP_TRIGGER || mv->kind == G3D_BSP_TELEPORT) {   /* fired as somebody goes in */
            if (b->timer > 0) { b->timer -= dt; continue; }
            if (!b->touch || (mv->kind == G3D_BSP_TELEPORT && b->named && !b->used) || (mv->wait < 0 && b->used && mv->kind == G3D_BSP_TRIGGER)) continue;
            int n = g3d_char_max(); if (n > 32) n = 32;
            for (int id = 1; id < n; id++) {
                float x, y, z, r, h;
                unsigned bit = 1u << id;
                int in = g3d_char_info(id, &x, &y, &z, &r, &h) && x + r > mv->mn[0] && x - r < mv->mx[0] &&
                         z + r > mv->mn[2] && z - r < mv->mx[2] && y + h > mv->mn[1] && y < mv->mx[1];
                if (in && !(b->inside & bit)) {
                    if (mv->kind == G3D_BSP_TELEPORT) { teleport(i, id); in = 0; }
                    else { b->used = 1; b->timer = mv->wait > 0 ? mv->wait : 0; fire_of(mv->ent, 0); }
                }
                if (in) b->inside |= bit; else b->inside &= ~bit;
            }
            continue;
        }
        /* touched: a door group, a button, a platform stepped on */
        if (mv->kind == G3D_BSP_PLAT) {
            if (!b->held) {
                bm_box(mv, b->p, mn, mx);
                int on = chars_in(mn, mx, -0.05f, 1, NULL);
                if (on && b->armed && b->state == 0) { b->state = 1; b->armed = 0; }
                if (on && b->state == 2 && b->timer < 1.0) b->timer = 1.0;   /* it waits while somebody is on it */
                if (!on && b->state == 0) b->armed = 1;
            }
        } else if (b->touch && b->state != 1) {
            int t = mv->kind == G3D_BSP_DOOR ? chars_in(b->tmn, b->tmx, 0.0f, 0, NULL) : (bm_box(mv, b->p, mn, mx), chars_in(mn, mx, 0.1f, 0, NULL));
            if (t && (b->state == 0 || (mv->kind == G3D_BSP_DOOR && (b->state == 2 || b->state == 3)))) use(i, 0);
        }
        if (b->state == 2 && !b->held) {
            if (mv->wait < 0) continue;
            b->timer -= dt;
            if (b->timer <= 0) b->state = 3;
        }
        if (b->state != 1 && b->state != 3) continue;
        double target = b->state == 1 ? b->len : 0.0, step = mv->speed * dt;
        double np = b->p < target ? (b->p + step > target ? target : b->p + step) : (b->p - step < target ? target : b->p - step);
        bm_box(mv, np, mn, mx);
        /* closing on somebody: it opens again (a platform coming down on somebody goes back up) */
        if (b->state == 3 && mv->kind != G3D_BSP_BUTTON && chars_in(mn, mx, -0.02f, 0, NULL)) { b->state = 1; continue; }
        if (mv->kind == G3D_BSP_PLAT) {                       /* it carries who stands on it */
            float om[3], ox[3]; bm_box(mv, b->p, om, ox);
            for (int id = 1; id < g3d_char_max(); id++) {
                float x, y, z, r, h;
                if (!g3d_char_info(id, &x, &y, &z, &r, &h)) continue;
                if (x + r < om[0] || x - r > ox[0] || z + r < om[2] || z - r > ox[2]) continue;
                if (fabsf(y - ox[1]) < 0.25f && mx[1] > ox[1]) g3d_char_set_position(id, x, mx[1] + 0.01f, z);
            }
        }
        b->p = np;
        bm_place(i);
        if (np == target) {
            if (b->state == 1) { b->state = 2; b->timer = mv->wait; }
            else b->state = 0;
        }
    }
}
