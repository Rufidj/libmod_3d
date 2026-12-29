/* Doom maps (libmod_3d_wad): a small WAD made here is read, its map becomes a .wld map with layers (heights, doors by
   hand and by tag, a liquid, flags, teleporters, the graphics with their holes) and is saved with its graphics as PNG.
   With G3D_TEST_WAD=<iwad> [G3D_TEST_PWAD=<pwad>] it also converts every map of a real WAD and checks the result. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "libmod_3d_wad.h"
#include "libmod_3d_wld.h"
#include "libmod_3d_wldedit.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

/* ---- writing a WAD ---- */
typedef struct { char name[8]; unsigned char *d; int n; } Lump;
static Lump lumps[32]; static int nl;
static unsigned char *lump(const char *name, int n) {
    Lump *L = &lumps[nl++];
    memset(L->name, 0, 8); memcpy(L->name, name, strlen(name) < 8 ? strlen(name) : 8);
    L->d = (unsigned char *)calloc(1, (size_t)(n ? n : 1)); L->n = n;
    return L->d;
}
static void w16(unsigned char *b, int v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); }
static void w32(unsigned char *b, int v) { w16(b, v); w16(b + 2, v >> 16); }
static void wname(unsigned char *b, const char *s) { memset(b, 0, 8); memcpy(b, s, strlen(s) < 8 ? strlen(s) : 8); }
static int save_wad(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int pos = 12; unsigned char h[12];
    for (int i = 0; i < nl; i++) pos += lumps[i].n;
    memcpy(h, "PWAD", 4); w32(h + 4, nl); w32(h + 8, pos);
    fwrite(h, 1, 12, f);
    for (int i = 0; i < nl; i++) fwrite(lumps[i].d, 1, (size_t)lumps[i].n, f);
    pos = 12;
    for (int i = 0; i < nl; i++) {
        unsigned char e[16]; w32(e, pos); w32(e + 4, lumps[i].n); memcpy(e + 8, lumps[i].name, 8);
        fwrite(e, 1, 16, f); pos += lumps[i].n;
    }
    fclose(f);
    for (int i = 0; i < nl; i++) free(lumps[i].d);
    nl = 0;
    return 1;
}

/* The map: room A (0..256 x 0..256, floor 0, ceiling 128), a door B (256..272 x 96..160) that is opened by hand from A,
   room C (272..528 x 0..256, nukage floor, ceiling 160, tag 7: a teleport destination in it), and a small room D
   (0..64 x 256..320, tag 5) whose ceiling comes down to its floor: a door opened by a line walked over in A (W1, tag 5).
   A teleport line (W, tag 7) is in A, at x = 128; the W1 line at x = 192. */
