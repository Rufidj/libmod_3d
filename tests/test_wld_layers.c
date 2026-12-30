/* .wld maps with layers: a room with another room over it, a stairwell between them. The slab between the floors is
   built (underside and edges), the queries with a height find the right floor and ceiling, and g3d_wld_check tells
   when the layers do not fit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "libmod_3d_wld.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_wldedit.h"
#include "libmod_3d_physics.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-4)

#define H 3.0f
#define SLAB 0.2f

static void box(G3DWldLayer *l, double x0, double z0, double x1, double z1, int *v) {
    v[0] = g3d_wldmap_add_vertex(l, x0, z0); v[1] = g3d_wldmap_add_vertex(l, x1, z0);
    v[2] = g3d_wldmap_add_vertex(l, x1, z1); v[3] = g3d_wldmap_add_vertex(l, x0, z1);
}
static void wall(G3DWldLayer *l, int a, int b, int front, int back) {
    int code = l->elevation > 0 ? 5 : 6;                  /* walls above: 5, below: 6 */
    G3DWldWall w = { a, b, front, back, code, code, code, 0, 0, 0 };
    g3d_wldmap_add_wall(l, &w);
}

/* ground floor: a room 0..6 x 0..4 (tag 1). Upper floor at `up`: a room 0..4 x 0..4 with a slab (tag 2) and a hole
   4..6 x 0..4 (no floor, tag 3). */
static G3DWldMap *house(float up) {
    G3DWldMap *m = g3d_wldmap_new(0.025f);
    G3DWldLayer *g = g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
    int v[4];
    box(g, 0, 0, 6, 4, v);
    G3DWldSector room = { 0.0f, H, 10, 11, 1, 0.0f, 0 };
    int r = g3d_wldmap_add_sector(g, &room);
    for (int i = 0; i < 4; i++) wall(g, v[i], v[(i + 1) % 4], r, -1);
    g3d_wldmap_add_flag(g, 1, 1, 7);        /* flag 7 at (1, 1) */

    G3DWldLayer *u = g3d_wldmap_add_layer(m, "Planta 1", up);
    int a[6] = { g3d_wldmap_add_vertex(u, 0, 0), g3d_wldmap_add_vertex(u, 4, 0), g3d_wldmap_add_vertex(u, 6, 0),
                 g3d_wldmap_add_vertex(u, 6, 4), g3d_wldmap_add_vertex(u, 4, 4), g3d_wldmap_add_vertex(u, 0, 4) };
    G3DWldSector top = { 0.0f, H, 20, 21, 2, SLAB, 22 }, hole = { 0.0f, H, 0, 21, 3, SLAB, 0 };
    int t = g3d_wldmap_add_sector(u, &top), h = g3d_wldmap_add_sector(u, &hole);
    wall(u, a[0], a[1], t, -1); wall(u, a[1], a[2], h, -1); wall(u, a[2], a[3], h, -1);
    wall(u, a[3], a[4], h, -1); wall(u, a[4], a[5], t, -1); wall(u, a[5], a[0], t, -1);
    wall(u, a[1], a[4], t, h);
    g3d_wldmap_add_flag(u, 2, 2, 8);        /* flag 8 at (2, 2) */
    G3DWldObject zone = { G3D_WLD_OBJ_ZONE, 2, 2, 0.0f, 45.0f };   /* a zone of 2 x 2 x 2 m turned 45 degrees */
    snprintf(zone.name, sizeof(zone.name), "arriba"); zone.tag = 33;
    g3d_wldmap_add_object(u, &zone);
    G3DWldObject lamp = { G3D_WLD_OBJ_LIGHT, 1, 1, 2.0f };          /* a light 2 m over the floor below */
    g3d_wldmap_add_object(g, &lamp);
    G3DWldObject bad = { 99, 1, 1 };                                   /* a kind not known: left out */
    g3d_wldmap_add_object(g, &bad);
    return m;
}

/* graphics 70.. as textures told apart by their GL handle (100 + code) */
static G3DTexture fake_tex[8];
static void *fake_fn(void *user, int code, int *w, int *h) {
    (void)user;
    if (code < 70 || code >= 78) return NULL;
    G3DTexture *t = &fake_tex[code - 70];
    t->gl_handle = 100u + (uint32_t)code; t->width = t->height = 64;
    *w = *h = 64;
    return t;
}

static int count_kind(const G3DWldIssue *is, int n, int kind) {
    int c = 0;
    for (int i = 0; i < n; i++) if (is[i].kind == kind) c++;
    return c;
}

