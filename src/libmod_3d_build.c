/*
 * libmod_3d_build.c - Maps of the Build engine (Duke Nukem 3D) as .wld maps. See libmod_3d_build.h.
 *
 * Build's units: x, y on the plan (y to the south), z down and 16 times finer. By default 1 unit across = 1/320 m (a
 * corridor of 1024 is 3.2 m, a room 16384 high too). The plan here is (-x, -y): turned half round, not mirrored, so
 * what is seen is as in the game. One texel of the graphics is 16 units across (0.05 m): the floors' own size.
 *
 * What becomes what:
 *   - a sector: a sector of the layer (floor, ceiling, slopes as ramps, a parallax ceiling open to the sky, the shade
 *     as its light); lotag 1 (water you go into) a shallow liquid, lotag 2 (under water) a room full of water;
 *     lotags 20 and 22 (ceiling and splitting doors) doors, 9, 25, 26 (sliding doors) sliding doors, 16 to 19
 *     (platforms and elevators) lifts; 32767 (a secret place) and 65535 (the end) zones;
 *   - a wall: one wall for the two sides of a two-sided wall: the graphics of each side (the lower part swapped with
 *     cstat 2), their stretch (xrepeat, yrepeat), panning, Build's anchors (cstat 4), masked walls (cstat 16) as panes;
 *   - channels: a switch (a wall, or a sprite on a wall, with a switch graphic and a lotag) starts the sectors that
 *     hold an activator with that lotag (their tag); a touchplate is a zone over its sector that starts them too;
 *   - sprites: the starts of the players (flag 0 and 1 the map's own, 11.. the multiplayer ones), the nuke button (a
 *     zone "salida"). The rest (decoration, actors, effectors) is left out.
 */
#include "libmod_3d_build.h"
#include "libmod_3d_wad.h"
#include "libmod_3d_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

/* ---- the files -------------------------------------------------------------------------------------------------- */
typedef struct { char name[64]; const unsigned char *p; long size; } BFile;
typedef struct { int w, h; const unsigned char *px; } BTile;
struct G3DBuild {
    unsigned char **buf; int nbuf;          /* everything read, freed at the end */
    BFile *file; int nfile;                 /* GRP entries first, loose files after (searched from the end) */
    BTile *tile; int ntile;
    unsigned char pal[768];
    char dir[512];                          /* the folder of the loose files ("" = none) */
    char (*maps)[64]; int nmaps;
};

static int rd16(const unsigned char *b) { return (int16_t)(b[0] | (b[1] << 8)); }
static int ru16(const unsigned char *b) { return b[0] | (b[1] << 8); }
static int32_t rd32(const unsigned char *b) { return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)); }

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
static void keep(G3DBuild *b, unsigned char *p) {
    b->buf = (unsigned char **)realloc(b->buf, (size_t)(b->nbuf + 1) * sizeof(*b->buf));
    b->buf[b->nbuf++] = p;
}
static void add_file(G3DBuild *b, const char *name, const unsigned char *p, long size) {
    b->file = (BFile *)realloc(b->file, (size_t)(b->nfile + 1) * sizeof(BFile));
    BFile *f = &b->file[b->nfile++];
    int i;
    for (i = 0; name[i] && i < 63; i++) f->name[i] = (char)toupper((unsigned char)name[i]);
    f->name[i] = 0;
    f->p = p; f->size = size;
}
static const BFile *find(const G3DBuild *b, const char *name) {
    char up[64]; int i;
    for (i = 0; name[i] && i < 63; i++) up[i] = (char)toupper((unsigned char)name[i]);
    up[i] = 0;
    for (int k = b->nfile - 1; k >= 0; k--) if (!strcmp(b->file[k].name, up)) return &b->file[k];
    return NULL;
}
static int ends_with(const char *s, const char *ext) {
    size_t n = strlen(s), e = strlen(ext);
    if (n < e) return 0;
    for (size_t i = 0; i < e; i++) if (tolower((unsigned char)s[n - e + i]) != tolower((unsigned char)ext[i])) return 0;
    return 1;
}
static int is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }

static int add_grp(G3DBuild *b, const char *path) {
    long n;
    unsigned char *g = read_all(path, &n);
    if (!g) { g3d_log(G3D_LOG_ERROR, "build: cannot read %s\n", path); return 0; }
    if (n < 16 || memcmp(g, "KenSilverman", 12)) { g3d_log(G3D_LOG_ERROR, "build: not a GRP: %s\n", path); free(g); return 0; }
    keep(b, g);
    int32_t count = rd32(g + 12);
    if (count < 0 || 16 + (long)count * 16 > n) { g3d_log(G3D_LOG_ERROR, "build: broken GRP: %s\n", path); return 0; }
    long off = 16 + (long)count * 16;
    for (int i = 0; i < count; i++) {
        const unsigned char *e = g + 16 + i * 16;
        char nm[13]; memcpy(nm, e, 12); nm[12] = 0;
        int32_t sz = rd32(e + 12);
        if (sz < 0 || off + sz > n) break;
        add_file(b, nm, g + off, sz);
        off += sz;
    }
    return 1;
}

/* the loose files of a folder: graphics, palette, maps (and the first GRP, read before them) */
static void add_folder(G3DBuild *b, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    char grp[1024] = "";
    char (*names)[256] = NULL; int nn = 0;
    while ((de = readdir(d))) {
        const char *n = de->d_name;
        if (!grp[0] && ends_with(n, ".grp")) snprintf(grp, sizeof(grp), "%s/%s", dir, n);
        else if (ends_with(n, ".art") || ends_with(n, ".map") || (strlen(n) == 11 && ends_with(n, "palette.dat"))) {
            names = (char (*)[256])realloc(names, (size_t)(nn + 1) * 256);
            snprintf(names[nn++], 256, "%s", n);
        }
    }
    closedir(d);
    if (grp[0]) add_grp(b, grp);
    for (int i = 0; i < nn; i++) {
        char full[1024]; snprintf(full, sizeof(full), "%s/%s", dir, names[i]);
        long sz;
        unsigned char *p = read_all(full, &sz);
        if (!p) continue;
        keep(b, p);
        add_file(b, names[i], p, sz);
    }
    free(names);
}

