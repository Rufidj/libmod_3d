/* Dents (g3d_entity_impl_dent) split across threads: on the CPU, no window.
   The pieces of a dent are split and dented at the same time on the job system's threads. Checks that:
     - the result is the same, byte for byte, with threads and with G3D_JOBS=0 (all on one thread)
     - what was sent to the "GPU" (a fake backend that keeps the buffers in memory) is exactly the mesh
     - the hit moved vertices, only near it, and the far piece was not copied
     - G3D_ENTITY_DENT_RESET leaves every piece as it was */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include "g_rhi.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_primitives.h"
#include "libmod_3d_jobs.h"

static int fails = 0;
static void check(const char *w, int ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", w); if (!ok) fails++; }

/* ---- a fake GPU: buffers in memory; a write out of range is an error ---- */
typedef struct { size_t size; unsigned char *data; } FakeBuf;
static int bad_writes = 0;
static rhi_buffer *fb_create(rhi_buffer_kind k, rhi_usage u, size_t size, const void *data) {
    (void)k; (void)u;
    FakeBuf *b = (FakeBuf *)calloc(1, sizeof(FakeBuf));
    b->size = size; b->data = (unsigned char *)calloc(1, size ? size : 1);
    if (data) memcpy(b->data, data, size);
    return (rhi_buffer *)b;
}
static void fb_update(rhi_buffer *rb, size_t off, size_t size, const void *data) {
    FakeBuf *b = (FakeBuf *)rb;
    if (off + size > b->size) { bad_writes++; return; }
    memcpy(b->data + off, data, size);
}
static rhi_geometry *fb_geo(const rhi_vertex_layout *l, rhi_buffer *v, rhi_buffer *i, rhi_index_type t) {
    (void)l; (void)v; (void)i; (void)t; return (rhi_geometry *)calloc(1, 16);
}
static uint32_t fb_id(const rhi_buffer *b) { (void)b; return 0; }
static uint32_t fb_vao(const rhi_geometry *g) { (void)g; return 0; }
static rhi_backend_ops fake;

/* ---- the "car": a root with several pieces of its own mesh each ---- */
#define NP 9
static int root, piece[NP];
static G3DMesh *orig[NP];
static void build(int sc) {
    root = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
    for (int p = 0; p < NP; p++) {
        G3DMesh *m = p == NP - 1 ? g3d_primitive_create_cube() : g3d_primitive_create_sphere(p == 0 ? 160 : 24 + p * 4);
        snprintf(m->name, sizeof(m->name), p == NP - 1 ? "far" : "panel%d", p);
        g3d_mesh_calculate_bounds(m);
        orig[p] = m;
        float x = p == NP - 1 ? 40.0f : (p % 4) * 0.6f - 0.9f, y = p == NP - 1 ? 0.0f : (p / 4) * 0.5f;
        int id = g3d_entity_impl_spawn(sc, 0, x, y, 0);
        G3DEntity *e = g3d_entity_impl_get(id);
        e->mesh = m; e->model_id = 0;
        g3d_entity_impl_set_parent(id, root);
        piece[p] = id;
    }
}
static void hits(void) {
    g3d_entity_impl_dent(root, "", 0.0f, 0.3f, 0.6f, 0.0f, 0.0f, -1.0f, 1.2f, 0.25f, 0.45f);
    g3d_entity_impl_dent(root, "", -0.6f, 0.0f, 0.5f, 0.2f, 0.0f, -1.0f, 0.8f, 0.15f, 0.0f);
    g3d_entity_impl_dent(root, "!panel3", 0.6f, 0.5f, -0.5f, 0.0f, -0.3f, 1.0f, 1.0f, -0.12f, 1.0f);
}
/* a copy of every piece's current mesh (vertices and indices) */
typedef struct { uint32_t vc, ic; G3DVertex *v; uint32_t *i; } Snap;
static void snap(Snap *s) {
    for (int p = 0; p < NP; p++) {
        G3DMesh *m = (G3DMesh *)g3d_entity_impl_get(piece[p])->mesh;
        s[p].vc = m->vertex_count; s[p].ic = m->index_count;
        s[p].v = (G3DVertex *)malloc(m->vertex_count * sizeof(G3DVertex)); memcpy(s[p].v, m->vertices, m->vertex_count * sizeof(G3DVertex));
        s[p].i = (uint32_t *)malloc(m->index_count * sizeof(uint32_t)); memcpy(s[p].i, m->indices, m->index_count * sizeof(uint32_t));
    }
}
static int same(const Snap *a, const Snap *b) {
    for (int p = 0; p < NP; p++)
        if (a[p].vc != b[p].vc || a[p].ic != b[p].ic || memcmp(a[p].v, b[p].v, a[p].vc * sizeof(G3DVertex)) ||
            memcmp(a[p].i, b[p].i, a[p].ic * sizeof(uint32_t))) return 0;
    return 1;
}
/* the fake GPU buffers hold exactly the mesh */
static int gpu_matches(void) {
    for (int p = 0; p < NP; p++) {
        G3DMesh *m = (G3DMesh *)g3d_entity_impl_get(piece[p])->mesh;
        if (m == orig[p]) continue;                          /* not copied: not touched */
        FakeBuf *vb = (FakeBuf *)m->rhi_vb, *ib = (FakeBuf *)m->rhi_ib;
        if (!vb || !ib) return 0;
        if (memcmp(vb->data, m->vertices, m->vertex_count * sizeof(G3DVertex))) return 0;
        if (memcmp(ib->data, m->indices, m->index_count * sizeof(uint32_t))) return 0;
    }
    return 1;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    memset(&fake, 0, sizeof(fake));
    fake.buffer_create = fb_create; fake.buffer_update = fb_update; fake.geometry_create = fb_geo;
    fake.buffer_id = fb_id; fake.geometry_vao = fb_vao;
    rhi_register_backend(RHI_BACKEND_GL, &fake);
    rhi_select_backend(RHI_BACKEND_GL);              /* (the real GL one may already be the current one) */
    int sc = g3d_scene_impl_create("dent");
    g3d_scene_impl_set_active(sc);
    build(sc);

    Snap before[NP], thr[NP], one[NP];
    snap(before);
    setenv("G3D_JOBS", "4", 1);
    hits();
    printf("with %d worker threads: %d dented copies\n", g3d_jobs_workers(), g3d_entity_impl_dent_copies());
    snap(thr);
    check("the hits moved vertices", !same(before, thr));
    check("the far piece was not copied", g3d_entity_impl_get(piece[NP - 1])->mesh == orig[NP - 1]);
    check("the GPU buffers hold exactly the dented meshes", gpu_matches());
    check("no write past the end of a GPU buffer", bad_writes == 0);

    g3d_entity_impl_dent_reset(root);
    { Snap r[NP]; snap(r); check("reset leaves every piece as it was", same(before, r)); }
    check("after the reset the GPU buffers match too", gpu_matches());

    g3d_jobs_shutdown();
    setenv("G3D_JOBS", "0", 1);
    hits();
    printf("with %d worker threads\n", g3d_jobs_workers());
    snap(one);
    check("the same result with threads and on one thread", same(thr, one));
    check("the GPU buffers match on one thread too", gpu_matches());

    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