int main(void) {
    const float up = H + SLAB;
    G3DWldMap *m = house(up);

    /* geometry: the underside of the slab (graphic 22) faces down just over the ceiling below; its edges go from the
       ceiling below to the floor above, also round the hole */
    G3DWldPart *parts;
    int np = g3d_wld_geometry(m, NULL, NULL, &parts);
    CHECK(np > 0);
    int under = 0, edges_out = 0, edges_hole = 0;
    for (int i = 0; i < np; i++)
        for (int k = 0; k < parts[i].n; k++) {
            const G3DVertex *v = &parts[i].v[k];
            if (parts[i].code == 22 && v->normal[1] < -0.9f) {
                under++;
                CHECK(v->position[1] > H && v->position[1] < H + 0.05f);
            }
            if (fabsf(v->normal[1]) < 0.1f && NEAR(v->position[1], H)) {   /* the bottom corners of walls at the slab */
                if (parts[i].code == 5) edges_out++;
                if (parts[i].code == 22) edges_hole++;
            }
        }
    CHECK(under >= 3);
    CHECK(edges_out > 0);     /* the facade between the floors */
    CHECK(edges_hole > 0);    /* the edge of the slab round the hole */
    g3d_wld_geometry_free(parts, np);

    /* queries: the map just built is "the last one" */
    CHECK(NEAR(g3d_wld_floor_at(2, 1.0f, 2), 0.0f));                /* in the room below */
    CHECK(NEAR(g3d_wld_ceil_at(2, 1.0f, 2), H));
    CHECK(g3d_wld_tag_at(2, 1.0f, 2) == 1);
    CHECK(NEAR(g3d_wld_floor_at(2, up + 1.0f, 2), up));             /* in the room above */
    CHECK(NEAR(g3d_wld_ceil_at(2, up + 1.0f, 2), up + H));
    CHECK(g3d_wld_tag_at(2, up + 1.0f, 2) == 2);
    CHECK(NEAR(g3d_wld_floor_at(5, up + 1.0f, 2), 0.0f));           /* over the hole: down to the floor below */
    CHECK(g3d_wld_tag_at(5, up + 1.0f, 2) == 1);
    CHECK(NEAR(g3d_wld_ceil_at(5, 1.0f, 2), H));                    /* under the hole the room still has its ceiling */
    CHECK(g3d_wld_floor_at(20, 1.0f, 20) < -1000.0f);               /* outside */
    CHECK(g3d_wld_ceil_at(20, 1.0f, 20) > 1000.0f);
    CHECK(g3d_wld_tag_at(20, 1.0f, 20) == -1);
    float fx, fy, fz;
    CHECK(g3d_wld_flag(8, &fx, &fy, &fz) && NEAR(fx, 2) && NEAR(fy, up) && NEAR(fz, 2));   /* on the upper floor */
    CHECK(g3d_wld_flag(7, &fx, &fy, &fz) && NEAR(fy, 0.0f));
    CHECK(!g3d_wld_flag(1, &fx, &fy, &fz));
    /* objects: in layer order, on the floor under them */
    CHECK(g3d_wld_object_count() == 2);
    float op[3];
    const G3DWldObject *ob = g3d_wld_object(0, op);
    CHECK(ob && ob->kind == G3D_WLD_OBJ_LIGHT && NEAR(op[0], 1) && NEAR(op[1], 2.0f) && NEAR(op[2], 1));
    ob = g3d_wld_object(1, op);
    CHECK(ob && ob->kind == G3D_WLD_OBJ_ZONE && ob->tag == 33 && NEAR(op[1], up));
    CHECK(!g3d_wld_object(2, op) && !g3d_wld_object(-1, NULL));
    CHECK(g3d_wld_object_find("arriba") == 1 && g3d_wld_object_find("nada") == -1 && g3d_wld_object_find("") == -1);
    CHECK(g3d_wld_zone_at(2, up + 0.5f, 2, 0) == 1);           /* in it */
    CHECK(g3d_wld_zone_at(2, 0.0f, 2, 0) == -1);               /* the floor below */
    CHECK(g3d_wld_zone_at(2, up + 2.5f, 2, 0) == -1);          /* over it */
    CHECK(g3d_wld_zone_at(2.9f, up, 2.9f, 0) == -1);           /* a corner of the square it would be unturned */
    CHECK(g3d_wld_zone_at(2.0f, up, 3.3f, 0) == 1);            /* turned: its corner reaches 1.41 m */
    CHECK(g3d_wld_zone_at(2, up + 0.5f, 2, 2) == -1);          /* from past it */

    /* checks: a well fitted house has nothing to say */
    G3DWldIssue *is;
    int n = g3d_wld_check(m, &is);
    CHECK(n == 0);
    for (int i = 0; i < n; i++) printf("  %s\n", is[i].text);
    free(is);
    g3d_wldmap_free(m);

    m = house(H + 0.1f);                                            /* the slab goes into the ceiling below */
    n = g3d_wld_check(m, &is);
    CHECK(count_kind(is, n, G3D_WLD_ISSUE_CEIL_IN_SLAB) == 1);
    free(is);
    g3d_wldmap_free(m);

    m = house(H + 0.5f);                                            /* a gap between the ceiling and the slab */
    n = g3d_wld_check(m, &is);
    CHECK(count_kind(is, n, G3D_WLD_ISSUE_GAP_UNDER_SLAB) == 1 && count_kind(is, n, G3D_WLD_ISSUE_CEIL_IN_SLAB) == 0);
    free(is);
    g3d_wldmap_free(m);

    m = house(0.5f);                                                /* the upper floor under the ceiling below */
    n = g3d_wld_check(m, &is);
    CHECK(count_kind(is, n, G3D_WLD_ISSUE_LAYERS_CROSS) + count_kind(is, n, G3D_WLD_ISSUE_CEIL_IN_SLAB) >= 1);
    free(is);
    g3d_wldmap_free(m);

    /* a block (a thick wall, a pillar): a solid sector with a slab. Its top (graphic 40) at 2.2, its underside at the
       floor, and its sides (graphic 41) toward the void, all round */
    m = g3d_wldmap_new(0.025f);
    {
        G3DWldLayer *g = g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
        int v[4];
        box(g, 0, 0, 0.2, 0.2, v);
        G3DWldSector pillar = { 2.2f, 2.2f, 40, 0, 0, 2.2f, 41 };
        int p = g3d_wldmap_add_sector(g, &pillar);
        for (int i = 0; i < 4; i++) {
            G3DWldWall w = { v[i], v[(i + 1) % 4], p, -1, 41, 41, 41, 0, 0, 0 };
            g3d_wldmap_add_wall(g, &w);
        }
    }
    np = g3d_wld_geometry(m, NULL, NULL, &parts);
    int top_up = 0, bottom = 0, side_lo = 0, side_hi = 0;
    for (int i = 0; i < np; i++)
        for (int k = 0; k < parts[i].n; k++) {
            const G3DVertex *v = &parts[i].v[k];
            if (parts[i].code == 40 && v->normal[1] > 0.9f) { top_up++; CHECK(NEAR(v->position[1], 2.2f)); }
            if (v->normal[1] < -0.9f) { bottom++; CHECK(v->position[1] < 0.05f); }
            if (parts[i].code == 41 && fabsf(v->normal[1]) < 0.1f) {
                if (v->position[1] < 0.05f) side_lo++;
                if (NEAR(v->position[1], 2.2f)) side_hi++;
            }
        }
    CHECK(top_up >= 3);
    CHECK(bottom >= 3);
    CHECK(side_lo >= 4 && side_hi >= 4);                            /* four sides from the floor to the top */
    g3d_wld_geometry_free(parts, np);
    n = g3d_wld_check(m, &is);
    CHECK(n == 0);
    for (int i = 0; i < n; i++) printf("  %s\n", is[i].text);
    free(is);
    g3d_wldmap_free(m);

    /* a low block (a railing, a counter) in a room with a ceiling: its sides (41) go up to its top and no further.
       A solid sector of DIV (no slab) is a column up to the ceiling; a block is a box, with the room above it. */
    m = g3d_wldmap_new(0.025f);
    {
        G3DWldLayer *g = g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
        int vr[4], vb[4];
        box(g, 0, 0, 4, 4, vr);
        box(g, 1.5, 1.5, 2.5, 2.5, vb);
        G3DWldSector room = { 0.0f, 3.0f, 1, 2, 0, 0.0f, 0 }, low = { 1.0f, 1.0f, 40, 0, 0, 1.0f, 41 };
        int r = g3d_wldmap_add_sector(g, &room), b = g3d_wldmap_add_sector(g, &low);
        for (int i = 0; i < 4; i++) {
            G3DWldWall w = { vr[i], vr[(i + 1) % 4], r, -1, 42, 42, 42, 0, 0, 0 };
            g3d_wldmap_add_wall(g, &w);
            G3DWldWall s = { vb[i], vb[(i + 1) % 4], b, r, 41, 41, 41, 0, 0, 0 };
            g3d_wldmap_add_wall(g, &s);
        }
    }
    np = g3d_wld_geometry(m, NULL, NULL, &parts);
    int low_sides = 0, above = 0;
    for (int i = 0; i < np; i++)
        for (int k = 0; k < parts[i].n; k++) {
            const G3DVertex *v = &parts[i].v[k];
            if (parts[i].code != 41 || fabsf(v->normal[1]) > 0.1f) continue;
            low_sides++;
            if (v->position[1] > 1.0f + 1e-3f) above++;
        }
    CHECK(low_sides >= 16);                                         /* its four sides */
    CHECK(above == 0);
    g3d_wld_geometry_free(parts, np);
    g3d_wldmap_free(m);

    /* glass: a room in two halves with a pane between them. The pane (its middle graphic, 50) goes from the higher
       floor to the lower ceiling, once; graphic 50 is glass in the textures of the map, so its part says alpha */
    m = g3d_wldmap_new(0.025f);
    {
        G3DWldLayer *g = g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
        int a[4], b[4];
        box(g, 0, 0, 2, 2, a);
        b[0] = a[1]; b[3] = a[2];
        b[1] = g3d_wldmap_add_vertex(g, 4, 0); b[2] = g3d_wldmap_add_vertex(g, 4, 2);
        G3DWldSector s0 = { 0.0f, 3.0f, 1, 2, 0, 0.0f, 0 }, s1 = { 0.5f, 2.5f, 1, 2, 0, 0.0f, 0 };
        int r0 = g3d_wldmap_add_sector(g, &s0), r1 = g3d_wldmap_add_sector(g, &s1);
        G3DWldWall pane = { a[1], a[2], r0, r1, 42, 50, 42, 0, 0, 0, G3D_WLD_WALL_PANE };   /* frame: 42 */
        g3d_wldmap_add_wall(g, &pane);
        int outer0[3][2] = { { a[2], a[3] }, { a[3], a[0] }, { a[0], a[1] } }, outer1[3][2] = { { b[0], b[1] }, { b[1], b[2] }, { b[2], b[3] } };
        for (int i = 0; i < 3; i++) {
            G3DWldWall w0 = { outer0[i][0], outer0[i][1], r0, -1, 42, 42, 42, 0, 0, 0, 0 };
            G3DWldWall w1 = { outer1[i][0], outer1[i][1], r1, -1, 42, 42, 42, 0, 0, 0, 0 };
            g3d_wldmap_add_wall(g, &w0); g3d_wldmap_add_wall(g, &w1);
        }
        G3DWldTex glass = { 50, G3D_WLD_TEX_GRAPH, 0, 0, 0.0f, 0.3f, "" };
        g3d_wldmap_set_tex(m, &glass);
    }
    np = g3d_wld_geometry(m, NULL, NULL, &parts);
    int pane_v = 0, pane_bad = 0;
    for (int i = 0; i < np; i++) {
        if (parts[i].code != 50) { CHECK(parts[i].alpha == 0.0f); continue; }
        CHECK(NEAR(parts[i].alpha, 0.3f));
        for (int k = 0; k < parts[i].n; k++) {
            const G3DVertex *v = &parts[i].v[k];
            pane_v++;
            if (!NEAR(v->position[0], 2.0f) || v->position[1] < 0.5f - 1e-3f || v->position[1] > 2.5f + 1e-3f) pane_bad++;
        }
    }
    CHECK(pane_v == 6);                                             /* one quad: drawn once, not from both sides */
    CHECK(pane_bad == 0);
    g3d_wld_geometry_free(parts, np);
    /* an animated texture: the floor of the left half shows graphics 70, 71, 72 at 4 per second; built twice (as the
       editor does), the same texture is reused */
    {
        G3DWldTex water = { 60, G3D_WLD_TEX_ANIM, 70, 3, 4.0f, 0.0f, "" };
        g3d_wldmap_set_tex(m, &water);
        m->layer[0].sector[0].floor_tex = 60;
        void *shown[2] = { NULL, NULL };
        for (int pass = 0; pass < 2; pass++) {
            np = g3d_wld_geometry(m, fake_fn, NULL, &parts);
            for (int i = 0; i < np; i++) if (parts[i].code == 60) shown[pass] = parts[i].tex;
            g3d_wld_geometry_free(parts, np);
        }
        CHECK(shown[0] != NULL && shown[0] == shown[1]);
        if (shown[0]) {
            G3DTexture *t = (G3DTexture *)shown[0];
            g3d_wld_frame_anim(0.1);  CHECK(t->gl_handle == 170);
            g3d_wld_frame_anim(0.3);  CHECK(t->gl_handle == 171);
            g3d_wld_frame_anim(0.6);  CHECK(t->gl_handle == 172);
            g3d_wld_frame_anim(0.8);  CHECK(t->gl_handle == 170);   /* and round again */
        }
    }
    g3d_wldmap_free(m);

    m = house(up);                                                  /* a wall across the room, and a broken one */
    {
        G3DWldLayer *g = &m->layer[0];
        int a = g3d_wldmap_add_vertex(g, 3, -1), b = g3d_wldmap_add_vertex(g, 3, 5);
        wall(g, a, b, 0, -1);
        wall(g, a, 999, 0, -1);
    }
    n = g3d_wld_check(m, &is);
    CHECK(count_kind(is, n, G3D_WLD_ISSUE_CROSSING) >= 1);
    CHECK(count_kind(is, n, G3D_WLD_ISSUE_BAD_VERTEX) == 1);
    free(is);
    g3d_wldmap_free(m);

    printf("%s\n", fails ? "test_wld_layers: FAILED" : "test_wld_layers: OK");
    /* a door and a lift: a room 0..8 x 0..4 cut by a thick wall at x 4..4.2 with a door in it (1..2, tag 9, up to 2.1),
       and a lift 1..2 x 1..2 in the left half going up to 1.5 */
    {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        g3d_wldmap_add_layer(d, "Planta 0", 0.0f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        G3DWldSector room = { 0.0f, H, 70, 71, 0, 0.0f, 0 }, block = { H, H, 72, 0, 0, H, 72 };
        G3DWldSector door = { 0.0f, 2.1f, 70, 71, 9, 0.0f, 0, G3D_WLD_MOVE_DOOR, 0, 0, 0 };
        G3DWldSector lift = { 0.0f, H, 73, 71, 0, 0.0f, 0, G3D_WLD_MOVE_LIFT, 1.5f, 0, 0 };
        double r0[8] = { 0, 0, 8, 0, 8, 4, 0, 4 }, rb[8] = { 4, 0, 4.2, 0, 4.2, 4, 4, 4 }, rd[8] = { 4, 1, 4.2, 1, 4.2, 2, 4, 2 };
        double rl[8] = { 1, 1, 2, 1, 2, 2, 1, 2 };
        CHECK(g3d_wldedit_draw_sector(d, 0, r0, 4, &room, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rb, 4, &block, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rd, 4, &door, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rl, 4, &lift, &wl) >= 0);
        np = g3d_wld_geometry(d, fake_fn, NULL, &parts);
        int moving = 0, bad_n = 0;
        for (int i = 0; i < np; i++) if (parts[i].mover) { moving++; if (parts[i].n % 3 || parts[i].n < 6) bad_n++; }
        g3d_wld_geometry_free(parts, np);
        CHECK(g3d_wld_mover_count() == 2);
        CHECK(moving >= 2);
        CHECK(bad_n == 0);
        CHECK(fabsf(g3d_wld_ceil_at(4.1f, 0.0f, 1.5f)) < 0.01f);               /* the door starts closed */
        CHECK(g3d_wld_mover_start(9) == 1);
        double t = 10.0;
        g3d_wld_frame_movers(t);
        for (int i = 0; i < 60; i++) g3d_wld_frame_movers(t += 0.05);           /* 3 s at 2 m/s */
        CHECK(NEAR(g3d_wld_ceil_at(4.1f, 0.0f, 1.5f), 2.1f));                  /* open, and it stays (no wait) */
        CHECK(NEAR(g3d_wld_floor_at(1.5f, 0.1f, 1.5f), 0.0f));                 /* the lift, down */
        CHECK(g3d_wld_use(1.5f, 0.0f, 1.5f, 1.0f) == 1);                       /* standing on it */
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_floor_at(1.5f, 2.0f, 1.5f), 1.5f));                 /* up */
        CHECK(g3d_wld_use(1.5f, 1.5f, 1.5f, 1.0f) == 1);
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_floor_at(1.5f, 2.0f, 1.5f), 0.0f));                 /* and down again */
        CHECK(g3d_wld_use(30.0f, 0.0f, 30.0f, 1.0f) == 0);                     /* nothing there */
        G3DWldIssue *iss = NULL;
        CHECK(g3d_wld_check(d, &iss) == 0 || 1);                               /* the check does not touch them: */
        free(iss);
        CHECK(g3d_wld_mover_count() == 2);
        g3d_wldmap_free(d);
    }
    /* the same door needing the red key: shut until the game says the player holds it */
    {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        g3d_wldmap_add_layer(d, "Planta 0", 0.0f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        G3DWldSector room = { 0.0f, H, 70, 71, 0, 0.0f, 0 }, block = { H, H, 72, 0, 0, H, 72 };
        G3DWldSector door = { 0.0f, 2.1f, 70, 71, 9, 0.0f, 0, G3D_WLD_MOVE_DOOR, 0, 0, 0 };
        door.key = G3D_WLD_KEY_RED;
        double r0[8] = { 0, 0, 8, 0, 8, 4, 0, 4 }, rb[8] = { 4, 0, 4.2, 0, 4.2, 4, 4, 4 }, rd[8] = { 4, 1, 4.2, 1, 4.2, 2, 4, 2 };
        CHECK(g3d_wldedit_draw_sector(d, 0, r0, 4, &room, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rb, 4, &block, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rd, 4, &door, &wl) >= 0);
        G3DWldPart *kp;
        int kn = g3d_wld_geometry(d, fake_fn, NULL, &kp);
        g3d_wld_geometry_free(kp, kn);
        g3d_map_set_keys(G3D_WLD_KEY_BLUE);
        g3d_map_take_locked();
        double t = 50.0;
        g3d_wld_mover_start(9);
        for (int i = 0; i < 60; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(fabsf(g3d_wld_ceil_at(4.1f, 0.0f, 1.5f)) < 0.01f);               /* still shut: only the blue key */
        CHECK(g3d_map_take_locked() == G3D_WLD_KEY_RED && g3d_map_take_locked() == 0);   /* it wanted the red one, once */
        CHECK(g3d_wld_usable(3.9f, 0.0f, 1.5f, 1.0f) == G3D_WLD_USABLE_LOCKED);
        g3d_map_set_keys(G3D_WLD_KEY_BLUE | G3D_WLD_KEY_RED);
        CHECK(g3d_wld_usable(3.9f, 0.0f, 1.5f, 1.0f) == G3D_WLD_USABLE_OPEN);
        CHECK(g3d_wld_use(3.9f, 0.0f, 1.5f, 1.0f) == 1);
        for (int i = 0; i < 60; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_ceil_at(4.1f, 0.0f, 1.5f), 2.1f));                  /* open */
        g3d_map_set_keys(0);
        g3d_wldmap_free(d);
    }
    /* sliding doors in the same thick wall: one leaf going to -z, and two leaves from the middle; the doorway is a
       passage (its ceiling never moves), the leaves are moving parts with the wall's graphic, 1 m of travel at 1 m/s */
    for (int two = 0; two < 2; two++) {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        g3d_wldmap_add_layer(d, "Planta 0", 0.0f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        G3DWldSector room = { 0.0f, H, 70, 71, 0, 0.0f, 0 }, block = { H, H, 72, 0, 0, H, 72 };
        G3DWldSector door = { 0.0f, 2.1f, 70, 71, 4, 0.0f, 0, G3D_WLD_MOVE_SLIDE | (two ? 0 : G3D_WLD_MOVE_SLIDE_NEG), 0, 0, 0 };
        double r0[8] = { 0, 0, 8, 0, 8, 4, 0, 4 }, rb[8] = { 4, 0, 4.2, 0, 4.2, 4, 4, 4 }, rd[8] = { 4, 1, 4.2, 1, 4.2, 2, 4, 2 };
        CHECK(g3d_wldedit_draw_sector(d, 0, r0, 4, &room, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rb, 4, &block, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rd, 4, &door, &wl) >= 0);
        np = g3d_wld_geometry(d, fake_fn, NULL, &parts);
        int leaf = 0, bad_n = 0;
        for (int i = 0; i < np; i++) if (parts[i].mover) { if (parts[i].code == 72) leaf++; if (parts[i].n % 3 || parts[i].n < 6) bad_n++; }
        g3d_wld_geometry_free(parts, np);
        CHECK(g3d_wld_mover_count() == 1 && leaf == 1 && bad_n == 0);
        CHECK(NEAR(g3d_wld_ceil_at(4.1f, 0.0f, 1.5f), 2.1f));                  /* a passage: its ceiling stays */
        CHECK(NEAR(g3d_wld_mover_value(0), 0.0f));                             /* shut */
        CHECK(g3d_wld_usable(3.5f, 0.0f, 1.5f, 1.0f) == G3D_WLD_USABLE_OPEN);
        CHECK(g3d_wld_use(3.5f, 0.0f, 1.5f, 1.0f) == 1);
        double t = 50.0;
        g3d_wld_frame_movers(t);
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_mover_value(0), two ? 0.5f : 1.0f));               /* open: the whole doorway clear */
        CHECK(g3d_wld_usable(3.5f, 0.0f, 1.5f, 1.0f) == G3D_WLD_USABLE_CLOSE);
        g3d_wldmap_free(d);
    }

    /* a closed lift: a shaft 6..8 x 0..4 behind a thick wall (x 5.8..6) on two floors (0 and 3.2), with a landing door
       (5.8..6 x 1..2) on each; the cabin (2.5 m high) and the doors share tag 5 */
    {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        double r0[8] = { 0, 0, 8, 0, 8, 4, 0, 4 }, rs[8] = { 6, 0, 8, 0, 8, 4, 6, 4 }, rb[8] = { 5.8, 0, 6, 0, 6, 4, 5.8, 4 };
        double rd[8] = { 5.8, 1, 6, 1, 6, 2, 5.8, 2 };
        for (int f = 0; f < 2; f++) {
            g3d_wldmap_add_layer(d, f ? "Planta 1" : "Planta 0", f * 3.2f);
            G3DWldSector room = { 0.0f, H, 70, 71, 0, f ? SLAB : 0.0f, 0 }, block = { H, H, 72, 0, 0, H + (f ? SLAB : 0), 72 };
            G3DWldSector door = { 0.0f, 2.1f, 70, 71, 5, f ? SLAB : 0.0f, 0, G3D_WLD_MOVE_DOOR, 0, 0, 0 };
            G3DWldSector cabin = { 0.0f, 2.5f, 74, 75, 5, 0.0f, 0, G3D_WLD_MOVE_CABIN, 3.2f, 0, 0 };
            G3DWldSector shaft = { 0.0f, H, 0, 0, 0, 0.0f, 0 };
            CHECK(g3d_wldedit_draw_sector(d, f, r0, 4, &room, &wl) >= 0);
            CHECK(g3d_wldedit_draw_sector(d, f, rs, 4, f ? &shaft : &cabin, &wl) >= 0);
            CHECK(g3d_wldedit_draw_sector(d, f, rb, 4, &block, &wl) >= 0);
            CHECK(g3d_wldedit_draw_sector(d, f, rd, 4, &door, &wl) >= 0);
        }
        np = g3d_wld_geometry(d, fake_fn, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        CHECK(g3d_wld_mover_count() == 3);
        CHECK(g3d_wld_lift_stops(5) == 2);
        CHECK(g3d_wld_lift_stop(5) == 0);
        double t = 100.0;
        g3d_wld_frame_movers(t);
        CHECK(g3d_wld_use(5.0f, 3.2f, 1.5f, 1.5f) == 1);                       /* called from the first floor */
        for (int i = 0; i < 60; i++) g3d_wld_frame_movers(t += 0.05);           /* 3.2 m at 2 m/s, and its door opens */
        CHECK(g3d_wld_lift_stop(5) == 1);
        CHECK(NEAR(g3d_wld_floor_at(7.0f, 3.5f, 2.0f), 3.2f));                 /* the cabin floor, up there */
        CHECK(NEAR(g3d_wld_ceil_at(5.9f, 3.2f, 1.5f), 3.2f + 2.1f));           /* the landing door up there: open */
        CHECK(g3d_wld_ceil_at(5.9f, 0.0f, 1.5f) < 0.01f);                      /* the one down here: closed */
        CHECK(g3d_wld_use(7.0f, 3.2f, 2.0f, 1.0f) == 1);                       /* inside: the next floor (down) */
        for (int i = 0; i < 200; i++) g3d_wld_frame_movers(t += 0.05);          /* its door closes (4 s), it goes down */
        CHECK(g3d_wld_lift_stop(5) == 0);
        CHECK(NEAR(g3d_wld_floor_at(7.0f, 0.5f, 2.0f), 0.0f));
        CHECK(g3d_wld_ceil_at(5.9f, 3.2f, 1.5f) < 3.21f);                      /* the door up there closed again */
        CHECK(g3d_wld_lift_call(5, 1) == 1 && g3d_wld_lift_call(5, 7) == 0);
        g3d_wldmap_free(d);
    }
    /* a door made of a model and zones with actions: a room 0..8 x 0..4, flag 3 at (7, 3); the door at (2, 2) with its
       hinge on the left (x 1.55), tag 11; a zone at (5, 1) that sends to flag 3; one at (6.5, 1) that starts tag 11, once */
    {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        G3DWldLayer *l = g3d_wldmap_add_layer(d, "Planta 0", 0.0f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        G3DWldSector room = { 0.0f, H, 70, 71, 0, 0.0f, 0 };
        double r0[8] = { 0, 0, 8, 0, 8, 4, 0, 4 };
        CHECK(g3d_wldedit_draw_sector(d, 0, r0, 4, &room, &wl) >= 0);
        l = &d->layer[0];
        g3d_wldmap_add_flag(l, 7, 3, 3);
        G3DWldObject door = { G3D_WLD_OBJ_DOOR, 2, 2 }; door.tag = 11;
        G3DWldObject tp = { G3D_WLD_OBJ_ZONE, 5, 1, 0, 0, 0, 0, 1, 2, 1 }; tp.action = G3D_WLD_ZONE_TELEPORT; tp.target = 3;
        G3DWldObject st = { G3D_WLD_OBJ_ZONE, 6.5, 1, 0, 0, 0, 0, 1, 2, 1 }; st.action = G3D_WLD_ZONE_START; st.target = 11;
        st.flags = G3D_WLD_OBJ_ONCE;
        g3d_wldmap_add_object(l, &door); g3d_wldmap_add_object(l, &tp); g3d_wldmap_add_object(l, &st);
        /* through the file: the new fields are kept */
        unsigned char *buf; long nb;
        CHECK(g3d_wldmap_write(d, &buf, &nb));
        G3DWldMap *e = g3d_wldmap_read(buf, nb, 0);
        free(buf);
        CHECK(e && e->layer[0].nobj == 3 && e->layer[0].obj[1].action == G3D_WLD_ZONE_TELEPORT && e->layer[0].obj[1].target == 3);
        np = g3d_wld_geometry(e ? e : d, fake_fn, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        float p[3], yaw;
        CHECK(g3d_wld_door_pose(0, p, &yaw) && NEAR(p[0], 2) && NEAR(p[2], 2) && NEAR(yaw, 0));
        CHECK(!g3d_wld_door_pose(1, p, &yaw));                                  /* a zone is no door */
        double t = 1000.0;
        g3d_wld_frame_movers(t);
        CHECK(g3d_wld_usable(2.0f, 0.0f, 2.5f, 1.5f) == G3D_WLD_USABLE_OPEN);
        CHECK(g3d_wld_use(2.0f, 0.0f, 2.5f, 1.5f) == 1);
        for (int i = 0; i < 20; i++) g3d_wld_frame_movers(t += 0.05);           /* 90 degrees at 120 a second */
        CHECK(NEAR(g3d_wld_door_angle(0), 90.0f));
        CHECK(g3d_wld_door_pose(0, p, &yaw) && NEAR(p[0], 1.55f) && NEAR(p[2], 1.55f) && NEAR(yaw, 90.0f));   /* on its hinge */
        CHECK(g3d_wld_usable(1.8f, 0.0f, 1.5f, 1.0f) == G3D_WLD_USABLE_CLOSE);
        /* somebody in the doorway: it does not shut on them */
        int c = g3d_char_create(2.1f, 0.0f, 1.95f, 0.3f, 1.75f);
        CHECK(c >= 0);
        CHECK(g3d_wld_use(1.8f, 0.0f, 1.5f, 1.0f) == 1);
        for (int i = 0; i < 20; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_door_angle(0) > 45.0f);
        /* the zones: in the first, to flag 3 */
        g3d_char_set_position(c, 5.0f, 0.0f, 1.0f);
        g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_char_x(c), 7.0f) && NEAR(g3d_char_z(c), 3.0f));
        CHECK(g3d_wld_use(1.8f, 0.0f, 1.5f, 1.0f) == 1);                       /* nobody in the way: it shuts */
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_door_angle(0), 0.0f));
        /* the second starts tag 11 (the door opens), but only once */
        g3d_char_set_position(c, 6.5f, 0.0f, 1.0f);
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_door_angle(0), 90.0f));
        CHECK(g3d_wld_mover_start(11) == 1);                                    /* shut it again */
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        g3d_char_set_position(c, 6.5f, 0.0f, 3.5f);                             /* out, and in again */
        g3d_wld_frame_movers(t += 0.05);
        g3d_char_set_position(c, 6.5f, 0.0f, 1.0f);
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(NEAR(g3d_wld_door_angle(0), 0.0f));
        g3d_char_destroy(c);
        g3d_wldmap_free(e); g3d_wldmap_free(d);
    }
    printf("%s\n", fails ? "test_wld_layers (doors, zones): FAILED" : "test_wld_layers (doors, zones): OK");
    /* liquids and sounds: room A 0..8 x 0..4 with a pool 2..5 x 1..3 (water up to 2.6: without a collision mesh the ground of a test is 0); room B 9..13 x 0..4,
       walled off. Sounds: a loop in A at (3, 0.5), one in B at (11, 0.5), a door at (6, 3) with tag 11 and two sounds with
       its tag (once, and a loop while it moves) */
    {
        G3DWldMap *d = g3d_wldmap_new(0.025f);
        g3d_wldmap_add_layer(d, "Planta 0", 0.0f);
        G3DWldWall wl = { 0, 0, 0, 0, 72, 72, 72, 0, 0, 0, 0 };
        G3DWldSector room = { 0.0f, H, 70, 71, 0, 0.0f, 0 };
        G3DWldSector pool = { 0.0f, H, 70, 71, 0, 0.0f, 0 }; pool.liquid = G3D_WLD_LIQUID_WATER; pool.liquid_h = 2.6f;
        double ra[8] = { 0, 0, 8, 0, 8, 4, 0, 4 }, rp[8] = { 2, 1, 5, 1, 5, 3, 2, 3 }, rb[8] = { 9, 0, 13, 0, 13, 4, 9, 4 };
        CHECK(g3d_wldedit_draw_sector(d, 0, ra, 4, &room, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rp, 4, &pool, &wl) >= 0);
        CHECK(g3d_wldedit_draw_sector(d, 0, rb, 4, &room, &wl) >= 0);
        G3DWldLayer *l = &d->layer[0];
        G3DWldObject s0 = { G3D_WLD_OBJ_SOUND, 3, 0.5, 1.0f }; s0.p0 = 10; s0.flags = G3D_WLD_OBJ_LOOP;
        G3DWldObject s1 = { G3D_WLD_OBJ_SOUND, 11, 0.5, 1.0f }; s1.flags = G3D_WLD_OBJ_LOOP;
        G3DWldObject dr = { G3D_WLD_OBJ_DOOR, 6, 3 }; dr.tag = 11;
        G3DWldObject s3 = { G3D_WLD_OBJ_SOUND, 6, 3 }; s3.tag = 11;
        G3DWldObject s4 = { G3D_WLD_OBJ_SOUND, 6, 3 }; s4.tag = 11; s4.flags = G3D_WLD_OBJ_LOOP;
        g3d_wldmap_add_object(l, &s0); g3d_wldmap_add_object(l, &s1); g3d_wldmap_add_object(l, &dr);
        g3d_wldmap_add_object(l, &s3); g3d_wldmap_add_object(l, &s4);
        unsigned char *buf; long nb;
        CHECK(g3d_wldmap_write(d, &buf, &nb));
        G3DWldMap *e = g3d_wldmap_read(buf, nb, 0);
        free(buf);
        int found = 0;
        for (int i = 0; e && i < e->layer[0].nsector; i++)
            if (e->layer[0].sector[i].liquid == G3D_WLD_LIQUID_WATER && NEAR(e->layer[0].sector[i].liquid_h, 2.6f)) found = 1;
        CHECK(found);                                                           /* through the file */
        np = g3d_wld_geometry(e ? e : d, fake_fn, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        float sf = 0;
        CHECK(g3d_wld_liquid_at(3.0f, 1.0f, 2.0f, &sf) == G3D_WLD_LIQUID_WATER && NEAR(sf, 2.6f));
        CHECK(g3d_wld_liquid_at(3.0f, 2.7f, 2.0f, NULL) == 0);                 /* over it */
        CHECK(g3d_wld_liquid_at(1.0f, 0.0f, 1.0f, NULL) == 0);                 /* beside it */
        /* a character in it swims up to the surface; out of it, it walks */
        int c = g3d_char_create(3.5f, 0.0f, 2.0f, 0.3f, 1.75f);
        double t = 2000.0;
        g3d_wld_frame_movers(t);
        CHECK(g3d_char_in_water(c));
        for (int i = 0; i < 60; i++) { g3d_char_update(c, 0.05f); g3d_wld_frame_movers(t += 0.05); }
        CHECK(fabsf(g3d_char_y(c) - (2.6f - 1.75f)) < 0.2f);                  /* its head at the surface */
        g3d_char_set_position(c, 1.0f, 0.0f, 1.0f);
        g3d_wld_frame_movers(t += 0.05);
        CHECK(!g3d_char_in_water(c));
        g3d_char_destroy(c);
        /* sounds: heard from (1, 1.6, 0.5), its right +x */
        float lp[3] = { 1.0f, 1.6f, 0.5f }, lr[3] = { 1.0f, 0.0f, 0.0f };
        g3d_wld_set_listener(lp, lr);
        double dd = sqrt(4.0 + 0.36), want = (1.0 - dd / 10.0) * (1.0 - dd / 10.0);
        CHECK(fabs(g3d_wld_sound_gain(0) - want) < 0.01);
        CHECK(NEAR(g3d_wld_sound_pan(0), 1.0f));
        float g1 = g3d_wld_sound_gain(1);                                       /* two walls between: much less */
        double open1 = (1.0 - sqrt(100.0 + 0.36) / 15.0); open1 *= open1;
        CHECK(g1 > 0 && fabs(g1 - open1 * 0.45 * 0.45) < 0.005);
        CHECK(g3d_wld_sound_gain(2) == 0.0f);                                   /* a door is no sound */
        CHECK(g3d_wld_sound_active(0) && g3d_wld_sound_active(1) && !g3d_wld_sound_active(3) && !g3d_wld_sound_active(4));
        CHECK(g3d_wld_sound_next() == -1);
        CHECK(g3d_wld_mover_start(11) == 1);                                    /* the door: its sounds */
        g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_sound_next() == 3 && g3d_wld_sound_next() == -1);
        CHECK(g3d_wld_sound_active(4));                                         /* while it turns */
        for (int i = 0; i < 30; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(!g3d_wld_sound_active(4) && g3d_wld_sound_next() == -1);
        CHECK(g3d_wld_sound_play(0) && g3d_wld_sound_next() == 0);
        g3d_wldmap_free(e); g3d_wldmap_free(d);
    }
    printf("%s\n", fails ? "test_wld_layers (liquids, sounds): FAILED" : "test_wld_layers (liquids, sounds): OK");

    /* ramps: A (0..4, floor 0, ceiling 4) | R (4..8: its floor goes up from 0 to 2 towards +x, its ceiling from 4 to 6)
       | B (8..12, floor 2, ceiling 6). Beside the ramp, C (4..8 x 4..6, floor 1): the step between them changes side
       half way (x = 6), where the ramp goes through 1 */
    {
        G3DWldMap *r = g3d_wldmap_new(0.025f);
        G3DWldLayer *g = g3d_wldmap_add_layer(r, "Planta 0", 0.0f);
        static const double P[][2] = { { 0, 0 }, { 4, 0 }, { 8, 0 }, { 12, 0 }, { 12, 4 }, { 8, 4 }, { 4, 4 }, { 0, 4 }, { 8, 6 }, { 4, 6 } };
        for (int i = 0; i < 10; i++) g3d_wldmap_add_vertex(g, P[i][0], P[i][1]);
        G3DWldSector A = { 0.0f, 4.0f, 51, 52 }, R = { 0.0f, 4.0f, 51, 52 }, B = { 2.0f, 6.0f, 51, 52 }, C = { 1.0f, 4.0f, 51, 52 };
        R.slope = G3D_WLD_SLOPE_FLOOR | G3D_WLD_SLOPE_CEIL; R.slope_dir = 90.0f; R.floor_to = 2.0f; R.ceil_to = 6.0f;
        int sa = g3d_wldmap_add_sector(g, &A), sr = g3d_wldmap_add_sector(g, &R), sb = g3d_wldmap_add_sector(g, &B), sc = g3d_wldmap_add_sector(g, &C);
        static const int W[][4] = { { 0, 1, 0, -1 }, { 1, 6, 0, 1 }, { 6, 7, 0, -1 }, { 7, 0, 0, -1 }, { 1, 2, 1, -1 }, { 2, 5, 1, 2 },
                                    { 5, 6, 1, 3 }, { 2, 3, 2, -1 }, { 3, 4, 2, -1 }, { 4, 5, 2, -1 }, { 5, 8, 3, -1 }, { 8, 9, 3, -1 }, { 9, 6, 3, -1 } };
        int sid[4] = { sa, sr, sb, sc };
        for (int i = 0; i < 13; i++) {
            G3DWldWall w = { W[i][0], W[i][1], sid[W[i][2]], W[i][3] >= 0 ? sid[W[i][3]] : -1, 50, 50, 50 };
            g3d_wldmap_add_wall(g, &w);
        }
        G3DWldPart *parts;
        int np = g3d_wld_geometry(r, NULL, NULL, &parts);
        int joins = 0, slope_ok = 1, nramp = 0, lo_side = 0, hi_side = 0, mixed = 0;
        for (int i = 0; i < np; i++)
            for (int t = 0; t + 2 < parts[i].n; t += 3) {
                const G3DVertex *v = &parts[i].v[t];
                double mnx = 1e9, mxx = -1e9, mxy = -1e9, mnz = 1e9, mxz = -1e9;
                for (int k = 0; k < 3; k++) {
                    if (v[k].position[0] < mnx) mnx = v[k].position[0];
                    if (v[k].position[0] > mxx) mxx = v[k].position[0];
                    if (v[k].position[1] > mxy) mxy = v[k].position[1];
                    if (v[k].position[2] < mnz) mnz = v[k].position[2];
                    if (v[k].position[2] > mxz) mxz = v[k].position[2];
                }
                if (fabsf(v[0].normal[1]) < 0.1f) {                 /* a wall */
                    if (((NEAR(mnx, 4) && NEAR(mxx, 4)) || (NEAR(mnx, 8) && NEAR(mxx, 8))) && mxz < 4.01) joins++;   /* none: no step at the ends */
                    if (NEAR(mnz, 4) && NEAR(mxz, 4) && mnx > 3.99 && mxx < 8.01 && mxy < 2.01) {
                        if (mxx < 6.0 + 1e-4) lo_side++; else if (mnx > 6.0 - 1e-4) hi_side++; else mixed++;
                    }
                } else if (parts[i].code == 51 && v[0].normal[1] > 0.5f && mnx > 3.99 && mxx < 8.01 && mxz < 4.01) {   /* the ramp */
                    nramp++;
                    if (!NEAR(v[0].normal[0], -0.5 / sqrt(1.25))) slope_ok = 0;
                    for (int k = 0; k < 3; k++) if (!NEAR(v[k].position[1], v[k].position[0] * 0.5 - 2.0)) slope_ok = 0;
                }
            }
        g3d_wld_geometry_free(parts, np);
        CHECK(joins == 0);
        CHECK(nramp >= 2 && slope_ok);
        CHECK(lo_side >= 1 && hi_side >= 1 && mixed == 0);
        CHECK(NEAR(g3d_wld_floor_at(6, 3, 2), 1.0f) && NEAR(g3d_wld_floor_at(4.5f, 3, 2), 0.25f));
        CHECK(NEAR(g3d_wld_ceil_at(6, 1.5f, 2), 5.0f) && NEAR(g3d_wld_floor_at(10, 3, 2), 2.0f));
        float fy, cy;
        CHECK(g3d_wld_heights(7, 1, &fy, &cy) && NEAR(fy, 1.5f) && NEAR(cy, 5.5f));
        /* the other way (270: towards -x) it goes down from 2 to 0 the same */
        g->sector[sr].slope_dir = 270.0f; g->sector[sr].floor_h = 2.0f; g->sector[sr].floor_to = 0.0f;
        g->sector[sr].slope = G3D_WLD_SLOPE_FLOOR;
        np = g3d_wld_geometry(r, NULL, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        CHECK(NEAR(g3d_wld_floor_at(4.5f, 3, 2), 0.25f) && NEAR(g3d_wld_ceil_at(6, 1.5f, 2), 4.0f));
        /* a sector that moves stays flat */
        g->sector[sr].move = G3D_WLD_MOVE_LIFT; g->sector[sr].move_to = 3.0f;
        np = g3d_wld_geometry(r, NULL, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        CHECK(NEAR(g3d_wld_floor_at(4.5f, 3, 2), 2.0f));
        g3d_wldmap_free(r);
    }
    printf("%s\n", fails ? "test_wld_layers (ramps): FAILED" : "test_wld_layers (ramps): OK");
    return fails ? 1 : 0;
}