static void make_wad(const char *path) {
    unsigned char *p = lump("PLAYPAL", 768 * 2);
    for (int i = 0; i < 256; i++) { p[i * 3] = (unsigned char)i; p[i * 3 + 1] = (unsigned char)(255 - i); p[i * 3 + 2] = 7; }
    p = lump("PNAMES", 4 + 8); w32(p, 1); wname(p + 4, "P1");
    p = lump("TEXTURE1", 4 + 4 + 22 + 10);
    w32(p, 1); w32(p + 4, 8);
    wname(p + 8, "WALL"); w16(p + 8 + 12, 8); w16(p + 8 + 14, 8); w16(p + 8 + 20, 1);
    w16(p + 8 + 22, 0); w16(p + 8 + 24, 0); w16(p + 8 + 26, 0);
    /* the patch P1: 8 x 8, every column one post of rows 2..5 (colour 10 + column): rows 0, 1, 6, 7 are holes */
    p = lump("P_START", 0);
    p = lump("P1", 8 + 8 * 4 + 8 * (4 + 4 + 1));
    w16(p, 8); w16(p + 2, 8);
    for (int x = 0; x < 8; x++) {
        int o = 8 + 32 + x * 9;
        w32(p + 8 + x * 4, o);
        p[o] = 2; p[o + 1] = 4; p[o + 2] = 0;
        for (int k = 0; k < 4; k++) p[o + 3 + k] = (unsigned char)(10 + x);
        p[o + 7] = 0; p[o + 8] = 255;
    }
    lump("P_END", 0);
    lump("F_START", 0);
    p = lump("FLOOR", 64 * 64); memset(p, 20, 64 * 64);
    p = lump("NUKAGE1", 64 * 64); memset(p, 30, 64 * 64);
    lump("F_END", 0);

    lump("MAP01", 0);
    static const int TH[][5] = { { 64, 128, 0, 1, 7 }, { 400, 128, 90, 14, 7 }, { 32, 32, 0, 2028, 7 }, { 100, 100, 0, 3004, 7 } };
    p = lump("THINGS", 4 * 10);
    for (int i = 0; i < 4; i++) for (int k = 0; k < 5; k++) w16(p + i * 10 + k * 2, TH[i][k]);
    static const int V[][2] = { { 0, 0 }, { 256, 0 }, { 256, 96 }, { 256, 160 }, { 256, 256 }, { 0, 256 },     /* 0..5 A */
                                { 272, 96 }, { 272, 160 }, { 272, 0 }, { 528, 0 }, { 528, 256 }, { 272, 256 }, /* 6..11 */
                                { 64, 256 }, { 64, 320 }, { 0, 320 }, { 128, 0 }, { 128, 256 },              /* 12..16 */
                                { 192, 0 }, { 192, 256 } };                                                  /* 17, 18 */
    p = lump("VERTEXES", 19 * 4);
    for (int i = 0; i < 19; i++) { w16(p + i * 4, V[i][0]); w16(p + i * 4 + 2, V[i][1]); }
    /* sides: 0 A wall, 1 A towards B (upper WALL), 2 B towards A, 3 B wall, 4 B towards C, 5 C towards B (upper), 6 C wall,
       7 A towards D (upper), 8 D towards A, 9 D wall, 10 A both sides of the teleport line, 11 C under the step (empty) */
    static const char *SD[][4] = { { "-", "-", "WALL", "0" }, { "WALL", "-", "-", "0" }, { "-", "-", "-", "1" },
                                   { "-", "-", "WALL", "1" }, { "-", "-", "-", "1" }, { "WALL", "-", "-", "2" },
                                   { "-", "-", "WALL", "2" }, { "WALL", "-", "-", "0" }, { "-", "-", "-", "3" },
                                   { "-", "-", "WALL", "3" }, { "-", "-", "-", "0" }, { "-", "-", "-", "2" } };
    p = lump("SIDEDEFS", 12 * 30);
    for (int i = 0; i < 12; i++) {
        unsigned char *s = p + i * 30;
        w16(s, i == 0 ? 3 : 0); w16(s + 2, i == 0 ? -2 : 0);
        wname(s + 4, SD[i][0]); wname(s + 12, SD[i][1]); wname(s + 20, SD[i][2]); w16(s + 28, atoi(SD[i][3]));
    }
    /* lines: v1, v2, flags, special, tag, right, left */
    static const int LD[][7] = {
        { 1, 0, 1, 0, 0, 0, -1 }, { 0, 5, 1, 0, 0, 0, -1 }, { 12, 4, 1, 0, 0, 0, -1 },        /* A: south, west, north (12..4) */
        { 2, 1, 1, 0, 0, 0, -1 }, { 4, 3, 1, 0, 0, 0, -1 },                                     /* A east, round the door */
        { 3, 2, 4, 1, 0, 1, 2 },                                                                /* A | B: the door, used from A */
        { 6, 2, 1, 0, 0, 3, -1 }, { 3, 7, 1, 0, 0, 3, -1 },                                     /* B sides */
        { 7, 6, 4, 0, 0, 4, 5 },                                                                /* B | C */
        { 9, 8, 1, 0, 0, 6, -1 }, { 10, 9, 1, 0, 0, 6, -1 }, { 11, 10, 1, 0, 0, 6, -1 },
        { 7, 11, 1, 0, 0, 6, -1 }, { 8, 6, 1, 0, 0, 6, -1 },                                    /* C */
        { 12, 5, 4, 0, 0, 8, 7 },                                                               /* D | A */
        { 13, 12, 1, 0, 0, 9, -1 }, { 14, 13, 1, 0, 0, 9, -1 }, { 5, 14, 1, 0, 0, 9, -1 },      /* D */
        { 15, 16, 4, 97, 7, 10, 10 },                                                           /* the teleport line in A */
        { 17, 18, 4, 2, 5, 10, 10 },                                                            /* W1: open door D (tag 5) */
    };
    int nld = (int)(sizeof(LD) / sizeof(LD[0]));
    p = lump("LINEDEFS", nld * 14);
    for (int i = 0; i < nld; i++) for (int k = 0; k < 7; k++) w16(p + i * 14 + k * 2, LD[i][k]);
    p = lump("SECTORS", 4 * 26);
    static const int SC[][5] = { { 0, 128, 160, 0, 0 }, { 0, 0, 255, 0, 0 }, { 0, 160, 96, 0, 7 }, { 0, 0, 255, 0, 5 } };
    for (int i = 0; i < 4; i++) {
        unsigned char *s = p + i * 26;
        w16(s, SC[i][0]); w16(s + 2, SC[i][1]);
        wname(s + 4, i == 2 ? "NUKAGE1" : "FLOOR"); wname(s + 12, i == 0 ? "F_SKY1" : "FLOOR");
        w16(s + 20, SC[i][2]); w16(s + 22, 0); w16(s + 24, SC[i][4]);
    }
    lump("SEGS", 0); lump("SSECTORS", 0); lump("NODES", 0); lump("REJECT", 0); lump("BLOCKMAP", 0);
    save_wad(path);
}