/* the tiles of every TILESnnn.ART */
static void read_tiles(G3DBuild *b) {
    for (int k = 0; k < 1000; k++) {
        char nm[16]; snprintf(nm, sizeof(nm), "TILES%03d.ART", k);
        const BFile *f = find(b, nm);
        if (!f) { if (k > 20) break; continue; }
        const unsigned char *p = f->p; long n = f->size;
        if (n < 16 || rd32(p) != 1) continue;
        int32_t first = rd32(p + 8), last = rd32(p + 12);
        if (first < 0 || last < first || last >= 65536) continue;
        int cnt = last - first + 1;
        if (16 + (long)cnt * 8 > n) continue;
        if (last + 1 > b->ntile) {
            b->tile = (BTile *)realloc(b->tile, (size_t)(last + 1) * sizeof(BTile));
            memset(b->tile + b->ntile, 0, (size_t)(last + 1 - b->ntile) * sizeof(BTile));
            b->ntile = last + 1;
        }
        long off = 16 + (long)cnt * 8;
        for (int i = 0; i < cnt; i++) {
            int w = rd16(p + 16 + i * 2), h = rd16(p + 16 + cnt * 2 + i * 2);
            if (w < 0 || h < 0) w = h = 0;
            long sz = (long)w * h;
            if (off + sz > n) break;
            BTile *t = &b->tile[first + i];
            t->w = w; t->h = h; t->px = sz ? p + off : NULL;
            off += sz;
        }
    }
}

G3DBuild *g3d_build_open(const char *data) {
    if (!data || !data[0]) return NULL;
    G3DBuild *b = (G3DBuild *)calloc(1, sizeof(G3DBuild));
    if (!b) return NULL;
    if (is_dir(data)) { snprintf(b->dir, sizeof(b->dir), "%s", data); add_folder(b, data); }
    else if (ends_with(data, ".map")) {
        snprintf(b->dir, sizeof(b->dir), "%s", data);
        char *s = strrchr(b->dir, '/'), *bs = strrchr(b->dir, '\\');
        if (bs > s) s = bs;
        if (s) *s = 0; else snprintf(b->dir, sizeof(b->dir), ".");
        add_folder(b, b->dir);
    } else if (!add_grp(b, data)) { g3d_build_close(b); return NULL; }
    read_tiles(b);
    const BFile *pal = find(b, "PALETTE.DAT");
    if (!b->ntile || !pal || pal->size < 768) {
        g3d_log(G3D_LOG_ERROR, "build: no graphics (TILES*.ART, PALETTE.DAT) in %s\n", data);
        g3d_build_close(b);
        return NULL;
    }
    for (int i = 0; i < 768; i++) { int v = pal->p[i]; b->pal[i] = (unsigned char)(v >= 64 ? 255 : v * 255 / 63); }
    for (int i = 0; i < b->nfile; i++) {
        if (!ends_with(b->file[i].name, ".MAP")) continue;
        char nm[64]; snprintf(nm, sizeof(nm), "%s", b->file[i].name);
        nm[strlen(nm) - 4] = 0;
        int dup = 0;
        for (int k = 0; k < b->nmaps; k++) if (!strcmp(b->maps[k], nm)) dup = 1;
        if (dup) continue;
        b->maps = (char (*)[64])realloc(b->maps, (size_t)(b->nmaps + 1) * 64);
        memcpy(b->maps[b->nmaps++], nm, 64);
    }
    g3d_log(G3D_LOG_INFO, "build: %s: %d tiles, %d maps\n", data, b->ntile, b->nmaps);
    return b;
}

void g3d_build_close(G3DBuild *b) {
    if (!b) return;
    for (int i = 0; i < b->nbuf; i++) free(b->buf[i]);
    free(b->buf); free(b->file); free(b->tile); free(b->maps);
    free(b);
}

int g3d_build_map_count(const G3DBuild *b) { return b ? b->nmaps : 0; }
const char *g3d_build_map_name(const G3DBuild *b, int i) { return b && i >= 0 && i < b->nmaps ? b->maps[i] : ""; }

static int tile_of(const char *path) {
    if (!path || strncmp(path, "art:", 4)) return -1;
    return atoi(path + 4);
}
unsigned char *g3d_build_image(const G3DBuild *b, const char *path, int *width, int *height) {
    int n = tile_of(path);
    if (!b || n < 0 || n >= b->ntile || !b->tile[n].px) return NULL;
    const BTile *t = &b->tile[n];
    unsigned char *img = (unsigned char *)malloc((size_t)t->w * t->h * 4);
    if (!img) return NULL;
    for (int x = 0; x < t->w; x++)                              /* ART keeps the columns */
        for (int y = 0; y < t->h; y++) {
            int c = t->px[(size_t)x * t->h + y];
            unsigned char *o = img + ((size_t)y * t->w + x) * 4;
            o[0] = b->pal[c * 3]; o[1] = b->pal[c * 3 + 1]; o[2] = b->pal[c * 3 + 2]; o[3] = c == 255 ? 0 : 255;
        }
    *width = t->w; *height = t->h;
    return img;
}

/* ---- the map ---------------------------------------------------------------------------------------------------- */
typedef struct {
    int wallptr, wallnum, ceilz, floorz, cstat, fstat, cpic, cheinum, cshade, fpic, fheinum, fshade, lotag, hitag, extra;
} BSector;
typedef struct { int x, y, point2, nextwall, nextsector, cstat, pic, overpic, xrep, yrep, xpan, ypan, lotag, hitag, pal; } BWall;
typedef struct { int x, y, z, cstat, pic, sect, ang, lotag, hitag, pal; } BSprite;
/* the access switches and the key cards of Duke Nukem 3D: their palette is their colour */
#define B_ACCESSCARD 60
static int is_access(int pic) { return pic == 130 || pic == 131 || pic == 1111 || pic == 1112; }
static int key_of_pal(int pal) { return pal == 21 ? G3D_WLD_KEY_RED : pal == 23 ? G3D_WLD_KEY_YELLOW : G3D_WLD_KEY_BLUE; }

typedef struct { int *pic; int n; } Codes;
static int code_of(Codes *c, int pic) {
    if (pic < 0) return 0;
    for (int i = 0; i < c->n; i++) if (c->pic[i] == pic) return i + 1;
    c->pic = (int *)realloc(c->pic, (size_t)(c->n + 1) * sizeof(int));
    c->pic[c->n++] = pic;
    return c->n;
}

/* Build's tiles that are switches (each has its "on" graphic right after) */
static int is_switch(int pic) {
    static const int sw[] = { 130, 132, 134, 136, 138, 140, 142, 146, 162, 164, 166, 168, 170, 712, 860, 862, 864,
                              1111, 1122, 1142, 1155 };
    for (size_t i = 0; i < sizeof(sw) / sizeof(sw[0]); i++) if (pic == sw[i] || pic == sw[i] + 1) return 1;
    if (pic >= 146 && pic <= 149) return 1;                     /* the multiswitch: four graphics */
    return 0;
}
#define B_ACTIVATOR 2
#define B_TOUCHPLATE 3
#define B_ACTIVATORLOCKED 4
#define B_SECTOREFFECTOR 1
#define B_NUKEBUTTON 142
#define B_APLAYER 1405

