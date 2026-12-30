/*
 * libmod_3d_wad.c - Doom maps as .wld maps. See libmod_3d_wad.h.
 *
 * Doom's units: 1 unit = 1/32 m by default (the player is 56 high: 1.75 m). Its plan is (x, y) with y to the north;
 * here it is (-x, y) so that what is seen is not mirrored (in the engine +x is to the left looking along +z).
 *
 * What becomes what:
 *   - a sector: a sector of the layer (floor, ceiling, flats, tag, light -> bright); a sky ceiling (F_SKY*) is open;
 *     a floor of nukage, slime, water or lava sinks a little under a liquid of that kind;
 *   - a line: a wall with the graphics of its right side (front) and of its left side (back), the offsets, and Doom's
 *     anchors (G3D_WLD_WALL_UPPER_LOW unless upper unpegged; lower unpegged: LOWER_CEIL or MID_FLOOR); a middle graphic
 *     between two sectors is a grille drawn once (PANE | PANE_ONCE);
 *   - the specials of the lines: a door used by hand (its back sector is the door); doors, lifts and floors started by
 *     tag (the tagged sectors move; a switch line is a G3D_WLD_WALL_SWITCH wall, a line walked over is a zone that
 *     starts the tag); teleporters (a zone to the flag of the teleport destination); exits (a zone named "salida");
 *   - things: the starts of the players (flags 1..4, flag 0 the first), deathmatch starts (flags 11..), teleport
 *     destinations (flags 1000..), lamps and torches (lights and small fires). Monsters and items are left out.
 */
#include "libmod_3d_wad.h"
#include "libmod_3d_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

/* ---- the files -------------------------------------------------------------------------------------------------- */
typedef struct { const unsigned char *p; int size; char name[9]; int flat; } WadLump;
struct G3DWad {
    unsigned char *file[2]; long fsize[2];
    WadLump *lump; int nlump;
    char (*maps)[9]; int nmaps;
};

static int rd16(const unsigned char *b) { return (int16_t)(b[0] | (b[1] << 8)); }
static int ru16(const unsigned char *b) { return b[0] | (b[1] << 8); }
static int32_t rd32(const unsigned char *b) { return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)); }

static void name8(char out[9], const unsigned char *b) {
    int i;
    for (i = 0; i < 8 && b[i]; i++) out[i] = (char)((b[i] >= 'a' && b[i] <= 'z') ? b[i] - 32 : b[i]);
    out[i] = 0;
}

static unsigned char *read_all(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = sz > 12 ? (unsigned char *)malloc((size_t)sz) : NULL;
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    *n = sz;
    return b;
}

static int add_file(G3DWad *w, int k, const char *path) {
    long n;
    unsigned char *b = read_all(path, &n);
    if (!b) { g3d_log(G3D_LOG_ERROR, "wad: cannot read %s\n", path); return 0; }
    if (memcmp(b, "IWAD", 4) && memcmp(b, "PWAD", 4)) { g3d_log(G3D_LOG_ERROR, "wad: not a WAD: %s\n", path); free(b); return 0; }
    int32_t num = rd32(b + 4), dir = rd32(b + 8);
    if (num < 0 || num > 1000000 || dir < 12 || (int64_t)dir + (int64_t)num * 16 > n) { g3d_log(G3D_LOG_ERROR, "wad: broken: %s\n", path); free(b); return 0; }
    w->file[k] = b; w->fsize[k] = n;
    w->lump = (WadLump *)realloc(w->lump, (size_t)(w->nlump + num) * sizeof(WadLump));
    int inflat = 0;
    for (int i = 0; i < num; i++) {
        const unsigned char *e = b + dir + i * 16;
        int32_t pos = rd32(e), sz = rd32(e + 4);
        WadLump *L = &w->lump[w->nlump];
        name8(L->name, e + 8);
        if (pos < 0 || sz < 0 || (int64_t)pos + sz > n) { pos = 0; sz = 0; }
        L->p = b + pos; L->size = sz;
        if (!strcmp(L->name, "F_START") || !strcmp(L->name, "FF_START") || !strcmp(L->name, "F1_START") || !strcmp(L->name, "F2_START")) inflat = 1;
        else if (!strcmp(L->name, "F_END") || !strcmp(L->name, "FF_END") || !strcmp(L->name, "F1_END") || !strcmp(L->name, "F2_END")) inflat = 0;
        L->flat = inflat && sz > 0;
        w->nlump++;
    }
    return 1;
}

static int is_map_lump(const G3DWad *w, int i) {
    if (i + 1 >= w->nlump || strcmp(w->lump[i + 1].name, "THINGS")) return 0;
    for (int k = i + 2; k < w->nlump && k <= i + 11; k++) if (!strcmp(w->lump[k].name, "LINEDEFS")) return 1;
    return 0;
}

G3DWad *g3d_wad_open(const char *iwad, const char *pwad) {
    G3DWad *w = (G3DWad *)calloc(1, sizeof(G3DWad));
    if (!w) return NULL;
    if (!iwad || !add_file(w, 0, iwad)) { g3d_wad_close(w); return NULL; }
    if (pwad && pwad[0] && !add_file(w, 1, pwad)) { g3d_wad_close(w); return NULL; }
    /* the maps: an add-on's take the place of the game's of the same name; listed in the order they come */
    for (int i = 0; i < w->nlump; i++) {
        if (!is_map_lump(w, i)) continue;
        int dup = 0;
        for (int k = 0; k < w->nmaps; k++) if (!strcmp(w->maps[k], w->lump[i].name)) dup = 1;
        if (dup) continue;
        w->maps = (char (*)[9])realloc(w->maps, (size_t)(w->nmaps + 1) * 9);
        memcpy(w->maps[w->nmaps++], w->lump[i].name, 9);
    }
    return w;
}

void g3d_wad_close(G3DWad *w) {
    if (!w) return;
    free(w->file[0]); free(w->file[1]); free(w->lump); free(w->maps); free(w);
}

int g3d_wad_map_count(const G3DWad *w) { return w ? w->nmaps : 0; }
const char *g3d_wad_map_name(const G3DWad *w, int i) { return w && i >= 0 && i < w->nmaps ? w->maps[i] : ""; }

