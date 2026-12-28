/* Editing .wld maps (libmod_3d_wldedit.c): drawing sectors inside, across and beside others, deleting, joining,
   moving vertices and layers. After every change each wall must name exactly the sectors the loader finds on its
   two sides (a clean map), and no walls may cross. Then hundreds of random rooms drawn over each other. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "libmod_3d_wldedit.h"
#include "libmod_3d_wld.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* every wall names the sectors on its sides, and they are what the builder sees there */
static int clean(const G3DWldMap *m, int li) {
    const G3DWldLayer *l = &m->layer[li];
    G3DWldPlan *p = g3d_wld_plan(m, li);
    int bad = 0;
    for (int i = 0; i < l->nwall; i++) {
        const G3DWldWall *w = &l->wall[i];
        const G3DWldVertex *a = &l->vert[w->v0], *b = &l->vert[w->v1];
        int s1, s2;
        if (!g3d_wld_plan_wall_sides(p, a->x, a->z, b->x, b->z, &s1, &s2)) { bad++; continue; }
        /* a wall with a sector on one side only is solid: what is behind it does not matter (DIV draws it as a full
           wall; a closed pocket of nothing is a solid pillar) */
        int ok = w->back < 0 ? (w->front == s1 || w->front == s2)
                             : ((w->front == s1 && w->back == s2) || (w->front == s2 && w->back == s1));
        if (!ok && bad < 5) printf("  wall %d (%.3f,%.3f)-(%.3f,%.3f) names %d|%d, sees %d|%d\n", i, a->x, a->z, b->x, b->z,
                                   w->front, w->back, s1, s2);
        if (!ok) bad++;
        if (w->front < 0) bad++;                                 /* a wall with nothing on either side */
    }
    g3d_wld_plan_free(p);
    G3DWldIssue *is;
    int n = g3d_wld_check(m, &is);
    for (int i = 0; i < n; i++)
        if (is[i].kind == G3D_WLD_ISSUE_CROSSING || is[i].kind == G3D_WLD_ISSUE_BAD_VERTEX || is[i].kind == G3D_WLD_ISSUE_ZERO_WALL) {
            if (bad < 5) printf("  %s\n", is[i].text);
            bad++;
        }
    free(is);
    return bad == 0;
}

static int at(const G3DWldMap *m, int li, double x, double z) {
    G3DWldPlan *p = g3d_wld_plan(m, li);
    int s = g3d_wld_plan_sector_at(p, x, z);
    g3d_wld_plan_free(p);
    return s;
}

static int rect(G3DWldMap *m, int li, double x0, double z0, double x1, double z1, float floor) {
    double xz[8] = { x0, z0, x1, z0, x1, z1, x0, z1 };
    G3DWldSector s = { floor, 3.0f, 1, 2, 0, 0, 0 };
    return g3d_wldedit_draw_sector(m, li, xz, 4, &s, NULL);
}

/* sector s has a wall lying on the outline of rectangle (x0, z0)-(x1, z1) */
static int on_rect(const G3DWldLayer *l, int s, double x0, double z0, double x1, double z1) {
    for (int i = 0; i < l->nwall; i++) {
        const G3DWldWall *w = &l->wall[i];
        if (w->front != s && w->back != s) continue;
        const G3DWldVertex *a = &l->vert[w->v0], *b = &l->vert[w->v1];
        if ((fabs(a->x - x0) < 1e-6 && fabs(b->x - x0) < 1e-6) || (fabs(a->x - x1) < 1e-6 && fabs(b->x - x1) < 1e-6) ||
            (fabs(a->z - z0) < 1e-6 && fabs(b->z - z0) < 1e-6) || (fabs(a->z - z1) < 1e-6 && fabs(b->z - z1) < 1e-6)) return 1;
    }
    return 0;
}

static int same_bytes(const G3DWldMap *a, const G3DWldMap *b) {
    unsigned char *x, *y; long nx, ny;
    g3d_wldmap_write(a, &x, &nx); g3d_wldmap_write(b, &y, &ny);
    int r = nx == ny && !memcmp(x, y, (size_t)nx);
    free(x); free(y);
    return r;
}

