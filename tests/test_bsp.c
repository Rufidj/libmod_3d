/* Quake maps (libmod_3d_bsp): a small BSP made here, inside a PAK with a palette, is read: its faces by texture (a
   floor, a pool of water as a liquid), their positions, normals and texture coordinates in the engine's space, its
   entities (the start, a light), the image of a texture with the palette, and what moves: a door that goes up, a
   platform resting down, a trigger and a second door that touches the first (they open together). And a .map (the
   source of a map, Valve's format): its brushes cut into faces, those that touch hidden, water that does not hide the
   floor, a door. With G3D_TEST_MAP=<folder> it reads every .map of the folder and of its folders. With G3D_TEST_BSP=<folder, .pak or .bsp>
   it also reads every map of the real game and checks the result. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <dirent.h>
#include "libmod_3d_bsp.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

static void w16(unsigned char *b, int v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); }
static void w32(unsigned char *b, int v) { w16(b, v); w16(b + 2, v >> 16); }
static void wf(unsigned char *b, float f) { uint32_t u; memcpy(&u, &f, 4); w32(b, (int)u); }

static unsigned char bsp[4096]; static int nbsp;
static unsigned char *lump(int i, int len) {          /* lump i of the BSP, appended at the end */
    unsigned char *p = bsp + nbsp;
    w32(bsp + 4 + i * 8, nbsp); w32(bsp + 8 + i * 8, len);
    nbsp += (len + 3) & ~3;
    return p;
}

static void make_pak(const char *path) {
    memset(bsp, 0, sizeof(bsp));
    w32(bsp, 29); nbsp = 4 + 15 * 8;
    const char *ent = "{ \"classname\" \"worldspawn\" }\n{ \"classname\" \"info_player_start\" \"origin\" \"32 24 40\" \"angle\" \"90\" }\n"
                      "{ \"classname\" \"light\" \"origin\" \"0 0 100\" \"light\" \"200\" \"_color\" \"1 0.5 0.5\" }\n"
                      "{ \"classname\" \"func_door\" \"model\" \"*1\" \"angle\" \"-1\" \"targetname\" \"d\" }\n"
                      "{ \"classname\" \"func_plat\" \"model\" \"*2\" \"speed\" \"64\" }\n"
                      "{ \"classname\" \"trigger_once\" \"model\" \"*3\" \"target\" \"d\" }\n"
                      "{ \"classname\" \"func_door\" \"model\" \"*4\" \"angle\" \"0\" \"wait\" \"-1\" }\n";
    memcpy(lump(0, (int)strlen(ent) + 1), ent, strlen(ent) + 1);
    unsigned char *p = lump(1, 40);                         /* planes: z = 0 and z = -16, up */
    wf(p + 8, 1); wf(p + 20 + 8, 1); wf(p + 20 + 12, -16);
    p = lump(2, 4 + 8 + 2 * (40 + 16));                     /* textures: "floor" and "*water", 4 x 4 */
    w32(p, 2); w32(p + 4, 12); w32(p + 8, 12 + 56);
    for (int t = 0; t < 2; t++) {
        unsigned char *mt = p + 12 + t * 56;
        strcpy((char *)mt, t ? "*water" : "floor");
        w32(mt + 16, 4); w32(mt + 20, 4); w32(mt + 24, 40); w32(mt + 28, 40); w32(mt + 32, 40); w32(mt + 36, 40);
        for (int k = 0; k < 16; k++) mt[40 + k] = (unsigned char)(t ? 200 : 10 + k);
    }
    p = lump(3, 12 * 12);                                   /* vertices: the floor square, the water square, a wall */
    int V[12][3] = { { 0, 0, 0 }, { 64, 0, 0 }, { 64, 64, 0 }, { 0, 64, 0 }, { 64, 0, -16 }, { 128, 0, -16 }, { 128, 64, -16 }, { 64, 64, -16 },
                     { 0, 0, 0 }, { 64, 0, 0 }, { 64, 0, 64 }, { 0, 0, 64 } };
    for (int i = 0; i < 12; i++) for (int k = 0; k < 3; k++) wf(p + i * 12 + k * 4, (float)V[i][k]);
    p = lump(6, 2 * 40);                                    /* texinfo: s = x, t = y */
    for (int t = 0; t < 2; t++) { wf(p + t * 40, 1); wf(p + t * 40 + 16 + 4, 1); w32(p + t * 40 + 32, t); }
    p = lump(7, 3 * 20);                                    /* faces: the wall is the brushes' (all four) */
    for (int t = 0; t < 3; t++) { w16(p + t * 20, t & 1); w16(p + t * 20 + 2, 0); w32(p + t * 20 + 4, t * 4); w16(p + t * 20 + 8, 4); w16(p + t * 20 + 10, t & 1); w32(p + t * 20 + 16, -1); }
    p = lump(12, 13 * 4);                                   /* edges: 0 unused, then the two squares and the wall */
    int E[13][2] = { { 0, 0 }, { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 }, { 8, 9 }, { 9, 10 }, { 10, 11 }, { 11, 8 } };
    for (int i = 0; i < 13; i++) { w16(p + i * 4, E[i][0]); w16(p + i * 4 + 2, E[i][1]); }
    p = lump(13, 12 * 4);
    for (int i = 0; i < 12; i++) w32(p + i * 4, i + 1);
    p = lump(14, 5 * 64);                                   /* the world: both faces; brushes 1 - 4: the wall */
    w32(p + 56, 0); w32(p + 60, 2);
    for (int k = 1; k < 5; k++) { w32(p + k * 64 + 56, 2); w32(p + k * 64 + 60, 1); }

    unsigned char pal[768];
    for (int i = 0; i < 256; i++) { pal[i * 3] = (unsigned char)i; pal[i * 3 + 1] = (unsigned char)(255 - i); pal[i * 3 + 2] = 9; }
    FILE *f = fopen(path, "wb");
    unsigned char h[12]; memcpy(h, "PACK", 4);
    int dir = 12 + 768 + nbsp;
    w32(h + 4, dir); w32(h + 8, 2 * 64);
    fwrite(h, 1, 12, f); fwrite(pal, 1, 768, f); fwrite(bsp, 1, (size_t)nbsp, f);
    unsigned char e[64];
    memset(e, 0, 64); strcpy((char *)e, "gfx/palette.lmp"); w32(e + 56, 12); w32(e + 60, 768); fwrite(e, 1, 64, f);
    memset(e, 0, 64); strcpy((char *)e, "maps/test.bsp"); w32(e + 56, 12 + 768); w32(e + 60, nbsp); fwrite(e, 1, 64, f);
    fclose(f);
}