/* the last lump with that name (an add-on's wins); flat: only among the flats (1), not (0), any (-1) */
static const WadLump *find(const G3DWad *w, const char *name, int flat) {
    for (int i = w->nlump - 1; i >= 0; i--)
        if ((flat < 0 || w->lump[i].flat == flat) && !strcmp(w->lump[i].name, name)) return &w->lump[i];
    return NULL;
}

/* ---- the graphics ---------------------------------------------------------------------------------------------- */
/* a picture (patch) drawn into an RGBA image at (ox, oy) */
static void draw_patch(const G3DWad *w, const WadLump *pl, const unsigned char *pal, unsigned char *img, int iw, int ih, int ox, int oy) {
    if (!pl || pl->size < 8) return;
    const unsigned char *p = pl->p;
    int pw = ru16(p), ph = ru16(p + 2);
    if (pw <= 0 || ph <= 0 || 8 + pw * 4 > pl->size) return;
    (void)w; (void)ph;
    for (int x = 0; x < pw; x++) {
        int tx = ox + x;
        int32_t co = rd32(p + 8 + x * 4);
        if (co < 0 || co >= pl->size) continue;
        int top = -1;
        for (int guard = 0; guard < 256 && co < pl->size; guard++) {
            int td = p[co];
            if (td == 255) break;
            if (co + 3 > pl->size) break;
            int len = p[co + 1];
            top = (td <= top) ? top + td : td;                 /* tall patches: a delta not above the last adds to it */
            const unsigned char *src = p + co + 3;
            if (co + 3 + len > pl->size) break;
            if (tx >= 0 && tx < iw)
                for (int k = 0; k < len; k++) {
                    int ty = oy + top + k;
                    if (ty < 0 || ty >= ih) continue;
                    unsigned char *d = img + ((size_t)ty * iw + tx) * 4;
                    d[0] = pal[src[k] * 3]; d[1] = pal[src[k] * 3 + 1]; d[2] = pal[src[k] * 3 + 2]; d[3] = 255;
                }
            co += len + 4;
        }
    }
}

/* a texture of TEXTURE1 / TEXTURE2: its size and, if img, its pixels */
static int texture_def(const G3DWad *w, const char *name, const unsigned char **def, int *tw, int *th) {
    const char *lists[2] = { "TEXTURE2", "TEXTURE1" };
    for (int k = 0; k < 2; k++) {
        const WadLump *L = find(w, lists[k], -1);
        if (!L || L->size < 4) continue;
        int32_t n = rd32(L->p);
        if (n < 0 || 4 + (int64_t)n * 4 > L->size) continue;
        for (int i = 0; i < n; i++) {
            int32_t off = rd32(L->p + 4 + i * 4);
            if (off < 0 || off + 22 > L->size) continue;
            char nm[9]; name8(nm, L->p + off);
            if (strcmp(nm, name)) continue;
            int pc = rd16(L->p + off + 20);
            if (pc < 0 || off + 22 + pc * 10 > L->size) return 0;
            *def = L->p + off; *tw = ru16(L->p + off + 12); *th = ru16(L->p + off + 14);
            return *tw > 0 && *th > 0;
        }
    }
    return 0;
}

static int texture_size(const G3DWad *w, const char *name, int *tw, int *th) {
    const unsigned char *def;
    return texture_def(w, name, &def, tw, th);
}

unsigned char *g3d_wad_image(const G3DWad *w, const char *path, int *width, int *height) {
    if (!w || !path || strncmp(path, "wad:", 4) || !path[4] || path[5] != '/') return NULL;
    const WadLump *pp = find(w, "PLAYPAL", -1);
    if (!pp || pp->size < 768) return NULL;
    const unsigned char *pal = pp->p;
    const char *name = path + 6;
    if (path[4] == 'F') {                                       /* a flat: a square of palette indices */
        const WadLump *f = find(w, name, 1);
        if (!f) f = find(w, name, -1);
        if (!f || f->size < 64) return NULL;
        int s = (int)sqrt((double)f->size);
        if (s < 8) return NULL;
        unsigned char *img = (unsigned char *)malloc((size_t)s * s * 4);
        if (!img) return NULL;
        for (int i = 0; i < s * s; i++) {
            unsigned char c = f->p[i];
            img[i * 4] = pal[c * 3]; img[i * 4 + 1] = pal[c * 3 + 1]; img[i * 4 + 2] = pal[c * 3 + 2]; img[i * 4 + 3] = 255;
        }
        *width = *height = s;
        return img;
    }
    const unsigned char *def; int tw, th;
    if (!texture_def(w, name, &def, &tw, &th)) return NULL;
    const WadLump *pn = find(w, "PNAMES", -1);
    if (!pn || pn->size < 4) return NULL;
    int32_t npn = rd32(pn->p);
    unsigned char *img = (unsigned char *)calloc((size_t)tw * th, 4);
    if (!img) return NULL;
    int pc = rd16(def + 20);
    for (int i = 0; i < pc; i++) {
        const unsigned char *pe = def + 22 + i * 10;
        int ox = rd16(pe), oy = rd16(pe + 2), pi = rd16(pe + 4);
        if (pi < 0 || pi >= npn || 4 + (pi + 1) * 8 > pn->size) continue;
        char pnm[9]; name8(pnm, pn->p + 4 + pi * 8);
        const WadLump *pl = find(w, pnm, 0);
        draw_patch(w, pl, pal, img, tw, th, ox, oy);
    }
    *width = tw; *height = th;
    return img;
}

/* ---- the map ---------------------------------------------------------------------------------------------------- */
typedef struct { int v1, v2, flags, special, tag, side[2]; } DLine;
typedef struct { int xoff, yoff; char top[9], bot[9], mid[9]; int sector; } DSide;
typedef struct { int floor, ceil; char ffl[9], cfl[9]; int light, special, tag; } DSector;
typedef struct { int x, y, angle, type, flags; } DThing;

typedef struct {
    G3DWldMap *map; const G3DWad *w;
    char (*names)[11]; int nnames;              /* the graphics used: "T/NAME" or "F/NAME"; code = index + 1 */
} Conv;

