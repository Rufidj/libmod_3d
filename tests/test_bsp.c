/* Quake maps (libmod_3d_bsp): a small BSP made here, inside a PAK with a palette, is read: its faces by texture (a
   floor, a pool of water as a liquid), their positions, normals and texture coordinates in the engine's space, its
   entities (the start, a light), the image of a texture with the palette, and what moves: a door that goes up, a
   platform resting down, a trigger and a second door that touches the first (they open together). With G3D_TEST_BSP=<folder, .pak or .bsp>
   it also reads every map of the real game and checks the result. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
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

static void real_bsp(const char *data) {
    G3DBsp *b = g3d_bsp_open(data);
    if (!b) { printf("FAIL: cannot open %s\n", data); fails++; return; }
    if (!g3d_bsp_has_palette(b)) printf("  (no palette)\n");
    int bad = 0, total = 0;
    for (int i = 0; i < g3d_bsp_map_count(b); i++) {
        const char *nm = g3d_bsp_map_name(b, i);
        G3DBspMap *m = g3d_bsp_map(b, nm, 0);
        if (!m) { printf("  %s: not read\n", nm); bad++; total++; continue; }
        int tris = 0, liq = 0, nimg = 0;
        for (int k = 0; k < m->npart; k++) { tris += m->part[k].n / 3; liq += m->part[k].kind == G3D_BSP_LIQUID; }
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
            if (mv->speed <= 0 || !(mv->mx[0] > mv->mn[0]) || (mv->kind < G3D_BSP_TRIGGER && mv->nseg < 1)) { printf("  %s: mover %d bad\n", nm, k); bad++; break; }
        }
        if (!tris || nimg < used) bad++;
        total++;
        g3d_bsp_map_free(m);
    }
    printf("  %d maps, %d bad\n", total, bad);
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

    const char *real = getenv("G3D_TEST_BSP");
    if (real && real[0]) real_bsp(real);

    printf(fails ? "test_bsp: %d FAILED\n" : "test_bsp: OK\n", fails);
    return fails ? 1 : 0;
}