static int tex_code(const G3DWldMap *m, const char *path) {
    for (int i = 0; i < m->ntex; i++) if (!strcmp(m->tex[i].path, path)) return m->tex[i].code;
    return -1;
}

/* every map of a real WAD: converted, built and checked */
static void real_wad(const char *iwad, const char *pwad) {
    G3DWad *w = g3d_wad_open(iwad, pwad);
    if (!w) { printf("FAIL: cannot open %s\n", iwad); fails++; return; }
    int bad = 0, total = 0;
    for (int i = 0; i < g3d_wad_map_count(w); i++) {
        G3DWldMap *m = g3d_wad_map(w, g3d_wad_map_name(w, i), 0);
        if (!m) { printf("  %s: not converted\n", g3d_wad_map_name(w, i)); fails++; continue; }
        G3DWldPart *parts;
        int np = g3d_wld_geometry(m, NULL, NULL, &parts), tris = 0;
        for (int k = 0; k < np; k++) tris += parts[k].n / 3;
        g3d_wld_geometry_free(parts, np);
        G3DWldIssue *is;
        int ni = g3d_wld_check(m, &is);
        int nimg = 0, nmiss = 0;
        for (int k = 0; k < m->ntex; k++) {
            int iw, ih;
            unsigned char *img = g3d_wad_image(w, m->tex[k].path, &iw, &ih);
            if (img) nimg++; else { nmiss++; if (nmiss <= 3) printf("    no image: %s\n", m->tex[k].path); }
            free(img);
        }
        int movers = 0, zones = 0;
        const G3DWldLayer *l = &m->layer[0];
        for (int k = 0; k < l->nsector; k++) movers += l->sector[k].move != 0;
        for (int k = 0; k < l->nobj; k++) zones += l->obj[k].kind == G3D_WLD_OBJ_ZONE;
        float fx, fy, fz;
        int start = g3d_wld_flag(0, &fx, &fy, &fz);
        printf("  %-6s %5d walls %4d sectors %6d triangles %3d graphics (%d missing) %3d movers %3d zones, %d issues%s\n",
               g3d_wad_map_name(w, i), l->nwall, l->nsector, tris, m->ntex, nmiss, movers, zones, ni, start ? "" : " NO START");
        if (ni && is) for (int k = 0; k < ni && k < 3; k++) printf("    issue %d: %s\n", is[k].kind, is[k].text);
        {   /* its exits: to which map */
            char ex[256] = ""; int nex = 0;
            for (int k = 0; k < l->nobj; k++) {
                const G3DWldObject *o = &l->obj[k];
                if (o->kind != G3D_WLD_OBJ_ZONE || o->action != G3D_WLD_ZONE_EXIT) continue;
                nex++;
                if (!strstr(ex, o->path[0] ? o->path : "(end)") && strlen(ex) < 200) { strcat(ex, " "); strcat(ex, o->path[0] ? o->path : "(end)"); }
            }
            int locked[3] = { 0, 0, 0 }, keys = 0;              /* doors with a key (blue, yellow, red); the keys */
            for (int k = 0; k < l->nsector; k++) for (int c = 0; c < 3; c++) locked[c] += (l->sector[k].key >> c) & 1;
            for (int k = 0; k < l->nobj; k++) keys += !strncmp(l->obj[k].name, "llave_", 6);
            printf("    exits: %d ->%s; locked doors %d/%d/%d, keys %d\n", nex, ex, locked[0], locked[1], locked[2], keys);
            if ((locked[0] || locked[1] || locked[2]) && !keys) { printf("    locked doors but no keys\n"); bad++; }
        }
        free(is);
        if (!tris || !start) bad++;
        total++;
        g3d_wldmap_free(m);
    }
    printf("  %d maps, %d bad\n", total, bad);
    if (bad || !total) fails++;
    g3d_wad_close(w);
}

