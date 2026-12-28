/* .wld maps with layers: a room with another room over it, a stairwell between them. The slab between the floors is
   built (underside and edges), the queries with a height find the right floor and ceiling, and g3d_wld_check tells
   when the layers do not fit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "libmod_3d_wld.h"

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
    return m;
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
    return fails ? 1 : 0;
}