static int code_of(Conv *c, char kind, const char *name) {
    if (!name[0] || !strcmp(name, "-")) return 0;
    char key[11]; snprintf(key, sizeof(key), "%c/%s", kind, name);
    for (int i = 0; i < c->nnames; i++) if (!strcmp(c->names[i], key)) return i + 1;
    c->names = (char (*)[11])realloc(c->names, (size_t)(c->nnames + 1) * 11);
    memcpy(c->names[c->nnames++], key, 11);
    return c->nnames;
}

static int is_sky(const char *flat) { return !strncmp(flat, "F_SKY", 5); }

/* the liquid of a flat (G3D_WLD_LIQUID_*), 0 none */
static int flat_liquid(const char *f) {
    if (!strncmp(f, "FWATER", 6)) return G3D_WLD_LIQUID_WATER;
    if (!strncmp(f, "LAVA", 4)) return G3D_WLD_LIQUID_LAVA;
    if (!strncmp(f, "NUKAGE", 6)) return G3D_WLD_LIQUID_ACID;
    if (!strncmp(f, "SLIME", 5)) { int n = atoi(f + 5); return n >= 9 ? G3D_WLD_LIQUID_LAVA : G3D_WLD_LIQUID_ACID; }
    return 0;
}

/* what a special of a line does to the sectors with its tag (or to its back sector, by hand) */
enum { SP_NONE, SP_DOOR, SP_LIFT, SP_FLOOR_LOW, SP_FLOOR_HIGH, SP_FLOOR_CEIL, SP_FLOOR_NEXT, SP_TELEPORT, SP_EXIT };
typedef struct { int special; int what; char trig; int once; int wait; int fast; } DSpec;   /* trig: 'D' by hand, 'S', 'W', 'G' */
static const DSpec SPECS[] = {
    /* doors used by hand: the sector behind the line */
    { 1, SP_DOOR, 'D', 0, 4, 0 }, { 26, SP_DOOR, 'D', 0, 4, 0 }, { 27, SP_DOOR, 'D', 0, 4, 0 }, { 28, SP_DOOR, 'D', 0, 4, 0 },
    { 31, SP_DOOR, 'D', 1, 0, 0 }, { 32, SP_DOOR, 'D', 1, 0, 0 }, { 33, SP_DOOR, 'D', 1, 0, 0 }, { 34, SP_DOOR, 'D', 1, 0, 0 },
    { 117, SP_DOOR, 'D', 0, 4, 1 }, { 118, SP_DOOR, 'D', 1, 0, 1 },
    /* doors by tag */
    { 2, SP_DOOR, 'W', 1, 0, 0 }, { 3, SP_DOOR, 'W', 1, 0, 0 }, { 4, SP_DOOR, 'W', 1, 4, 0 }, { 16, SP_DOOR, 'W', 1, 0, 0 },
    { 75, SP_DOOR, 'W', 0, 0, 0 }, { 76, SP_DOOR, 'W', 0, 0, 0 }, { 86, SP_DOOR, 'W', 0, 0, 0 }, { 90, SP_DOOR, 'W', 0, 4, 0 },
    { 105, SP_DOOR, 'W', 0, 4, 1 }, { 106, SP_DOOR, 'W', 0, 0, 1 }, { 107, SP_DOOR, 'W', 0, 0, 1 },
    { 108, SP_DOOR, 'W', 1, 4, 1 }, { 109, SP_DOOR, 'W', 1, 0, 1 }, { 110, SP_DOOR, 'W', 1, 0, 1 },
    { 29, SP_DOOR, 'S', 1, 4, 0 }, { 42, SP_DOOR, 'S', 0, 0, 0 }, { 50, SP_DOOR, 'S', 1, 0, 0 }, { 61, SP_DOOR, 'S', 0, 0, 0 },
    { 63, SP_DOOR, 'S', 0, 4, 0 }, { 103, SP_DOOR, 'S', 1, 0, 0 }, { 111, SP_DOOR, 'S', 1, 4, 1 }, { 112, SP_DOOR, 'S', 1, 0, 1 },
    { 113, SP_DOOR, 'S', 1, 0, 1 }, { 114, SP_DOOR, 'S', 0, 4, 1 }, { 115, SP_DOOR, 'S', 0, 0, 1 }, { 116, SP_DOOR, 'S', 0, 0, 1 },
    { 99, SP_DOOR, 'S', 0, 0, 1 }, { 133, SP_DOOR, 'S', 1, 0, 1 }, { 134, SP_DOOR, 'S', 0, 0, 1 }, { 135, SP_DOOR, 'S', 1, 0, 1 },
    { 136, SP_DOOR, 'S', 0, 0, 1 }, { 137, SP_DOOR, 'S', 1, 0, 1 }, { 46, SP_DOOR, 'G', 0, 0, 0 },
    /* lifts: down, a wait, up */
    { 10, SP_LIFT, 'W', 1, 3, 0 }, { 88, SP_LIFT, 'W', 0, 3, 0 }, { 21, SP_LIFT, 'S', 1, 3, 0 }, { 62, SP_LIFT, 'S', 0, 3, 0 },
    { 120, SP_LIFT, 'W', 0, 3, 1 }, { 121, SP_LIFT, 'W', 1, 3, 1 }, { 122, SP_LIFT, 'S', 1, 3, 1 }, { 123, SP_LIFT, 'S', 0, 3, 1 },
    /* floors that move and stay */
    { 38, SP_FLOOR_LOW, 'W', 1, 0, 0 }, { 82, SP_FLOOR_LOW, 'W', 0, 0, 0 }, { 23, SP_FLOOR_LOW, 'S', 1, 0, 0 }, { 60, SP_FLOOR_LOW, 'S', 0, 0, 0 },
    { 19, SP_FLOOR_HIGH, 'W', 1, 0, 0 }, { 83, SP_FLOOR_HIGH, 'W', 0, 0, 0 }, { 102, SP_FLOOR_HIGH, 'S', 1, 0, 0 }, { 45, SP_FLOOR_HIGH, 'S', 0, 0, 0 },
    { 36, SP_FLOOR_HIGH, 'W', 1, 0, 1 }, { 98, SP_FLOOR_HIGH, 'W', 0, 0, 1 }, { 71, SP_FLOOR_HIGH, 'S', 1, 0, 1 }, { 70, SP_FLOOR_HIGH, 'S', 0, 0, 1 },
    { 5, SP_FLOOR_CEIL, 'W', 1, 0, 0 }, { 91, SP_FLOOR_CEIL, 'W', 0, 0, 0 }, { 101, SP_FLOOR_CEIL, 'S', 1, 0, 0 }, { 64, SP_FLOOR_CEIL, 'S', 0, 0, 0 },
    { 24, SP_FLOOR_CEIL, 'G', 1, 0, 0 },
    { 119, SP_FLOOR_NEXT, 'W', 1, 0, 0 }, { 128, SP_FLOOR_NEXT, 'W', 0, 0, 0 }, { 18, SP_FLOOR_NEXT, 'S', 1, 0, 0 }, { 69, SP_FLOOR_NEXT, 'S', 0, 0, 0 },
    { 130, SP_FLOOR_NEXT, 'W', 1, 0, 1 }, { 129, SP_FLOOR_NEXT, 'W', 0, 0, 1 }, { 131, SP_FLOOR_NEXT, 'S', 1, 0, 1 }, { 132, SP_FLOOR_NEXT, 'S', 0, 0, 1 },
    /* teleporters and exits */
    { 39, SP_TELEPORT, 'W', 1, 0, 0 }, { 97, SP_TELEPORT, 'W', 0, 0, 0 },
    { 11, SP_EXIT, 'S', 1, 0, 0 }, { 51, SP_EXIT, 'S', 1, 0, 0 }, { 52, SP_EXIT, 'W', 1, 0, 0 }, { 124, SP_EXIT, 'W', 1, 0, 0 },
    { 197, SP_EXIT, 'G', 1, 0, 0 }, { 198, SP_EXIT, 'G', 1, 0, 0 },
};
/* the key a special needs: cards and skulls of a colour */
static int doom_key(int special) {
    switch (special) {
        case 26: case 32: case 99: case 133: return G3D_WLD_KEY_BLUE;
        case 27: case 34: case 136: case 137: return G3D_WLD_KEY_YELLOW;
        case 28: case 33: case 134: case 135: return G3D_WLD_KEY_RED;
    }
    return 0;
}
static const DSpec *spec_of(int special) {
    for (size_t i = 0; i < sizeof(SPECS) / sizeof(SPECS[0]); i++) if (SPECS[i].special == special) return &SPECS[i];
    return NULL;
}

