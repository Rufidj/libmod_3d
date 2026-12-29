/* Build maps (libmod_3d_build): a small GRP made here (palette, tiles, a map) is read, its map becomes a .wld map with
   layers (heights, a ceiling door, a sloped floor, a parallax sky, the stretch of the walls, anchors, a switch and its
   activator, the start) and is saved with its graphics as PNG. With G3D_TEST_BUILD=<grp or folder> it also converts
   every map of the real game and checks the result. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "libmod_3d_build.h"
#include "libmod_3d_wld.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

static void w16(unsigned char *b, int v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); }
static void w32(unsigned char *b, int v) { w16(b, v); w16(b + 2, v >> 16); }

/* ---- the files of the GRP ---- */
typedef struct { char name[12]; unsigned char *d; int n; } GFile;
static GFile gf[8]; static int ngf;
static unsigned char *gfile(const char *name, int n) {
    GFile *f = &gf[ngf++];
    memset(f->name, 0, 12); memcpy(f->name, name, strlen(name));
    f->d = (unsigned char *)calloc(1, (size_t)n); f->n = n;
    return f->d;
}
static void save_grp(const char *path) {
    FILE *f = fopen(path, "wb");
    unsigned char h[16]; memcpy(h, "KenSilverman", 12); w32(h + 12, ngf);
    fwrite(h, 1, 16, f);
    for (int i = 0; i < ngf; i++) { unsigned char e[16]; memcpy(e, gf[i].name, 12); w32(e + 12, gf[i].n); fwrite(e, 1, 16, f); }
    for (int i = 0; i < ngf; i++) { fwrite(gf[i].d, 1, (size_t)gf[i].n, f); free(gf[i].d); }
    fclose(f);
    ngf = 0;
}

/* The map (Build units, y to the south, z down):
     sector 0, a room 0..2048 x 0..2048, floor 0, ceiling -16384 (3.2 m); its wall at x = 2048 opens to
     sector 1, a ceiling door (lotag 20) 2048..2112 x 768..1280, shut (ceiling = floor), with an activator (lotag 5);
     sector 2, a room 2112..4160 x 0..2048 with a parallax ceiling (tile 2) and a floor sloping up to the south
     (heinum -512 on its first wall, along x: 0.8 m higher at y = 2048).
   The wall of room 0 at y = 2048 is a switch (tile 162, lotag 5). The start is at (1024, 1024). */