/* the z of the floor / ceiling of sector s at (x, y): Build's slopes hinge on the first wall of the sector */
static double slope_z(const BSector *S, const BWall *W, int nw, int s, int ceil, double x, double y) {
    const BSector *q = &S[s];
    double z = ceil ? q->ceilz : q->floorz;
    int st = ceil ? q->cstat : q->fstat, he = ceil ? q->cheinum : q->fheinum;
    if (!(st & 2) || !he || q->wallptr < 0 || q->wallptr >= nw) return z;
    const BWall *a = &W[q->wallptr];
    if (a->point2 < 0 || a->point2 >= nw) return z;
    const BWall *b = &W[a->point2];
    double dx = b->x - a->x, dy = b->y - a->y, len = sqrt(dx * dx + dy * dy);
    if (len < 1) return z;
    return z + he * (dx * (y - a->y) - dy * (x - a->x)) / (len * 256.0);
}

/* the neighbour of sector s whose floor (ceil 0) or ceiling (ceil 1) is the nearest to z going down (dir 1, larger z)
   or up (dir -1): its z, or `none` (as Build's nextsectorneighborz) */
static int neighbour_z(const BSector *S, int ns, const BWall *W, int nw, int s, int ceil, int z, int dir, int none) {
    int best = none, found = 0;
    for (int i = S[s].wallptr; i < S[s].wallptr + S[s].wallnum && i < nw; i++) {
        int o = W[i].nextsector;
        if (o < 0 || o >= ns || o == s) continue;
        int oz = ceil ? S[o].ceilz : S[o].floorz;
        if (dir > 0 ? oz > z : oz < z) {
            if (!found || (dir > 0 ? oz < best : oz > best)) { best = oz; found = 1; }
        }
    }
    return best;
}

/* ---- sectors that overlap on the plan ---- */
static int64_t orient(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy) {
    int64_t v = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    return v > 0 ? 1 : (v < 0 ? -1 : 0);
}
/* is (x, y) inside sector s, and not on (or within 1 unit of) one of its walls */
static int inside_strict(const BSector *S, const BWall *W, int nw, int s, double x, double y) {
    int in = 0;
    for (int i = S[s].wallptr; i < S[s].wallptr + S[s].wallnum && i < nw; i++) {
        const BWall *a = &W[i], *b = &W[a->point2];
        double ex = b->x - a->x, ey = b->y - a->y, l2 = ex * ex + ey * ey;
        double u = l2 > 0 ? ((x - a->x) * ex + (y - a->y) * ey) / l2 : 0;
        if (u < 0) u = 0;
        if (u > 1) u = 1;
        double dx = a->x + ex * u - x, dy = a->y + ey * u - y;
        if (dx * dx + dy * dy < 1.0) return 0;
        if ((a->y > y) != (b->y > y) && x < ex * (y - a->y) / ey + a->x) in = !in;
    }
    return in;
}
static void sector_box(const BSector *S, const BWall *W, int nw, int s, int box[4]) {
    box[0] = box[1] = 0x7fffffff; box[2] = box[3] = -0x7fffffff;
    for (int i = S[s].wallptr; i < S[s].wallptr + S[s].wallnum && i < nw; i++) {
        if (W[i].x < box[0]) box[0] = W[i].x;
        if (W[i].y < box[1]) box[1] = W[i].y;
        if (W[i].x > box[2]) box[2] = W[i].x;
        if (W[i].y > box[3]) box[3] = W[i].y;
    }
}
/* do sectors a and b share some ground on the plan: their walls cross, or a point of one is inside the other */
static int sectors_overlap(const BSector *S, const BWall *W, int nw, int a, int b) {
    if (a == b) return 0;
    int ba[4], bb[4];
    sector_box(S, W, nw, a, ba); sector_box(S, W, nw, b, bb);
    if (ba[2] <= bb[0] || bb[2] <= ba[0] || ba[3] <= bb[1] || bb[3] <= ba[1]) return 0;
    for (int i = S[a].wallptr; i < S[a].wallptr + S[a].wallnum && i < nw; i++) {
        const BWall *p = &W[i], *q = &W[p->point2];
        for (int j = S[b].wallptr; j < S[b].wallptr + S[b].wallnum && j < nw; j++) {
            const BWall *r = &W[j], *t = &W[r->point2];
            int64_t o1 = orient(p->x, p->y, q->x, q->y, r->x, r->y), o2 = orient(p->x, p->y, q->x, q->y, t->x, t->y);
            int64_t o3 = orient(r->x, r->y, t->x, t->y, p->x, p->y), o4 = orient(r->x, r->y, t->x, t->y, q->x, q->y);
            if (o1 && o2 && o3 && o4 && o1 != o2 && o3 != o4) return 1;
        }
    }
    for (int k = 0; k < 2; k++) {
        int x = k ? b : a, y = k ? a : b;
        for (int i = S[x].wallptr; i < S[x].wallptr + S[x].wallnum && i < nw; i++) {
            const BWall *p = &W[i], *q = &W[p->point2];
            if (inside_strict(S, W, nw, y, p->x, p->y) || inside_strict(S, W, nw, y, (p->x + q->x) * 0.5, (p->y + q->y) * 0.5))
                return 1;
        }
    }
    return 0;
}
/* the layer of each sector: from the lowest floor up, the lowest layer where it overlaps none already placed */
static int assign_layers(const BSector *S, int ns, const BWall *W, int nw, int *lay_of) {
    int *order = (int *)malloc((size_t)(ns ? ns : 1) * sizeof(int));
    for (int i = 0; i < ns; i++) order[i] = i;
    for (int i = 1; i < ns; i++) {                              /* by floor, the lowest first (z down) */
        int v = order[i], j = i - 1;
        while (j >= 0 && S[order[j]].floorz < S[v].floorz) { order[j + 1] = order[j]; j--; }
        order[j + 1] = v;
    }
    int nlay = 1;
    for (int i = 0; i < ns; i++) lay_of[i] = -1;
    for (int k = 0; k < ns; k++) {
        int s = order[k], L = 0;
        for (;;) {
            int clash = 0;
            for (int t = 0; t < ns && !clash; t++) if (lay_of[t] == L && sectors_overlap(S, W, nw, s, t)) clash = 1;
            if (!clash) break;
            L++;
        }
        lay_of[s] = L;
        if (L + 1 > nlay) nlay = L + 1;
    }
    free(order);
    return nlay;
}

