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
#include "libmod_3d_wldmap.h"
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
    struct { char name[16]; const unsigned char *p; long len; int own_pal; } *wtex; int nwtex;   /* textures of .wad files */
    char root[4][512]; int nroot;           /* its folders (Half-Life's valve): where gfx/env/ (its skies) is */
};
/* a folder of its data; that of a maps/ folder too */
static void add_root(G3DBsp *b, const char *dir) {
    if (!dir || !dir[0] || b->nroot >= 4) return;
    char d[512]; snprintf(d, sizeof(d), "%s", dir);
    size_t n = strlen(d);
    while (n > 1 && (d[n - 1] == '/' || d[n - 1] == '\\')) d[--n] = 0;
    for (int i = 0; i < b->nroot; i++) if (!strcmp(b->root[i], d)) return;
    memcpy(b->root[b->nroot++], d, sizeof(d));
    if (n > 5 && (!strcmp(d + n - 5, "/maps") || !strcmp(d + n - 5, "\\maps"))) { d[n - 5] = 0; add_root(b, d); }
}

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
/* a .wad (WAD2 of Quake, WAD3 of Half-Life): its textures, by name. The first one found wins */
static void add_wad(G3DBsp *b, const char *path) {
    long n;
    unsigned char *p = read_all(path, &n);
    if (!p) return;
    if (n < 12 || (memcmp(p, "WAD2", 4) && memcmp(p, "WAD3", 4))) { free(p); return; }
    keep(b, p);
    int own = p[3] == '3';
    int32_t num = rd32(p + 4), dir = rd32(p + 8);
    if (num < 0 || dir < 12 || (long)dir + (long)num * 32 > n) { g3d_log(G3D_LOG_WARN, "bsp: broken WAD %s\n", path); return; }
    int added = 0;
    for (int i = 0; i < num; i++) {
        const unsigned char *e = p + dir + i * 32;
        int32_t pos = rd32(e), size = rd32(e + 4);
        if ((e[12] != 0x43 && e[12] != 0x44) || e[13] || pos < 0 || size < 40 || (long)pos + size > n) continue;
        b->wtex = realloc(b->wtex, (size_t)(b->nwtex + 1) * sizeof(*b->wtex));
        lower(b->wtex[b->nwtex].name, (const char *)e + 16, 16);
        b->wtex[b->nwtex].p = p + pos; b->wtex[b->nwtex].len = size; b->wtex[b->nwtex].own_pal = own;
        b->nwtex++; added++;
    }
    g3d_log(G3D_LOG_INFO, "bsp: %s: %d textures\n", path, added);
}
static int find_wtex(const G3DBsp *b, const char *name) {
    if (!b) return -1;
    char lo[16]; lower(lo, name, sizeof(lo));
    for (int i = 0; i < b->nwtex; i++) if (!strcmp(b->wtex[i].name, lo)) return i;
    return -1;
}
static int cmp_str(const void *a, const void *c) { return strcmp((const char *)a, (const char *)c); }
/* a folder: its .pak and .wad files (in order: pak0, pak1...), its .bsp and palette.lmp, and those of maps/ and gfx/ */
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
            if (k == 0 && ends_with(n, ".wad")) { char f[1300]; snprintf(f, sizeof(f), "%s%s", d, n); add_wad(b, f); }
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
    if (is_dir(data)) { add_folder(b, data); add_root(b, data); }
    else {
        char dir[1024]; snprintf(dir, sizeof(dir), "%s", data);
        char *s = strrchr(dir, '/'), *bs = strrchr(dir, '\\');
        if (bs > s) s = bs;
        if (s) *s = 0; else snprintf(dir, sizeof(dir), ".");
        add_root(b, dir);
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

G3DBsp *g3d_bsp_open_wads(const char *list) {
    G3DBsp *b = (G3DBsp *)calloc(1, sizeof(G3DBsp));
    char all[2048]; snprintf(all, sizeof(all), "%s", list ? list : "");
    for (char *tok = strtok(all, ";"); tok; tok = strtok(NULL, ";")) {
        if (ends_with(tok, ".wad")) {
            add_wad(b, tok);
            char d[1024]; snprintf(d, sizeof(d), "%s", tok);
            char *sl = strrchr(d, '/'); if (sl) { *sl = 0; add_root(b, d); }
            continue;
        }
        if (!is_dir(tok)) continue;
        add_root(b, tok);
        DIR *dd = opendir(tok);
        struct dirent *de;
        while (dd && (de = readdir(dd))) {
            char f[1300]; snprintf(f, sizeof(f), "%s/%s", tok, de->d_name);
            if (ends_with(de->d_name, ".wad")) add_wad(b, f);
            else if (!strcmp(de->d_name, "palette.lmp") && !b->has_pal) {
                long n; unsigned char *p = read_all(f, &n);
                if (p && n >= 768) { memcpy(b->pal, p, 768); b->has_pal = 1; }
                free(p);
            }
        }
        if (dd) closedir(dd);
        char gp[1300]; snprintf(gp, sizeof(gp), "%s/gfx/palette.lmp", tok);
        long n; unsigned char *p = b->has_pal ? NULL : read_all(gp, &n);
        if (p && n >= 768) { memcpy(b->pal, p, 768); b->has_pal = 1; }
        free(p);
    }
    return b;
}

void g3d_bsp_close(G3DBsp *b) {
    if (!b) return;
    for (int i = 0; i < b->nbuf; i++) free(b->buf[i]);
    free(b->buf); free(b->file); free(b->maps); free(b->wtex);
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
/* the direction of an entity in Quake's degrees: "angle", or the yaw of "angles" (pitch yaw roll, Half-Life) */
static double entity_angle(const G3DBspEntity *e) {
    const char *a = g3d_bsp_entity_value(e, "angle");
    if (a[0]) return atof(a);
    double p = 0, y = 0, r = 0;
    const char *as = g3d_bsp_entity_value(e, "angles");
    if (as[0]) sscanf(as, "%lf %lf %lf", &p, &y, &r);
    return y;
}
static void entity_place(G3DBspEntity *e, double sc) {
    double x = 0, y = 0, z = 0;
    const char *o = g3d_bsp_entity_value(e, "origin");
    if (o[0]) sscanf(o, "%lf %lf %lf", &x, &y, &z);
    e->pos[0] = (float)(-x * sc); e->pos[1] = (float)(z * sc); e->pos[2] = (float)(y * sc);
    double a = entity_angle(e);
    /* Quake: 0 = +x, 90 = +y; the engine: 0 = +z, 90 = +x. (cos a, sin a) -> (-cos a, sin a) */
    e->yaw = (float)(atan2(-cos(a * 3.14159265358979323846 / 180.0), sin(a * 3.14159265358979323846 / 180.0)) * 180.0 / 3.14159265358979323846);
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
        entity_place(e, sc);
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
    if (!strcmp(cl, "func_door_rotating")) return G3D_BSP_ROTATE;
    if (!strcmp(cl, "trigger_teleport")) return G3D_BSP_TELEPORT;
    if (!strcmp(cl, "trigger_changelevel")) return G3D_BSP_CHANGE;
    if (!strcmp(cl, "func_train")) return G3D_BSP_TRAIN;
    if (!strcmp(cl, "func_tracktrain")) return G3D_BSP_TRACKTRAIN;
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
/* Half-Life's see-through brushes (glass): render modes colour (1), texture (2) and additive (5) with an amount
   between 1 and 254; 0 if opaque */
static float entity_alpha(const G3DBspEntity *e) {
    int mode = (int)key_num(e, "rendermode", 0), amt = (int)key_num(e, "renderamt", 255);
    if ((mode != 1 && mode != 2 && mode != 5) || amt <= 0 || amt >= 255) return 0.0f;
    return amt / 255.0f;
}
/* how it moves, as Quake's doors.qc, plats.qc and buttons.qc */
static void mover_make(G3DBspMover *mv, const G3DBspEntity *e, int kind, const float q0[3], const float q1[3], double sc, int hl) {
    memset(mv, 0, sizeof(*mv));
    mv->kind = kind;
    mv->mn[0] = (float)(-q1[0] * sc); mv->mx[0] = (float)(-q0[0] * sc);
    mv->mn[1] = (float)(q0[2] * sc);  mv->mx[1] = (float)(q1[2] * sc);
    mv->mn[2] = (float)(q0[1] * sc);  mv->mx[2] = (float)(q1[1] * sc);
    double size[3] = { q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2] };
    double ang = entity_angle(e), a = ang * 3.14159265358979323846 / 180.0;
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
        case G3D_BSP_ROTATE: {                                   /* round its origin (or its middle) */
            double o[3] = { (q0[0] + q1[0]) * 0.5, (q0[1] + q1[1]) * 0.5, (q0[2] + q1[2]) * 0.5 };
            const char *os = g3d_bsp_entity_value(e, "origin");
            if (os[0]) sscanf(os, "%lf %lf %lf", &o[0], &o[1], &o[2]);
            to_engine(o, sc, mv->base);
            double deg = key_num(e, "distance", 90);
            mv->seg[0][0] = (float)((flags & 2) ? -deg : deg);
            mv->speed = (float)key_num(e, "speed", 100);
            mv->wait = (float)key_num(e, "wait", 3);
            if (mv->speed <= 0) mv->speed = 100;
            return;
        }
        case G3D_BSP_TRAIN: case G3D_BSP_TRACKTRAIN: {           /* its path is found as it is spawned */
            double o[3] = { (q0[0] + q1[0]) * 0.5, (q0[1] + q1[1]) * 0.5, (q0[2] + q1[2]) * 0.5 };
            if (kind == G3D_BSP_TRAIN && !hl) { o[0] = q0[0]; o[1] = q0[1]; o[2] = q0[2]; }   /* Quake's: its mins */
            const char *os = g3d_bsp_entity_value(e, "origin");
            if (kind == G3D_BSP_TRACKTRAIN && os[0]) sscanf(os, "%lf %lf %lf", &o[0], &o[1], &o[2]);
            to_engine(o, sc, mv->base);
            mv->speed = (float)(key_num(e, "speed", 100) * sc);
            mv->wait = 0;
            if (mv->speed <= 0) mv->speed = (float)(100 * sc);
            return;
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

/* ---- where its liquids are: the leaves of the BSP's trees (the world's, and those of brush entities with liquid),
   or a .map's liquid brushes. In Quake's units */
typedef struct { int kind, np; double (*pl)[4]; double mn[3], mx[3]; } LBrush;   /* inside: n . p <= d */
typedef struct { int head, force; float mn[3], mx[3], org[3]; } LRoot;   /* force: its kind if not empty (func_water) */
typedef struct {
    float (*plane)[4]; int nplane;
    int (*node)[3]; int nnode;                  /* plane, front, back (< 0: leaf -(c + 1)) */
    int *leaf; int nleaf;                       /* contents */
    LRoot *root; int nroot;
    LBrush *br; int nbr;
} LVol;

static int contents_kind(int c) {
    if (c == -3 || (c <= -9 && c >= -14)) return G3D_BSP_WATER;        /* water, and Half-Life's currents */
    if (c == -4) return G3D_BSP_ACID;                                    /* slime */
    if (c == -5) return G3D_BSP_LAVA;
    return 0;
}
static int name_kind(const char *n) {                                    /* "*lava1", "!toxicgrn", "*04water1" */
    char l[32]; int i = 0;
    for (; n[i] && i < 31; i++) l[i] = (char)tolower((unsigned char)n[i]);
    l[i] = 0;
    if (strstr(l, "lava")) return G3D_BSP_LAVA;
    if (strstr(l, "slime") || strstr(l, "toxic") || strstr(l, "acid")) return G3D_BSP_ACID;
    return G3D_BSP_WATER;
}
static int skin_kind(const G3DBspEntity *e) {                             /* func_water: its "skin" (-3 water) */
    const char *s = g3d_bsp_entity_value(e, "skin");
    int k = contents_kind(s[0] ? atoi(s) : -3);
    return k ? k : G3D_BSP_WATER;
}
static void vol_free(LVol *v) {
    if (!v) return;
    for (int i = 0; i < v->nbr; i++) free(v->br[i].pl);
    free(v->plane); free(v->node); free(v->leaf); free(v->root); free(v->br);
    free(v);
}
static int vol_tree(const LVol *v, int n, const double q[3]) {
    for (int guard = 0; n >= 0 && guard < 4096; guard++) {
        if (n >= v->nnode) return -1;
        int pl = v->node[n][0];
        if (pl < 0 || pl >= v->nplane) return -1;
        const float *P = v->plane[pl];
        n = v->node[n][P[0] * q[0] + P[1] * q[1] + P[2] * q[2] - P[3] >= 0 ? 1 : 2];
    }
    if (n >= 0) return -1;
    int li = -(n + 1);
    return li < v->nleaf ? v->leaf[li] : -1;
}
static int vol_at(const LVol *v, const double q[3]) {
    if (!v) return 0;
    for (int r = 0; r < v->nroot; r++) {
        const LRoot *R = &v->root[r];
        double p[3] = { q[0] - R->org[0], q[1] - R->org[1], q[2] - R->org[2] };
        if (r && (p[0] < R->mn[0] || p[0] > R->mx[0] || p[1] < R->mn[1] || p[1] > R->mx[1] || p[2] < R->mn[2] || p[2] > R->mx[2])) continue;
        int c = vol_tree(v, R->head, p);
        int k = R->force ? (c != -1 && c != 0 ? R->force : 0) : contents_kind(c);
        if (k) return k;
    }
    for (int i = 0; i < v->nbr; i++) {
        const LBrush *b = &v->br[i];
        if (q[0] < b->mn[0] || q[0] > b->mx[0] || q[1] < b->mn[1] || q[1] > b->mx[1] || q[2] < b->mn[2] || q[2] > b->mx[2]) continue;
        int in = 1;
        for (int k = 0; k < b->np && in; k++) if (b->pl[k][0] * q[0] + b->pl[k][1] * q[1] + b->pl[k][2] * q[2] > b->pl[k][3]) in = 0;
        if (in) return b->kind;
    }
    return 0;
}
int g3d_bsp_map_liquid(const G3DBspMap *m, float x, float y, float z) {
    if (!m || !m->vol || m->scale <= 0) return 0;
    double q[3] = { -x / m->scale, z / m->scale, y / m->scale };
    return vol_at((const LVol *)m->vol, q);
}


/* ---- baked light: the lightmaps of the faces (Quake's grey, Half-Life's RGB; one luxel each 16 texels), all in one
   picture (an atlas). Each face's styles are added up (its switchable lights, on). Faces without one (water, sky) get a
   white corner: fully lit, as in Quake ---- */
typedef struct { int x, y, w, h; float smin, tmin; } LFace;        /* w 0: none; -1: fully lit */
static double g_lm_bright = 1.0;                                  /* G3D_BSP_LIGHTMAPS: 0 none */
void g3d_bsp_set_lightmaps(float brightness) { g_lm_bright = brightness < 0 ? 0 : brightness; }
static LFace *g_lm_sort;
static int lm_cmp(const void *a, const void *b) {
    const LFace *A = &g_lm_sort[*(const int *)a], *B = &g_lm_sort[*(const int *)b];
    return B->h != A->h ? B->h - A->h : *(const int *)a - *(const int *)b;
}
/* the s, t of a vertex on a face's texture (the coordinates of the file, as the compiler lit them) */
static void lm_st(const unsigned char *tf, const unsigned char *vp, double *s, double *t) {
    double x = rf32(vp), y = rf32(vp + 4), z = rf32(vp + 8);
    *s = x * rf32(tf) + y * rf32(tf + 4) + z * rf32(tf + 8) + rf32(tf + 12);
    *t = x * rf32(tf + 16) + y * rf32(tf + 20) + z * rf32(tf + 24) + rf32(tf + 28);
}
static LFace *lm_build(G3DBspMap *m, const BspFile *f, const unsigned char *drawn, int nmodel) {
    int nface = f->l[L_FACE].len / 20, nvert = f->l[L_VERT].len / 12, ntinfo = f->l[L_TINFO].len / 40;
    int nedge = f->l[L_EDGE].len / 4, nsedge = f->l[L_SEDGE].len / 4, bpp = f->version == 30 ? 3 : 1;
    long nlight = f->l[L_LIGHT].len;
    if (g_lm_bright <= 0 || nlight <= 0 || nface <= 0) return NULL;
    LFace *lf = (LFace *)calloc((size_t)nface, sizeof(LFace));
    int *order = (int *)malloc((size_t)nface * sizeof(int)), no = 0, any_white = 0;
    long area = 0;
    for (int mi = 0; mi < nmodel; mi++) {
        if (!drawn[mi]) continue;
        const unsigned char *md = f->l[L_MODEL].p + mi * 64;
        int first = rd32(md + 56), num = rd32(md + 60);
        for (int fi = first; fi < first + num && fi < nface; fi++) {
            if (fi < 0) continue;
            const unsigned char *fc = f->l[L_FACE].p + fi * 20;
            int fe = rd32(fc + 4), ne = rd16(fc + 8), ti = ru16(fc + 10), ofs = rd32(fc + 16);
            if (ti >= ntinfo || ne < 3 || fe < 0 || fe + ne > nsedge) continue;
            const unsigned char *tf = f->l[L_TINFO].p + ti * 40;
            double s0 = 1e30, s1 = -1e30, t0 = 1e30, t1 = -1e30;
            for (int k = 0; k < ne; k++) {
                int se = rd32(f->l[L_SEDGE].p + (fe + k) * 4), ei = se < 0 ? -se : se;
                if (ei >= nedge) break;
                int vi = ru16(f->l[L_EDGE].p + ei * 4 + (se < 0 ? 2 : 0));
                if (vi >= nvert) break;
                double sv, tv; lm_st(tf, f->l[L_VERT].p + vi * 12, &sv, &tv);
                if (sv < s0) s0 = sv; if (sv > s1) s1 = sv;
                if (tv < t0) t0 = tv; if (tv > t1) t1 = tv;
            }
            int bs0 = (int)floor(s0 / 16), bs1 = (int)ceil(s1 / 16), bt0 = (int)floor(t0 / 16), bt1 = (int)ceil(t1 / 16);
            int w = bs1 - bs0 + 1, h = bt1 - bt0 + 1;
            if (ofs < 0 || fc[12] == 255 || w <= 0 || h <= 0 || w > 256 || h > 256 || ofs + (long)w * h * bpp > nlight) { lf[fi].w = -1; any_white = 1; continue; }
            lf[fi].w = w; lf[fi].h = h; lf[fi].smin = (float)(bs0 * 16); lf[fi].tmin = (float)(bt0 * 16);
            order[no++] = fi; area += (long)(w + 2) * (h + 2);
        }
    }
    if (!no) { free(order); free(lf); return NULL; }
    g_lm_sort = lf;
    qsort(order, (size_t)no, sizeof(int), lm_cmp);
    /* shelves: the tallest first; a white block of 4 at the start */
    int W = 256;
    while ((long)W * W < area * 5 / 4 && W < 4096) W *= 2;
    int H = 0;
    for (;;) {
        int x = 4, y = 0, row = 4, ok = 1;
        for (int k = 0; k < no; k++) {
            LFace *r = &lf[order[k]];
            if (x + r->w + 2 > W) { x = 0; y += row; row = 0; }
            if (r->w + 2 > W) { ok = 0; break; }
            r->x = x; r->y = y;
            x += r->w + 2;
            if (r->h + 2 > row) row = r->h + 2;
        }
        H = y + row;
        if (ok && H <= W) break;
        if (W >= 4096) { if (ok && H <= 4096) break; free(order); free(lf); g3d_log(G3D_LOG_WARN, "bsp: lightmaps do not fit: none\n"); return NULL; }
        W *= 2;
    }
    int Hp = 4; while (Hp < H) Hp *= 2;
    H = Hp;
    unsigned char *img = (unsigned char *)calloc((size_t)W * H, 4);
    double scale = (f->version == 30 ? 1.6 : 2.0) * g_lm_bright;         /* Half-Life's are brighter */
    int white = (int)(255.0 / scale + 0.5); if (white > 255) white = 255;
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { unsigned char *d = img + ((size_t)y * W + x) * 4; d[0] = d[1] = d[2] = (unsigned char)white; d[3] = 255; }
    for (int k = 0; k < no; k++) {
        int fi = order[k];
        const unsigned char *fc = f->l[L_FACE].p + fi * 20;
        const LFace *r = &lf[fi];
        long ofs = rd32(fc + 16), each = (long)r->w * r->h * bpp;
        for (int j = -1; j <= r->h; j++)
            for (int i = -1; i <= r->w; i++) {                 /* its edge repeated round it (no bleeding) */
                int ci = i < 0 ? 0 : i >= r->w ? r->w - 1 : i, cj = j < 0 ? 0 : j >= r->h ? r->h - 1 : j;
                int c[3] = { 0, 0, 0 };
                for (int st = 0; st < 4 && fc[12 + st] != 255; st++) {
                    long o = ofs + st * each + ((long)cj * r->w + ci) * bpp;
                    if (o + bpp > nlight) break;
                    const unsigned char *p = f->l[L_LIGHT].p + o;
                    for (int q = 0; q < 3; q++) c[q] += p[bpp == 3 ? q : 0];
                }
                unsigned char *d = img + ((size_t)(r->y + 1 + j) * W + (r->x + 1 + i)) * 4;
                for (int q = 0; q < 3; q++) d[q] = (unsigned char)(c[q] > 255 ? 255 : c[q]);
                d[3] = 255;
            }
    }
    (void)any_white;
    free(order);
    free(m->lmap);
    m->lmap = img; m->lmw = W; m->lmh = H; m->lmscale = (float)scale;
    g3d_log(G3D_LOG_INFO, "bsp: lightmaps %dx%d (%d faces)\n", W, H, no);
    return lf;
}
/* where a vertex of face fi is in the lightmaps */
static void lm_uv(const G3DBspMap *m, const LFace *lf, const unsigned char *tf, const unsigned char *vp, float uv[2]) {
    if (!lf || lf->w <= 0) { uv[0] = 2.0f / m->lmw; uv[1] = 2.0f / m->lmh; return; }
    double sv, tv; lm_st(tf, vp, &sv, &tv);
    uv[0] = (float)((lf->x + 1 + (sv - lf->smin) / 16.0 + 0.5) / m->lmw);
    uv[1] = (float)((lf->y + 1 + (tv - lf->tmin) / 16.0 + 0.5) / m->lmh);
}
static G3DBspMap *load_map(const G3DBsp *b, const char *name, double scale, BspFile *f, unsigned char **owned) {
    if (!open_file(b, name, f, owned)) return NULL;
    double sc = scale > 0 ? scale : f->version == 30 ? 1.0 / 40.0 : 1.0 / 32.0;   /* Half-Life's units are smaller */
    G3DBspMap *m = (G3DBspMap *)calloc(1, sizeof(G3DBspMap));
    m->scale = sc; m->sky = -1;
    m->feet = (float)((f->version == 30 ? 36 : 24) * sc);
    m->halflife = f->version == 30;
    {
        char *txt = (char *)malloc((size_t)f->l[L_ENT].len + 1);
        memcpy(txt, f->l[L_ENT].p, (size_t)f->l[L_ENT].len); txt[f->l[L_ENT].len] = 0;
        parse_entities(m, txt, sc);
        free(txt);
    }
    m->ntex = f->l[L_TEX].len >= 4 ? rd32(f->l[L_TEX].p) : 0;
    if (m->ntex < 0 || m->ntex > 65536) m->ntex = 0;
    m->texname = (char (*)[16])calloc((size_t)(m->ntex ? m->ntex : 1), 16);
    for (int t = 0; t < m->ntex; t++) { int tw, th; miptex(f, t, m->texname[t], &tw, &th); }

    int nplane = f->l[L_PLANE].len / 20, nvert = f->l[L_VERT].len / 12, ntinfo = f->l[L_TINFO].len / 40;
    int nface = f->l[L_FACE].len / 20, nedge = f->l[L_EDGE].len / 4, nsedge = f->l[L_SEDGE].len / 4, nmodel = f->l[L_MODEL].len / 64;
    /* which brush models are drawn: the world, and those of entities that are not triggers; those that move are
       movers, each with its own parts */
    unsigned char *drawn = (unsigned char *)calloc((size_t)(nmodel ? nmodel : 1), 1);
    int *own = (int *)malloc((size_t)(nmodel ? nmodel : 1) * sizeof(int));
    float (*org)[3] = (float (*)[3])calloc((size_t)(nmodel ? nmodel : 1), sizeof(*org));
    unsigned char *wet = (unsigned char *)calloc((size_t)(nmodel ? nmodel : 1), 1);   /* 0x80 | a func_water's kind */
    float *alp = (float *)calloc((size_t)(nmodel ? nmodel : 1), sizeof(float));      /* see-through (glass) */
    for (int i = 0; i < nmodel; i++) own[i] = -1;
    if (nmodel) drawn[0] = 1;
    for (int i = 0; i < m->nent; i++) {
        const char *mo = g3d_bsp_entity_value(&m->ent[i], "model");
        if (mo[0] != '*') continue;
        int k = atoi(mo + 1);
        if (k <= 0 || k >= nmodel) continue;
        const char *cl = g3d_bsp_entity_value(&m->ent[i], "classname");
        drawn[k] = strncmp(cl, "trigger_", 8) != 0;
        /* Half-Life: drawn invisible (a render mode with no amount) */
        if (atoi(g3d_bsp_entity_value(&m->ent[i], "rendermode")) && g3d_bsp_entity_value(&m->ent[i], "renderamt")[0] &&
            !atoi(g3d_bsp_entity_value(&m->ent[i], "renderamt"))) drawn[k] = 0;
        /* a model built round an origin (Half-Life's origin brushes): its vertices are from there */
        const char *o = g3d_bsp_entity_value(&m->ent[i], "origin");
        if (o[0]) sscanf(o, "%f %f %f", &org[k][0], &org[k][1], &org[k][2]);
        alp[k] = entity_alpha(&m->ent[i]);
        if (!strcmp(cl, "func_water") || (!strcmp(cl, "func_illusionary") && contents_kind(atoi(g3d_bsp_entity_value(&m->ent[i], "skin")))))
            wet[k] = (unsigned char)(0x80 | skin_kind(&m->ent[i]));   /* (Half-Life: its "skin", its contents) */
        int kind = mover_kind(cl);
        if (!kind) continue;
        m->mov = (G3DBspMover *)realloc(m->mov, (size_t)(m->nmov + 1) * sizeof(G3DBspMover));
        G3DBspMover *mv = &m->mov[m->nmov];
        float q0[3], q1[3];
        if (!model_bounds(f, k, q0, q1)) continue;
        for (int c = 0; c < 3; c++) { q0[c] += org[k][c]; q1[c] += org[k][c]; }
        mover_make(mv, &m->ent[i], kind, q0, q1, sc, m->halflife);
        mv->ent = i; mv->model = k; mv->group = m->nmov;
        own[k] = m->nmov++;
    }
    link_doors(m);
    LFace *lfa = lm_build(m, f, drawn, nmodel);                  /* its baked light (NULL: none) */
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
            float al = alp[mi];
            int s = mover < 0 && al == 0.0f ? slot[tex] : -1;
            if (mover >= 0 || al > 0.0f)
                for (int q = m->npart - 1; q >= 0 && m->part[q].mover == mover; q--) if (m->part[q].tex == tex && m->part[q].alpha == al) { s = q; break; }
            if (s < 0) {
                s = m->npart++;
                if (mover < 0 && al == 0.0f) slot[tex] = s;
                m->part = (G3DBspPart *)realloc(m->part, (size_t)m->npart * sizeof(G3DBspPart));
                cap = (int *)realloc(cap, (size_t)m->npart * sizeof(int));
                m->part[s].tex = tex; m->part[s].kind = kind; m->part[s].v = NULL; m->part[s].n = 0; cap[s] = 0;
                m->part[s].mover = mover; m->part[s].alpha = al; m->part[s].lm = NULL;
            }
            G3DBspPart *pt = &m->part[s];
            if (pt->n + (ne - 2) * 3 > cap[s]) {
                cap[s] = (pt->n + (ne - 2) * 3) * 2;
                pt->v = (G3DVertex *)realloc(pt->v, (size_t)cap[s] * sizeof(G3DVertex));
                if (lfa) pt->lm = (float *)realloc(pt->lm, (size_t)cap[s] * 2 * sizeof(float));
            }
            G3DVertex poly[64];
            float plm[64][2];
            int np = 0;
            for (int k = 0; k < ne && np < 64; k++) {
                int se = rd32(f->l[L_SEDGE].p + (fe + k) * 4);
                int ei = se < 0 ? -se : se;
                if (ei >= nedge) { np = 0; break; }
                int vi = ru16(f->l[L_EDGE].p + ei * 4 + (se < 0 ? 2 : 0));
                if (vi >= nvert) { np = 0; break; }
                const unsigned char *vp = f->l[L_VERT].p + vi * 12;
                float x = rf32(vp) + org[mi][0], y = rf32(vp + 4) + org[mi][1], z = rf32(vp + 8) + org[mi][2];
                if (lfa) lm_uv(m, &lfa[fi], tf, vp, plm[np]);
                G3DVertex *o = &poly[np++];
                o->position[0] = (float)(-x * sc); o->position[1] = (float)(z * sc); o->position[2] = (float)(y * sc);
                o->normal[0] = -nx; o->normal[1] = nz; o->normal[2] = ny;
                o->texcoord[0] = (x * sv[0] + y * sv[1] + z * sv[2] + sv[3]) / (float)tw;
                o->texcoord[1] = (x * tv[0] + y * tv[1] + z * tv[2] + tv[3]) / (float)th;
            }
            for (int k = 1; k + 1 < np; k++) {                  /* a fan */
                if (lfa) {
                    float *L = pt->lm + pt->n * 2;
                    L[0] = plm[0][0]; L[1] = plm[0][1]; L[2] = plm[k + 1][0]; L[3] = plm[k + 1][1]; L[4] = plm[k][0]; L[5] = plm[k][1];
                }
                pt->v[pt->n++] = poly[0]; pt->v[pt->n++] = poly[k + 1]; pt->v[pt->n++] = poly[k];
            }
        }
    }
    free(lfa);
    /* where its liquids are: the world's tree, and those of its func_water (and func_illusionary of a liquid "skin");
       water drawn on a func_wall, a door or a train is not (as in Half-Life) */
    {
        LVol *v = (LVol *)calloc(1, sizeof(LVol));
        int nnode = f->l[L_NODE].len / 24, nleaf = f->l[L_LEAF].len / 28;
        v->plane = (float (*)[4])malloc((size_t)(nplane ? nplane : 1) * sizeof(*v->plane)); v->nplane = nplane;
        for (int i = 0; i < nplane; i++) for (int c = 0; c < 4; c++) v->plane[i][c] = rf32(f->l[L_PLANE].p + i * 20 + c * 4);
        v->node = (int (*)[3])malloc((size_t)(nnode ? nnode : 1) * sizeof(*v->node)); v->nnode = nnode;
        for (int i = 0; i < nnode; i++) {
            const unsigned char *nd = f->l[L_NODE].p + i * 24;
            v->node[i][0] = rd32(nd); v->node[i][1] = rd16(nd + 4); v->node[i][2] = rd16(nd + 6);
        }
        v->leaf = (int *)malloc((size_t)(nleaf ? nleaf : 1) * sizeof(int)); v->nleaf = nleaf;
        for (int i = 0; i < nleaf; i++) v->leaf[i] = rd32(f->l[L_LEAF].p + i * 28);
        v->root = (LRoot *)calloc((size_t)(nmodel ? nmodel : 1), sizeof(LRoot));
        for (int mi = 0; mi < nmodel; mi++) {
            if (mi && !wet[mi]) continue;
            const unsigned char *md = f->l[L_MODEL].p + mi * 64;
            LRoot *R = &v->root[v->nroot++];
            R->head = rd32(md + 36);
            for (int c = 0; c < 3; c++) { R->mn[c] = rf32(md + c * 4) - 1; R->mx[c] = rf32(md + 12 + c * 4) + 1; R->org[c] = org[mi][c]; }
            R->force = (wet[mi] & 0x80) ? (wet[mi] & 0x7f) : 0;
        }
        m->vol = v;
    }
    free(slot); free(cap); free(drawn); free(own); free(org); free(wet); free(alp);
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
    for (int i = 0; i < m->npart; i++) { free(m->part[i].v); free(m->part[i].lm); }
    for (int i = 0; i < m->nent; i++) { for (int k = 0; k < m->ent[i].n; k++) free(m->ent[i].kv[k].value); free(m->ent[i].kv); }
    free(m->part); free(m->ent); free(m->mov); free(m->texname); free(m->lmap);
    vol_free((LVol *)m->vol);
    free(m);
}

/* a miptex (a texture of a BSP or a WAD: name, size, four levels) as RGBA. Its own palette (Half-Life) follows its
   last level; otherwise pal (Quake's), grey without it. The sky: its back (right half) under its clouds (left half);
   a masked texture ('{'): its last colour is a hole */
static unsigned char *miptex_rgba(const unsigned char *mt, long len, int own_pal, const unsigned char *pal, int *width, int *height, char name[16]) {
    if (len < 40) return NULL;
    memcpy(name, mt, 16); name[15] = 0;
    int w = rd32(mt + 16), h = rd32(mt + 20);
    int32_t m0 = rd32(mt + 24), m3 = rd32(mt + 36);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || m0 <= 0 || m0 + (long)w * h > len) return NULL;
    const unsigned char *px = mt + m0;
    if (own_pal) {
        long after = (m3 > 0 ? m3 : m0 + (long)w * h + (long)(w / 2) * (h / 2) + (long)(w / 4) * (h / 4)) + (long)(w / 8) * (h / 8);
        if (after + 2 + 768 <= len && ru16(mt + after) == 256) pal = mt + after + 2;
    }
    unsigned char grey[768];
    if (!pal) { for (int i = 0; i < 256; i++) grey[i * 3] = grey[i * 3 + 1] = grey[i * 3 + 2] = (unsigned char)i; pal = grey; }
    int sky = texture_kind(name) == G3D_BSP_SKY && w == 2 * h;
    int ow = sky ? w / 2 : w;
    unsigned char *img = (unsigned char *)malloc((size_t)ow * h * 4);
    if (!img) return NULL;
    int holes = name[0] == '{';
    for (int y = 0; y < h; y++)
        for (int x = 0; x < ow; x++) {
            int c = px[y * w + x];
            if (sky && c == 0) c = px[y * w + ow + x];
            unsigned char *o = img + ((size_t)y * ow + x) * 4;
            o[0] = pal[c * 3]; o[1] = pal[c * 3 + 1]; o[2] = pal[c * 3 + 2];
            o[3] = holes && c == 255 ? 0 : 255;
        }
    *width = ow; *height = h;
    return img;
}
/* a texture of the .wad files by name (NULL if none has it) */
static unsigned char *wad_rgba(const G3DBsp *b, const char *tname, int *width, int *height) {
    int k = find_wtex(b, tname);
    if (k < 0) return NULL;
    char nm[16];
    return miptex_rgba(b->wtex[k].p, b->wtex[k].len, b->wtex[k].own_pal, b->has_pal ? b->pal : NULL, width, height, nm);
}
/* the RGBA of texture t of file f; one that the map does not carry (Half-Life's): from the .wad files */
static unsigned char *image_of(const G3DBsp *b, const BspFile *f, int t, int *width, int *height, char name[16]) {
    const Lump *L = &f->l[L_TEX];
    name[0] = 0;
    if (L->len < 4) return NULL;
    int nt = rd32(f->data + L->ofs);
    if (t < 0 || t >= nt || 4 + (t + 1) * 4 > L->len) return NULL;
    int32_t o = rd32(f->data + L->ofs + 4 + t * 4);
    if (o < 0 || o + 40 > L->len) return NULL;
    const unsigned char *mt = f->data + L->ofs + o;
    unsigned char *img = miptex_rgba(mt, L->len - o, f->version == 30, b && b->has_pal ? b->pal : NULL, width, height, name);
    if (!img) { memcpy(name, mt, 16); name[15] = 0; img = wad_rgba(b, name, width, height); }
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
    G3DModel **mmodel; int nmmodel; /* the model of each mover (NULL: a trigger) */
    G3DModel *world;                /* the solid model given to the game */
    void **tex; int ntex;           /* the textures uploaded */
    void *lightmap;                 /* its baked light (a G3DTexture), NULL none */
} g_bsp;
/* what make_model gives its meshes: the lightmap and how bright (NULL: none) */
static void *g_mk_lm; static float g_mk_lmscale;
static void bsp_swim_release(void);
extern int g3d_last_map_bsp;
extern int g3d_map_keys, g3d_map_locked;   /* (libmod_3d_wld.c) the keys the player holds; the one a door wanted */

/* a model of ours (not a glTF's): its meshes, and the array of its textures (not the textures: they are shared) */
static void bsp_model_free(G3DModel *model) {
    if (!model) return;
    void **tx = model->mesh_textures;
    g3d_model_free(model);
    free(tx);
}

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
        meshes[nout].blend_alpha = p->alpha;                    /* glass */
        meshes[nout].turb = p->kind == G3D_BSP_LIQUID;           /* lava, water, teleports: they ripple */
        if (g_mk_lm && p->lm) {                                 /* baked light */
            meshes[nout].lm_uv = (float *)malloc((size_t)p->n * 2 * sizeof(float));
            if (meshes[nout].lm_uv) {
                memcpy(meshes[nout].lm_uv, p->lm, (size_t)p->n * 2 * sizeof(float));
                meshes[nout].lightmap = g_mk_lm; meshes[nout].lm_scale = g_mk_lmscale;
            }
        }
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


/* ---- Half-Life's sky: six pictures (gfx/env/<skyname>rt.tga...) made one panorama for the engine's sky ---- */
/* a .tga (true colour, raw or RLE) as RGBA from its top row; NULL if it is not one */
static unsigned char *tga_read(const char *path, int *w, int *h) {
    long n; unsigned char *f = read_all(path, &n);
    if (!f || n < 18) { free(f); return NULL; }
    int idl = f[0], type = f[2], bpp = f[16], W = ru16(f + 12), H = ru16(f + 14), top = (f[17] & 0x20) != 0;
    if ((type != 2 && type != 10) || (bpp != 24 && bpp != 32) || W <= 0 || H <= 0 || W > 8192 || H > 8192) { free(f); return NULL; }
    int bp = bpp / 8;
    unsigned char *o = (unsigned char *)malloc((size_t)W * H * 4);
    const unsigned char *p = f + 18 + idl, *e = f + n;
    for (long i = 0; i < (long)W * H;) {
        int run = 1, raw = 1;
        if (type == 10) { if (p >= e) break; int c = *p++; run = (c & 0x7f) + 1; raw = !(c & 0x80); }
        for (int k = 0; k < run && i < (long)W * H; k++, i++) {
            if (p + bp > e) { i = (long)W * H; break; }
            long y = i / W, x = i % W, row = top ? y : H - 1 - y;
            unsigned char *d = o + (row * W + x) * 4;
            d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = bp == 4 ? p[3] : 255;
            if (raw || k == run - 1) p += bp;
        }
    }
    free(f);
    *w = W; *h = H;
    return o;
}
static void cube_texel(unsigned char *const img[6], const int fw[6], const int fh[6], int face, double u, double v, double c[3]) {
    const unsigned char *im = img[face];
    double x = u * fw[face] - 0.5, y = v * fh[face] - 0.5;
    int x0 = (int)floor(x), y0 = (int)floor(y);
    double ax = x - x0, ay = y - y0;
    c[0] = c[1] = c[2] = 0;
    for (int k = 0; k < 4; k++) {
        int xi = x0 + (k & 1), yi = y0 + (k >> 1);
        if (xi < 0) xi = 0; if (xi >= fw[face]) xi = fw[face] - 1;
        if (yi < 0) yi = 0; if (yi >= fh[face]) yi = fh[face] - 1;
        double wgt = (k & 1 ? ax : 1 - ax) * (k >> 1 ? ay : 1 - ay);
        const unsigned char *t = im + ((size_t)yi * fw[face] + xi) * 4;
        for (int q = 0; q < 3; q++) c[q] += t[q] * wgt;
    }
}
static unsigned char *hl_sky(const G3DBsp *b, const char *skyname, int *pw, int *ph) {
    static const char *suf[6] = { "rt", "bk", "lf", "ft", "up", "dn" };
    /* the face of each direction (Quake's +x, -x, +y, -y, +z, -z: as Quake 2 and Half-Life draw them), and where s, t
       and the distance are along x, y, z (1 s, 2 t, 3 distance; minus: the other way) */
    static const int pic[6] = { 0, 2, 1, 3, 4, 5 };
    static const int st[6][3] = { { 3, -1, 2 }, { -3, 1, 2 }, { 1, 3, 2 }, { -1, -3, 2 }, { -2, -1, 3 }, { 2, -1, -3 } };
    unsigned char *img[6] = { 0 }; int fw[6], fh[6], ok = 1;
    char nm[64]; snprintf(nm, sizeof(nm), "%s", skyname);
    for (char *c = nm; *c; c++) *c = (char)tolower((unsigned char)*c);
    for (int k = 0; k < 6 && ok; k++) {
        for (int r = 0; r < b->nroot && !img[k]; r++) {
            char path[1024]; snprintf(path, sizeof(path), "%s/gfx/env/%s%s.tga", b->root[r], nm, suf[k]);
            img[k] = tga_read(path, &fw[k], &fh[k]);
        }
        if (!img[k]) ok = 0;
    }
    if (!ok) {
        for (int k = 0; k < 6; k++) free(img[k]);
        g3d_log(G3D_LOG_WARN, "bsp: no sky %s (gfx/env/%srt.tga...)\n", nm, nm);
        return NULL;
    }
    int W = fw[0] * 4; if (W < 1024) W = 1024; if (W > 4096) W = 4096;
    int H = W / 2;
    unsigned char *o = (unsigned char *)malloc((size_t)W * H * 4);
    for (int y = 0; y < H; y++) {
        double ph_ = (y + 0.5) / H * 3.14159265358979323846;            /* from the top: the engine's sky */
        for (int x = 0; x < W; x++) {
            double th = ((x + 0.5) / W - 0.5) * 2.0 * 3.14159265358979323846;
            double ex = cos(th) * sin(ph_), ey = cos(ph_), ez = sin(th) * sin(ph_);
            double q[3] = { -ex, ez, ey };                                 /* the engine's to Quake's */
            int ax = fabs(q[0]) >= fabs(q[1]) && fabs(q[0]) >= fabs(q[2]) ? 0 : fabs(q[1]) >= fabs(q[2]) ? 1 : 2;
            int face = ax * 2 + (q[ax] < 0);
            double sv = 0, tv = 0, dv = 1;
            for (int j = 0; j < 3; j++) {
                int k = st[face][j], a = k < 0 ? -k : k;
                double v = k < 0 ? -q[j] : q[j];
                if (a == 1) sv = v; else if (a == 2) tv = v; else dv = v;
            }
            if (dv <= 1e-9) dv = 1e-9;
            double u = (sv / dv + 1) * 0.5, v = 1.0 - (tv / dv + 1) * 0.5, c[3];
            if (u < 0) u = 0; if (u > 1) u = 1; if (v < 0) v = 0; if (v > 1) v = 1;
            cube_texel(img, fw, fh, pic[face], u, v, c);
            unsigned char *d = o + ((size_t)y * W + x) * 4;
            for (int q2 = 0; q2 < 3; q2++) d[q2] = (unsigned char)(c[q2] + 0.5);
            d[3] = 255;
        }
    }
    for (int k = 0; k < 6; k++) free(img[k]);
    *pw = W; *ph = H;
    return o;
}
/* the lightmaps' picture: without mipmaps (they would mix the faces' light) nor repeating */
static void *upload_lightmap(const unsigned char *img, int w, int h) {
    if (!img) return NULL;
    G3DTexture *t = g3d_texture_create_from_data("bsp:lightmap", (uint32_t)w, (uint32_t)h, 4, (uint8_t *)img);
    if (!t) return NULL;
#ifndef VITA
    rhi_texture_desc d = { RHI_FMT_RGBA8, (uint32_t)w, (uint32_t)h, 0,
                           { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
    t->rhi = rhi_texture_create(&d);
    if (!t->rhi) { g3d_texture_free(t); return NULL; }
    rhi_texture_upload_level(t->rhi, 0, (uint32_t)w, (uint32_t)h, t->data, 0);
    t->gl_handle = rhi_gl_texture_id(t->rhi);
    t->gpu_uploaded = 1;
    return t;
#else
    g3d_texture_free(t);
    return NULL;
#endif
}
static void *upload(const char *name, unsigned char *img, int w, int h) {
    if (!img) return NULL;
    G3DTexture *t = g3d_texture_create_from_data(name, (uint32_t)w, (uint32_t)h, 4, img);
    free(img);
    if (t) g3d_texture_upload_gpu(t);
    return t;
}

typedef unsigned char *(*ImageFn)(void *ctx, int t, int *w, int *h, char name[16]);
/* a map made (a BSP's or a .map's) into the engine: its models, its sky, its lights. It keeps m */

/* ---- animated textures: "+0name", "+1name"... (Quake's and Half-Life's), ten frames a second. What the map's parts
   use is a texture of its own whose GPU image is the frame of the moment ---- */
typedef struct { G3DTexture *shown; G3DTexture *frame[10]; int n; } BAnim;
static BAnim *g_banim; static int g_nbanim;
static void bsp_anim_free(void) {
    for (int i = 0; i < g_nbanim; i++) free(g_banim[i].shown);    /* (its frames are the map's textures) */
    free(g_banim); g_banim = NULL; g_nbanim = 0;
}
static void bsp_anim_frame(double seconds) {
    int k = (int)(seconds * 10.0);
    for (int i = 0; i < g_nbanim; i++) {
        BAnim *a = &g_banim[i];
        G3DTexture *f = a->frame[k % a->n];
        a->shown->rhi = f->rhi; a->shown->gl_handle = f->gl_handle;
    }
}
/* the texture each of the map's textures is drawn with: use[t] (NULL: tex[t] itself) */
static void bsp_anim_make(const G3DBspMap *m, void **tex, void **use, ImageFn image, void *ctx) {
    if (!m->texname) return;
    for (int t = 0; t < m->ntex; t++) {
        const char *n = m->texname[t];
        if (n[0] != '+' || n[1] != '0' || use[t]) continue;
        int fr[10], nf = 0;
        for (int d = 0; d < 10; d++) {                         /* +0, +1... while there are */
            int found = -1;
            for (int u = 0; u < m->ntex && found < 0; u++) {
                const char *o = m->texname[u];
                if (o[0] == '+' && o[1] == '0' + d && !strcasecmp(o + 2, n + 2)) found = u;
            }
            if (found < 0) break;
            fr[nf++] = found;
        }
        if (nf < 2) continue;
        BAnim a; memset(&a, 0, sizeof(a)); a.n = nf;
        for (int k = 0; k < nf; k++) {
            int u = fr[k];
            if (!tex[u]) { int w, h; char tn[16]; unsigned char *img = image(ctx, u, &w, &h, tn); char nm[40]; snprintf(nm, sizeof(nm), "bsp:%s", tn); tex[u] = upload(nm, img, w, h); }
            a.frame[k] = (G3DTexture *)tex[u];
        }
        int ok = 1;
        for (int k = 0; k < nf; k++) if (!a.frame[k]) ok = 0;
        if (!ok) continue;
        a.shown = (G3DTexture *)calloc(1, sizeof(G3DTexture));
        *a.shown = *a.frame[0];
        a.shown->data = NULL; a.shown->data_size = 0;            /* not its own: the frames keep their pixels */
        for (int k = 0; k < nf; k++) use[fr[k]] = a.shown;
        g_banim = (BAnim *)realloc(g_banim, (size_t)(g_nbanim + 1) * sizeof(BAnim));
        g_banim[g_nbanim++] = a;
    }
}
static G3DModel *install(const G3DBsp *b, G3DBspMap *m, ImageFn image, void *ctx, const char *name) {
    void **tex = (void **)calloc((size_t)(m->ntex ? m->ntex : 1), sizeof(void *));
    G3DBspPart **solid = (G3DBspPart **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(*solid));
    G3DBspPart **liq = (G3DBspPart **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(*liq));
    void **ts = (void **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(void *));
    void **tl = (void **)malloc((size_t)(m->npart ? m->npart : 1) * sizeof(void *));
    int ns = 0, nl = 0;
    void **use = (void **)calloc((size_t)(m->ntex ? m->ntex : 1), sizeof(void *));
    bsp_anim_make(m, tex, use, image, ctx);
#define BSP_TEX(t) (use[t] ? use[t] : tex[t])
    for (int i = 0; i < m->npart; i++) {
        int t = m->part[i].tex, w, h; char tn[16];
        if (!tex[t]) { unsigned char *img = image(ctx, t, &w, &h, tn); char nm[40]; snprintf(nm, sizeof(nm), "bsp:%s", tn); tex[t] = upload(nm, img, w, h); }
        if (m->part[i].mover >= 0) continue;
        if (m->part[i].kind == G3D_BSP_LIQUID) { liq[nl] = &m->part[i]; tl[nl++] = BSP_TEX(t); }
        else { solid[ns] = &m->part[i]; ts[ns++] = BSP_TEX(t); }
    }
    g_bsp.lightmap = m->lmap ? upload_lightmap(m->lmap, m->lmw, m->lmh) : NULL;   /* (the map before's stays with it) */
    g_mk_lm = g_bsp.lightmap; g_mk_lmscale = m->lmscale;
    G3DModel *model = make_model(solid, ns, ts, name);
    g3d_bsp_movers_clear();                                 /* (their entities go: their models too) */
    for (int k = 0; k < g_bsp.nmmodel; k++) bsp_model_free(g_bsp.mmodel[k]);
    bsp_swim_release();
    free(g_bsp.mmodel);
    g_bsp.nmmodel = m->nmov;
    g_bsp.mmodel = (G3DModel **)calloc((size_t)(m->nmov ? m->nmov : 1), sizeof(G3DModel *));
    for (int k = 0; k < m->nmov; k++) {                     /* each door, platform or button: a model of its own */
        int n = 0;
        for (int i = 0; i < m->npart; i++)
            if (m->part[i].mover == k) { solid[n] = &m->part[i]; ts[n++] = BSP_TEX(m->part[i].tex); }
        char nm[64]; snprintf(nm, sizeof(nm), "%s*%d", name, m->mov[k].model);
        g_bsp.mmodel[k] = make_model(solid, n, ts, nm);
    }
    if (g_bsp.map) g3d_bsp_map_free(g_bsp.map);
    g_bsp.liquids = make_model(liq, nl, tl, "liquids");
    g_mk_lm = NULL;
    g_bsp.sky = NULL;
    if (m->sky >= 0 && m->halflife && b) {                  /* Half-Life's: the six pictures of its "skyname" */
        const char *sn = g3d_bsp_entity_value(m->nent ? &m->ent[0] : NULL, "skyname");
        int w, h; unsigned char *img = hl_sky(b, sn[0] ? sn : "desert", &w, &h);
        if (img) g_bsp.sky = upload("bsp:sky", img, w, h);
    }
    if (m->sky >= 0 && !g_bsp.sky) { int w, h; char tn[16]; unsigned char *img = image(ctx, m->sky, &w, &h, tn); g_bsp.sky = upload("bsp:sky", img, w, h); }
#undef BSP_TEX
    free(solid); free(liq); free(ts); free(tl); free(use);
    free(g_bsp.tex);                /* (those of the map before stay: the game may still draw it; G3D_BSP_UNLOAD) */
    g_bsp.tex = tex; g_bsp.ntex = m->ntex; g_bsp.world = model;
    /* the lights: "light*" entities, their "light" value (300) the reach in units */
    free(g_bsp.light); g_bsp.light = NULL; g_bsp.nlight = 0;
    for (int i = 0; i < m->nent && !g_bsp.lightmap; i++) {     /* (with its baked light, not again) */
        const G3DBspEntity *e = &m->ent[i];
        const char *cl = g3d_bsp_entity_value(e, "classname");
        if (strncmp(cl, "light", 5) || !strcmp(cl, "light_environment")) continue;   /* (the sun of Half-Life: no) */
        const char *lv = g3d_bsp_entity_value(e, "light");
        double v = lv[0] ? atof(lv) : 300.0;
        float r = 1.0f, g = 0.92f, bl = 0.8f;
        const char *hl = g3d_bsp_entity_value(e, "_light");     /* Half-Life: "r g b brightness" */
        if (hl[0]) {
            float c[4] = { 255, 255, 255, 200 };
            int k = sscanf(hl, "%f %f %f %f", &c[0], &c[1], &c[2], &c[3]);
            if (k == 1) c[3] = c[0], c[0] = c[1] = c[2] = 255;
            float mx = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
            if (mx > 0) { r = c[0] / mx; g = c[1] / mx; bl = c[2] / mx; }
            if (!lv[0]) v = k >= 4 ? c[3] : 200.0;
        }
        if (v <= 0) continue;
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
    g3d_last_map_bsp = 1;
    int tris = 0;
    for (int i = 0; i < m->npart; i++) tris += m->part[i].n / 3;
    g3d_log(G3D_LOG_INFO, "BSP loaded: %s (%d textures, %d triangles, %d entities, %d lights, %d movers%s)\n", name, m->ntex, tris,
            m->nent, g_bsp.nlight, m->nmov, g_bsp.liquids ? ", liquids" : "");
    return model;
}

typedef struct { const G3DBsp *b; const BspFile *f; } BspCtx;
static unsigned char *bsp_image(void *ctx, int t, int *w, int *h, char name[16]) {
    BspCtx *c = (BspCtx *)ctx;
    return image_of(c->b, c->f, t, w, h, name);
}
G3DModel *g3d_bsp_load(G3DBsp *b, const char *name, double scale) {
    if (!name) return NULL;
    BspFile f; unsigned char *owned;
    G3DBspMap *m = load_map(b, name, scale, &f, &owned);
    if (!m) { free(owned); return NULL; }
    BspCtx c = { b, &f };
    G3DModel *model = install(b, m, bsp_image, &c, name);
    free(owned);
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
float g3d_bsp_feet(void) { return g_bsp.map ? g_bsp.map->feet : 0.75f; }

/* its liquids: what a point is in, the surface over it; the characters swim (as in a .wld) */
/* everything of the last map out of memory: its models (the game removes their entities before), textures, sky */
void g3d_bsp_unload(void) {
    g3d_bsp_movers_clear();
    bsp_anim_free();
    bsp_swim_release();
    for (int k = 0; k < g_bsp.nmmodel; k++) bsp_model_free(g_bsp.mmodel[k]);
    free(g_bsp.mmodel); g_bsp.mmodel = NULL; g_bsp.nmmodel = 0;
    bsp_model_free(g_bsp.world); g_bsp.world = NULL;
    bsp_model_free(g_bsp.liquids); g_bsp.liquids = NULL;
    for (int i = 0; i < g_bsp.ntex; i++) if (g_bsp.tex[i]) g3d_texture_free((G3DTexture *)g_bsp.tex[i]);
    free(g_bsp.tex); g_bsp.tex = NULL; g_bsp.ntex = 0;
    if (g_bsp.lightmap) g3d_texture_free((G3DTexture *)g_bsp.lightmap);
    g_bsp.lightmap = NULL;
    if (g_bsp.sky) g3d_texture_free((G3DTexture *)g_bsp.sky);
    g_bsp.sky = NULL;
    free(g_bsp.light); g_bsp.light = NULL; g_bsp.nlight = 0;
    g3d_bsp_map_free(g_bsp.map); g_bsp.map = NULL;
}
int g3d_bsp_liquid_at(float x, float y, float z) { return g3d_bsp_map_liquid(g_bsp.map, x, y, z); }
float g3d_bsp_liquid_surface(float x, float y, float z) {
    int k = g3d_bsp_liquid_at(x, y, z);
    if (!k) return -1e9f;
    float lo = y, hi = y;
    for (int i = 0; i < 640 && g3d_bsp_liquid_at(x, hi, z) == k; i++) { lo = hi; hi += 0.1f; }
    for (int i = 0; i < 12; i++) { float md = (lo + hi) * 0.5f; if (g3d_bsp_liquid_at(x, md, z) == k) lo = md; else hi = md; }
    return lo;
}
static uint64_t g_bswim;                 /* the characters swimming in it (bit = id) */
extern int g3d_last_map_bsp;      /* (libmod_3d_wld.c) a .wld loaded after it: it stays quiet */
static void bsp_swim_frame(void) {
    if (!g3d_last_map_bsp) { bsp_swim_release(); return; }
    int n = g3d_char_max(); if (n > 64) n = 64;
    for (int id = 1; id < n; id++) {
        uint64_t bit = (uint64_t)1 << id;
        float x, y, z, r, h, sf = 0; int swim = 0;
        if (g_bsp.map && g_bsp.map->vol && g3d_char_info(id, &x, &y, &z, &r, &h)) {
            float probe = y + h * ((g_bswim & bit) ? 0.3f : 0.45f);   /* covered to the chest */
            int k = g3d_bsp_liquid_at(x, probe, z);
            if (k == G3D_BSP_WATER || k == G3D_BSP_ACID) { sf = g3d_bsp_liquid_surface(x, probe, z); swim = 1; }
        }
        if (swim) { g3d_char_set_water(id, 1, sf); g_bswim |= bit; }
        else if (g_bswim & bit) { g3d_char_set_water(id, 0, 0.0f); g_bswim &= ~bit; }
    }
}
static void bsp_swim_release(void) {
    for (int id = 1; id < 64; id++) if (g_bswim & ((uint64_t)1 << id)) g3d_char_set_water(id, 0, 0.0f);
    g_bswim = 0;
}

#define BSP_LIGHT_VIEW 60.0f
void g3d_bsp_frame_lights(Vec3 cam) {
    if (g_bsp.k <= 0.0f || !g3d_last_map_bsp) return;   /* (a .wld loaded after it: not its lights) */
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
    float sign;                     /* a turning door: which way it opens this time */
    unsigned inside;                /* characters inside (a trigger) */
    float tmn[3], tmx[3];           /* where it is touched (a door: its group's, 60 units round) */
    /* a train: its path (points, their entities, the distance to each: cum[npt] is its length), going round or not */
    float (*pt)[3]; int *pe; double *cum; int npt, loop;
    int next;                       /* the point it reaches next (npt: the first again, a lap) */
    double spd, resume;             /* its speed now (0: stopped), and that when used again */
    float T[3], yaw;                /* how it is drawn: offset, and turn (radians, the engine's) */
    int mesh;                       /* its collision: a mesh (Jolt), or -1 (its box) */
} BMov;
static BMov *g_bm; static int g_nbm;
#define BSP_COUNTERS 4096
static int g_count[BSP_COUNTERS];   /* how many times each trigger_counter was used */
/* what fires later ("delay", Half-Life's multi_manager): a name and when */
#define BSP_EVENTS 256
static struct { char name[64]; double t; } g_ev[BSP_EVENTS];
static int g_nev;
static double g_now;
/* a change of map pending: its map, its landmark, where the character was from it */
static struct { char map[64], landmark[64]; float off[3]; int has_off, pending; } g_change;
/* who rides a train with a "globalname" as the map changes (Half-Life's: the same train goes on in the next map) */
static struct { char global[64]; float loc[3], yaw; double spd; int has; } g_carry;
static void train_carry_out(int who);
static int train_carry_in(int id);
static void change_map(int i, int who) {
    const G3DBspMap *m = g_bsp.map;
    const G3DBspEntity *e = &m->ent[m->mov[i].ent];
    if (g_change.pending || !g3d_bsp_entity_value(e, "map")[0]) return;
    memset(&g_change, 0, sizeof(g_change));
    snprintf(g_change.map, sizeof(g_change.map), "%s", g3d_bsp_entity_value(e, "map"));
    snprintf(g_change.landmark, sizeof(g_change.landmark), "%s", g3d_bsp_entity_value(e, "landmark"));
    float x, y, z, r, h;
    if (who < 1) for (who = 1; who < g3d_char_max() && !g3d_char_info(who, &x, &y, &z, &r, &h); who++) ;
    if (g_change.landmark[0] && g3d_char_info(who, &x, &y, &z, &r, &h))
        for (int k = 0; k < m->nent; k++)
            if (!strcmp(g3d_bsp_entity_value(&m->ent[k], "classname"), "info_landmark") &&
                !strcmp(g3d_bsp_entity_value(&m->ent[k], "targetname"), g_change.landmark)) {
                g_change.off[0] = x - m->ent[k].pos[0]; g_change.off[1] = y - m->ent[k].pos[1]; g_change.off[2] = z - m->ent[k].pos[2];
                g_change.has_off = 1;
                break;
            }
    g_change.pending = 1;
    train_carry_out(who);
    g3d_log(G3D_LOG_INFO, "bsp: to map %s%s%s\n", g_change.map, g_change.landmark[0] ? " by " : "", g_change.landmark);
}
const char *g3d_bsp_next_map(void) { return g_change.pending ? g_change.map : ""; }
int g3d_bsp_arrive(int id) {
    int done = train_carry_in(id);
    const G3DBspMap *m = g_bsp.map;
    if (m && g_change.has_off && !done)
        for (int k = 0; k < m->nent; k++)
            if (!strcmp(g3d_bsp_entity_value(&m->ent[k], "classname"), "info_landmark") &&
                !strcmp(g3d_bsp_entity_value(&m->ent[k], "targetname"), g_change.landmark)) {
                g3d_char_set_position(id, m->ent[k].pos[0] + g_change.off[0], m->ent[k].pos[1] + g_change.off[1] + 0.02f,
                                      m->ent[k].pos[2] + g_change.off[2]);
                done = 1;
                break;
            }
    memset(&g_change, 0, sizeof(g_change));
    return done;
}
static void fire_later(const char *name, double after) {
    if (!name[0] || g_nev >= BSP_EVENTS) return;
    snprintf(g_ev[g_nev].name, sizeof(g_ev[g_nev].name), "%s", name);
    g_ev[g_nev++].t = g_now + after;
}

#define BSP_U(n) ((float)((n) * g_bsp.map->scale))
/* a turning door turned a degrees: world = t + R(a) v (R: the engine's yaw) */
static void bm_turn(const G3DBspMover *mv, double a, float t[3]) {
    double r = a * 3.14159265358979323846 / 180.0, c = cos(r), sn = sin(r);
    const float *P = mv->base;
    t[0] = (float)(P[0] - (P[0] * c + P[2] * sn)); t[1] = 0.0f; t[2] = (float)(P[2] - (-P[0] * sn + P[2] * c));
}
static double bm_angle(const G3DBspMover *mv, const BMov *b, double p) { return p * (mv->seg[0][0] < 0 ? -1 : 1) * (b && b->sign < 0 ? -1 : 1); }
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
    if (mv->kind == G3D_BSP_ROTATE) {                   /* the box round its turned corners */
        int i = (int)(mv - g_bsp.map->mov);
        double a = bm_angle(mv, g_bm ? &g_bm[i] : NULL, p) * 3.14159265358979323846 / 180.0, c = cos(a), sn = sin(a);
        const float *P = mv->base;
        for (int k = 0; k < 4; k++) {
            double x = (k & 1 ? mv->mx[0] : mv->mn[0]) - P[0], z = (k & 2 ? mv->mx[2] : mv->mn[2]) - P[2];
            float rx = (float)(P[0] + x * c + z * sn), rz = (float)(P[2] - x * sn + z * c);
            if (!k || rx < mn[0]) mn[0] = rx;
            if (!k || rx > mx[0]) mx[0] = rx;
            if (!k || rz < mn[2]) mn[2] = rz;
            if (!k || rz > mx[2]) mx[2] = rz;
        }
        mn[1] = mv->mn[1]; mx[1] = mv->mx[1];
        return;
    }
    float o[3]; bm_offset(mv, p, o);
    for (int c = 0; c < 3; c++) { mn[c] = mv->mn[c] + o[c]; mx[c] = mv->mx[c] + o[c]; }
}
static void bm_place(int i) {
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    BMov *b = &g_bm[i];
    float o[3], mn[3], mx[3];
    bm_box(mv, b->p, mn, mx);
    if (mv->kind == G3D_BSP_ROTATE) {
        double a = bm_angle(mv, b, b->p);
        bm_turn(mv, a, o);
        if (b->entity >= 0) g3d_entity_impl_set_rotation(b->entity, 0.0f, (float)(a * 3.14159265358979323846 / 180.0), 0.0f);
    } else bm_offset(mv, b->p, o);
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


/* ---- trains ---- */
#ifdef USE_JOLT
extern void g3d_jolt_body_place(int id, float x, float y, float z, float yaw);
#endif
static void fire(const char *name, int depth);
static int is_train(int kind) { return kind == G3D_BSP_TRAIN || kind == G3D_BSP_TRACKTRAIN; }
static int ent_named(const char *n) {
    if (!n || !n[0]) return -1;
    for (int k = 0; k < g_bsp.map->nent; k++) if (!strcmp(g3d_bsp_entity_value(&g_bsp.map->ent[k], "targetname"), n)) return k;
    return -1;
}
/* turned a radians round the engine's Y (as a turning door) */
static void rot_y(double a, const float v[3], float o[3]) {
    double c = cos(a), sn = sin(a);
    float x = v[0], z = v[2];
    o[0] = (float)(x * c + z * sn); o[1] = v[1]; o[2] = (float)(-x * sn + z * c);
}
/* its path: the points its "target" leads to, one after the other (round if it comes back to one) */
static void train_path(int i) {
    const G3DBspMap *m = g_bsp.map;
    const G3DBspMover *mv = &m->mov[i];
    BMov *b = &g_bm[i];
    const G3DBspEntity *e = &m->ent[mv->ent];
    double h = mv->kind == G3D_BSP_TRACKTRAIN ? key_num(e, "height", 0) * m->scale : 0.0;
    int k = ent_named(g3d_bsp_entity_value(e, "target")), cap = 0;
    while (k >= 0) {
        for (int q = 0; q < b->npt; q++) if (b->pe[q] == k) { b->loop = b->npt > 1; k = -1; break; }
        if (k < 0) break;
        if (b->npt == cap) {
            cap = cap ? cap * 2 : 16;
            b->pt = (float (*)[3])realloc(b->pt, (size_t)cap * sizeof(*b->pt));
            b->pe = (int *)realloc(b->pe, (size_t)cap * sizeof(int));
        }
        memcpy(b->pt[b->npt], m->ent[k].pos, sizeof(float) * 3);
        b->pt[b->npt][1] += (float)h;
        b->pe[b->npt++] = k;
        k = ent_named(g3d_bsp_entity_value(&m->ent[k], "target"));
    }
    b->cum = (double *)calloc((size_t)b->npt + 1, sizeof(double));
    for (int q = 1; q <= b->npt; q++) {
        const float *a = b->pt[q - 1], *c = b->pt[q % b->npt];
        if (q == b->npt && !b->loop) { b->cum[q] = b->cum[q - 1]; break; }
        b->cum[q] = b->cum[q - 1] + sqrt((c[0] - a[0]) * (c[0] - a[0]) + (c[1] - a[1]) * (c[1] - a[1]) + (c[2] - a[2]) * (c[2] - a[2]));
    }
    b->len = b->npt ? b->cum[b->npt] : 0.0;
    b->next = b->npt > 1 ? 1 : 0;
}
/* the point of its path at s along it */
static void train_at(const BMov *b, double s, float o[3]) {
    if (b->npt < 1) { o[0] = o[1] = o[2] = 0; return; }
    if (b->npt == 1 || b->len <= 0) { memcpy(o, b->pt[0], sizeof(float) * 3); return; }
    if (b->loop) { s = fmod(s, b->len); if (s < 0) s += b->len; }
    else if (s <= 0) { memcpy(o, b->pt[0], sizeof(float) * 3); return; }
    else if (s >= b->len) { memcpy(o, b->pt[b->npt - 1], sizeof(float) * 3); return; }
    int k = 0;
    while (k + 1 < b->npt && b->cum[k + 1] <= s) k++;
    double l = b->cum[k + 1] - b->cum[k], t = l > 0 ? (s - b->cum[k]) / l : 0.0;
    const float *a = b->pt[k], *c = b->pt[(k + 1) % b->npt];
    for (int q = 0; q < 3; q++) o[q] = (float)(a[q] + (c[q] - a[q]) * t);
}
/* where it is drawn at s: a func_train, its base on the path; a func_tracktrain, its origin there, facing the way
   from its back wheels to its front ones (Half-Life's trains are built facing west: +x of the engine) */
static void train_pose(int i, double s, float T[3], float *yaw) {
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    const BMov *b = &g_bm[i];
    float P[3], R[3];
    train_at(b, s, P);
    double a = 0.0;
    if (mv->kind == G3D_BSP_TRACKTRAIN) {
        double w = key_num(&g_bsp.map->ent[mv->ent], "wheels", 0) * g_bsp.map->scale * 0.5;
        if (w < 0.1) w = 0.1;
        float f[3], r[3];
        train_at(b, s + w, f); train_at(b, s - w, r);
        double dx = f[0] - r[0], dz = f[2] - r[2];
        a = dx * dx + dz * dz > 1e-8 ? atan2(-dz, dx) : *yaw;
    }
    rot_y(a, mv->base, R);
    for (int c = 0; c < 3; c++) T[c] = P[c] - R[c];
    *yaw = (float)a;
}
/* its box where it is now (round its turned corners) */
static void train_box(int i, float mn[3], float mx[3]) {
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    const BMov *b = &g_bm[i];
    for (int k = 0; k < 8; k++) {
        float v[3] = { k & 1 ? mv->mx[0] : mv->mn[0], k & 2 ? mv->mx[1] : mv->mn[1], k & 4 ? mv->mx[2] : mv->mn[2] }, o[3];
        rot_y(b->yaw, v, o);
        for (int c = 0; c < 3; c++) {
            o[c] += b->T[c];
            if (!k || o[c] < mn[c]) mn[c] = o[c];
            if (!k || o[c] > mx[c]) mx[c] = o[c];
        }
    }
}
static void train_place(int i) {
    BMov *b = &g_bm[i];
    if (b->entity >= 0) {
        g3d_entity_impl_set_position(b->entity, b->T[0], b->T[1], b->T[2]);
        g3d_entity_impl_set_rotation(b->entity, 0.0f, b->yaw, 0.0f);
    }
#ifdef USE_JOLT
    if (b->mesh >= 0) g3d_jolt_body_place(b->mesh, b->T[0], b->T[1], b->T[2], b->yaw);
#endif
    if (b->box >= 0) { float mn[3], mx[3]; train_box(i, mn, mx); g3d_collider_set_box(b->box, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]); }
}
/* a point of the world in the train's own place (as the map draws it), and back */
static void train_local(const BMov *b, const float w[3], float l[3]) {
    float d[3] = { w[0] - b->T[0], w[1] - b->T[1], w[2] - b->T[2] };
    rot_y(-b->yaw, d, l);
}
static void train_world(const BMov *b, const float l[3], float w[3]) {
    rot_y(b->yaw, l, w);
    for (int c = 0; c < 3; c++) w[c] += b->T[c];
}
/* is a character (its feet) in it or on it */
static int train_rides(int i, const float feet[3], float r) {
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    float l[3]; train_local(&g_bm[i], feet, l);
    return l[0] > mv->mn[0] - r && l[0] < mv->mx[0] + r && l[2] > mv->mn[2] - r && l[2] < mv->mx[2] + r &&
           l[1] > mv->mn[1] - 0.05f && l[1] < mv->mx[1] + 0.3f;
}
#define BSP_RIDERS 32
static float g_ride_turn[BSP_RIDERS];    /* degrees a train turned each character since g3d_bsp_ride_turn */
float g3d_bsp_ride_turn(int id) {
    if (id < 0 || id >= BSP_RIDERS) return 0.0f;
    float t = g_ride_turn[id]; g_ride_turn[id] = 0.0f;
    return t;
}
static void train_carry_out(int who) {
    memset(&g_carry, 0, sizeof(g_carry));
    float f[3], r, h;
    if (!g_bm || !g3d_char_info(who, &f[0], &f[1], &f[2], &r, &h)) return;
    for (int i = 0; i < g_nbm; i++) {
        const G3DBspMover *mv = &g_bsp.map->mov[i];
        const char *gl = g3d_bsp_entity_value(&g_bsp.map->ent[mv->ent], "globalname");
        if (!is_train(mv->kind) || !gl[0] || !train_rides(i, f, r)) continue;
        snprintf(g_carry.global, sizeof(g_carry.global), "%s", gl);
        train_local(&g_bm[i], f, g_carry.loc);
        g_carry.yaw = g_bm[i].yaw; g_carry.spd = g_bm[i].spd; g_carry.has = 1;
        return;
    }
}
/* in the train of the same name of this map, where it was in that of before: 1 if so */
static int train_carry_in(int id) {
    int done = 0;
    for (int i = 0; g_carry.has && g_bm && i < g_nbm; i++) {
        const G3DBspMover *mv = &g_bsp.map->mov[i];
        if (!is_train(mv->kind) || strcmp(g3d_bsp_entity_value(&g_bsp.map->ent[mv->ent], "globalname"), g_carry.global)) continue;
        float w[3]; train_world(&g_bm[i], g_carry.loc, w);
        g3d_char_set_position(id, w[0], w[1] + 0.02f, w[2]);
        if (g_carry.spd != 0.0) g_bm[i].spd = g_carry.spd;
        if (id > 0 && id < BSP_RIDERS) {
            double d = (g_bm[i].yaw - g_carry.yaw) * 180.0 / 3.14159265358979323846;
            while (d > 180) d -= 360; while (d < -180) d += 360;
            g_ride_turn[id] += (float)d;
        }
        done = 1;
        break;
    }
    memset(&g_carry, 0, sizeof(g_carry));
    return done;
}
/* used: a stopped train goes, a going one stops */
static void train_use(int i) {
    BMov *b = &g_bm[i];
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    if (b->spd != 0.0 || b->timer > 0) { b->resume = b->spd != 0.0 ? b->spd : b->resume; b->spd = 0.0; b->timer = 0; }
    else b->spd = mv->kind == G3D_BSP_TRACKTRAIN || b->resume <= 0 ? mv->speed : b->resume;
}
/* it reached point k of its path */
static void train_reach(int i, int k) {
    BMov *b = &g_bm[i];
    const G3DBspMover *mv = &g_bsp.map->mov[i];
    const G3DBspEntity *pe = &g_bsp.map->ent[b->pe[k]];
    double sp = key_num(pe, "speed", 0);
    if (sp > 0 && (mv->kind == G3D_BSP_TRACKTRAIN || g_bsp.map->halflife)) b->spd = sp * g_bsp.map->scale;
    const char *msg = g3d_bsp_entity_value(pe, "message");        /* Half-Life: what it fires as it goes by */
    if (g_bsp.map->halflife && msg[0]) fire(msg, 1);
    int fl = (int)key_num(pe, "spawnflags", 0);
    if (mv->kind == G3D_BSP_TRACKTRAIN) {
        if (fl & 8) { b->resume = b->spd; b->spd = 0.0; }          /* DISABLE_TRAIN: it stops there */
        return;
    }
    double w = key_num(pe, "wait", 0);                             /* a func_train waits at its corners */
    if (w < 0 || (g_bsp.map->halflife && (fl & 1))) { b->resume = b->spd; b->spd = 0.0; }
    else if (w > 0) b->timer = w;
}
static void train_frame(int i, double dt) {
    BMov *b = &g_bm[i];
    if (b->npt < 2) return;
    if (b->timer > 0) { b->timer -= dt; if (b->timer > 0) return; b->timer = 0; }
    if (b->spd == 0.0) return;
    double np = b->p + b->spd * dt;
    while (b->spd != 0.0 && b->timer <= 0 && b->next <= b->npt && np >= b->cum[b->next]) {
        int at = b->next;
        if (at == b->npt && !b->loop) { np = b->len; b->spd = 0.0; break; }   /* the end of its path: it stops */
        train_reach(i, at % b->npt);
        if (b->spd == 0.0 || b->timer > 0) np = b->cum[at];               /* stops (or waits) right there */
        if (at == b->npt) { np -= b->len; b->next = 1; }                  /* round again */
        else b->next = at + 1;
    }
    if (!b->loop && b->next >= b->npt && np >= b->len) { np = b->len; b->spd = 0.0; }
    /* who rides it goes with it */
    int riding[BSP_RIDERS]; float loc[BSP_RIDERS][3]; int nr = 0;
    for (int id = 1; id < g3d_char_max() && id < BSP_RIDERS; id++) {
        float f[3], r, h;
        if (!g3d_char_info(id, &f[0], &f[1], &f[2], &r, &h) || !train_rides(i, f, r)) continue;
        riding[nr] = id; train_local(b, f, loc[nr]); nr++;
    }
    float oy = b->yaw;
    b->p = np;
    train_pose(i, b->p, b->T, &b->yaw);
    train_place(i);
    for (int q = 0; q < nr; q++) {
        float w[3]; train_world(b, loc[q], w);
        g3d_char_set_position(riding[q], w[0], w[1], w[2]);
        double d = (b->yaw - oy) * 180.0 / 3.14159265358979323846;
        while (d > 180) d -= 360; while (d < -180) d += 360;
        g_ride_turn[riding[q]] += (float)d;
    }
}

int g3d_bsp_movers_spawn(int scene) {
    g3d_bsp_movers_clear();
    if (!g_bsp.map || !g3d_scene_impl_get(scene)) return 0;
    const G3DBspMap *m = g_bsp.map;
    g_bm = (BMov *)calloc((size_t)(m->nmov ? m->nmov : 1), sizeof(BMov));
    memset(g_count, 0, sizeof(g_count));
    g_nev = 0; g_now = 0.0;
    for (int i = 0; i < m->nent; i++)                           /* trigger_auto: fires as the map starts */
        if (!strcmp(g3d_bsp_entity_value(&m->ent[i], "classname"), "trigger_auto")) {
            const char *t = g3d_bsp_entity_value(&m->ent[i], "target");
            fire_later(t, key_num(&m->ent[i], "delay", 0) + 0.2);
        }
    g_nbm = m->nmov;
    int made = 0;
    for (int i = 0; i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        const G3DBspEntity *e = &m->ent[mv->ent];
        BMov *b = &g_bm[i];
        b->entity = b->box = b->mesh = -1; b->armed = 1;
        b->named = g3d_bsp_entity_value(e, "targetname")[0] != 0;
        b->sign = 1.0f;
        if (mv->kind == G3D_BSP_ROTATE) b->len = fabs(mv->seg[0][0]);
        for (int s = 0; s < mv->nseg; s++)
            b->len += sqrt(mv->seg[s][0] * mv->seg[s][0] + mv->seg[s][1] * mv->seg[s][1] + mv->seg[s][2] * mv->seg[s][2]);
        memcpy(b->tmn, mv->mn, sizeof(b->tmn)); memcpy(b->tmx, mv->mx, sizeof(b->tmx));
        if (mv->kind == G3D_BSP_TRIGGER || mv->kind == G3D_BSP_TELEPORT || mv->kind == G3D_BSP_CHANGE) {
            int fl = (int)key_num(e, "spawnflags", 0);
            b->touch = mv->kind == G3D_BSP_TELEPORT || (mv->kind == G3D_BSP_CHANGE ? !(fl & 2) : !(fl & 1));
            continue;
        }
        if (is_train(mv->kind)) {
            train_path(i);
            b->mesh = -1; b->len = b->cum ? b->cum[b->npt] : 0.0;
            if (g_bsp.mmodel && g_bsp.mmodel[i]) {
                b->entity = g3d_model_spawn(scene, g_bsp.mmodel[i], 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
                made++;
#ifdef USE_JOLT
                b->mesh = g3d_collider_add_model(g_bsp.mmodel[i], 0.0f, 0.0f, 0.0f, 1.0f);   /* it can be ridden inside */
#endif
            }
            train_pose(i, 0.0, b->T, &b->yaw);
            if (b->mesh < 0) { float mn[3], mx[3]; train_box(i, mn, mx); b->box = g3d_collider_add_box(mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]); }
            b->resume = mv->speed;
            if (mv->kind == G3D_BSP_TRACKTRAIN) b->spd = key_num(e, "startspeed", 0) * m->scale;
            else b->spd = b->named ? 0.0 : mv->speed;                      /* a func_train with no name goes at once */
            train_place(i);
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
        if (mv->kind == G3D_BSP_ROTATE) {                       /* opens to whoever comes within a metre */
            g_bm[i].touch = !g_bm[i].named;
            for (int c = 0; c < 3; c++) { g_bm[i].tmn[c] = mv->mn[c] - 1.0f; g_bm[i].tmx[c] = mv->mx[c] + 1.0f; }
        }
    }
    g3d_log(G3D_LOG_INFO, "BSP: %d movers, %d triggers\n", made, m->nmov - made);
    return made;
}

void g3d_bsp_movers_clear(void) {
    for (int i = 0; i < g_nbm; i++) {
        if (g_bm[i].entity >= 0) g3d_entity_impl_destroy_tree(g_bm[i].entity, 1);   /* its submeshes too: their model goes */
        if (g_bm[i].box >= 0) g3d_collider_remove_box(g_bm[i].box);
#ifdef USE_JOLT
        if (g_bm[i].mesh >= 0) g3d_rigidbody_destroy(g_bm[i].mesh);
#endif
        free(g_bm[i].pt); free(g_bm[i].pe); free(g_bm[i].cum);
    }
    free(g_bm); g_bm = NULL; g_nbm = 0;
}
int g3d_bsp_mover_count(void) { return g_nbm; }
int g3d_bsp_mover_state(int i) { return i >= 0 && i < g_nbm ? g_bm[i].state : -1; }

static void fire(const char *name, int depth);
static void fire_of(int ent, int depth) {          /* what entity ent targets (after its "delay") */
    const G3DBspEntity *e = &g_bsp.map->ent[ent];
    const char *t = g3d_bsp_entity_value(e, "target");
    double delay = key_num(e, "delay", 0);
    if (t[0]) { if (delay > 0) fire_later(t, delay); else fire(t, depth + 1); }
    const char *msg = g3d_bsp_entity_value(e, "message");
    if (msg[0] && !strncmp(g3d_bsp_entity_value(e, "classname"), "trigger_", 8)) g3d_log(G3D_LOG_INFO, "bsp: %s\n", msg);
}
/* Half-Life's multi_manager: each of its keys (but its own) is a name to fire, its value the seconds after */
static void multi_manager(int ent, int depth) {
    static const char *own[] = { "classname", "targetname", "origin", "spawnflags", "wait", "delay", "angles", "angle", NULL };
    const G3DBspEntity *e = &g_bsp.map->ent[ent];
    for (int k = 0; k < e->n; k++) {
        int skip = 0;
        for (int q = 0; own[q]; q++) if (!strcmp(e->kv[k].key, own[q])) skip = 1;
        if (skip) continue;
        char nm[64]; snprintf(nm, sizeof(nm), "%s", e->kv[k].key);
        char *h = strchr(nm, '#'); if (h) *h = 0;          /* "name#2": the same name twice */
        double after = atof(e->kv[k].value);
        if (after > 0) fire_later(nm, after); else fire(nm, depth + 1);
    }
}
/* opens mover i (and its group): from rest, or keeps it open */
static void use(int i, int depth) {
    const G3DBspMap *m = g_bsp.map;
    const G3DBspMover *mv = &m->mov[i];
    if (mv->kind == G3D_BSP_TRIGGER) { fire_of(mv->ent, depth); return; }
    if (mv->kind == G3D_BSP_TELEPORT) { g_bm[i].used = 1; return; }
    if (mv->kind == G3D_BSP_CHANGE) { change_map(i, 0); return; }
    if (is_train(mv->kind)) { train_use(i); return; }
    if (mv->kind == G3D_BSP_PLAT) {
        BMov *b = &g_bm[i];
        if (b->held) { b->held = 0; b->state = 3; }             /* down, and from then on a platform */
        else if (b->state == 0 || b->state == 3) b->state = 1;
        return;
    }
    int g = mv->kind == G3D_BSP_DOOR ? mv->group : i;
    if (mv->kind == G3D_BSP_DOOR && !m->halflife) {              /* Quake's: the gold key (8), the silver one (16) */
        int sf = (int)key_num(&m->ent[m->mov[g].ent], "spawnflags", 0);
        int key = (sf & 8 ? G3D_WLD_KEY_YELLOW : 0) | (sf & 16 ? G3D_WLD_KEY_BLUE : 0);
        if (key && (key & ~g3d_map_keys) && (g_bm[g].state == 0 || g_bm[g].state == 3)) { g3d_map_locked = key; return; }
    }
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
        else if (!strcmp(cl, "multi_manager")) multi_manager(i, depth);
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
            g3d_char_set_position(who, p[0], p[1] - g_bsp.map->feet + 0.05f, p[2]);   /* its feet */
            return;
        }
}

void g3d_bsp_frame_movers(double seconds) {
    static double last = -1.0;
    double dt = last < 0 ? 0.0 : seconds - last;
    last = seconds;
    if (dt < 0) dt = 0; if (dt > 0.1) dt = 0.1;
    if (g_bsp.map || g_bswim) bsp_swim_frame();
    if (g_nbanim && g3d_last_map_bsp) bsp_anim_frame(seconds);
    if (!g_bm || !g_bsp.map || !g3d_last_map_bsp) return;
    const G3DBspMap *m = g_bsp.map;
    g_now += dt;
    for (int k = 0; k < g_nev; k++)                             /* what was to fire by now */
        if (g_ev[k].t <= g_now) {
            char nm[64]; memcpy(nm, g_ev[k].name, sizeof(nm));
            g_ev[k] = g_ev[--g_nev]; k--;
            fire(nm, 0);
        }
    for (int i = 0; i < g_nbm && i < m->nmov; i++) {
        const G3DBspMover *mv = &m->mov[i];
        BMov *b = &g_bm[i];
        float mn[3], mx[3];
        if (mv->kind == G3D_BSP_TRIGGER || mv->kind == G3D_BSP_TELEPORT || mv->kind == G3D_BSP_CHANGE) {   /* fired as somebody goes in */
            if (b->timer > 0) { b->timer -= dt; continue; }
            if (!b->touch || (mv->kind == G3D_BSP_TELEPORT && b->named && !b->used) || (mv->wait < 0 && b->used && mv->kind == G3D_BSP_TRIGGER)) continue;
            int n = g3d_char_max(); if (n > 32) n = 32;
            for (int id = 1; id < n; id++) {
                float x, y, z, r, h;
                unsigned bit = 1u << id;
                int in = g3d_char_info(id, &x, &y, &z, &r, &h) && x + r > mv->mn[0] && x - r < mv->mx[0] &&
                         z + r > mv->mn[2] && z - r < mv->mx[2] && y + h > mv->mn[1] && y < mv->mx[1];
                if (in && !(b->inside & bit) && g_now > 1.0) {      /* (not who is inside as the map starts) */
                    if (mv->kind == G3D_BSP_TELEPORT) { teleport(i, id); in = 0; }
                    else if (mv->kind == G3D_BSP_CHANGE) change_map(i, id);
                    else { b->used = 1; b->timer = mv->wait > 0 ? mv->wait : 0; fire_of(mv->ent, 0); }
                }
                if (in) b->inside |= bit; else b->inside &= ~bit;
            }
            continue;
        }
        if (is_train(mv->kind)) { train_frame(i, dt); continue; }
        /* touched: a door group, a button, a platform stepped on */
        if (mv->kind == G3D_BSP_PLAT) {
            if (!b->held) {
                bm_box(mv, b->p, mn, mx);
                int on = chars_in(mn, mx, -0.05f, 1, NULL);
                if (on && b->armed && b->state == 0) { b->state = 1; b->armed = 0; }
                if (on && b->state == 2 && b->timer < 1.0) b->timer = 1.0;   /* it waits while somebody is on it */
                if (!on && b->state == 0) b->armed = 1;
            }
        } else if (mv->kind == G3D_BSP_ROTATE && b->touch && b->state != 1) {
            int who = 0;
            if (chars_in(b->tmn, b->tmx, 0.0f, 0, &who)) {
                if (b->state == 0) {                              /* away from who opens it */
                    float x, y, z, r, h;
                    g3d_char_info(who, &x, &y, &z, &r, &h);
                    double cx = (mv->mn[0] + mv->mx[0]) * 0.5, cz = (mv->mn[2] + mv->mx[2]) * 0.5;
                    double dx = cx - mv->base[0], dz = cz - mv->base[2];
                    double tx = dz * (mv->seg[0][0] < 0 ? -1 : 1), tz = -dx * (mv->seg[0][0] < 0 ? -1 : 1);
                    int oneway = ((int)key_num(&m->ent[mv->ent], "spawnflags", 0) & 16) != 0;
                    b->sign = !oneway && tx * (x - cx) + tz * (z - cz) > 0 ? -1.0f : 1.0f;
                }
                if (b->state == 0 || b->state == 2 || b->state == 3) use(i, 0);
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

/* ==== .map: the source of a map (Quake's, or Valve's 220 of Half-Life; what J.A.C.K., Hammer or TrenchBroom save) ====
   Each brush is a few planes: each of its faces is a big square on its plane cut by the others. Faces inside other
   brushes of the same entity go (CSG: of two faces on the same plane facing the same way, the later brush's stays;
   facing each other, both go). Brush entities as in a BSP: doors, platforms and buttons move, triggers are not drawn. */
#define MAXW 96
#define MEPS 0.01
typedef struct { int n; double p[MAXW][3]; } Wind;
typedef struct { double n[3], d; int tex; double tv[2][4]; } MFace;
typedef struct { MFace *f; int nf; double mn[3], mx[3]; Wind **poly; } MBrush;

static double dot3(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void cross3(const double *a, const double *b, double *o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }

static void wbase(const double n[3], double d, Wind *w) {
    int x = 0; double mx = -1;
    for (int i = 0; i < 3; i++) if (fabs(n[i]) > mx) { mx = fabs(n[i]); x = i; }
    double up[3] = { 0, 0, 0 }, rt[3];
    if (x == 2) up[0] = 1; else up[2] = 1;
    double v = dot3(up, n);
    for (int i = 0; i < 3; i++) up[i] -= v * n[i];
    double l = sqrt(dot3(up, up));
    for (int i = 0; i < 3; i++) up[i] = up[i] / l * 131072.0;
    cross3(up, n, rt);
    w->n = 4;
    for (int i = 0; i < 3; i++) {
        double o = n[i] * d;
        w->p[0][i] = o - rt[i] + up[i]; w->p[1][i] = o + rt[i] + up[i];
        w->p[2][i] = o + rt[i] - up[i]; w->p[3][i] = o - rt[i] - up[i];
    }
}
/* w cut by a plane: what is in front of it (outside), what is behind (inside) */
static void wsplit(const Wind *w, const double n[3], double d, Wind *front, Wind *back) {
    double dist[MAXW]; int side[MAXW];
    for (int i = 0; i < w->n; i++) {
        dist[i] = dot3(w->p[i], n) - d;
        side[i] = dist[i] > MEPS ? 1 : dist[i] < -MEPS ? -1 : 0;
    }
    front->n = back->n = 0;
    for (int i = 0; i < w->n; i++) {
        int j = (i + 1) % w->n;
        if (side[i] >= 0 && front->n < MAXW) memcpy(front->p[front->n++], w->p[i], sizeof(w->p[i]));
        if (side[i] <= 0 && back->n < MAXW) memcpy(back->p[back->n++], w->p[i], sizeof(w->p[i]));
        if (!side[i] || !side[j] || side[i] == side[j]) continue;
        double t = dist[i] / (dist[i] - dist[j]), m[3];
        for (int c = 0; c < 3; c++) m[c] = w->p[i][c] + t * (w->p[j][c] - w->p[i][c]);
        if (front->n < MAXW) memcpy(front->p[front->n++], m, sizeof(m));
        if (back->n < MAXW) memcpy(back->p[back->n++], m, sizeof(m));
    }
}

/* ---- reading the text ---- */
static void mskip(const char **s) {
    for (;;) {
        while (**s && isspace((unsigned char)**s)) (*s)++;
        if ((*s)[0] == '/' && (*s)[1] == '/') { while (**s && **s != '\n') (*s)++; continue; }
        return;
    }
}
static int mnum(const char **s, double *v) {
    mskip(s);
    char *e; *v = strtod(*s, &e);
    if (e == *s) return 0;
    *s = e; return 1;
}
static int mchar(const char **s, char c) { mskip(s); if (**s != c) return 0; (*s)++; return 1; }
static void mword(const char **s, char *out, int n) {
    mskip(s);
    int k = 0;
    if (**s == '"') { (*s)++; while (**s && **s != '"') { if (k + 1 < n) out[k++] = **s; (*s)++; } if (**s) (*s)++; }
    else while (**s && !isspace((unsigned char)**s)) { if (k + 1 < n) out[k++] = **s; (*s)++; }
    out[k] = 0;
}
static char *mstring(const char **s) {                 /* "..." */
    if (!mchar(s, '"')) return NULL;
    const char *e = strchr(*s, '"');
    if (!e) return NULL;
    size_t l = (size_t)(e - *s);
    char *t = (char *)malloc(l + 1); memcpy(t, *s, l); t[l] = 0;
    *s = e + 1;
    return t;
}
static void skip_block(const char **s) {               /* a block this reader does not know (Quake 3's patches...) */
    int depth = 0;
    while (**s) {
        if (**s == '{') depth++;
        else if (**s == '}') { if (--depth <= 0) { (*s)++; return; } }
        (*s)++;
    }
}

typedef struct {
    G3DBspMap *m;
    char (*names)[16]; int *tw, *th; int ntex;
    const G3DBsp *b;
    int valve;
} MRead;
static int mtex(MRead *r, const char *name) {
    char lo[16]; lower(lo, name, sizeof(lo));
    for (int i = 0; i < r->ntex; i++) if (!strcmp(r->names[i], lo)) return i;
    r->names = (char (*)[16])realloc(r->names, (size_t)(r->ntex + 1) * 16);
    r->tw = (int *)realloc(r->tw, (size_t)(r->ntex + 1) * sizeof(int));
    r->th = (int *)realloc(r->th, (size_t)(r->ntex + 1) * sizeof(int));
    memcpy(r->names[r->ntex], lo, 16);
    int k = find_wtex(r->b, lo);
    r->tw[r->ntex] = k >= 0 ? rd32(r->b->wtex[k].p + 16) : 64;
    r->th[r->ntex] = k >= 0 ? rd32(r->b->wtex[k].p + 20) : 64;
    if (r->tw[r->ntex] <= 0 || r->th[r->ntex] <= 0) r->tw[r->ntex] = r->th[r->ntex] = 64;
    return r->ntex++;
}
/* Quake's texture axes for a plane: those of the nearest axis (qbsp's TextureAxisFromPlane) */
static void quake_axes(const double n[3], double xv[3], double yv[3]) {
    static const double base[18][3] = { { 0, 0, 1 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 0, -1 }, { 1, 0, 0 }, { 0, -1, 0 },
                                        { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, 0, -1 },
                                        { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } };
    int best = 0; double bd = 0;
    for (int i = 0; i < 6; i++) { double d = dot3(n, base[i * 3]); if (d > bd) { bd = d; best = i; } }
    memcpy(xv, base[best * 3 + 1], sizeof(double) * 3); memcpy(yv, base[best * 3 + 2], sizeof(double) * 3);
}
/* a face: ( x y z ) ( x y z ) ( x y z ) TEXTURE  [ ux uy uz u ] [ vx vy vz v ] rot sx sy   (Valve 220)
                                               or  u v rot sx sy                            (Quake) */
static int mface(MRead *r, const char **s, MFace *f) {
    double p[3][3];
    for (int k = 0; k < 3; k++) {
        if (!mchar(s, '(')) return 0;
        for (int c = 0; c < 3; c++) if (!mnum(s, &p[k][c])) return 0;
        if (!mchar(s, ')')) return 0;
    }
    char tn[64]; mword(s, tn, sizeof(tn));
    double a[3], b[3];
    for (int c = 0; c < 3; c++) { a[c] = p[0][c] - p[1][c]; b[c] = p[2][c] - p[1][c]; }
    cross3(a, b, f->n);
    double l = sqrt(dot3(f->n, f->n));
    if (l < 1e-9) return 0;
    for (int c = 0; c < 3; c++) f->n[c] /= l;
    f->d = dot3(p[1], f->n);
    f->tex = mtex(r, tn);
    mskip(s);
    if (**s == '[') {
        r->valve = 1;
        double U[4], V[4], rot, sx, sy;
        if (!mchar(s, '[')) return 0;
        for (int c = 0; c < 4; c++) if (!mnum(s, &U[c])) return 0;
        if (!mchar(s, ']') || !mchar(s, '[')) return 0;
        for (int c = 0; c < 4; c++) if (!mnum(s, &V[c])) return 0;
        if (!mchar(s, ']') || !mnum(s, &rot) || !mnum(s, &sx) || !mnum(s, &sy)) return 0;
        if (sx == 0) sx = 1;
        if (sy == 0) sy = 1;
        for (int c = 0; c < 3; c++) { f->tv[0][c] = U[c] / sx; f->tv[1][c] = V[c] / sy; }
        f->tv[0][3] = U[3]; f->tv[1][3] = V[3];
    } else {
        double sh[2], rot, sc[2];
        if (!mnum(s, &sh[0]) || !mnum(s, &sh[1]) || !mnum(s, &rot) || !mnum(s, &sc[0]) || !mnum(s, &sc[1])) return 0;
        double v[2][3];
        quake_axes(f->n, v[0], v[1]);
        double sn, cs;
        if (rot == 0) { sn = 0; cs = 1; } else if (rot == 90) { sn = 1; cs = 0; } else if (rot == 180) { sn = 0; cs = -1; }
        else if (rot == 270) { sn = -1; cs = 0; } else { sn = sin(rot * 3.14159265358979323846 / 180.0); cs = cos(rot * 3.14159265358979323846 / 180.0); }
        int sv = v[0][0] ? 0 : v[0][1] ? 1 : 2, tv = v[1][0] ? 0 : v[1][1] ? 1 : 2;
        for (int i = 0; i < 2; i++) {
            double ns = cs * v[i][sv] - sn * v[i][tv], nt = sn * v[i][sv] + cs * v[i][tv];
            v[i][sv] = ns; v[i][tv] = nt;
        }
        for (int i = 0; i < 2; i++) {
            if (sc[i] == 0) sc[i] = 1;
            for (int c = 0; c < 3; c++) f->tv[i][c] = v[i][c] / sc[i];
            f->tv[i][3] = sh[i];
        }
    }
    while (**s && **s != '\n' && **s != '(' && **s != '}') (*s)++;   /* the rest of the line (Quake 2's flags...) */
    return 1;
}

/* the polygons of a brush; its box */
static void brush_polys(MBrush *br) {
    br->poly = (Wind **)calloc((size_t)br->nf, sizeof(Wind *));
    int any = 0;
    for (int i = 0; i < br->nf; i++) {
        Wind *w = (Wind *)malloc(sizeof(Wind)), fr, bk;
        wbase(br->f[i].n, br->f[i].d, w);
        for (int j = 0; j < br->nf && w->n >= 3; j++) {
            if (j == i) continue;
            if (dot3(br->f[i].n, br->f[j].n) > 0.9999 && fabs(br->f[i].d - br->f[j].d) < MEPS) continue;   /* the same plane */
            wsplit(w, br->f[j].n, br->f[j].d, &fr, &bk);
            *w = bk;
        }
        if (w->n < 3) { free(w); continue; }
        br->poly[i] = w;
        for (int k = 0; k < w->n; k++, any = 1)
            for (int c = 0; c < 3; c++) {
                if (!any || w->p[k][c] < br->mn[c]) br->mn[c] = w->p[k][c];
                if (!any || w->p[k][c] > br->mx[c]) br->mx[c] = w->p[k][c];
            }
    }
}
static int boxes_touch(const double *a0, const double *a1, const double *b0, const double *b1) {
    for (int c = 0; c < 3; c++) if (a0[c] > b1[c] + MEPS || b0[c] > a1[c] + MEPS) return 0;
    return 1;
}

static void wpush(Wind ***out, int *nout, int *cap, const Wind *w) {
    if (*nout >= *cap) { *cap = *cap * 2 + 8; *out = (Wind **)realloc(*out, (size_t)*cap * sizeof(Wind *)); }
    Wind *c = (Wind *)malloc(sizeof(Wind)); *c = *w; (*out)[(*nout)++] = c;
}
/* what of polygon w (of a face of normal n) is outside brush bj: appended to out. On a face of bj facing the same
   way: it stays if `wins` (its brush is the later one); facing it: it is inside */
static void outside_of(const Wind *w, const double n[3], const MBrush *bj, int wins, Wind ***out, int *nout, int *cap) {
    Wind rem = *w, fr, bk;
    for (int k = 0; k < bj->nf; k++) {
        if (!bj->poly[k]) continue;                              /* a plane that does not bound it */
        const MFace *f = &bj->f[k];
        int on = 1;
        for (int q = 0; q < rem.n && on; q++) if (fabs(dot3(rem.p[q], f->n) - f->d) > MEPS) on = 0;
        if (on) {
            if (dot3(f->n, n) > 0 && wins) { wpush(out, nout, cap, &rem); return; }
            continue;
        }
        wsplit(&rem, f->n, f->d, &fr, &bk);
        if (fr.n >= 3) wpush(out, nout, cap, &fr);
        if (bk.n < 3) return;
        rem = bk;
    }
    /* what is left is inside bj: it goes */
}

/* what a brush is made of: its first face says it (as qbsp) */
enum { MC_SOLID, MC_LIQUID, MC_SKIP };
static int brush_content(const MRead *r, const MBrush *br) {
    if (!br->nf) return MC_SKIP;
    const char *n = r->names[br->f[0].tex];
    if (texture_skipped(n)) return MC_SKIP;
    if (texture_kind(n) == G3D_BSP_LIQUID) return MC_LIQUID;
    return MC_SOLID;                                         /* the sky too: it hides what is behind it */
}
static int mpart(G3DBspMap *m, int **cap, int *slot, int tex, int kind, int mover, float al) {
    int s = mover < 0 && al == 0.0f ? slot[tex] : -1;
    if (mover >= 0 || al > 0.0f)
        for (int q = m->npart - 1; q >= 0 && m->part[q].mover == mover; q--) if (m->part[q].tex == tex && m->part[q].alpha == al) { s = q; break; }
    if (s >= 0) return s;
    s = m->npart++;
    if (mover < 0 && al == 0.0f) slot[tex] = s;
    m->part = (G3DBspPart *)realloc(m->part, (size_t)m->npart * sizeof(G3DBspPart));
    *cap = (int *)realloc(*cap, (size_t)m->npart * sizeof(int));
    m->part[s].tex = tex; m->part[s].kind = kind; m->part[s].v = NULL; m->part[s].n = 0; m->part[s].mover = mover;
    m->part[s].alpha = al; m->part[s].lm = NULL;
    (*cap)[s] = 0;
    return s;
}
static void memit(G3DBspMap *m, int **cap, int s, const Wind *w, const MFace *f, int tw, int th, double sc) {
    G3DBspPart *pt = &m->part[s];
    int need = (w->n - 2) * 3;
    if (pt->n + need > (*cap)[s]) { (*cap)[s] = (pt->n + need) * 2; pt->v = (G3DVertex *)realloc(pt->v, (size_t)(*cap)[s] * sizeof(G3DVertex)); }
    G3DVertex poly[MAXW];
    for (int k = 0; k < w->n; k++) {
        const double *p = w->p[k];
        G3DVertex *o = &poly[k];
        o->position[0] = (float)(-p[0] * sc); o->position[1] = (float)(p[2] * sc); o->position[2] = (float)(p[1] * sc);
        o->normal[0] = (float)-f->n[0]; o->normal[1] = (float)f->n[2]; o->normal[2] = (float)f->n[1];
        o->texcoord[0] = (float)((dot3(p, f->tv[0]) + f->tv[0][3]) / tw);
        o->texcoord[1] = (float)((dot3(p, f->tv[1]) + f->tv[1][3]) / th);
    }
    for (int k = 1; k + 1 < w->n; k++) { pt->v[pt->n++] = poly[0]; pt->v[pt->n++] = poly[k + 1]; pt->v[pt->n++] = poly[k]; }
}

typedef struct { MBrush *br; int nbr; } MEnt;
G3DBspMap *g3d_qmap(const G3DBsp *b, const char *file, double scale) {
    long n;
    unsigned char *raw = file ? read_all(file, &n) : NULL;
    if (!raw) { g3d_log(G3D_LOG_ERROR, "map: cannot read %s\n", file ? file : "(null)"); return NULL; }
    char *text = (char *)realloc(raw, (size_t)n + 1); text[n] = 0;
    MRead r; memset(&r, 0, sizeof(r)); r.b = b;
    G3DBspMap *m = (G3DBspMap *)calloc(1, sizeof(G3DBspMap));
    m->sky = -1;
    MEnt *ents = NULL;
    const char *s = text;
    int bad = 0;
    while (mchar(&s, '{')) {
        m->ent = (G3DBspEntity *)realloc(m->ent, (size_t)(m->nent + 1) * sizeof(G3DBspEntity));
        ents = (MEnt *)realloc(ents, (size_t)(m->nent + 1) * sizeof(MEnt));
        G3DBspEntity *e = &m->ent[m->nent];
        MEnt *me = &ents[m->nent++];
        memset(e, 0, sizeof(*e)); memset(me, 0, sizeof(*me));
        for (;;) {
            mskip(&s);
            if (!*s) break;
            if (*s == '}') { s++; break; }
            if (*s == '"') {
                char *k = mstring(&s), *v = k ? mstring(&s) : NULL;
                if (!k || !v) { free(k); free(v); break; }
                e->kv = (G3DBspPair *)realloc(e->kv, (size_t)(e->n + 1) * sizeof(G3DBspPair));
                snprintf(e->kv[e->n].key, sizeof(e->kv[e->n].key), "%s", k);
                e->kv[e->n++].value = v;
                free(k);
                continue;
            }
            if (*s == '{') {
                const char *open = s++;
                mskip(&s);
                if (*s != '(' && *s != '}') { s = open; skip_block(&s); continue; }
                MBrush br; memset(&br, 0, sizeof(br));
                for (;;) {
                    mskip(&s);
                    if (!*s) break;
                    if (*s == '}') { s++; break; }
                    if (*s == '(') {
                        MFace f;
                        if (mface(&r, &s, &f)) {
                            br.f = (MFace *)realloc(br.f, (size_t)(br.nf + 1) * sizeof(MFace));
                            br.f[br.nf++] = f;
                        } else { bad++; while (*s && *s != '\n' && *s != '}') s++; }
                        continue;
                    }
                    char w[64]; mword(&s, w, sizeof(w));
                }
                if (br.nf >= 4) {
                    me->br = (MBrush *)realloc(me->br, (size_t)(me->nbr + 1) * sizeof(MBrush));
                    me->br[me->nbr++] = br;
                } else free(br.f);
                continue;
            }
            char w[64]; mword(&s, w, sizeof(w));                /* something else: skipped */
        }
    }
    free(text);
    if (!m->nent) { g3d_log(G3D_LOG_ERROR, "map: %s has no entities\n", file); free(ents); g3d_bsp_map_free(m); free(r.names); free(r.tw); free(r.th); return NULL; }
    if (!strcmp(g3d_bsp_entity_value(&m->ent[0], "mapversion"), "220")) r.valve = 1;
    double sc = scale > 0 ? scale : r.valve ? 1.0 / 40.0 : 1.0 / 32.0;    /* Valve's: Half-Life's units */
    m->scale = sc;
    m->feet = (float)((r.valve ? 36 : 24) * sc);
    m->halflife = r.valve;
    for (int i = 0; i < m->nent; i++) entity_place(&m->ent[i], sc);
    /* func_group: of the world */
    for (int i = 1; i < m->nent; i++) {
        if (strcmp(g3d_bsp_entity_value(&m->ent[i], "classname"), "func_group") || !ents[i].nbr) continue;
        ents[0].br = (MBrush *)realloc(ents[0].br, (size_t)(ents[0].nbr + ents[i].nbr) * sizeof(MBrush));
        memcpy(ents[0].br + ents[0].nbr, ents[i].br, (size_t)ents[i].nbr * sizeof(MBrush));
        ents[0].nbr += ents[i].nbr;
        free(ents[i].br); ents[i].br = NULL; ents[i].nbr = 0;
    }
    int *slot = (int *)malloc((size_t)(r.ntex ? r.ntex : 1) * sizeof(int));
    for (int i = 0; i < r.ntex; i++) slot[i] = -1;
    int *cap = NULL, culled = 0, kept = 0;
    for (int ei = 0; ei < m->nent; ei++) {
        MEnt *me = &ents[ei];
        if (!me->nbr) continue;
        for (int i = 0; i < me->nbr; i++) brush_polys(&me->br[i]);
        const char *cl = g3d_bsp_entity_value(&m->ent[ei], "classname");
        int fwater = !strcmp(cl, "func_water");
        if (!ei || fwater) {                                     /* where its liquids are */
            LVol *v = (LVol *)m->vol;
            if (!v) m->vol = v = (LVol *)calloc(1, sizeof(LVol));
            for (int i = 0; i < me->nbr; i++) {
                const MBrush *br = &me->br[i];
                if (!br->nf || !strcmp(r.names[br->f[0].tex], "origin")) continue;
                if (!fwater && brush_content(&r, br) != MC_LIQUID) continue;
                v->br = (LBrush *)realloc(v->br, (size_t)(v->nbr + 1) * sizeof(LBrush));
                LBrush *lb = &v->br[v->nbr++];
                lb->kind = fwater ? skin_kind(&m->ent[ei]) : name_kind(r.names[br->f[0].tex]);
                lb->np = br->nf;
                lb->pl = (double (*)[4])malloc((size_t)br->nf * sizeof(*lb->pl));
                for (int k = 0; k < br->nf; k++) { for (int c = 0; c < 3; c++) lb->pl[k][c] = br->f[k].n[c]; lb->pl[k][3] = br->f[k].d + MEPS; }
                for (int c = 0; c < 3; c++) { lb->mn[c] = br->mn[c] - 1; lb->mx[c] = br->mx[c] + 1; }
            }
        }
        int kind = ei ? mover_kind(cl) : 0, mover = -1;
        if (kind) {
            float q0[3] = { 0, 0, 0 }, q1[3] = { 0, 0, 0 }; int any = 0;
            for (int i = 0; i < me->nbr; i++) {
                const MBrush *br = &me->br[i];
                if (br->nf && !strcmp(r.names[br->f[0].tex], "origin")) continue;
                for (int c = 0; c < 3; c++) {
                    if (!any || br->mn[c] < q0[c]) q0[c] = (float)br->mn[c];
                    if (!any || br->mx[c] > q1[c]) q1[c] = (float)br->mx[c];
                }
                any = 1;
            }
            if (any) {
                m->mov = (G3DBspMover *)realloc(m->mov, (size_t)(m->nmov + 1) * sizeof(G3DBspMover));
                G3DBspMover *mv = &m->mov[m->nmov];
                mover_make(mv, &m->ent[ei], kind, q0, q1, sc, m->halflife);
                mv->ent = ei; mv->model = ei; mv->group = m->nmov;
                for (int i = 0; i < me->nbr && (kind == G3D_BSP_ROTATE || kind == G3D_BSP_TRACKTRAIN); i++) {   /* its axis: the origin brush */
                    const MBrush *br = &me->br[i];
                    if (!br->nf || strcmp(r.names[br->f[0].tex], "origin")) continue;
                    double o[3] = { (br->mn[0] + br->mx[0]) * 0.5, (br->mn[1] + br->mx[1]) * 0.5, (br->mn[2] + br->mx[2]) * 0.5 };
                    to_engine(o, sc, mv->base);
                    break;
                }
                mover = m->nmov++;
            }
        }
        if (!strncmp(cl, "trigger_", 8)) continue;               /* not drawn */
        for (int i = 0; i < me->nbr; i++) {
            MBrush *bi = &me->br[i];
            int ci = brush_content(&r, bi);
            for (int k = 0; k < bi->nf; k++) {
                if (!bi->poly[k]) continue;
                const MFace *f = &bi->f[k];
                const char *tn = r.names[f->tex];
                if (texture_skipped(tn)) continue;
                int tk = texture_kind(tn);
                if (tk == G3D_BSP_SKY) { if (m->sky < 0 && find_wtex(b, tn) >= 0) m->sky = f->tex; continue; }
                Wind **fr = (Wind **)malloc(sizeof(Wind *)); int nfr = 1, cfr = 1;
                fr[0] = (Wind *)malloc(sizeof(Wind)); *fr[0] = *bi->poly[k];
                for (int j = 0; j < me->nbr && nfr; j++) {
                    if (j == i) continue;
                    const MBrush *bj = &me->br[j];
                    int cj = brush_content(&r, bj);
                    if (cj == MC_SKIP || (cj == MC_LIQUID && ci != MC_LIQUID)) continue;   /* clip and water do not hide */
                    if (!boxes_touch(bi->mn, bi->mx, bj->mn, bj->mx)) continue;
                    Wind **nw = NULL; int nn = 0, cn = 0;
                    for (int q = 0; q < nfr; q++) { outside_of(fr[q], f->n, bj, i > j, &nw, &nn, &cn); free(fr[q]); }
                    free(fr); fr = nw; nfr = nn; cfr = cn;
                }
                (void)cfr;
                if (!nfr) culled++;
                for (int q = 0; q < nfr; q++) {
                    int sp = mpart(m, &cap, slot, f->tex, tk, mover, entity_alpha(&m->ent[ei]));
                    memit(m, &cap, sp, fr[q], f, r.tw[f->tex], r.th[f->tex], sc);
                    free(fr[q]); kept++;
                }
                free(fr);
            }
        }
    }
    for (int ei = 0; ei < m->nent; ei++) {
        for (int i = 0; i < ents[ei].nbr; i++) {
            MBrush *br = &ents[ei].br[i];
            if (br->poly) for (int k = 0; k < br->nf; k++) free(br->poly[k]);
            free(br->poly); free(br->f);
        }
        free(ents[ei].br);
    }
    free(ents); free(slot); free(cap); free(r.tw); free(r.th);
    m->ntex = r.ntex; m->texname = r.names;
    link_doors(m);
    if (bad) g3d_log(G3D_LOG_WARN, "map: %s: %d faces not understood\n", file, bad);
    g3d_log(G3D_LOG_INFO, "map: %s: %d entities, %d textures, %d faces drawn (%d hidden), %d movers\n", file, m->nent, m->ntex, kept, culled, m->nmov);
    return m;
}

/* the image of texture t of a .map: from the .wad files; without them, a check of a colour of its own */
typedef struct { const G3DBsp *b; const G3DBspMap *m; } MapCtx;
static unsigned char *map_image(void *ctx, int t, int *w, int *h, char name[16]) {
    MapCtx *c = (MapCtx *)ctx;
    const char *tn = c->m->texname[t];
    snprintf(name, 16, "%s", tn);
    unsigned char *img = wad_rgba(c->b, tn, w, h);
    if (img) return img;
    uint32_t hs = 2166136261u;
    for (const char *p = tn; *p; p++) hs = (hs ^ (unsigned char)*p) * 16777619u;
    int liquid = texture_kind(tn) == G3D_BSP_LIQUID;
    int r0 = 70 + (int)(hs & 127), g0 = 70 + (int)((hs >> 8) & 127), b0 = 70 + (int)((hs >> 16) & 127);
    if (liquid) { r0 = 40; g0 = 90; b0 = 160; }
    *w = *h = 64;
    img = (unsigned char *)malloc(64 * 64 * 4);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int k = ((x >> 4) + (y >> 4)) & 1, edge = (x & 15) == 0 || (y & 15) == 0;
            unsigned char *o = img + (y * 64 + x) * 4;
            float f = edge ? 0.6f : k ? 1.0f : 0.85f;
            o[0] = (unsigned char)(r0 * f); o[1] = (unsigned char)(g0 * f); o[2] = (unsigned char)(b0 * f); o[3] = 255;
        }
    return img;
}
G3DModel *g3d_qmap_load(G3DBsp *b, const char *file, double scale) {
    G3DBspMap *m = g3d_qmap(b, file, scale);
    if (!m) return NULL;
    MapCtx c = { b, m };
    return install(b, m, map_image, &c, file);
}
