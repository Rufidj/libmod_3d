/* Software occlusion of entities (libmod_3d_softocc.c), on the CPU, no window.
   A camera looks down +Z at a wall; boxes are placed so each case has one right answer:
     - behind the wall: hidden
     - in front of the wall: visible
     - behind the wall's plane but past its edge: visible
     - behind a terrain ridge: hidden; on the near slope of that ridge: visible
     - a box BIGGER than the wall, behind it: visible (it shows around it)
     - a wall with a cut-out texture is no occluder: the box behind it stays visible */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include "libmod_3d_softocc.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_primitives.h"
#include "libmod_3d_camera.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"

static int fails = 0;
static void check(const char *w, int ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", w); if (!ok) fails++; }

static int ids[64], nid;
static int box(int sc, G3DMesh *m, float x, float y, float z, float sx, float sy, float sz) {
    int id = g3d_entity_impl_spawn(sc, 0, x, y, z);
    G3DEntity *e = g3d_entity_impl_get(id);
    e->mesh = m; e->model_id = 0;
    g3d_entity_impl_set_scale(id, sx, sy, sz);
    ids[nid++] = id;
    return id;
}
static int visible(int id) { return g3d_entity_impl_get(id)->occ_visible; }

int main(void) {
    int sc = g3d_scene_impl_create("softocc");
    g3d_scene_impl_set_active(sc);
    G3DMesh *cube = g3d_primitive_create_cube();
    G3DCamera *cam = g3d_camera_impl_create(G3D_CAMERA_PERSPECTIVE);
    g3d_camera_set_perspective(cam, 60.0f, 2.0f, 0.1f, 1000.0f);
    g3d_camera_set_position_impl(cam, vec3_make(0, 2, 0));
    g3d_camera_look_at_impl(cam, vec3_make(0, 2, 10), vec3_make(0, 1, 0));
    g3d_camera_update(cam);

    /* the wall: 20 x 10 x 0.5 at z = 10 (x -10..10, y -3..7) */
    box(sc, cube, 0, 2, 10, 20, 10, 0.5f);
    int behind = box(sc, cube, 0, 1, 20, 1, 1, 1);
    int front = box(sc, cube, 0, 1, 5, 1, 1, 1);
    int past_edge = box(sc, cube, 22, 1, 20, 1, 1, 1);     /* the wall hides |x| < 20 at z = 20 */
    int big = box(sc, cube, 0, 2, 12, 26, 2, 1);           /* wider than the wall: its ends show */
    g3d_softocc_frame(cam, ids, nid);
    int o, t, h; g3d_softocc_stats(&o, &t, &h);
    printf("wall: %d occluders, %d triangles, %d hidden\n", o, t, h);
    check("a box behind the wall is hidden", !visible(behind));
    check("a box in front of the wall is visible", visible(front));
    check("a box past the wall's edge is visible", visible(past_edge));
    check("a box wider than the wall behind it is visible", visible(big));
    check("the wall itself is visible", visible(ids[0]));

    /* a cut-out wall (a fence: its texture has holes) occludes nothing */
    {
        unsigned char *px = (unsigned char *)malloc(16 * 16 * 4);
        for (int i = 0; i < 16 * 16; i++) { px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 200; px[i * 4 + 3] = (i % 2) ? 255 : 0; }
        G3DTexture *tx = g3d_texture_create_from_data("fence", 16, 16, 4, px);
        int mat = g3d_material_impl_create();
        G3DMaterial *m = g3d_material_impl_get(mat);
        if (m && tx) m->albedo_texture = tx;
        g3d_entity_impl_get(ids[0])->material_id = mat;
        G3DEntity *be = g3d_entity_impl_get(big);
        be->opacity = 0.5f;                                  /* see-through: no occluder (it hides that box too) */
        g3d_softocc_frame(cam, ids, nid);
        be->opacity = 1.0f;
        check("a fence (cut-out texture) hides nothing", visible(behind));
        g3d_entity_impl_get(ids[0])->material_id = -1;
    }

    /* terrain: flat at y = 0 with a 12 m ridge across z = 30..34; camera low, looking along +Z */
    {
        nid = 0;
        int side = 65; float ws = 128.0f;
        float *hts = (float *)calloc((size_t)side * side, sizeof(float));
        for (int j = 0; j < side; j++) for (int i = 0; i < side; i++) {
            float z = (j / (float)(side - 1) - 0.5f) * ws;
            if (z >= 30.0f && z <= 34.0f) hts[j * side + i] = 12.0f;
        }
        G3DMesh *ter = g3d_primitive_terrain_from_heights(side, ws, hts, 1.0f);
        free(hts);
        int tid = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
        G3DEntity *te = g3d_entity_impl_get(tid); te->mesh = ter; te->model_id = 0; ids[nid++] = tid;
        int hidden_far = box(sc, cube, 0, 1, 50, 2, 2, 2);
        int slope = box(sc, cube, 0, 1, 20, 2, 2, 2);
        int tall = box(sc, cube, 5, 15, 50, 2, 30, 2);      /* a tower behind the ridge, higher than it */
        g3d_camera_set_position_impl(cam, vec3_make(0, 3, 0));
        g3d_camera_look_at_impl(cam, vec3_make(0, 3, 10), vec3_make(0, 1, 0));
        g3d_camera_update(cam);
        g3d_softocc_frame(cam, ids, nid);
        g3d_softocc_stats(&o, &t, &h);
        printf("terrain: %d occluders, %d triangles, %d hidden\n", o, t, h);
        check("a box behind a terrain ridge is hidden", !visible(hidden_far));
        check("a box in front of the ridge is visible", visible(slope));
        check("a tower taller than the ridge is visible", visible(tall));
        check("the terrain itself is visible", visible(tid));
    }
    /* a big bumpy terrain (257 x 257, reduced to a coarse grid): it must never hide what stands on its surface. A row of
       small boxes resting on the ground, in view, all visible; and the time it takes per frame. */
    {
        nid = 0;
        int side = 257; float ws = 512.0f;
        float *hts = (float *)malloc((size_t)side * side * sizeof(float));
        for (int j = 0; j < side; j++) for (int i = 0; i < side; i++)
            hts[j * side + i] = 6.0f * sinf(i * 0.21f) * cosf(j * 0.17f) + 3.0f * sinf(i * 0.05f + j * 0.07f);
        G3DMesh *ter = g3d_primitive_terrain_from_heights(side, ws, hts, 1.0f);
        int tid = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
        G3DEntity *te = g3d_entity_impl_get(tid); te->mesh = ter; te->model_id = 0; ids[nid++] = tid;
        int onground[16], n = 0, hid = 0;
        for (int k = 0; k < 16; k++) {
            float z = 20.0f + k * 4.0f, x = (k % 2 ? -3.0f : 3.0f);
            int gi = (int)lrintf((x / ws + 0.5f) * (side - 1)), gj = (int)lrintf((z / ws + 0.5f) * (side - 1));
            float y = hts[gj * side + gi];
            /* the camera above the ground, looking along: things resting on the surface in plain view */
            onground[n++] = box(sc, cube, x, y + 1.0f, z, 2, 2, 2);
        }
        free(hts);
        g3d_camera_set_position_impl(cam, vec3_make(0, 25, 0));
        g3d_camera_look_at_impl(cam, vec3_make(0, 5, 40), vec3_make(0, 1, 0));
        g3d_camera_update(cam);
        Uint64 t0 = SDL_GetPerformanceCounter();
        for (int r = 0; r < 20; r++) g3d_softocc_frame(cam, ids, nid);
        double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency() / 20.0;
        g3d_softocc_stats(&o, &t, &h);
        for (int k = 0; k < n; k++) if (!visible(onground[k])) hid++;
        printf("big terrain: %d occluders, %d triangles, %d hidden, %.2f ms per frame\n", o, t, h, ms);
        check("nothing resting on a reduced terrain is hidden by it", hid == 0);
        check("the pass costs under 2 ms", ms < 2.0);
    }
    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