typedef struct { int x, y, p2, nw, ns, cstat, pic, xr, yr, lotag; } TW;
static void make_grp(const char *path) {
    unsigned char *p = gfile("PALETTE.DAT", 768 + 2);
    for (int i = 0; i < 256; i++) { p[i * 3] = (unsigned char)(i % 64); p[i * 3 + 1] = (unsigned char)((i / 4) % 64); p[i * 3 + 2] = 63; }
    /* tiles 0..2: 4x4, 8x8 (colour x * 8 + y, 255 at 0,0), 2x2 */
    int sz[3][2] = { { 4, 4 }, { 8, 8 }, { 2, 2 } }, px = 0;
    for (int i = 0; i < 3; i++) px += sz[i][0] * sz[i][1];
    p = gfile("TILES000.ART", 16 + 3 * 8 + px);
    w32(p, 1); w32(p + 4, 3); w32(p + 8, 0); w32(p + 12, 2);
    for (int i = 0; i < 3; i++) { w16(p + 16 + i * 2, sz[i][0]); w16(p + 16 + 6 + i * 2, sz[i][1]); }
    unsigned char *d = p + 16 + 24;
    for (int i = 0; i < 16; i++) *d++ = 3;
    for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) *d++ = (unsigned char)(x == 0 && y == 0 ? 255 : x * 8 + y);
    for (int i = 0; i < 4; i++) *d++ = 7;

    TW W[16] = {
        { 0, 0, 1, -1, -1, 0, 0, 8, 16, 0 }, { 2048, 0, 2, -1, -1, 0, 0, 8, 8, 0 },
        { 2048, 768, 3, 9, 1, 0, 0, 8, 8, 0 }, { 2048, 1280, 4, -1, -1, 0, 0, 8, 8, 0 },
        { 2048, 2048, 5, -1, -1, 0, 162, 8, 8, 5 }, { 0, 2048, 0, -1, -1, 4, 0, 8, 8, 0 },
        { 2048, 768, 7, -1, -1, 0, 1, 8, 8, 0 }, { 2112, 768, 8, 14, 2, 0, 1, 8, 8, 0 },
        { 2112, 1280, 9, -1, -1, 0, 1, 8, 8, 0 }, { 2048, 1280, 6, 2, 0, 0, 1, 8, 8, 0 },
        { 2112, 0, 11, -1, -1, 0, 0, 8, 8, 0 }, { 4160, 0, 12, -1, -1, 0, 0, 8, 8, 0 },
        { 4160, 2048, 13, -1, -1, 0, 0, 8, 8, 0 }, { 2112, 2048, 14, -1, -1, 0, 0, 8, 8, 0 },
        { 2112, 1280, 15, 7, 1, 0, 0, 8, 8, 0 }, { 2112, 768, 10, -1, -1, 0, 0, 8, 8, 0 },
    };
    int ns = 3, nw = 16, nspr = 3;
    p = gfile("TEST.MAP", 22 + 2 + ns * 40 + 2 + nw * 32 + 2 + nspr * 44);
    w32(p, 7); w32(p + 4, 1024); w32(p + 8, 1024); w32(p + 12, 0); w16(p + 16, 512); w16(p + 18, 0);
    long o = 20;
    w16(p + o, ns); o += 2;
    struct { int wp, wn, cz, fz, cst, fst, cpic, che, fpic, fhe, lotag; } S[3] = {
        { 0, 6, -16384, 0, 0, 0, 0, 0, 0, 0, 0 }, { 6, 4, 0, 0, 0, 0, 0, 0, 0, 0, 20 }, { 10, 6, -16384, 0, 1, 2, 2, 0, 0, -512, 0 } };
    for (int i = 0; i < ns; i++, o += 40) {
        unsigned char *r = p + o;
        w16(r, S[i].wp); w16(r + 2, S[i].wn); w32(r + 4, S[i].cz); w32(r + 8, S[i].fz); w16(r + 12, S[i].cst); w16(r + 14, S[i].fst);
        w16(r + 16, S[i].cpic); w16(r + 18, S[i].che); w16(r + 24, S[i].fpic); w16(r + 26, S[i].fhe); w16(r + 34, S[i].lotag);
    }
    w16(p + o, nw); o += 2;
    for (int i = 0; i < nw; i++, o += 32) {
        unsigned char *r = p + o;
        w32(r, W[i].x); w32(r + 4, W[i].y); w16(r + 8, W[i].p2); w16(r + 10, W[i].nw); w16(r + 12, W[i].ns); w16(r + 14, W[i].cstat);
        w16(r + 16, W[i].pic); w16(r + 18, 0); r[22] = (unsigned char)W[i].xr; r[23] = (unsigned char)W[i].yr; w16(r + 26, W[i].lotag);
    }
    w16(p + o, nspr); o += 2;
    {   /* the activator of the door */
        unsigned char *r = p + o;
        w32(r, 2080); w32(r + 4, 1024); w32(r + 8, 0); w16(r + 14, 2); w16(r + 24, 1); w16(r + 38, 5);
        /* two transporters in the air (effector 7, hitag 9), 1.6 m up: in room 0 and in room 2 */
        r += 44; w32(r, 512); w32(r + 4, 512); w32(r + 8, -8192); w16(r + 14, 1); w16(r + 24, 0); w16(r + 38, 7); w16(r + 40, 9);
        r += 44; w32(r, 3000); w32(r + 4, 512); w32(r + 8, -8192); w16(r + 14, 1); w16(r + 24, 2); w16(r + 38, 7); w16(r + 40, 9);
    }
    save_grp(path);
}