/* a zone (a box over the floor) over the bounding box of a sector, or around a point */
static void box_zone(G3DWldLayer *l, double x0, double z0, double x1, double z1, double h, int action, int target,
                     int once, const char *name, const char *text) {
    G3DWldObject o; memset(&o, 0, sizeof(o));
    o.kind = G3D_WLD_OBJ_ZONE;
    o.x = (x0 + x1) * 0.5; o.z = (z0 + z1) * 0.5;
    o.sx = (float)fabs(x1 - x0); o.sz = (float)fabs(z1 - z0); o.sy = (float)(h > 0.5 ? h : 2.5);
    if (o.sx < 0.2f) o.sx = 0.2f;
    if (o.sz < 0.2f) o.sz = 0.2f;
    o.action = action; o.target = target;
    if (once) o.flags |= G3D_WLD_OBJ_ONCE;
    if (name) snprintf(o.name, sizeof(o.name), "%s", name);
    if (text) snprintf(o.text, sizeof(o.text), "%s", text);
    g3d_wldmap_add_object(l, &o);
}

/* the file of map `name`: in the folder or the GRP ("E1L1", "E1L1.MAP"), or a path */
static unsigned char *map_bytes(const G3DBuild *b, const char *name, long *n, int *owned) {
    *owned = 0;
    char nm[80]; snprintf(nm, sizeof(nm), "%s", name);
    if (!ends_with(nm, ".map") && strlen(nm) < 70) strcat(nm, ".MAP");
    const BFile *f = strchr(name, '/') || strchr(name, '\\') ? NULL : find(b, nm);
    if (f) { *n = f->size; return (unsigned char *)f->p; }
    unsigned char *p = read_all(name, n);
    if (p) { *owned = 1; return p; }
    return NULL;
}

/* the map after this one: E1L1 -> E1L2 (Duke Nukem 3D's names; the same folder and extension), or level `level` of
   the episode (a secret one); "" if not so named */
static void build_next(const char *name, int level, char out[128]) {
    out[0] = 0;
    const char *base = name;
    for (const char *s = name; *s; s++) if (*s == '/' || *s == '\\') base = s + 1;
    const char *e = base;
    if (!((e[0] == 'E' || e[0] == 'e') && isdigit((unsigned char)e[1]) && (e[2] == 'L' || e[2] == 'l') && isdigit((unsigned char)e[3]))) return;
    char *end; long l = strtol(e + 3, &end, 10);
    snprintf(out, 128, "%.*s%ld%s", (int)(e + 3 - name), name, level > 0 ? (long)level : l + 1, end);
}