/* is (x, y) inside sector s (Doom units): crossings of the lines of the sector, even / odd */
static int in_sector(const DLine *L, int nl, const DSide *S, int ns, const int *vx, const int *vy, int nv, int s, double x, double y) {
    int in = 0;
    for (int i = 0; i < nl; i++) {
        int a = L[i].side[0], b = L[i].side[1];
        int sa = a >= 0 && a < ns ? S[a].sector : -1, sb = b >= 0 && b < ns ? S[b].sector : -1;
        if ((sa == s) == (sb == s)) continue;                   /* not on its edge (or on both sides) */
        if (L[i].v1 < 0 || L[i].v1 >= nv || L[i].v2 < 0 || L[i].v2 >= nv) continue;
        double x1 = vx[L[i].v1], y1 = vy[L[i].v1], x2 = vx[L[i].v2], y2 = vy[L[i].v2];
        if ((y1 > y) != (y2 > y) && x < (x2 - x1) * (y - y1) / (y2 - y1) + x1) in = !in;
    }
    return in;
}

/* a zone along a line (Doom units, converted): thin, from the floor, turned with the line */
static void line_zone(G3DWldLayer *l, double sc, double x1, double y1, double x2, double y2, double depth, int action, int target, int once, const char *name) {
    G3DWldObject o; memset(&o, 0, sizeof(o));
    o.kind = G3D_WLD_OBJ_ZONE;
    double ax = -x1 * sc, az = y1 * sc, bx = -x2 * sc, bz = y2 * sc, ux = bx - ax, uz = bz - az, len = hypot(ux, uz);
    if (len < 1e-6) return;
    ux /= len; uz /= len;
    o.x = (ax + bx) * 0.5; o.z = (az + bz) * 0.5;
    o.yaw = (float)(atan2(-uz, ux) * 180.0 / 3.14159265358979323846);   /* its local x along the line */
    o.sx = (float)len; o.sy = 2.5f; o.sz = (float)depth;
    o.action = action; o.target = target;
    if (once) o.flags |= G3D_WLD_OBJ_ONCE;
    if (name) snprintf(o.name, sizeof(o.name), "%s", name);
    g3d_wldmap_add_object(l, &o);
}

/* the map after `cur` in Doom (ExMy) or Doom II (MAPxx), by the normal or the secret exit; "" at the end of an episode */
static void doom_next(const char *cur, int secret, char out[128]) {
    out[0] = 0;
    if (cur[0] == 'E' && cur[2] == 'M' && cur[1] >= '1' && cur[1] <= '9') {
        int e = cur[1] - '0', m = atoi(cur + 3);
        static const int back[5] = { 4, 4, 6, 7, 3 };             /* from ExM9 back to: E1M4, E2M6, E3M7, E4M3 */
        if (secret) m = 9;
        else if (m == 9) m = back[e <= 4 ? e : 0];
        else if (m >= 8) return;                                   /* the boss: the end of the episode */
        else m++;
        snprintf(out, 128, "E%dM%d", e, m);
    } else if (!strncmp(cur, "MAP", 3)) {
        int n = atoi(cur + 3);
        if (secret) n = n == 15 ? 31 : n == 31 ? 32 : n + 1;
        else if (n == 31 || n == 32) n = 16;
        else if (n >= 30) return;                                  /* the last */
        else n++;
        snprintf(out, 128, "MAP%02d", n);
    }
}