/* every map of the real game: converted, built and checked */
static void real_build(const char *data) {
    G3DBuild *b = g3d_build_open(data);
    if (!b) { printf("FAIL: cannot open %s\n", data); fails++; return; }
    int bad = 0, total = 0;
    for (int i = 0; i < g3d_build_map_count(b); i++) {
        G3DWldMap *m = g3d_build_map(b, g3d_build_map_name(b, i), 0);
        if (!m) { printf("  %s: not converted\n", g3d_build_map_name(b, i)); fails++; continue; }
        G3DWldPart *parts;
        int np = g3d_wld_geometry(m, NULL, NULL, &parts), tris = 0;
        for (int k = 0; k < np; k++) tris += parts[k].n / 3;
        g3d_wld_geometry_free(parts, np);
        G3DWldIssue *is;
        int ni = g3d_wld_check(m, &is);
        int nmiss = 0;
        for (int k = 0; k < m->ntex; k++) {
            int iw, ih;
            unsigned char *img = g3d_build_image(b, m->tex[k].path, &iw, &ih);
            if (!img) nmiss++;
            free(img);
        }
        int movers = 0, zones = 0, slopes = 0, sw = 0;
        const G3DWldLayer *l = &m->layer[0];
        for (int k = 0; k < l->nsector; k++) { movers += l->sector[k].move != 0; slopes += l->sector[k].slope != 0; }
        for (int k = 0; k < l->nwall; k++) sw += (l->wall[k].flags & G3D_WLD_WALL_SWITCH) != 0;
        for (int k = 0; k < l->nobj; k++) zones += l->obj[k].kind == G3D_WLD_OBJ_ZONE;
        float fx, fy, fz;
        int start = g3d_wld_flag(0, &fx, &fy, &fz);
        printf("  %-6s %5d walls %4d sectors %6d triangles %3d graphics (%d missing) %3d movers %3d ramps %3d switches %3d zones, %d layers, %d issues%s\n",
               g3d_build_map_name(b, i), l->nwall, l->nsector, tris, m->ntex, nmiss, movers, slopes, sw, zones, m->nlayer, ni, start ? "" : " NO START");
        if (ni && is) for (int k = 0; k < ni && k < 3; k++) printf("    issue %d: %s\n", is[k].kind, is[k].text);
        free(is);
        {   /* its exits (in every layer): to which map */
            int nex = 0; const char *to = "";
            for (int li = 0; li < m->nlayer; li++)
                for (int k = 0; k < m->layer[li].nobj; k++) {
                    const G3DWldObject *o = &m->layer[li].obj[k];
                    if (o->kind == G3D_WLD_OBJ_ZONE && o->action == G3D_WLD_ZONE_EXIT) { nex++; to = o->path; }
                }
            int locked = 0, keys = 0;
            for (int li = 0; li < m->nlayer; li++) {
                for (int k = 0; k < m->layer[li].nsector; k++) locked += m->layer[li].sector[k].key != 0;
                for (int k = 0; k < m->layer[li].nobj; k++) keys += !strncmp(m->layer[li].obj[k].name, "llave_", 6);
            }
            printf("    exits: %d -> %s; locked doors %d, keys %d\n", nex, to[0] ? to : "(none named)", locked, keys);
        }
        if (!tris || !start) bad++;
        total++;
        g3d_wldmap_free(m);
    }
    printf("  %d maps, %d bad\n", total, bad);
    if (bad || !total) fails++;
    g3d_build_close(b);
}

static int tex_code(const G3DWldMap *m, const char *path) {
    for (int i = 0; i < m->ntex; i++) if (!strcmp(m->tex[i].path, path)) return m->tex[i].code;
    return -1;
}