G3DWldMap *g3d_build_map(const G3DBuild *b, const char *name, double scale) {
    if (!b || !name) return NULL;
    long n; int owned;
    unsigned char *p = map_bytes(b, name, &n, &owned);
    if (!p) { g3d_log(G3D_LOG_ERROR, "build: there is no map %s\n", name); return NULL; }
    int ver = n >= 4 ? rd32(p) : 0;
    if (ver < 7 || ver > 9 || n < 22) {
        g3d_log(G3D_LOG_ERROR, "build: %s is not a map of version 7 to 9 (%d)\n", name, ver);
        if (owned) free(p);
        return NULL;
    }
    double sc = scale > 0 ? scale : 1.0 / 320.0, zs = sc / 16.0;
    char next[128]; build_next(name, 0, next);
    int px = rd32(p + 4), py = rd32(p + 8), cursect = rd16(p + 18);
    long off = 20;
    int ns = ru16(p + off); off += 2;
    if (off + (long)ns * 40 + 2 > n) goto broken;
    BSector *S = (BSector *)calloc((size_t)(ns ? ns : 1), sizeof(BSector));
    for (int i = 0; i < ns; i++, off += 40) {
        const unsigned char *r = p + off;
        BSector *q = &S[i];
        q->wallptr = rd16(r); q->wallnum = rd16(r + 2); q->ceilz = rd32(r + 4); q->floorz = rd32(r + 8);
        q->cstat = ru16(r + 12); q->fstat = ru16(r + 14); q->cpic = rd16(r + 16); q->cheinum = rd16(r + 18);
        q->cshade = (int8_t)r[20]; q->fpic = rd16(r + 24); q->fheinum = rd16(r + 26); q->fshade = (int8_t)r[28];
        q->lotag = ru16(r + 34); q->hitag = ru16(r + 36); q->extra = rd16(r + 38);
    }
    int nw = ru16(p + off); off += 2;
    if (off + (long)nw * 32 + 2 > n) { free(S); goto broken; }
    BWall *W = (BWall *)calloc((size_t)(nw ? nw : 1), sizeof(BWall));
    for (int i = 0; i < nw; i++, off += 32) {
        const unsigned char *r = p + off;
        BWall *w = &W[i];
        w->x = rd32(r); w->y = rd32(r + 4); w->point2 = rd16(r + 8); w->nextwall = rd16(r + 10); w->nextsector = rd16(r + 12);
        w->cstat = ru16(r + 14); w->pic = rd16(r + 16); w->overpic = rd16(r + 18); w->pal = r[21];
        w->xrep = r[22]; w->yrep = r[23]; w->xpan = r[24]; w->ypan = r[25]; w->lotag = ru16(r + 26); w->hitag = ru16(r + 28);
        if (w->point2 < 0 || w->point2 >= nw) w->point2 = i;
        if (w->nextwall >= nw) w->nextwall = -1;
        if (w->nextsector >= ns) w->nextsector = -1;
    }
    int nspr = ru16(p + off); off += 2;
    if (off + (long)nspr * 44 > n) nspr = (int)((n - off) / 44);
    BSprite *T = (BSprite *)calloc((size_t)(nspr > 0 ? nspr : 1), sizeof(BSprite));
    for (int i = 0; i < nspr; i++, off += 44) {
        const unsigned char *r = p + off;
        BSprite *t = &T[i];
        t->x = rd32(r); t->y = rd32(r + 4); t->z = rd32(r + 8); t->cstat = ru16(r + 12); t->pic = rd16(r + 14); t->pal = r[19];
        t->sect = rd16(r + 24); t->ang = rd16(r + 28); t->lotag = ru16(r + 38); t->hitag = ru16(r + 40);
    }
    if (owned) free(p);
    p = NULL;

#define BX(x) (-(double)(x) * sc)
#define BZ(y) (-(double)(y) * sc)
#define BH(z) ((float)(-(double)(z) * zs))
    int *wsec = (int *)malloc((size_t)(nw ? nw : 1) * sizeof(int));
    for (int i = 0; i < nw; i++) wsec[i] = -1;
    for (int s = 0; s < ns; s++)
        for (int i = S[s].wallptr; i >= 0 && i < S[s].wallptr + S[s].wallnum && i < nw; i++) wsec[i] = s;

    char title[64]; {
        const char *t = name, *s1 = strrchr(name, '/'), *s2 = strrchr(name, '\\');
        if (s2 > s1) s1 = s2;
        if (s1) t = s1 + 1;
        snprintf(title, sizeof(title), "%s", t);
        if (ends_with(title, ".map")) title[strlen(title) - 4] = 0;
        for (char *c = title; *c; c++) *c = (char)toupper((unsigned char)*c);
    }
    G3DWldMap *map = g3d_wldmap_new((float)(16.0 * sc));
    snprintf(map->title, sizeof(map->title), "%s", title);
    Codes c = { NULL, 0 };
    G3DWldSector *gs = (G3DWldSector *)calloc((size_t)(ns ? ns : 1), sizeof(G3DWldSector));

    /* the channels: the sectors with an activator take its lotag as their tag */
    int *stag = (int *)calloc((size_t)(ns ? ns : 1), sizeof(int));
    double *se10 = (double *)calloc((size_t)(ns ? ns : 1), sizeof(double));
    int *slide = (int *)calloc((size_t)(ns ? ns : 1), sizeof(int));
    for (int i = 0; i < nspr; i++) {
        const BSprite *t = &T[i];
        if (t->sect < 0 || t->sect >= ns) continue;
        if ((t->pic == B_ACTIVATOR || t->pic == B_ACTIVATORLOCKED) && t->lotag && !stag[t->sect]) stag[t->sect] = t->lotag;
        if (t->pic == B_SECTOREFFECTOR && t->lotag == 10) se10[t->sect] = t->hitag > 0 ? t->hitag / 30.0 : 3.0;   /* doors close by themselves */
        if (t->pic == B_SECTOREFFECTOR && t->lotag == 15) {     /* a sliding door: the way its leaf goes */
            double dx = -cos(t->ang * 3.14159265358979323846 / 1024.0), dz = -sin(t->ang * 3.14159265358979323846 / 1024.0);
            slide[t->sect] = fabs(dx) > fabs(dz) ? (dx > 0 ? 2 : 1) : (dz > 0 ? 2 : 1);
        }
    }

    /* the sky: the most used graphic of the parallax ceilings */
    int skypic = -1, skyn = 0;
    for (int s = 0; s < ns; s++) {
        if (!(S[s].cstat & 1)) continue;
        int k = 0;
        for (int o = 0; o < ns; o++) if ((S[o].cstat & 1) && S[o].cpic == S[s].cpic) k++;
        if (k > skyn) { skyn = k; skypic = S[s].cpic; }
    }

    /* sectors */
    for (int s = 0; s < ns; s++) {
        const BSector *q = &S[s];
        G3DWldSector g; memset(&g, 0, sizeof(g));
        g.floor_h = BH(q->floorz); g.ceil_h = BH(q->ceilz);
        g.floor_tex = code_of(&c, q->fpic);
        g.ceil_tex = (q->cstat & 1) ? 0 : code_of(&c, q->cpic);
        g.tag = stag[s];
        double sh = (q->fshade + q->cshade) * 0.5, lt = (32.0 - sh) / 32.0;
        if (lt > 1) lt = 1;
        if (lt < 0) lt = 0;
        g.bright = (float)(0.05 + 0.95 * pow(lt, 1.4));
        /* a slope: both planes hinge on the first wall, so they go the same way: across it */
        int fsl = (q->fstat & 2) && q->fheinum, csl = (q->cstat & 2) && q->cheinum;
        if ((fsl || csl) && q->wallptr >= 0 && q->wallptr < nw) {
            const BWall *a = &W[q->wallptr], *bw = &W[a->point2];
            double dx = bw->x - a->x, dy = bw->y - a->y, len = sqrt(dx * dx + dy * dy);
            if (len >= 1) {
                double ux = dy / len, uz = -dx / len;            /* across the wall, on the plan of the engine */
                double lo = 1e300, hi = -1e300; int ilo = -1, ihi = -1;
                for (int i = q->wallptr; i < q->wallptr + q->wallnum && i < nw; i++) {
                    double t = BX(W[i].x) * ux + BZ(W[i].y) * uz;
                    if (t < lo) { lo = t; ilo = i; }
                    if (t > hi) { hi = t; ihi = i; }
                }
                if (ilo >= 0 && hi - lo > 1e-6) {
                    g.slope_dir = (float)(atan2(ux, uz) * 180.0 / 3.14159265358979323846);
                    if (fsl) {
                        g.slope |= G3D_WLD_SLOPE_FLOOR;
                        g.floor_h = BH(slope_z(S, W, nw, s, 0, W[ilo].x, W[ilo].y));
                        g.floor_to = BH(slope_z(S, W, nw, s, 0, W[ihi].x, W[ihi].y));
                    }
                    if (csl) {
                        g.slope |= G3D_WLD_SLOPE_CEIL;
                        g.ceil_h = BH(slope_z(S, W, nw, s, 1, W[ilo].x, W[ilo].y));
                        g.ceil_to = BH(slope_z(S, W, nw, s, 1, W[ihi].x, W[ihi].y));
                    }
                }
            }
        }
        int kind = q->lotag == 32767 || q->lotag == 65535 ? 0 : (q->lotag & 0x7fff);
        double speed = q->extra > 0 ? q->extra * 30.0 * zs : 2.0;  /* z units a tic, 30 tics a second */
        if (speed < 0.5) speed = 0.5;
        if (speed > 8) speed = 8;
        if (kind == 20 || kind == 22) {                         /* ceiling doors: up to the nearest ceiling above */
            int top = neighbour_z(S, ns, W, nw, s, 1, q->ceilz, -1, q->ceilz);
            if (kind == 22) {                                   /* splitting: its floor opens down as well */
                int bot = neighbour_z(S, ns, W, nw, s, 0, q->floorz, 1, q->floorz);
                g.floor_h = BH(bot);
            }
            if (BH(top) > g.floor_h + 0.3f) {
                g.ceil_h = BH(top); g.move = G3D_WLD_MOVE_DOOR; g.slope = 0;
                g.move_speed = (float)speed; g.move_wait = (float)se10[s];
            }
        } else if (kind == 9 || kind == 25 || kind == 26) {     /* sliding doors */
            if (g.ceil_h > g.floor_h + 0.3f) {
                g.move = G3D_WLD_MOVE_SLIDE; g.slope = 0;
                if (kind == 25) g.move |= slide[s] == 2 ? G3D_WLD_MOVE_SLIDE_POS : G3D_WLD_MOVE_SLIDE_NEG;
                g.move_wait = (float)se10[s];
            }
        } else if (kind >= 16 && kind <= 19) {                  /* platforms (16, 17) and elevators (18, 19) */
            int none = -0x7fffffff;
            int to = kind <= 17 ? neighbour_z(S, ns, W, nw, s, 0, q->floorz, 1, none) : neighbour_z(S, ns, W, nw, s, 0, q->floorz, -1, none);
            if (to == none) to = kind <= 17 ? neighbour_z(S, ns, W, nw, s, 0, q->floorz, -1, none) : neighbour_z(S, ns, W, nw, s, 0, q->floorz, 1, none);
            if (to != none) {
                g.move = G3D_WLD_MOVE_LIFT | G3D_WLD_MOVE_AUTO; g.slope = 0;
                g.move_to = BH(to); g.move_speed = (float)speed;
                if (kind >= 18 && g.move_to > g.floor_h) {      /* an elevator takes its ceiling up with it */
                    float up = g.move_to + (g.ceil_h - g.floor_h);
                    if (g.ceil_tex && g.ceil_h < up) g.ceil_h = up;
                }
            }
        } else if (kind == 1 && !(q->fstat & 2)) {              /* water you go into */
            g.liquid = G3D_WLD_LIQUID_WATER; g.liquid_h = g.floor_h - 0.03f; g.floor_h -= 0.6f;
        } else if (kind == 2) {                                 /* under water */
            g.liquid = G3D_WLD_LIQUID_WATER; g.liquid_h = g.ceil_h - 0.02f;
        }
        gs[s] = g;
    }

    /* walls: one for both sides of a two-sided wall (canon: the wall of the pair that gives it) */
    G3DWldWall *tw = (G3DWldWall *)calloc((size_t)(nw ? nw : 1), sizeof(G3DWldWall));
    int *canon = (int *)malloc((size_t)(nw ? nw : 1) * sizeof(int));
    for (int i = 0; i < nw; i++) canon[i] = -1;
    for (int i = 0; i < nw; i++) {
        const BWall *w = &W[i];
        int s = wsec[i];
        if (s < 0) continue;
        int o = w->nextsector, nwi = w->nextwall;
        if (o >= 0 && nwi >= 0 && nwi < i && canon[nwi] >= 0) { canon[i] = canon[nwi]; continue; }
        const BWall *nb = o >= 0 && nwi >= 0 ? &W[nwi] : NULL;
        const BWall *w2 = &W[w->point2];
        double len = hypot((double)(w2->x - w->x), (double)(w2->y - w->y));
        if (len < 1e-6) continue;
        G3DWldWall wl; memset(&wl, 0, sizeof(wl));
        wl.v0 = i; wl.v1 = w->point2;
        wl.front = s; wl.back = o;
        /* the stretch: xrepeat * 8 texels along the whole wall; yrepeat 8 = a texel every 256 z (16 units) */
        wl.scale_x = w->xrep ? (float)(128.0 * w->xrep / len) : 1.0f;
        wl.scale_y = w->yrep ? (float)(w->yrep / 8.0) : 1.0f;
        int th = w->pic >= 0 && w->pic < b->ntile ? b->tile[w->pic].h : 0, p2 = 1;
        while (p2 < th) p2 <<= 1;
        wl.tex_x = (float)w->xpan; wl.tex_y = (float)(w->ypan * p2 / 256.0);
        if (o < 0) {
            wl.mid = code_of(&c, w->pic);
            if (w->cstat & 4) wl.flags |= G3D_WLD_WALL_MID_FLOOR;
        } else {
            wl.top = code_of(&c, w->pic);
            wl.bot = code_of(&c, (w->cstat & 2) && nb ? nb->pic : w->pic);
            if (w->cstat & 16) { wl.mid = code_of(&c, w->overpic); wl.flags |= G3D_WLD_WALL_PANE; }
            if (nb) {
                wl.btop = code_of(&c, nb->pic);
                wl.bbot = code_of(&c, (nb->cstat & 2) ? w->pic : nb->pic);
                if (nb->cstat & 16) { wl.bmid = code_of(&c, nb->overpic); wl.flags |= G3D_WLD_WALL_PANE; }
                if (!wl.mid && wl.bmid) wl.mid = wl.bmid;
                wl.bscale_x = nb->xrep ? (float)(128.0 * nb->xrep / len) : 1.0f;
                wl.bscale_y = nb->yrep ? (float)(nb->yrep / 8.0) : 1.0f;
                int bth = nb->pic >= 0 && nb->pic < b->ntile ? b->tile[nb->pic].h : 0, bp2 = 1;
                while (bp2 < bth) bp2 <<= 1;
                wl.btex_x = (float)nb->xpan; wl.btex_y = (float)(nb->ypan * bp2 / 256.0);
            }
            /* the anchors, from the side that sees each part: the upper part from the higher ceiling (cstat 4: its
               own ceiling, else the lower one); the lower part from the lower floor (cstat 4 of the wall that gives
               its graphic: from its own ceiling, else the higher floor) */
            const BWall *up = S[s].ceilz <= S[o].ceilz ? w : (nb ? nb : w);
            if (!(up->cstat & 4)) wl.flags |= G3D_WLD_WALL_UPPER_LOW;
            const BWall *lw = S[s].floorz >= S[o].floorz ? w : (nb ? nb : w), *lo2 = lw == w ? nb : w;
            const BWall *gw = (lw->cstat & 2) && lo2 ? lo2 : lw;
            if (gw->cstat & 4) wl.flags |= G3D_WLD_WALL_LOWER_CEIL;
        }
        if (is_switch(w->pic) && w->lotag) { wl.flags |= G3D_WLD_WALL_SWITCH; wl.tag = w->lotag; }
        else if (nb && is_switch(nb->pic) && nb->lotag) { wl.flags |= G3D_WLD_WALL_SWITCH; wl.tag = nb->lotag; }
        else if ((w->cstat & 16) && is_switch(w->overpic) && w->lotag) { wl.flags |= G3D_WLD_WALL_SWITCH; wl.tag = w->lotag; }
        tw[i] = wl; canon[i] = i;
    }

    /* locked doors: what an access switch starts needs the key of its colour (a switch on a wall, or a sprite) */
    for (int i = 0; i < nw + nspr; i++) {
        int lotag, key;
        if (i < nw) {
            const BWall *w = &W[i];
            if (!w->lotag || !(is_access(w->pic) || ((w->cstat & 16) && is_access(w->overpic)))) continue;
            lotag = w->lotag; key = key_of_pal(w->pal);
        } else {
            const BSprite *t = &T[i - nw];
            if (!t->lotag || !is_access(t->pic)) continue;
            lotag = t->lotag; key = key_of_pal(t->pal);
        }
        for (int s = 0; s < ns; s++) if (gs[s].tag == lotag && gs[s].move) gs[s].key |= key;
    }

    /* Sectors that overlap on the plan (Build allows it where they are not seen together: a duct over a room) go to
       layers of their own: each sector, from the lowest floor up, to the lowest layer where it overlaps nothing. A
       sector next to one of another layer is copied into that layer too (unless it overlaps something there or moves),
       so that the way between them stays open; a wall to a sector that is not in the layer is left invisible. */
    int *lay_of = (int *)calloc((size_t)(ns ? ns : 1), sizeof(int));
    int nlay = assign_layers(S, ns, W, nw, lay_of);
    unsigned char *in = (unsigned char *)calloc((size_t)nlay * (ns ? ns : 1), 1);
    for (int s = 0; s < ns; s++) in[(size_t)lay_of[s] * ns + s] = 1;
    for (int i = 0; i < nw && nlay > 1; i++) {
        if (canon[i] != i || tw[i].back < 0) continue;
        for (int k = 0; k < 2; k++) {
            int a = k ? tw[i].back : tw[i].front, o = k ? tw[i].front : tw[i].back, L = lay_of[a];
            if (lay_of[o] == L || in[(size_t)L * ns + o] || gs[o].move) continue;
            int ok = 1;
            for (int t = 0; t < ns && ok; t++)
                if (in[(size_t)L * ns + t] && t != o && sectors_overlap(S, W, nw, o, t)) ok = 0;
            if (ok) in[(size_t)L * ns + o] = 2;
        }
    }
    int *lidx = (int *)malloc((size_t)(ns ? ns : 1) * sizeof(int));
    int *whome = (int *)malloc((size_t)(nw ? nw : 1) * sizeof(int));
    for (int i = 0; i < nw; i++) whome[i] = -1;
    for (int L = 0; L < nlay; L++) {
        char ln[32];
        if (nlay > 1) snprintf(ln, sizeof(ln), "%.20s %d", title, L); else snprintf(ln, sizeof(ln), "%.30s", title);
        G3DWldLayer *ly = g3d_wldmap_add_layer(map, ln, 0.0f);
        for (int i = 0; i < nw; i++) g3d_wldmap_add_vertex(ly, BX(W[i].x), BZ(W[i].y));
        for (int s = 0; s < ns; s++) lidx[s] = in[(size_t)L * ns + s] ? g3d_wldmap_add_sector(ly, &gs[s]) : -1;
        for (int i = 0; i < nw; i++) {
            if (canon[i] != i) continue;
            G3DWldWall wl = tw[i];
            int fs = lidx[wl.front], bs = wl.back >= 0 ? lidx[wl.back] : -1;
            if (fs < 0 && bs < 0) continue;
            if (wl.back >= 0 && (fs < 0 || bs < 0)) {           /* to a sector of another layer: invisible */
                wl.top = wl.mid = wl.bot = wl.btop = wl.bmid = wl.bbot = 0;
                wl.flags &= ~(G3D_WLD_WALL_SWITCH | G3D_WLD_WALL_PANE);
                if (fs < 0) { fs = bs; bs = -1; int v = wl.v0; wl.v0 = wl.v1; wl.v1 = v; }
                bs = -1;
            }
            wl.front = fs; wl.back = bs;
            int k = g3d_wldmap_add_wall(ly, &wl);
            int pair[2] = { i, W[i].nextwall };
            for (int q = 0; q < 2; q++) {
                int j = pair[q];
                if (j >= 0 && j < nw && canon[j] == i && wsec[j] >= 0 && lay_of[wsec[j]] == L) whome[j] = k;
            }
        }
    }

    /* sprites: starts, switches on walls, touchplates, the nuke button (in the layer of their sector) */
#define LAYER_OF(sec) (&map->layer[(sec) >= 0 && (sec) < ns ? lay_of[sec] : 0])
    G3DWldLayer *lay = LAYER_OF(cursect);
    g3d_wldmap_add_flag(lay, BX(px), BZ(py), 0);
    g3d_wldmap_add_flag(lay, BX(px), BZ(py), 1);
    int nmp = 0;
    for (int i = 0; i < nspr; i++) {
        const BSprite *t = &T[i];
        double x = BX(t->x), z = BZ(t->y);
        lay = LAYER_OF(t->sect);
        if (t->pic == B_APLAYER) { g3d_wldmap_add_flag(lay, x, z, 11 + nmp++); continue; }
        if (t->pic == B_ACCESSCARD) {                           /* a key card: a zone with its name, for the game's own */
            int k = key_of_pal(t->pal);
            box_zone(lay, x - 0.5, z - 0.5, x + 0.5, z + 0.5, 1.5, 0, 0, 0,
                     k == G3D_WLD_KEY_RED ? "llave_roja" : k == G3D_WLD_KEY_YELLOW ? "llave_amarilla" : "llave_azul", NULL);
            lay->obj[lay->nobj - 1].tag = k;
            continue;
        }
        if (t->pic == B_NUKEBUTTON) {      /* (on a wall or standing): the end; lotag 1..: to that level (the secret one) */
            int lv = t->lotag > 0 && t->lotag < 100 ? t->lotag : 0;
            box_zone(lay, x - 0.6, z - 0.6, x + 0.6, z + 0.6, 2.5, G3D_WLD_ZONE_EXIT, 0, 0, "salida", "Salida");
            G3DWldObject *o = &lay->obj[lay->nobj - 1];
            build_next(name, lv, o->path);
            if (lv && strcmp(o->path, next) && strcmp(o->path, next) > 0) snprintf(o->text, sizeof(o->text), "Salida secreta");
            continue;
        }
        if (is_switch(t->pic) && t->lotag && (t->cstat & 16) && t->sect >= 0 && t->sect < ns) {
            /* a switch on a wall: that wall (the nearest of its sector) is the switch */
            int best = -1; double bd = 1e300;
            for (int k = S[t->sect].wallptr; k < S[t->sect].wallptr + S[t->sect].wallnum && k < nw; k++) {
                const BWall *a = &W[k], *e = &W[a->point2];
                double ex = e->x - a->x, ey = e->y - a->y, l2 = ex * ex + ey * ey;
                double u = l2 > 0 ? ((t->x - a->x) * ex + (t->y - a->y) * ey) / l2 : 0;
                if (u < 0) u = 0;
                if (u > 1) u = 1;
                double ddx = a->x + ex * u - t->x, ddy = a->y + ey * u - t->y, d = ddx * ddx + ddy * ddy;
                if (d < bd) { bd = d; best = k; }
            }
            if (best >= 0 && whome[best] >= 0 && bd < 64.0 * 64.0) {
                G3DWldWall *ww = &lay->wall[whome[best]];
                if (!(ww->flags & G3D_WLD_WALL_SWITCH)) { ww->flags |= G3D_WLD_WALL_SWITCH; ww->tag = t->lotag; }
            }
            continue;
        }
        if (t->pic == B_TOUCHPLATE && t->lotag && t->sect >= 0 && t->sect < ns) {
            double x0 = 1e300, z0 = 1e300, x1 = -1e300, z1 = -1e300;
            for (int k = S[t->sect].wallptr; k < S[t->sect].wallptr + S[t->sect].wallnum && k < nw; k++) {
                double vx = BX(W[k].x), vz = BZ(W[k].y);
                if (vx < x0) x0 = vx;
                if (vx > x1) x1 = vx;
                if (vz < z0) z0 = vz;
                if (vz > z1) z1 = vz;
            }
            if (x0 < x1) box_zone(lay, x0, z0, x1, z1, 2.5, G3D_WLD_ZONE_START, t->lotag, 0, NULL, NULL);
        }
    }
    /* transporters (effector 7) up in the air: a long fall in Build is cut short this way. Who goes down through its
       height (1.2 m either side, as Duke) in its sector comes out at its partner (the effector with the same hitag)
       and goes on falling there: a zone over the sector at that height, to a flag (2000 + n) where the partner is.
       Those on a floor (pads) and those of water are left out */
    for (int i = 0, k = 0; i < nspr; i++) {
        const BSprite *t = &T[i];
        if (t->pic != B_SECTOREFFECTOR || t->lotag != 7 || t->sect < 0 || t->sect >= ns) continue;
        if (S[t->sect].lotag == 1 || S[t->sect].lotag == 2 || abs(t->z - S[t->sect].floorz) < 1024) continue;
        int pb = -1;
        for (int j = 0; j < nspr && pb < 0; j++)
            if (j != i && T[j].pic == B_SECTOREFFECTOR && (T[j].lotag == 7 || T[j].lotag == 23) && T[j].hitag == t->hitag &&
                T[j].sect >= 0 && T[j].sect < ns) pb = j;
        if (pb < 0) continue;
        int flag = 2000 + k++;
        g3d_wldmap_add_flag(LAYER_OF(T[pb].sect), BX(T[pb].x), BZ(T[pb].y), flag);
        double x0 = 1e300, z0 = 1e300, x1 = -1e300, z1 = -1e300;
        for (int w = S[t->sect].wallptr; w < S[t->sect].wallptr + S[t->sect].wallnum && w < nw; w++) {
            double vx = BX(W[w].x), vz = BZ(W[w].y);
            if (vx < x0) x0 = vx;
            if (vx > x1) x1 = vx;
            if (vz < z0) z0 = vz;
            if (vz > z1) z1 = vz;
        }
        if (x0 >= x1) continue;
        lay = LAYER_OF(t->sect);
        box_zone(lay, x0, z0, x1, z1, 2.4, G3D_WLD_ZONE_TELEPORT, flag, 0, "caida", NULL);
        float y = BH(t->z + 6144) - gs[t->sect].floor_h;        /* from 1.2 m under it, over the floor of its sector */
        lay->obj[lay->nobj - 1].y = y > 0 ? y : 0;
    }
    /* secret places and the end of the level: zones over their sectors */
    for (int s = 0; s < ns; s++) {
        if (S[s].lotag != 32767 && S[s].lotag != 65535) continue;
        double x0 = 1e300, z0 = 1e300, x1 = -1e300, z1 = -1e300;
        for (int k = S[s].wallptr; k < S[s].wallptr + S[s].wallnum && k < nw; k++) {
            double vx = BX(W[k].x), vz = BZ(W[k].y);
            if (vx < x0) x0 = vx;
            if (vx > x1) x1 = vx;
            if (vz < z0) z0 = vz;
            if (vz > z1) z1 = vz;
        }
        if (x0 >= x1) continue;
        double h = gs[s].ceil_h - gs[s].floor_h;
        lay = LAYER_OF(s);
        if (S[s].lotag == 32767) box_zone(lay, x0, z0, x1, z1, h, G3D_WLD_ZONE_MESSAGE, 0, 1, "secreto", "Zona secreta");
        else {
            box_zone(lay, x0, z0, x1, z1, h, G3D_WLD_ZONE_EXIT, 0, 0, "salida", "Salida");
            snprintf(lay->obj[lay->nobj - 1].path, sizeof(lay->obj[0].path), "%s", next);
        }
    }

    if (skypic >= 0) map->sky = code_of(&c, skypic);
    for (int i = 0; i < c.n; i++) {
        G3DWldTex t; memset(&t, 0, sizeof(t));
        t.code = i + 1; t.kind = G3D_WLD_TEX_PNG;
        snprintf(t.path, sizeof(t.path), "art:%d", c.pic[i]);
        g3d_wldmap_set_tex(map, &t);
    }
    g3d_log(G3D_LOG_INFO, "build: map %s: %d sectors, %d walls, %d sprites, %d graphics, %d layers\n", title, ns, nw, nspr, c.n, nlay);
#undef BX
#undef BZ
#undef BH
#undef LAYER_OF
    free(c.pic); free(S); free(W); free(T); free(wsec); free(stag); free(se10); free(slide);
    free(gs); free(tw); free(canon); free(lay_of); free(in); free(lidx); free(whome);
    return map;

broken:
    g3d_log(G3D_LOG_ERROR, "build: map %s is cut short\n", name);
    if (owned) free(p);
    return NULL;
}