G3DWldMap *g3d_wad_map(const G3DWad *w, const char *mapname, double scale) {
    if (!w || !mapname) return NULL;
    char want[9]; name8(want, (const unsigned char *)mapname);
    int mi = -1;
    for (int i = w->nlump - 1; i >= 0 && mi < 0; i--) if (!strcmp(w->lump[i].name, want) && is_map_lump(w, i)) mi = i;
    if (mi < 0) { g3d_log(G3D_LOG_ERROR, "wad: there is no map %s\n", want); return NULL; }
    const WadLump *lt = NULL, *ll = NULL, *ls = NULL, *lv = NULL, *lsec = NULL;
    for (int i = mi + 1; i < w->nlump && i <= mi + 12; i++) {
        const char *n = w->lump[i].name;
        if (!strcmp(n, "THINGS")) lt = &w->lump[i];
        else if (!strcmp(n, "LINEDEFS")) ll = &w->lump[i];
        else if (!strcmp(n, "SIDEDEFS")) ls = &w->lump[i];
        else if (!strcmp(n, "VERTEXES")) lv = &w->lump[i];
        else if (!strcmp(n, "SECTORS")) lsec = &w->lump[i];
        else if (!strcmp(n, "BEHAVIOR")) { g3d_log(G3D_LOG_ERROR, "wad: %s is in Hexen's format (not supported)\n", want); return NULL; }
        else if (is_map_lump(w, i)) break;
    }
    if (!ll || !ls || !lv || !lsec) { g3d_log(G3D_LOG_ERROR, "wad: map %s is incomplete\n", want); return NULL; }
    double sc = scale > 0 ? scale : 1.0 / 32.0;

    int nv = lv->size / 4, nl = ll->size / 14, ns = ls->size / 30, nsec = lsec->size / 26, nt = lt ? lt->size / 10 : 0;
    int *vx = (int *)malloc((size_t)(nv ? nv : 1) * sizeof(int)), *vy = (int *)malloc((size_t)(nv ? nv : 1) * sizeof(int));
    DLine *L = (DLine *)calloc((size_t)(nl ? nl : 1), sizeof(DLine));
    DSide *S = (DSide *)calloc((size_t)(ns ? ns : 1), sizeof(DSide));
    DSector *Q = (DSector *)calloc((size_t)(nsec ? nsec : 1), sizeof(DSector));
    DThing *T = (DThing *)calloc((size_t)(nt ? nt : 1), sizeof(DThing));
    for (int i = 0; i < nv; i++) { vx[i] = rd16(lv->p + i * 4); vy[i] = rd16(lv->p + i * 4 + 2); }
    for (int i = 0; i < nl; i++) {
        const unsigned char *p = ll->p + i * 14;
        L[i].v1 = ru16(p); L[i].v2 = ru16(p + 2); L[i].flags = ru16(p + 4); L[i].special = ru16(p + 6); L[i].tag = ru16(p + 8);
        L[i].side[0] = ru16(p + 10); L[i].side[1] = ru16(p + 12);
        if (L[i].side[0] == 0xFFFF || L[i].side[0] >= ns) L[i].side[0] = -1;
        if (L[i].side[1] == 0xFFFF || L[i].side[1] >= ns) L[i].side[1] = -1;
    }
    for (int i = 0; i < ns; i++) {
        const unsigned char *p = ls->p + i * 30;
        S[i].xoff = rd16(p); S[i].yoff = rd16(p + 2);
        name8(S[i].top, p + 4); name8(S[i].bot, p + 12); name8(S[i].mid, p + 20);
        S[i].sector = ru16(p + 28);
        if (S[i].sector >= nsec) S[i].sector = -1;
    }
    for (int i = 0; i < nsec; i++) {
        const unsigned char *p = lsec->p + i * 26;
        Q[i].floor = rd16(p); Q[i].ceil = rd16(p + 2);
        name8(Q[i].ffl, p + 4); name8(Q[i].cfl, p + 12);
        Q[i].light = ru16(p + 20); Q[i].special = ru16(p + 22); Q[i].tag = ru16(p + 24);
    }
    for (int i = 0; i < nt; i++) {
        const unsigned char *p = lt->p + i * 10;
        T[i].x = rd16(p); T[i].y = rd16(p + 2); T[i].angle = rd16(p + 4); T[i].type = ru16(p + 6); T[i].flags = ru16(p + 8);
    }
#define SEC_OF(side) ((side) >= 0 ? S[side].sector : -1)

    Conv c; memset(&c, 0, sizeof(c)); c.w = w;
    G3DWldMap *map = g3d_wldmap_new((float)sc);
    c.map = map;
    snprintf(map->title, sizeof(map->title), "%s", want);
    G3DWldLayer *lay = g3d_wldmap_add_layer(map, want, 0.0f);
    for (int i = 0; i < nv; i++) g3d_wldmap_add_vertex(lay, -vx[i] * sc, vy[i] * sc);

    /* what moves: by hand (the back sector of the line) or by tag */
    int *mv_kind = (int *)calloc((size_t)(nsec ? nsec : 1), sizeof(int));
    int *mv_wait = (int *)calloc((size_t)(nsec ? nsec : 1), sizeof(int)), *mv_fast = (int *)calloc((size_t)(nsec ? nsec : 1), sizeof(int));
    int *mv_key = (int *)calloc((size_t)(nsec ? nsec : 1), sizeof(int));
    for (int i = 0; i < nl; i++) {
        const DSpec *sp = spec_of(L[i].special);
        if (!sp || sp->what == SP_TELEPORT || sp->what == SP_EXIT) continue;
        if (sp->trig == 'D') {
            int b = SEC_OF(L[i].side[1]);
            if (b >= 0 && !mv_kind[b]) { mv_kind[b] = sp->what; mv_wait[b] = sp->wait; mv_fast[b] = sp->fast; }
            if (b >= 0) mv_key[b] |= doom_key(L[i].special);
        } else if (L[i].tag) {
            for (int s = 0; s < nsec; s++)
                if (Q[s].tag == L[i].tag) {
                    if (!mv_kind[s]) { mv_kind[s] = sp->what; mv_wait[s] = sp->wait; mv_fast[s] = sp->fast; }
                    mv_key[s] |= doom_key(L[i].special);
                }
        }
    }
    /* the heights around each sector (for where doors open and lifts go) */
    int *lo_f = (int *)malloc((size_t)(nsec ? nsec : 1) * sizeof(int)), *hi_f = (int *)malloc((size_t)(nsec ? nsec : 1) * sizeof(int));
    int *lo_c = (int *)malloc((size_t)(nsec ? nsec : 1) * sizeof(int)), *nx_f = (int *)malloc((size_t)(nsec ? nsec : 1) * sizeof(int));
    for (int s = 0; s < nsec; s++) { lo_f[s] = Q[s].floor; hi_f[s] = -32768; lo_c[s] = 32767; nx_f[s] = 32767; }
    for (int i = 0; i < nl; i++) {
        int a = SEC_OF(L[i].side[0]), b = SEC_OF(L[i].side[1]);
        if (a < 0 || b < 0 || a == b) continue;
        for (int k = 0; k < 2; k++) {
            int s = k ? b : a, o = k ? a : b;
            if (Q[o].floor < lo_f[s]) lo_f[s] = Q[o].floor;
            if (Q[o].floor > hi_f[s]) hi_f[s] = Q[o].floor;
            if (Q[o].ceil < lo_c[s]) lo_c[s] = Q[o].ceil;
            if (Q[o].floor > Q[s].floor && Q[o].floor < nx_f[s]) nx_f[s] = Q[o].floor;
        }
    }

    /* sectors */
    for (int s = 0; s < nsec; s++) {
        G3DWldSector g; memset(&g, 0, sizeof(g));
        g.floor_h = (float)(Q[s].floor * sc); g.ceil_h = (float)(Q[s].ceil * sc);
        g.floor_tex = code_of(&c, 'F', Q[s].ffl);
        g.ceil_tex = is_sky(Q[s].cfl) ? 0 : code_of(&c, 'F', Q[s].cfl);
        g.tag = Q[s].tag;
        double lt = Q[s].light / 255.0; if (lt > 1) lt = 1;
        g.bright = (float)(0.05 + 0.95 * pow(lt, 1.8));
        int k = mv_kind[s];
        if (k == SP_DOOR) {
            int top = lo_c[s] < 32767 ? lo_c[s] - 4 : Q[s].ceil;
            if (top > Q[s].floor + 8) {
                g.ceil_h = (float)(top * sc); g.move = G3D_WLD_MOVE_DOOR;
                g.move_speed = (float)((mv_fast[s] ? 8 : 2) * 35.0 * sc);   /* units a tic, 35 tics a second */
                g.move_wait = (float)mv_wait[s];
                g.key = mv_key[s];
            }
        } else if (k) {
            int to = Q[s].floor;
            if (k == SP_LIFT || k == SP_FLOOR_LOW) to = lo_f[s];
            else if (k == SP_FLOOR_HIGH) to = hi_f[s] > -32768 && hi_f[s] < Q[s].floor ? hi_f[s] + (mv_fast[s] ? 8 : 0) : Q[s].floor;
            else if (k == SP_FLOOR_CEIL) to = lo_c[s] < 32767 ? lo_c[s] : Q[s].floor;
            else if (k == SP_FLOOR_NEXT) to = nx_f[s] < 32767 ? nx_f[s] : Q[s].floor;
            if (to != Q[s].floor) {
                g.move = G3D_WLD_MOVE_LIFT; g.move_to = (float)(to * sc);
                g.move_speed = (float)((k == SP_LIFT ? (mv_fast[s] ? 8 : 4) : (mv_fast[s] ? 4 : 1)) * 35.0 * sc);
                g.move_wait = (float)mv_wait[s];
            }
        }
        int liq = g.move ? 0 : flat_liquid(Q[s].ffl);
        if (liq) { g.liquid = liq; g.liquid_h = g.floor_h - 0.03f; g.floor_h -= 0.3f; }
        g3d_wldmap_add_sector(lay, &g);
    }

    /* lines */
    for (int i = 0; i < nl; i++) {
        if (L[i].v1 >= nv || L[i].v2 >= nv || L[i].side[0] < 0) continue;
        const DSide *fs = &S[L[i].side[0]], *bs = L[i].side[1] >= 0 ? &S[L[i].side[1]] : NULL;
        G3DWldWall wl; memset(&wl, 0, sizeof(wl));
        wl.v0 = L[i].v1; wl.v1 = L[i].v2;
        wl.front = fs->sector; wl.back = bs ? bs->sector : -1;
        wl.top = code_of(&c, 'T', fs->top); wl.mid = code_of(&c, 'T', fs->mid); wl.bot = code_of(&c, 'T', fs->bot);
        wl.tex_x = (float)fs->xoff; wl.tex_y = (float)fs->yoff;
        if (bs) {
            wl.btop = code_of(&c, 'T', bs->top); wl.bmid = code_of(&c, 'T', bs->mid); wl.bbot = code_of(&c, 'T', bs->bot);
            wl.btex_x = (float)bs->xoff; wl.btex_y = (float)bs->yoff;
        }
        /* under a liquid the floor sank: the step it makes gets the liquid's flat if its side has no graphic */
        for (int k = 0; k < 2 && bs; k++) {
            int s = k ? bs->sector : fs->sector;
            if (s < 0 || !flat_liquid(Q[s].ffl) || mv_kind[s]) continue;
            int fl = code_of(&c, 'F', Q[s].ffl);
            if (k == 0 && !wl.bot) wl.bot = fl;
            if (k == 1 && !wl.bbot) wl.bbot = fl;
        }
        int fl = L[i].flags;
        if (!(fl & 8)) wl.flags |= G3D_WLD_WALL_UPPER_LOW;          /* upper unpegged: from the higher ceiling */
        if (fl & 16) wl.flags |= bs ? G3D_WLD_WALL_LOWER_CEIL : G3D_WLD_WALL_MID_FLOOR;
        if (bs && (wl.mid || wl.bmid)) {
            wl.flags |= G3D_WLD_WALL_PANE | G3D_WLD_WALL_PANE_ONCE;
            if (fl & 16) wl.flags |= G3D_WLD_WALL_MID_FLOOR;
            if (!wl.mid) wl.mid = wl.bmid;
        }
        const DSpec *sp = spec_of(L[i].special);
        if (sp && sp->trig == 'S' && sp->what != SP_EXIT && L[i].tag) {
            wl.flags |= G3D_WLD_WALL_SWITCH | (sp->once ? G3D_WLD_WALL_ONCE : 0);
            wl.tag = L[i].tag;
        }
        g3d_wldmap_add_wall(lay, &wl);
    }

    /* things: flags and lights */
    int nstart = 0, ndm = 0, ntele = 0;
    for (int i = 0; i < nt; i++) {
        double x = -T[i].x * sc, z = T[i].y * sc;
        int ty = T[i].type;
        if (ty >= 1 && ty <= 4) { g3d_wldmap_add_flag(lay, x, z, ty); if (ty == 1 && !nstart++) g3d_wldmap_add_flag(lay, x, z, 0); continue; }
        if (ty == 11) { g3d_wldmap_add_flag(lay, x, z, 11 + ndm++); continue; }
        if (ty == 14) { g3d_wldmap_add_flag(lay, x, z, 1000 + ntele++); continue; }
        {   /* keys (cards and skulls): a zone with their name, for the game to put its own there */
            const char *kn = ty == 5 || ty == 40 ? "llave_azul" : ty == 6 || ty == 39 ? "llave_amarilla" : ty == 13 || ty == 38 ? "llave_roja" : NULL;
            if (kn) {
                G3DWldObject o; memset(&o, 0, sizeof(o));
                o.kind = G3D_WLD_OBJ_ZONE; o.x = x; o.z = z; o.sx = o.sz = 1.0f; o.sy = 1.5f;
                o.tag = ty == 5 || ty == 40 ? G3D_WLD_KEY_BLUE : ty == 6 || ty == 39 ? G3D_WLD_KEY_YELLOW : G3D_WLD_KEY_RED;
                snprintf(o.name, sizeof(o.name), "%s", kn);
                g3d_wldmap_add_object(lay, &o);
                continue;
            }
        }
        G3DWldObject o; memset(&o, 0, sizeof(o));
        o.x = x; o.z = z; o.kind = G3D_WLD_OBJ_LIGHT; o.p0 = 0.8f; o.p1 = 6.0f;
        switch (ty) {
            case 2028: o.y = 1.5f; o.r = 1.0f; o.g = 0.95f; o.b = 0.8f; break;            /* a floor lamp */
            case 85: o.y = 2.4f; o.r = 0.85f; o.g = 0.9f; o.b = 1.0f; o.p1 = 9.0f; break;  /* tall techno lamp */
            case 86: o.y = 1.6f; o.r = 0.85f; o.g = 0.9f; o.b = 1.0f; break;
            case 34: o.y = 0.4f; o.r = 1.0f; o.g = 0.75f; o.b = 0.4f; o.p0 = 0.6f; o.p1 = 4.0f; break;   /* a candle */
            case 35: o.y = 1.5f; o.r = 1.0f; o.g = 0.75f; o.b = 0.4f; break;             /* a candelabra */
            case 44: o.y = 2.2f; o.r = 0.3f; o.g = 0.45f; o.b = 1.0f; break;             /* torches: blue, green */
            case 45: o.y = 2.2f; o.r = 0.3f; o.g = 1.0f; o.b = 0.35f; break;
            case 55: o.y = 1.1f; o.r = 0.3f; o.g = 0.45f; o.b = 1.0f; break;
            case 56: o.y = 1.1f; o.r = 0.3f; o.g = 1.0f; o.b = 0.35f; break;
            case 46: case 57: case 70:                                                 /* red torches, burning barrels: fire */
                o.kind = G3D_WLD_OBJ_FIRE; o.y = ty == 46 ? 2.1f : 1.0f; o.p0 = 0.3f; break;
            default: continue;
        }
        g3d_wldmap_add_object(lay, &o);
    }
    /* lines walked over (W), switches of exits (S), shot (G): zones */
    for (int i = 0; i < nl; i++) {
        const DSpec *sp = spec_of(L[i].special);
        if (!sp || L[i].v1 >= nv || L[i].v2 >= nv) continue;
        double x1 = vx[L[i].v1], y1 = vy[L[i].v1], x2 = vx[L[i].v2], y2 = vy[L[i].v2];
        if (sp->what == SP_EXIT) {
            /* in front of the switch (its right side), or along the line walked over */
            double dx = x2 - x1, dy = y2 - y1, len = hypot(dx, dy);
            if (len < 1) continue;
            double nx = dy / len * 24, ny = -dx / len * 24;    /* 24 units to its right */
            int secret = L[i].special == 51 || L[i].special == 124 || L[i].special == 198;
            int before = lay->nobj;
            if (sp->trig == 'W') line_zone(lay, sc, x1, y1, x2, y2, 0.4, G3D_WLD_ZONE_EXIT, 0, 0, "salida");
            else line_zone(lay, sc, x1 + nx, y1 + ny, x2 + nx, y2 + ny, 1.2, G3D_WLD_ZONE_EXIT, 0, 0, "salida");
            if (lay->nobj == before) continue;
            G3DWldObject *o = &lay->obj[lay->nobj - 1];
            snprintf(o->text, sizeof(o->text), "%s", secret ? "Salida secreta" : "Salida");
            doom_next(want, secret, o->path);
            continue;
        }
        if (sp->trig != 'W' && sp->trig != 'G') continue;
        if (sp->what == SP_TELEPORT) {
            /* to the teleport destination in the sector with its tag */
            int flag = -1, k = 0;
            for (int t = 0; t < nt && flag < 0; t++) {
                if (T[t].type != 14) continue;
                for (int s = 0; s < nsec && flag < 0; s++)
                    if (Q[s].tag == L[i].tag && in_sector(L, nl, S, ns, vx, vy, nv, s, T[t].x, T[t].y)) flag = 1000 + k;
                k++;
            }
            if (flag >= 0) line_zone(lay, sc, x1, y1, x2, y2, 0.4, G3D_WLD_ZONE_TELEPORT, flag, sp->once, "teleporte");
            continue;
        }
        if (L[i].tag) line_zone(lay, sc, x1, y1, x2, y2, 0.4, G3D_WLD_ZONE_START, L[i].tag, sp->once, NULL);
    }

    /* the sky: Doom's episode (ExMy) or Doom II's map number */
    {
        const char *sky = "SKY1";
        if (want[0] == 'E' && want[2] == 'M') { static char e[5] = "SKY1"; e[3] = (char)(want[1] >= '1' && want[1] <= '4' ? want[1] : '1'); sky = e; }
        else if (!strncmp(want, "MAP", 3)) { int n = atoi(want + 3); sky = n >= 21 ? "SKY3" : (n >= 12 ? "SKY2" : "SKY1"); }
        int tw, th;
        if (!texture_size(w, sky, &tw, &th)) sky = "SKY1";
        map->sky = code_of(&c, 'T', sky);
    }
    /* the graphics: a texture of the map for each, by its path in the WAD */
    for (int i = 0; i < c.nnames; i++) {
        G3DWldTex t; memset(&t, 0, sizeof(t));
        t.code = i + 1; t.kind = G3D_WLD_TEX_PNG;
        snprintf(t.path, sizeof(t.path), "wad:%s", c.names[i]);
        g3d_wldmap_set_tex(map, &t);
    }
    g3d_log(G3D_LOG_INFO, "wad: map %s: %d vertices, %d lines, %d sectors, %d things, %d graphics\n", want, nv, nl, nsec, nt, c.nnames);
#undef SEC_OF
    free(c.names); free(vx); free(vy); free(L); free(S); free(Q); free(T);
    free(mv_kind); free(mv_key); free(mv_wait); free(mv_fast); free(lo_f); free(hi_f); free(lo_c); free(nx_f);
    return map;
}