/* a box brush in Valve's format */
static void box(FILE *f, int x0, int y0, int z0, int x1, int y1, int z1, const char *t) {
    const char *uv = "[ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1";
    fprintf(f, "{\n");
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x1, y1, z0, x1, y0, z0, x1, y0, z1, t, uv);
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x0, y0, z1, x0, y0, z0, x0, y1, z0, t, uv);
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x0, y1, z1, x0, y1, z0, x1, y1, z0, t, uv);
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x1, y0, z0, x0, y0, z0, x0, y0, z1, t, uv);
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x1, y0, z1, x0, y0, z1, x0, y1, z1, t, uv);
    fprintf(f, "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s %s\n", x0, y1, z0, x0, y0, z0, x1, y0, z0, t, uv);
    fprintf(f, "}\n");
}
static void test_map(void) {
    const char *path = "test_bsp.map";
    FILE *f = fopen(path, "w");
    fprintf(f, "// a test\n{\n\"classname\" \"worldspawn\"\n\"mapversion\" \"220\"\n");
    box(f, 0, 0, 0, 64, 64, 64, "CRETE1");           /* two that touch at x = 64 */
    box(f, 64, 0, 0, 128, 64, 64, "CRETE2");
    box(f, 0, 0, 64, 64, 64, 96, "!WATER");           /* water on the first: its top stays */
    box(f, 0, 0, -64, 64, 64, 0, "CLIP");             /* clip: hides nothing, is not drawn */
    fprintf(f, "}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"32 32 100\"\n\"angles\" \"0 90 0\"\n}\n");
    fprintf(f, "{\n\"classname\" \"func_door\"\n\"angle\" \"-1\"\n\"lip\" \"0\"\n");
    box(f, 200, 0, 0, 216, 64, 128, "DOOR");
    fprintf(f, "}\n{\n\"classname\" \"trigger_once\"\n");
    box(f, 300, 0, 0, 340, 40, 40, "AAATRIGGER");
    fprintf(f, "}\n{\n\"classname\" \"func_door_rotating\"\n\"spawnflags\" \"2\"\n");   /* turns the other way */
    box(f, 400, 0, 0, 464, 8, 96, "DOOR");
    box(f, 400, 0, 0, 408, 8, 8, "ORIGIN");           /* its axis: not drawn, not its box */
    fprintf(f, "}\n{\n\"classname\" \"trigger_changelevel\"\n\"map\" \"next\"\n\"landmark\" \"lm\"\n");
    box(f, 500, 0, 0, 508, 64, 96, "AAATRIGGER");
    fprintf(f, "}\n{\n\"classname\" \"func_water\"\n\"skin\" \"-5\"\n");   /* lava, by its skin */
    box(f, 600, 0, 0, 664, 64, 32, "!WATERBLUE");
    fprintf(f, "}\n{\n\"classname\" \"func_wall\"\n\"rendermode\" \"2\"\n\"renderamt\" \"100\"\n");   /* glass */
    box(f, 700, 0, 0, 708, 64, 64, "GLASS");
    fprintf(f, "}\n{\n\"classname\" \"func_tracktrain\"\n\"target\" \"p1\"\n\"speed\" \"300\"\n\"height\" \"8\"\n");
    box(f, 800, 0, 0, 900, 40, 40, "TRAIN");
    box(f, 840, 16, 0, 856, 32, 16, "ORIGIN");          /* its origin: (848, 24, 8) */
    fprintf(f, "}\n{\n\"classname\" \"path_track\"\n\"targetname\" \"p1\"\n\"target\" \"p2\"\n\"origin\" \"1000 0 0\"\n}\n");
    fprintf(f, "{\n\"classname\" \"path_track\"\n\"targetname\" \"p2\"\n\"origin\" \"1000 400 0\"\n}\n");
    fclose(f);
    G3DBspMap *m = g3d_qmap(NULL, path, 0);
    remove(path);
    CHECK(m != NULL);
    if (!m) return;
    const double s = 1.0 / 40.0;
    CHECK(NEAR(m->scale, s) && NEAR(m->feet, 36 * s) && m->nent == 11);
    int solid = 0, water = 0, door = 0, glass = 0;
    for (int i = 0; i < m->npart; i++) {
        const G3DBspPart *p = &m->part[i];
        if (p->alpha > 0) { glass += p->n / 6; CHECK(NEAR(p->alpha, 100 / 255.0) && p->mover < 0); }
        else if (p->mover >= 0) door += p->n / 6;
        else if (p->kind == G3D_BSP_LIQUID) water += p->n / 6;
        else solid += p->n / 6;
        if (p->mover < 0 && p->kind == G3D_BSP_SOLID && !strcmp(m->texname[p->tex], "crete1"))
            for (int k = 0; k < p->n; k++) {                      /* u = x / 64 (the size without its .wad) */
                const G3DVertex *v = &p->v[k];
                CHECK(NEAR(v->texcoord[0], -v->position[0] / s / 64.0));
            }
    }
    /* 12 faces less the two that touch; the top of the first under the water stays; the water: 6 less its bottom?
       no: the water's bottom is on a solid face facing it: it goes. The door: 6 */
    CHECK(solid == 10);
    CHECK(water == 11);                                      /* and the func_water's 6 */
    /* where the liquids are: the water over the first box, the lava of the func_water */
    CHECK(g3d_bsp_map_liquid(m, -32 * s, 80 * s, 32 * s) == G3D_BSP_WATER);
    CHECK(g3d_bsp_map_liquid(m, -32 * s, 40 * s, 32 * s) == 0 && g3d_bsp_map_liquid(m, -32 * s, 100 * s, 32 * s) == 0);
    CHECK(g3d_bsp_map_liquid(m, -632 * s, 16 * s, 32 * s) == G3D_BSP_LAVA && g3d_bsp_map_liquid(m, -700 * s, 16 * s, 32 * s) == 0);
    CHECK(door == 18);                                       /* both doors and the train: 6 faces each */
    CHECK(glass == 6);                                       /* the glass: on its own, see-through */
    CHECK(m->nmov == 5 && m->mov[0].kind == G3D_BSP_DOOR && m->mov[1].kind == G3D_BSP_TRIGGER && m->mov[3].kind == G3D_BSP_CHANGE);
    if (m->nmov == 5) {                                       /* the train: round its origin brush */
        const G3DBspMover *t = &m->mov[4];
        CHECK(t->kind == G3D_BSP_TRACKTRAIN && NEAR(t->speed, 300 * s));
        CHECK(NEAR(t->base[0], -848 * s) && NEAR(t->base[1], 8 * s) && NEAR(t->base[2], 24 * s));
    }
    if (m->nmov >= 4) {
        const G3DBspMover *r = &m->mov[2];
        CHECK(r->kind == G3D_BSP_ROTATE && NEAR(r->seg[0][0], -90) && NEAR(r->speed, 100));
        CHECK(NEAR(r->base[0], -404 * s) && NEAR(r->base[1], 4 * s) && NEAR(r->base[2], 4 * s));
        CHECK(NEAR(r->mn[0], -464 * s) && NEAR(r->mx[0], -400 * s) && NEAR(r->mx[1], 96 * s));
    }
    if (m->nmov == 2) CHECK(NEAR(m->mov[0].seg[0][1], 128 * s) && NEAR(m->mov[0].mn[0], -216 * s));
    CHECK(NEAR(m->ent[1].pos[1], 100 * s) && fabs(m->ent[1].yaw) < 0.01);   /* "angles": its yaw */
    g3d_bsp_map_free(m);
}