int main(void) {
    G3DWldMap *m = g3d_wldmap_new(0.025f);
    g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
    G3DWldLayer *l = &m->layer[0];

    /* a room */
    int room = rect(m, 0, 0, 0, 4, 4, 0.0f);
    CHECK(room == 0 && l->nwall == 4 && l->nvert == 4);
    CHECK(clean(m, 0));
    CHECK(at(m, 0, 2, 2) == room && at(m, 0, 5, 5) == -1);

    /* a pillar inside: a hole of the room */
    int pillar = rect(m, 0, 1, 1, 2, 2, 0.5f);
    CHECK(pillar == 1 && clean(m, 0));
    CHECK(at(m, 0, 1.5, 1.5) == pillar && at(m, 0, 3, 3) == room);

    /* across the wall: half in the room, half outside (the wall is split where it is crossed) */
    int bay = rect(m, 0, 3, 2.5, 6, 3.5, 0.2f);
    CHECK(bay == 2 && clean(m, 0));
    CHECK(at(m, 0, 3.5, 3) == bay && at(m, 0, 5, 3) == bay && at(m, 0, 4.5, 1) == -1 && at(m, 0, 3, 1) == room);

    /* beside the room, drawn the other way round: the wall between them is shared, not doubled */
    double side[8] = { 0, 4, 0, 6, 4, 6, 4, 4 };
    int hall = g3d_wldedit_draw_sector(m, 0, side, 4, NULL, NULL);
    CHECK(hall == 3 && clean(m, 0));
    CHECK(l->sector[hall].floor_h == 0.0f);                      /* "like" NULL: outside everything -> a 3 m room */
    CHECK(at(m, 0, 2, 5) == hall);
    int on_z4 = 0;
    for (int i = 0; i < l->nwall; i++)
        if (l->vert[l->wall[i].v0].z == 4 && l->vert[l->wall[i].v1].z == 4 && l->vert[l->wall[i].v0].x + l->vert[l->wall[i].v1].x < 8.0) on_z4++;
    CHECK(on_z4 == 1);

    /* a sector drawn exactly over another replaces it (the old one has no walls left and goes) */
    int nsec = l->nsector;
    int over = rect(m, 0, 1, 1, 2, 2, 0.8f);
    CHECK(over >= 0 && l->nsector == nsec && clean(m, 0));
    CHECK(fabsf(l->sector[at(m, 0, 1.5, 1.5)].floor_h - 0.8f) < 1e-6f);

    /* a room around the pillar but inside the room: the pillar stays an island */
    int ring = rect(m, 0, 0.5, 0.5, 2.5, 2.5, 0.1f);
    CHECK(ring >= 0 && clean(m, 0));
    CHECK(fabsf(l->sector[at(m, 0, 1.5, 1.5)].floor_h - 0.8f) < 1e-6f);
    CHECK(at(m, 0, 0.7, 0.7) == ring);

    /* refused: too few points, no area, crossing itself; the map does not change */
    G3DWldMap *before = g3d_wldmap_copy(m);
    CHECK(before && same_bytes(m, before));
    double two[4] = { 0, 0, 1, 1 }, flat[6] = { 0, 0, 1, 0, 2, 0 }, bow[8] = { 0, 0, 2, 2, 2, 0, 0, 2 };
    CHECK(g3d_wldedit_draw_sector(m, 0, two, 2, NULL, NULL) == G3D_WLDEDIT_TOO_SMALL);
    CHECK(g3d_wldedit_draw_sector(m, 0, flat, 3, NULL, NULL) == G3D_WLDEDIT_TOO_SMALL);
    CHECK(g3d_wldedit_draw_sector(m, 0, bow, 4, NULL, NULL) == G3D_WLDEDIT_SELF_CROSS);
    CHECK(g3d_wldedit_draw_sector(m, 5, bow, 4, NULL, NULL) == G3D_WLDEDIT_BAD_ARGS);
    double nan_[6] = { 0, 0, NAN, 1, 1, 0 };
    CHECK(g3d_wldedit_draw_sector(m, 0, nan_, 3, NULL, NULL) == G3D_WLDEDIT_BAD_ARGS);
    CHECK(same_bytes(m, before));

    /* moving a vertex: a free move, one that would cross walls (refused), one onto another vertex (joined) */
    int v = g3d_wldedit_find_vertex(l, 0, 6, 0.01);
    CHECK(v >= 0);
    v = g3d_wldedit_move_vertex(m, 0, v, -0.5, 6.5);
    CHECK(v >= 0 && clean(m, 0));
    g3d_wldmap_free(before); before = g3d_wldmap_copy(m);
    CHECK(g3d_wldedit_move_vertex(m, 0, v, 2, 2) == G3D_WLDEDIT_CROSSES);
    CHECK(g3d_wldedit_move_vertex(m, 0, v, 3, 4) == G3D_WLDEDIT_CROSSES);   /* onto the middle of a wall */
    CHECK(same_bytes(m, before));
    g3d_wldmap_free(before);

    /* splitting a wall */
    int w = g3d_wldedit_find_wall(l, 4, 1, 0.01, NULL, NULL);
    CHECK(w >= 0);
    int nw = l->nwall, sv = g3d_wldedit_split_wall(l, w, 4, 1);
    CHECK(sv >= 0 && l->nwall == nw + 1 && clean(m, 0));
    CHECK(g3d_wldedit_vertex_at(l, 4, 1) == sv);

    /* join the bay into the room, then delete the hall: its area becomes nothing */
    int r2 = at(m, 0, 3, 1), b2 = at(m, 0, 5, 3);
    int j = g3d_wldedit_merge_sector(m, 0, b2, r2);
    CHECK(j >= 0 && clean(m, 0) && at(m, 0, 5, 3) == j && at(m, 0, 3, 1) == j);
    int h2 = at(m, 0, 2, 5);
    CHECK(g3d_wldedit_delete_sector(m, 0, h2) == 0 && clean(m, 0) && at(m, 0, 2, 5) == -1);
    CHECK(g3d_wldedit_delete_sector(m, 0, 99) == G3D_WLDEDIT_BAD_ARGS);

    /* layers: a copy above, moved to the front, removed */
    int up = g3d_wldedit_copy_layer(m, 0, "Planta 1", 3.2f);
    CHECK(up == 1 && m->nlayer == 2 && m->layer[1].nwall == m->layer[0].nwall && m->layer[1].elevation == 3.2f);
    CHECK(!strcmp(m->layer[1].name, "Planta 1") && m->layer[1].vert != m->layer[0].vert);
    CHECK(g3d_wldedit_move_layer(m, 1, 0) == 0 && !strcmp(m->layer[0].name, "Planta 1"));
    CHECK(g3d_wldedit_remove_layer(m, 0) == 0 && m->nlayer == 1 && !strcmp(m->layer[0].name, "Planta 0"));
    CHECK(clean(m, 0));
    g3d_wldmap_free(m);

    /* a stair from a room to the one above: 9 steps of 32 cm in the rectangle, a hole over it in the layer above;
       then a hole through the upper floor that opens the ceiling below. Refused without a layer above. */
    m = g3d_wldmap_new(0.025f);
    g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
    CHECK(rect(m, 0, 0, 0, 6, 6, 0.0f) >= 0);
    CHECK(g3d_wldedit_stair(m, 0, 1, 1, 3, 4.6, G3D_WLDEDIT_UP_PZ, NULL, NULL) == G3D_WLDEDIT_NO_LAYER);
    CHECK(g3d_wldedit_copy_layer(m, 0, "Planta 1", 3.2f) == 1);
    m->layer[1].sector[0].slab = 0.2f;
    CHECK(g3d_wldedit_stair(m, 0, 1, 1, 3, 4.6, G3D_WLDEDIT_UP_PZ, NULL, NULL) == 9);
    {
        int a = at(m, 0, 2, 1.2), b = at(m, 0, 2, 4.4), u = at(m, 1, 2, 2.8), o = at(m, 1, 5, 5);
        CHECK(a >= 0 && fabsf(m->layer[0].sector[a].floor_h - 0.32f) < 1e-4f && m->layer[0].sector[a].ceil_tex == 0);
        CHECK(b >= 0 && fabsf(m->layer[0].sector[b].floor_h - 2.88f) < 1e-4f);
        CHECK(u >= 0 && m->layer[1].sector[u].floor_tex == 0 && m->layer[1].sector[u].slab == 0.0f);
        CHECK(o >= 0 && m->layer[1].sector[o].floor_tex == 1);
    }
    {
        double xz[8] = { 4, 1, 5.5, 1, 5.5, 2, 4, 2 };
        CHECK(g3d_wldedit_hole(m, 1, xz, 4, NULL) == 0);
        int u = at(m, 1, 4.7, 1.5), d = at(m, 0, 4.7, 1.5);
        CHECK(u >= 0 && m->layer[1].sector[u].floor_tex == 0);
        CHECK(d >= 0 && m->layer[0].sector[d].ceil_tex == 0 && m->layer[0].sector[d].floor_tex == 1);
    }
    CHECK(clean(m, 0) && clean(m, 1));
    g3d_wldmap_free(m);

    /* a closed lift through three floors: shaft 4..6 x 4..6, its door on -z; the cabin goes to the top floor and stops on
       each; its walls and doors on every floor; refused without a layer above */
    m = g3d_wldmap_new(0.025f);
    g3d_wldmap_add_layer(m, "Planta 0", 0.0f);
    CHECK(rect(m, 0, 0, 0, 10, 10, 0.0f) >= 0);
    {
        G3DWldWall wl = { 0, 0, 0, 0, 7, 7, 7, 0, 0, 0, 0 };
        int tex[4] = { 19, 19, 19, 19 };
        CHECK(g3d_wldedit_lift(m, 0, -1, 4, 4, 6, 6, 0, 3, tex, &wl) == G3D_WLDEDIT_NO_LAYER);
        CHECK(g3d_wldedit_copy_layer(m, 0, "Planta 1", 3.2f) == 1);
        CHECK(g3d_wldedit_copy_layer(m, 0, "Planta 2", 6.4f) == 2);
        m->layer[1].sector[0].slab = m->layer[2].sector[0].slab = 0.2f;
        CHECK(g3d_wldedit_lift(m, 0, -1, 4, 4, 6, 6, 0, 3, tex, &wl) == 0);
        int cab = at(m, 0, 5, 5), d0 = at(m, 0, 5, 3.9), h2 = at(m, 2, 5, 5), d2 = at(m, 2, 5, 3.9), wl0 = at(m, 0, 4.2, 3.9);
        CHECK(cab >= 0 && (m->layer[0].sector[cab].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_CABIN && m->layer[0].sector[cab].tag == 3);
        CHECK(cab >= 0 && fabsf(m->layer[0].sector[cab].move_to - 6.4f) < 1e-4f);
        CHECK(d0 >= 0 && (m->layer[0].sector[d0].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_SLIDE);
        CHECK(d2 >= 0 && (m->layer[2].sector[d2].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_SLIDE && m->layer[2].sector[d2].tag == 3);
        CHECK(h2 >= 0 && m->layer[2].sector[h2].floor_tex == 0);
        CHECK(wl0 >= 0 && m->layer[0].sector[wl0].ceil_h <= m->layer[0].sector[wl0].floor_h);   /* wall beside the door */
        G3DWldPart *parts;
        int np = g3d_wld_geometry(m, NULL, NULL, &parts);
        g3d_wld_geometry_free(parts, np);
        CHECK(g3d_wld_lift_stops(3) == 3);
        CHECK(g3d_wld_mover_count() == 4);
        /* its buttons: 2 pressed, then 1 on its way up: it stops at 1 first, as a real lift; then 0 and 1 from the top */
        CHECK(g3d_wld_lift_at(5, 0, 5) == 3 && g3d_wld_lift_at(5, 3.2f, 5) == -1 && g3d_wld_lift_at(8, 0, 8) == -1);
        double t = 200.0;
        g3d_wld_frame_movers(t);
        CHECK(g3d_wld_lift_call(3, 2) == 1 && g3d_wld_lift_calls(3) == 4);
        for (int i = 0; i < 10; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_lift_dir(3) == 1 && g3d_wld_lift_floor(3) == 0 && g3d_wld_lift_stop(3) == -1);
        g3d_wld_lift_call(3, 1);
        int i = 0;
        while (g3d_wld_lift_stop(3) < 0 && i++ < 400) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_lift_stop(3) == 1 && g3d_wld_lift_calls(3) == 4);
        for (i = 0; i < 300 && g3d_wld_lift_stop(3) != 2; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_lift_stop(3) == 2 && g3d_wld_lift_calls(3) == 0 && g3d_wld_lift_at(5, 6.4f, 5) == 3);
        g3d_wld_lift_call(3, 0); g3d_wld_lift_call(3, 1);
        for (i = 0; i < 300 && g3d_wld_lift_stop(3) != 1; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_lift_stop(3) == 1 && g3d_wld_lift_calls(3) == 1);
        for (i = 0; i < 300 && g3d_wld_lift_stop(3) != 0; i++) g3d_wld_frame_movers(t += 0.05);
        CHECK(g3d_wld_lift_stop(3) == 0 && g3d_wld_lift_calls(3) == 0 && g3d_wld_lift_dir(3) == 0);
    }
    CHECK(clean(m, 0) && clean(m, 1) && clean(m, 2));
    g3d_wldmap_free(m);

    /* random rooms, on a coarse grid (so edges overlap and corners land on walls often) and off it */
    srand(1234);
    for (int round = 0; round < 2; round++) {
        m = g3d_wldmap_new(0.025f);
        g3d_wldmap_add_layer(m, "fuzz", 0.0f);
        int dirty = 0;
        for (int k = 0; k < 150 && !dirty; k++) {
            double x0, z0, x1, z1;
            if (round == 0) { x0 = rand() % 10; z0 = rand() % 10; x1 = x0 + 1 + rand() % 5; z1 = z0 + 1 + rand() % 5; }
            else { x0 = rand() % 1000 / 100.0; z0 = rand() % 1000 / 100.0; x1 = x0 + 0.3 + rand() % 400 / 100.0; z1 = z0 + 0.3 + rand() % 400 / 100.0; }
            int r = (k % 7 == 6) ? -1 : rect(m, 0, x0, z0, x1, z1, (float)(k % 5) * 0.1f);
            if (k % 7 == 6 && m->layer[0].nsector > 1) {          /* now and then, delete or join one */
                int s = rand() % m->layer[0].nsector;
                if (k % 2) g3d_wldedit_delete_sector(m, 0, s);
                else g3d_wldedit_merge_sector(m, 0, s, (s + 1) % m->layer[0].nsector);
            } else if (k % 7 != 6) {
                CHECK(r >= 0);
                /* inside it, near its edge: the new sector, or an island the outline does not run along (touching it at a
                   corner, say), which stays */
                int pr = r >= 0 ? at(m, 0, (x0 + x1) / 2 + 1e-3, z0 + 1e-3 * 7) : r;
                if (r >= 0) CHECK(pr == r || (pr >= 0 && !on_rect(&m->layer[0], pr, x0, z0, x1, z1)));
            }
            if (!clean(m, 0)) { printf("  round %d, room %d (%.2f,%.2f)-(%.2f,%.2f)\n", round, k, x0, z0, x1, z1); fails++; dirty = 1; }
        }
        g3d_wldmap_free(m);
    }

    if (fails) { printf("test_wld_edit: %d failures\n", fails); return 1; }
    printf("test_wld_edit: ok\n");
    return 0;
}