/* ---- PNG (stored deflate: no compression, no library) -------------------------------------------------------------- */
static uint32_t crc_tab[256];
static uint32_t crc32_of(uint32_t crc, const unsigned char *b, size_t n) {
    if (!crc_tab[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crc_tab[i] = c; }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = crc_tab[(crc ^ b[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}
static void put32(unsigned char *b, uint32_t v) { b[0] = (unsigned char)(v >> 24); b[1] = (unsigned char)(v >> 16); b[2] = (unsigned char)(v >> 8); b[3] = (unsigned char)v; }
static int chunk(FILE *f, const char *type, const unsigned char *data, uint32_t n) {
    unsigned char h[8]; put32(h, n); memcpy(h + 4, type, 4);
    uint32_t crc = crc32_of(0, (const unsigned char *)type, 4);
    crc = crc32_of(crc, data, n);
    unsigned char t[4]; put32(t, crc);
    return fwrite(h, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n) && fwrite(t, 1, 4, f) == 4;
}
int g3d_png_write(const char *path, const unsigned char *rgba, int width, int height) {
    if (!path || !rgba || width <= 0 || height <= 0) return 0;
    size_t row = (size_t)width * 4 + 1, raw = row * height;
    size_t nblk = (raw + 65534) / 65535, zn = 2 + raw + nblk * 5 + 4;
    unsigned char *z = (unsigned char *)malloc(zn), *line = (unsigned char *)malloc(raw);
    if (!z || !line) { free(z); free(line); return 0; }
    for (int y = 0; y < height; y++) { line[y * row] = 0; memcpy(line + y * row + 1, rgba + (size_t)y * width * 4, (size_t)width * 4); }
    size_t p = 0; z[p++] = 0x78; z[p++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw; off += 65535) {
        size_t n = raw - off < 65535 ? raw - off : 65535;
        z[p++] = off + n >= raw ? 1 : 0;
        z[p++] = (unsigned char)(n & 0xff); z[p++] = (unsigned char)(n >> 8);
        z[p++] = (unsigned char)(~n & 0xff); z[p++] = (unsigned char)((~n >> 8) & 0xff);
        memcpy(z + p, line + off, n); p += n;
        for (size_t i = 0; i < n; i++) { a = (a + line[off + i]) % 65521; b = (b + a) % 65521; }
    }
    put32(z + p, (b << 16) | a); p += 4;
    FILE *f = fopen(path, "wb");
    int ok = 0;
    if (f) {
        static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
        unsigned char ihdr[13]; put32(ihdr, (uint32_t)width); put32(ihdr + 4, (uint32_t)height);
        ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        ok = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, (uint32_t)p) && chunk(f, "IEND", NULL, 0);
        ok = fclose(f) == 0 && ok;
    }
    free(z); free(line);
    return ok;
}

/* ---- a map as a .wld with its graphics in PNG files ------------------------------------------------------------------ */
#ifdef _WIN32
#include <direct.h>
#define WAD_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define WAD_MKDIR(p) mkdir(p, 0755)
#endif
int g3d_wad_export(const G3DWad *w, const char *name, double scale, const char *dest) {
    G3DWldMap *map = g3d_wad_map(w, name, scale);
    if (!map || !dest) { g3d_wldmap_free(map); return 0; }
    char base[512]; snprintf(base, sizeof(base), "%s", dest);
    size_t n = strlen(base);
    if (n > 4 && (!strcmp(base + n - 4, ".wld") || !strcmp(base + n - 4, ".WLD"))) base[n - 4] = 0;
    char dir[600]; snprintf(dir, sizeof(dir), "%s_tex", base);
    WAD_MKDIR(dir);
    const char *slash = strrchr(dir, '/'), *bslash = strrchr(dir, '\\');
    if (bslash > slash) slash = bslash;
    const char *rel = slash ? slash + 1 : dir;                   /* the folder, as the map names it: next to it */
    int ok = 1;
    for (int i = 0; i < map->ntex; i++) {
        G3DWldTex *t = &map->tex[i];
        if (strncmp(t->path, "wad:", 4)) continue;
        int iw, ih;
        unsigned char *img = g3d_wad_image(w, t->path, &iw, &ih);
        char file[64]; snprintf(file, sizeof(file), "%s_%s.png", t->path[4] == 'F' ? "flat" : "tex", t->path + 6);
        char full[700]; snprintf(full, sizeof(full), "%s/%s", dir, file);
        if (img) { if (!g3d_png_write(full, img, iw, ih)) ok = 0; free(img); }
        snprintf(t->path, sizeof(t->path), "%.60s/%.60s", rel, file);
    }
    ok = g3d_wldmap_save(map, dest) && ok;
    g3d_wldmap_free(map);
    return ok;
}