int main(void) {
    const char *wad = "test_wad.wad";
    make_wad(wad);
    G3DWad *w = g3d_wad_open(wad, NULL);
    CHECK(w != NULL);
    if (!w) return 1;
    CHECK(g3d_wad_map_count(w) == 1 && !strcmp(g3d_wad_map_name(w, 0), "MAP01") && !strcmp(g3d_wad_map_name(w, 1), ""));
    CHECK(g3d_wad_map(w, "MAP02", 0) == NULL);

    /* the graphics: a texture with its holes, a flat */
    int iw = 0, ih = 0;
    unsigned char *img = g3d_wad_image(w, "wad:T/WALL", &iw, &ih);
    CHECK(img && iw == 8 && ih == 8);
    if (img) {
        CHECK(img[(0 * 8 + 3) * 4 + 3] == 0 && img[(7 * 8 + 3) * 4 + 3] == 0);          /* holes */
        const unsigned char *px = img + (3 * 8 + 5) * 4;                                 /* row 3, column 5: colour 15 */
        CHECK(px[3] == 255 && px[0] == 15 && px[1] == 240 && px[2] == 7);
    }
    free(img);
    img = g3d_wad_image(w, "wad:F/NUKAGE1", &iw, &ih);
    CHECK(img && iw == 64 && ih == 64 && img[0] == 30 && img[3] == 255);
    free(img);
    CHECK(g3d_wad_image(w, "wad:T/NADA", &iw, &ih) == NULL && g3d_wad_image(w, "otro.png", &iw, &ih) == NULL);

    /* the map */
    const double s = 1.0 / 32.0;
    G3DWldMap *m = g3d_wad_map(w, "map01", 0);
    CHECK(m && m->nlayer == 1);
    if (!m) return 1;
    const G3DWldLayer *l = &m->layer[0];
    CHECK(l->nvert == 19 && NEAR(l->vert[1].x, -256 * s) && NEAR(l->vert[1].z, 0) && NEAR(l->vert[4].z, 256 * s));
    CHECK(l->nsector == 4 && l->nwall == 20);
    const G3DWldSector *A = &l->sector[0], *B = &l->sector[1], *C = &l->sector[2], *D = &l->sector[3];
    CHECK(A->ceil_tex == 0 && A->floor_tex == tex_code(m, "wad:F/FLOOR"));              /* the sky */
    CHECK(NEAR(A->ceil_h, 128 * s) && A->bright > 0.3f && A->bright < 1.0f);
    CHECK((B->move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_DOOR && NEAR(B->ceil_h, (128 - 4) * s) && NEAR(B->move_wait, 4));
    CHECK((D->move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_DOOR && NEAR(D->ceil_h, (128 - 4) * s) && D->tag == 5);
    CHECK(C->liquid == G3D_WLD_LIQUID_ACID && C->liquid_h > C->floor_h && C->liquid_h < 0 && C->tag == 7);
    CHECK(!B->liquid && !A->liquid && A->bright < C->bright + 1.0f && C->bright < A->bright);
    /* walls: the door's upper graphic hangs from the door; the left side has its own graphics */
    const G3DWldWall *dw = &l->wall[5];
    CHECK(dw->front == 0 && dw->back == 1 && dw->top == tex_code(m, "wad:T/WALL") && dw->btop == 0);
    CHECK(dw->flags & G3D_WLD_WALL_UPPER_LOW);
    CHECK(NEAR(l->wall[0].tex_x, 3) && NEAR(l->wall[0].tex_y, -2) && l->wall[0].mid == tex_code(m, "wad:T/WALL"));
    /* the step down into the nukage got its flat */
    const G3DWldWall *bc = &l->wall[8];
    CHECK(bc->front == 1 && bc->back == 2 && bc->bbot == tex_code(m, "wad:F/NUKAGE1"));
    /* flags: the start (1 and 0), the teleport destination (1000); objects: the lamp; zones: teleport, start tag 5 */
    float fx, fy, fz;
    int nfl = l->nflag, f0 = -1, f1 = -1, f1000 = -1;
    for (int i = 0; i < nfl; i++) {
        if (l->flag[i].number == 0) f0 = i;
        if (l->flag[i].number == 1) f1 = i;
        if (l->flag[i].number == 1000) f1000 = i;
    }
    CHECK(f0 >= 0 && f1 >= 0 && f1000 >= 0 && nfl == 3);
    if (f1000 >= 0) CHECK(NEAR(l->flag[f1000].x, -400 * s) && NEAR(l->flag[f1000].z, 128 * s));
    int light = 0, tele = -1, start = -1;
    for (int i = 0; i < l->nobj; i++) {
        const G3DWldObject *o = &l->obj[i];
        if (o->kind == G3D_WLD_OBJ_LIGHT) light++;
        if (o->kind == G3D_WLD_OBJ_ZONE && o->action == G3D_WLD_ZONE_TELEPORT) tele = i;
        if (o->kind == G3D_WLD_OBJ_ZONE && o->action == G3D_WLD_ZONE_START) start = i;
    }
    CHECK(light == 1 && l->nobj == 3);
    CHECK(tele >= 0 && l->obj[tele].target == 1000 && !(l->obj[tele].flags & G3D_WLD_OBJ_ONCE));
    CHECK(start >= 0 && l->obj[start].target == 5 && (l->obj[start].flags & G3D_WLD_OBJ_ONCE));
    if (tele >= 0) CHECK(NEAR(l->obj[tele].x, -128 * s) && NEAR(l->obj[tele].z, 128 * s) && NEAR(l->obj[tele].sx, 256 * s));
    CHECK(m->sky == tex_code(m, "wad:T/SKY1") || m->sky > 0);

    /* built: the queries see it as any .wld (the start on A's floor; a zone where the teleport line is) */
    G3DWldPart *parts;
    int np = g3d_wld_geometry(m, NULL, NULL, &parts);
    CHECK(np > 0);
    g3d_wld_geometry_free(parts, np);
    CHECK(g3d_wld_flag(1000, &fx, &fy, &fz) && NEAR(fy, -0.3));                          /* on C's sunken floor */
    CHECK(g3d_wld_flag(0, &fx, &fy, &fz) && NEAR(fy, 0) && NEAR(fx, -64 * s));
    CHECK(g3d_wld_zone_at((float)(-128 * s), 0.5f, (float)(100 * s), 0) == tele);
    CHECK(g3d_wld_zone_at((float)(-150 * s), 0.5f, (float)(100 * s), 0) == -1);

    /* saved with its graphics as PNG, and read back */
    CHECK(g3d_wad_export(w, "MAP01", 0, "test_wad_out.wld"));
    G3DWldMap *r = g3d_wldmap_load("test_wad_out.wld", 0);
    CHECK(r && r->layer[0].nwall == 20 && tex_code(r, "test_wad_out_tex/tex_WALL.png") > 0);
    FILE *pf = fopen("test_wad_out_tex/tex_WALL.png", "rb");
    unsigned char sig[24] = { 0 };
    CHECK(pf && fread(sig, 1, 24, pf) == 24 && sig[0] == 137 && !memcmp(sig + 1, "PNG", 3) && !memcmp(sig + 12, "IHDR", 4) &&
          sig[19] == 8 && sig[23] == 8);
    if (pf) fclose(pf);
    g3d_wldmap_free(r);
    g3d_wldmap_free(m);
    g3d_wad_close(w);
    remove(wad);

    const char *real = getenv("G3D_TEST_WAD");
    if (real && real[0]) real_wad(real, getenv("G3D_TEST_PWAD"));

    printf(fails ? "test_wad: %d FAILED\n" : "test_wad: OK\n", fails);
    return fails ? 1 : 0;
}