int main(void) {
    const char *grp = "test_build.grp";
    make_grp(grp);
    G3DBuild *b = g3d_build_open(grp);
    CHECK(b != NULL);
    if (!b) return 1;
    CHECK(g3d_build_map_count(b) == 1 && !strcmp(g3d_build_map_name(b, 0), "TEST") && !strcmp(g3d_build_map_name(b, 1), ""));
    CHECK(g3d_build_map(b, "NADA", 0) == NULL);

    /* a tile: its columns, its palette (6 bits to 8), colour 255 transparent */
    int iw, ih;
    unsigned char *img = g3d_build_image(b, "art:1", &iw, &ih);
    CHECK(img && iw == 8 && ih == 8);
    if (img) {
        CHECK(img[3] == 0);                                     /* (0, 0): colour 255 */
        const unsigned char *q = img + (0 * 8 + 1) * 4;         /* (1, 0): colour 8 */
        CHECK(q[0] == 8 * 255 / 63 && q[1] == 2 * 255 / 63 && q[2] == 255 && q[3] == 255);
        q = img + (3 * 8 + 0) * 4;                              /* (0, 3): colour 3 */
        CHECK(q[0] == 3 * 255 / 63);
        free(img);
    }
    CHECK(g3d_build_image(b, "art:9", &iw, &ih) == NULL && g3d_build_image(b, "otro.png", &iw, &ih) == NULL);

    G3DWldMap *m = g3d_build_map(b, "test", 0);
    CHECK(m && m->nlayer == 1);
    if (!m) return 1;
    const double s = 1.0 / 320.0;
    const G3DWldLayer *l = &m->layer[0];
    CHECK(NEAR(m->texel, 0.05));
    CHECK(l->nsector == 3 && l->nwall == 14 && l->nvert == 16);   /* the two two-sided walls once each */
    /* the plan turned half round: (x, y) -> (-x, -y) */
    CHECK(NEAR(l->vert[1].x, -2048 * s) && NEAR(l->vert[5].z, -2048 * s));
    const G3DWldSector *r0 = &l->sector[0], *dr = &l->sector[1], *r2 = &l->sector[2];
    CHECK(NEAR(r0->floor_h, 0) && NEAR(r0->ceil_h, 3.2) && r0->ceil_tex > 0 && r0->move == 0);
    /* the door: shut, it opens up to the ceilings around it; its activator gives it its channel */
    CHECK(dr->move == G3D_WLD_MOVE_DOOR && NEAR(dr->ceil_h, 3.2) && NEAR(dr->floor_h, 0) && dr->tag == 5);
    /* the slope: up to the south (-z on the engine's plan), 0.8 m over the room */
    CHECK(r2->slope == G3D_WLD_SLOPE_FLOOR && NEAR(r2->floor_h, 0) && NEAR(r2->floor_to, 0.8) && NEAR(fabs(r2->slope_dir), 180));
    CHECK(r2->ceil_tex == 0 && m->sky == tex_code(m, "art:2") && m->sky > 0);
    /* walls: the stretch, the anchors, the switch */
    int wN = -1, wD = -1, wS = -1, wW = -1;
    for (int i = 0; i < l->nwall; i++) {
        const G3DWldWall *w = &l->wall[i];
        if (w->v0 == 0) wN = i;
        if (w->v0 == 2 || w->v0 == 9) wD = i;
        if (w->v0 == 4) wS = i;
        if (w->v0 == 5) wW = i;
    }
    CHECK(wN >= 0 && NEAR(l->wall[wN].scale_x, 0.5) && NEAR(l->wall[wN].scale_y, 2) && l->wall[wN].back == -1 && l->wall[wN].mid > 0);
    CHECK(wD >= 0 && l->wall[wD].front == 0 && l->wall[wD].back == 1 && (l->wall[wD].flags & G3D_WLD_WALL_UPPER_LOW) &&
          l->wall[wD].top == tex_code(m, "art:0") && l->wall[wD].btop == tex_code(m, "art:1"));
    CHECK(wS >= 0 && (l->wall[wS].flags & G3D_WLD_WALL_SWITCH) && l->wall[wS].tag == 5);
    CHECK(wW >= 0 && (l->wall[wW].flags & G3D_WLD_WALL_MID_FLOOR));
    /* the transporters: a zone at their height (from 1.2 m under them) to a flag where the other one is */
    int tele = -1, nt = 0;
    for (int i = 0; i < l->nobj; i++)
        if (l->obj[i].kind == G3D_WLD_OBJ_ZONE && l->obj[i].action == G3D_WLD_ZONE_TELEPORT) { nt++; if (NEAR(l->obj[i].x, -1024 * s)) tele = i; }
    CHECK(nt == 2 && tele >= 0);
    if (tele >= 0) CHECK(NEAR(l->obj[tele].y, 0.4) && NEAR(l->obj[tele].sy, 2.4) && l->obj[tele].target >= 2000);

    /* built: the queries see it as any .wld */
    G3DWldPart *parts;
    int np = g3d_wld_geometry(m, NULL, NULL, &parts);
    CHECK(np > 0);
    g3d_wld_geometry_free(parts, np);
    float fx, fy, fz;
    CHECK(g3d_wld_flag(0, &fx, &fy, &fz) && NEAR(fx, -1024 * s) && NEAR(fz, -1024 * s) && NEAR(fy, 0));
    CHECK(fabs(g3d_wld_floor_at((float)(-3136 * s), 2.0f, (float)(-1536 * s)) - 0.6f) < 0.01f);
    if (tele >= 0) {                                            /* the zone of room 0 leads to where the one of room 2 is */
        CHECK(g3d_wld_flag(l->obj[tele].target, &fx, &fy, &fz) && NEAR(fx, -3000 * s) && NEAR(fz, -512 * s));
        CHECK(g3d_wld_zone_at((float)(-600 * s), 1.0f, (float)(-600 * s), 0) == tele);
        CHECK(g3d_wld_zone_at((float)(-600 * s), 0.2f, (float)(-600 * s), 0) == -1);   /* under it: walking in the room */
    }
    G3DWldIssue *is;
    int ni = g3d_wld_check(m, &is);
    CHECK(ni == 0);
    free(is);

    /* saved with its graphics as PNG, and read back (the stretch too) */
    CHECK(g3d_build_export(b, "TEST", 0, "test_build_out.wld"));
    G3DWldMap *rm = g3d_wldmap_load("test_build_out.wld", 0);
    CHECK(rm && rm->layer[0].nwall == 14 && tex_code(rm, "test_build_out_tex/tile0001.png") > 0);
    if (rm && wN >= 0) CHECK(NEAR(rm->layer[0].wall[wN].scale_x, 0.5) && NEAR(rm->layer[0].wall[wN].scale_y, 2));
    FILE *pf = fopen("test_build_out_tex/tile0001.png", "rb");
    unsigned char sig[8] = { 0 };
    CHECK(pf && fread(sig, 1, 8, pf) == 8 && sig[0] == 137 && !memcmp(sig + 1, "PNG", 3));
    if (pf) fclose(pf);
    g3d_wldmap_free(rm);
    g3d_wldmap_free(m);
    g3d_build_close(b);
    remove(grp);

    const char *real = getenv("G3D_TEST_BUILD");
    if (real && real[0]) real_build(real);

    printf(fails ? "test_build: %d FAILED\n" : "test_build: OK\n", fails);
    return fails ? 1 : 0;
}