/* the liquids the map draws are where it says it has liquid: just under (or over) the middle of a face */
static void liquid_probe(const G3DBspMap *m, const G3DBsp *b, const char *nm, int *found, int *total) {
    for (int k = 0; k < m->npart; k++) {
        const G3DBspPart *p = &m->part[k];
        if (p->kind != G3D_BSP_LIQUID || p->mover >= 0) continue;
        int f0 = *found, t0 = *total;
        for (int t = 0; t + 2 < p->n; t += 3) {                 /* each of its triangles */
            const G3DVertex *v = &p->v[t];
            float c[3];
            for (int a = 0; a < 3; a++) c[a] = (v[0].position[a] + v[1].position[a] + v[2].position[a]) / 3.0f;
            int in = 0;
            for (int sg = -1; sg <= 1 && !in; sg += 2)
                in = g3d_bsp_map_liquid(m, c[0] + sg * 0.02f * v->normal[0], c[1] + sg * 0.02f * v->normal[1], c[2] + sg * 0.02f * v->normal[2]) != 0;
            *found += in; (*total)++;
        }
        if (getenv("G3D_TEST_LIQ") && *found - f0 < *total - t0) {
            char tn[16] = ""; int w, h;
            if (b) free(g3d_bsp_image(b, nm, p->tex, &w, &h, tn));
            printf("    %s: %s%s: liquid under %d of %d triangles\n", nm ? nm : "", m->texname ? m->texname[p->tex] : "", tn, *found - f0, *total - t0);
        }
    }
}