/* ---- a map as a .wld with its graphics in PNG files ------------------------------------------------------------------ */
#ifdef _WIN32
#include <direct.h>
#define BUILD_MKDIR(p) _mkdir(p)
#else
#define BUILD_MKDIR(p) mkdir(p, 0755)
#endif
int g3d_build_export(const G3DBuild *b, const char *name, double scale, const char *dest) {
    G3DWldMap *map = g3d_build_map(b, name, scale);
    if (!map || !dest) { g3d_wldmap_free(map); return 0; }
    char base[512]; snprintf(base, sizeof(base), "%s", dest);
    size_t n = strlen(base);
    if (n > 4 && ends_with(base, ".wld")) base[n - 4] = 0;
    char dir[600]; snprintf(dir, sizeof(dir), "%s_tex", base);
    BUILD_MKDIR(dir);
    const char *slash = strrchr(dir, '/'), *bslash = strrchr(dir, '\\');
    if (bslash > slash) slash = bslash;
    const char *rel = slash ? slash + 1 : dir;
    int ok = 1;
    for (int i = 0; i < map->ntex; i++) {
        G3DWldTex *t = &map->tex[i];
        int pic = tile_of(t->path);
        if (pic < 0) continue;
        int iw, ih;
        unsigned char *img = g3d_build_image(b, t->path, &iw, &ih);
        char file[64]; snprintf(file, sizeof(file), "tile%04d.png", pic);
        char full[700]; snprintf(full, sizeof(full), "%s/%s", dir, file);
        if (img) { if (!g3d_png_write(full, img, iw, ih)) ok = 0; free(img); }
        snprintf(t->path, sizeof(t->path), "%.60s/%.60s", rel, file);
    }
    ok = g3d_wldmap_save(map, dest) && ok;
    g3d_wldmap_free(map);
    return ok;
}