static int real_maps(const char *dir, int depth, int *bad) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int total = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char full[2048]; snprintf(full, sizeof(full), "%.1500s/%.255s", dir, de->d_name);
        size_t l = strlen(de->d_name);
        if (l > 4 && !strcmp(de->d_name + l - 4, ".map")) {
            G3DBspMap *m = g3d_qmap(NULL, full, 0);
            int tris = 0;
            if (m) for (int k = 0; k < m->npart; k++) tris += m->part[k].n / 3;
            printf("  %-40s %7d triangles %3d textures %4d entities %3d movers\n", de->d_name, tris, m ? m->ntex : 0, m ? m->nent : 0, m ? m->nmov : 0);
            if (!m || !tris) (*bad)++;
            if (m) { int lf = 0, lt = 0; liquid_probe(m, NULL, NULL, &lf, &lt); if (lf * 10 < lt * 9) printf("  %s: liquid under %d of %d liquid triangles (a func_wall's water is a wall)\n", de->d_name, lf, lt); }
            g3d_bsp_map_free(m);
            total++;
        } else if (depth < 2) total += real_maps(full, depth + 1, bad);
    }
    closedir(d);
    return total;
}

static void real_bsp(const char *data) {
    G3DBsp *b = g3d_bsp_open(data);
    if (!b) { printf("FAIL: cannot open %s\n", data); fails++; return; }
    if (!g3d_bsp_has_palette(b)) printf("  (no palette)\n");
    int bad = 0, total = 0, all_lf = 0, all_lt = 0, all_lit = 0, all_ltri = 0;
    for (int i = 0; i < g3d_bsp_map_count(b); i++) {
        const char *nm = g3d_bsp_map_name(b, i);
        G3DBspMap *m = g3d_bsp_map(b, nm, 0);
        if (!m) { printf("  %s: not read\n", nm); bad++; total++; continue; }
        int tris = 0, liq = 0, nimg = 0, lf = 0, lt = 0;
        for (int k = 0; k < m->npart; k++) { tris += m->part[k].n / 3; liq += m->part[k].kind == G3D_BSP_LIQUID; }
        liquid_probe(m, b, nm, &lf, &lt);
        all_lf += lf; all_lt += lt;
        if (lt && lf * 10 < lt * 9) printf("  %s: liquid under %d of %d of its liquid triangles\n", nm, lf, lt);
        int used = 0;
        for (int k = 0; k < m->npart; k++) {                    /* the images of the textures its faces use */
            int w, h; char tn[16];
            unsigned char *img = g3d_bsp_image(b, nm, m->part[k].tex, &w, &h, tn);
            if (img) nimg++;
            used++;
            free(img);
        }
        int start = -1, lights = 0, doors = 0;
        for (int k = 0; k < m->nent; k++) {
            const char *c = g3d_bsp_entity_value(&m->ent[k], "classname");
            if (!strcmp(c, "info_player_start") && start < 0) start = k;
            if (!strncmp(c, "light", 5)) lights++;
            if (!strcmp(c, "func_door")) doors++;
        }
        printf("  %-8s %6d triangles %3d textures (%d of %d used, with image) %2d liquid %3d entities %3d lights %2d doors %3d movers%s%s\n", nm, tris,
               m->ntex, nimg, used, liq, m->nent, lights, doors, m->nmov, start < 0 ? " NO START" : "", m->sky < 0 ? " no sky" : "");
        for (int k = 0; k < m->nmov; k++) {                    /* what moves goes somewhere, at a speed */
            const G3DBspMover *mv = &m->mov[k];
            if (mv->speed <= 0 || !(mv->mx[0] + mv->mx[1] + mv->mx[2] > mv->mn[0] + mv->mn[1] + mv->mn[2]) || (mv->kind < G3D_BSP_TRIGGER && mv->nseg < 1)) { printf("  %s: mover %d bad\n", nm, k); bad++; break; }
        }
        /* its baked light: every face's corners in the picture, and light under most of them */
        int lout = 0, llit = 0, ltri = 0;
        for (int k = 0; m->lmap && k < m->npart; k++) {
            const G3DBspPart *p = &m->part[k];
            if (!p->lm) { lout++; continue; }
            for (int t = 0; t + 2 < p->n; t += 3) {
                float u = 0, v = 0;
                for (int c = 0; c < 3; c++) {
                    float a = p->lm[(t + c) * 2], bb = p->lm[(t + c) * 2 + 1];
                    if (a < 0 || a > 1 || bb < 0 || bb > 1) lout++;
                    u += a / 3; v += bb / 3;
                }
                int x = (int)(u * m->lmw), y = (int)(v * m->lmh);
                if (x >= 0 && y >= 0 && x < m->lmw && y < m->lmh) { const unsigned char *px = m->lmap + ((size_t)y * m->lmw + x) * 4; llit += px[0] + px[1] + px[2] > 6; }
                ltri++;
            }
        }
        if (!m->lmap || lout || llit * 2 < ltri) { printf("  %s: lightmap %s, %d corners out, lit %d of %d\n", nm, m->lmap ? "made" : "NONE", lout, llit, ltri); bad++; }
        all_lit += llit; all_ltri += ltri;
        if (!tris || nimg < used) bad++;
        total++;
        g3d_bsp_map_free(m);
    }
    printf("  %d maps, %d bad; liquid under %d of %d liquid triangles; baked light on %d of %d triangles\n", total, bad, all_lf, all_lt, all_lit, all_ltri);
    if (all_lf * 10 < all_lt * 9) bad++;
    if (bad || !total) fails++;
    g3d_bsp_close(b);
}

int main(void) {
    const char *pak = "test_bsp.pak";
    make_pak(pak);
    G3DBsp *b = g3d_bsp_open(pak);
    CHECK(b && g3d_bsp_has_palette(b));
    if (!b) return 1;
    CHECK(g3d_bsp_map_count(b) == 1 && !strcmp(g3d_bsp_map_name(b, 0), "test") && !strcmp(g3d_bsp_map_name(b, 1), ""));
    CHECK(g3d_bsp_map(b, "nada", 0) == NULL);

    G3DBspMap *m = g3d_bsp_map(b, "test", 0);
    CHECK(m && m->npart == 5 && m->ntex == 2 && m->sky == -1);   /* the world's two, a door's, the platform's, a door's */
    if (!m) return 1;
    const double s = 1.0 / 32.0;
    const G3DBspPart *fl = NULL, *wa = NULL;
    for (int i = 0; i < m->npart; i++) if (m->part[i].mover < 0) { if (m->part[i].tex == 0) fl = &m->part[i]; else wa = &m->part[i]; }
    CHECK(fl && fl->kind == G3D_BSP_SOLID && fl->n == 6);
    CHECK(wa && wa->kind == G3D_BSP_LIQUID && wa->n == 6);
    if (fl) {
        /* (x, y, z) -> (-x, z, y); the normal up; u = x / width, v = y / height */
        int found = 0;
        for (int k = 0; k < fl->n; k++) {
            const G3DVertex *v = &fl->v[k];
            CHECK(NEAR(v->normal[0], 0) && NEAR(v->normal[1], 1) && NEAR(v->normal[2], 0));
            if (NEAR(v->position[0], -64 * s) && NEAR(v->position[2], 64 * s)) {
                found = 1;
                CHECK(NEAR(v->position[1], 0) && NEAR(v->texcoord[0], 16) && NEAR(v->texcoord[1], 16));
            }
        }
        CHECK(found);
    }
    if (wa) CHECK(NEAR(wa->v[0].position[1], -16 * s));
    /* entities */
    CHECK(m->nent == 7);
    if (m->nent == 7) {
        const G3DBspEntity *st = &m->ent[1];
        CHECK(!strcmp(g3d_bsp_entity_value(st, "classname"), "info_player_start") && !strcmp(g3d_bsp_entity_value(st, "nada"), ""));
        CHECK(NEAR(st->pos[0], -32 * s) && NEAR(st->pos[1], 40 * s) && NEAR(st->pos[2], 24 * s));
        CHECK(fabs(st->yaw) < 0.01);                        /* Quake's 90 (+y) is the engine's +z */
        CHECK(!strcmp(g3d_bsp_entity_value(&m->ent[2], "light"), "200"));
    }
    /* what moves: the wall (x 0..64, z 0..64 of Quake) is -2 .. 0 across, 0 .. 2 up */
    CHECK(m->nmov == 4);
    if (m->nmov == 4) {
        const G3DBspMover *d = &m->mov[0], *pl = &m->mov[1], *t = &m->mov[2], *d2 = &m->mov[3];
        CHECK(d->kind == G3D_BSP_DOOR && d->ent == 3 && d->model == 1 && d->nseg == 1);
        CHECK(NEAR(d->mn[0], -2) && NEAR(d->mx[0], 0) && NEAR(d->mn[1], 0) && NEAR(d->mx[1], 2));
        CHECK(NEAR(d->seg[0][0], 0) && NEAR(d->seg[0][1], 56 * s) && NEAR(d->seg[0][2], 0));   /* up: 64 less the lip */
        CHECK(NEAR(d->speed, 100 * s) && NEAR(d->wait, 3));
        CHECK(pl->kind == G3D_BSP_PLAT && NEAR(pl->base[1], -56 * s) && NEAR(pl->seg[0][1], 56 * s) && NEAR(pl->speed, 64 * s));
        CHECK(t->kind == G3D_BSP_TRIGGER && t->nseg == 0 && t->wait < 0);
        CHECK(d2->kind == G3D_BSP_DOOR && NEAR(d2->seg[0][0], -56 * s) && NEAR(d2->seg[0][1], 0) && d2->wait < 0);   /* +x of Quake */
        CHECK(d->group == 0 && d2->group == 0 && pl->group == 1);   /* the doors touch: one group */
        int moving = 0;
        for (int i = 0; i < m->npart; i++) moving += m->part[i].mover >= 0;
        CHECK(moving == 3);                                     /* the trigger is not drawn */
    }
    /* a texture with the palette */
    int w, h; char tn[16];
    unsigned char *img = g3d_bsp_image(b, "test", 0, &w, &h, tn);
    CHECK(img && w == 4 && h == 4 && !strcmp(tn, "floor"));
    if (img) { CHECK(img[0] == 10 && img[1] == 245 && img[2] == 9 && img[3] == 255 && img[5 * 4] == 15); free(img); }
    g3d_bsp_map_free(m);
    g3d_bsp_close(b);
    remove(pak);

    test_map();
    const char *real = getenv("G3D_TEST_BSP");
    if (real && real[0]) real_bsp(real);
    const char *rmap = getenv("G3D_TEST_MAP");
    if (rmap && rmap[0]) {
        int bad = 0, n = real_maps(rmap, 0, &bad);
        printf("  %d .map files, %d bad\n", n, bad);
        if (bad || !n) fails++;
    }

    printf(fails ? "test_bsp: %d FAILED\n" : "test_bsp: OK\n", fails);
    return fails ? 1 : 0;
}
