/*
 * libmod_3d_rt.c - Ray tracing (Vulkan with VK_KHR_ray_query; OpenGL has none and everything stays as always).
 *
 * Sun shadow by rays and reflections (puddles, wet ground, shiny surfaces). Every frame the TLAS is rebuilt with the
 * entities' meshes (each mesh has its BLAS, built once; CPU-skinned ones are refitted when they move) and the PBR casts
 * a ray towards the sun (g3d_shader_load_phong_rt). Instanced vegetation and sprites stay in the shadow map, which with
 * ray tracing no longer carries the entities.
 *
 * Turned on with g3d_rt_set(1), G3D_RT=1 in the environment or raytracing=1 in g3d.cfg. Without support, g3d_rt_enabled() is 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "libmod_3d_rhi.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_math.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_camera.h"
#include <math.h>

extern int g3d_dev_cfg_pub(const char *key, int def);

static int g_rt_want = -1;          /* -1: not decided yet (environment / g3d.cfg) */

int g3d_rt_available(void) {
#ifdef G3D_HAVE_VULKAN
    return rhi_backend_current() == RHI_BACKEND_VULKAN && rhi_vk_rt_supported();
#else
    return 0;
#endif
}
int g3d_rt_enabled(void) {
    if (g_rt_want < 0) { const char *e = getenv("G3D_RT"); g_rt_want = e ? atoi(e) != 0 : g3d_dev_cfg_pub("raytracing", 0) != 0; }
    return g_rt_want && g3d_rt_available();
}
void g3d_rt_set(int on) { g_rt_want = on ? 1 : 0; }
/* reflections: with ray tracing on, if the device supports them (G3D_RT_REFL=0 or g3d_rt_set_reflections(0) turns them off) */
static int g_rt_refl_want = -1;
int g3d_rt_reflections(void) {
#ifdef G3D_HAVE_VULKAN
    if (g_rt_refl_want < 0) { const char *e = getenv("G3D_RT_REFL"); g_rt_refl_want = e ? atoi(e) != 0 : g3d_dev_cfg_pub("raytracing_reflections", 1) != 0; }
    return g_rt_refl_want && rhi_vk_rt_reflections();
#else
    return 0;
#endif
}
void g3d_rt_set_reflections(int on) { g_rt_refl_want = on ? 1 : 0; }

void g3d_rt_mesh_free(G3DMesh *m) {
#ifdef G3D_HAVE_VULKAN
    if (m && m->rt_blas) { rhi_vk_blas_destroy((rhi_blas *)m->rt_blas); m->rt_blas = NULL; }
#else
    (void)m;
#endif
}

#ifdef G3D_HAVE_VULKAN
static unsigned int g_rt_frame;
static int g_rt_ninst, g_rt_nblas, g_rt_nrefit;
/* the mesh's BLAS (created the first time; if skinned, refitted once per frame) */
/* Skinned meshes deformed on the GPU: the BLAS is refitted once every g_rt_piel_cada frames (G3D_RT_SKIN_CADA, 2 by
   default) within g_rt_piel_cerca units of the camera (G3D_RT_SKIN_CERCA, 30), twice the spacing up to twice that
   distance and four times further away; meshes are spread across frames and their positions are computed on the CPU
   only then. The only thing that lags is the pose of arms and legs in shadows and reflections: the entity is where it should be. */
extern void g3d_skin_rt_positions(G3DMesh *mesh);
extern G3DCamera *g3d_renderer_get_camera(void);
static int g_rt_piel_cada = -1;
static float g_rt_piel_cerca = 30.0f;
/* Rebuilds of deformed meshes whose triangles changed (dents): at most this many triangles a frame (G3D_RT_REBUILD_TRIS);
   the rest keep their previous BLAS a few frames more. Five dents in one crash rebuilt some forty pieces at once:
   17 ms of GPU in that frame. */
static long g_rt_rebuild_max = -1, g_rt_rebuild_used;
static unsigned int g_rt_rebuild_frame;
static int rt_rebuild_ok(const G3DMesh *m) {
    if (g_rt_rebuild_max < 0) { const char *e = getenv("G3D_RT_REBUILD_TRIS"); g_rt_rebuild_max = e ? atol(e) : 40000; }
    if (g_rt_rebuild_frame != g_rt_frame) { g_rt_rebuild_frame = g_rt_frame; g_rt_rebuild_used = 0; }
    long t = (long)(m->index_count / 3);
    if (g_rt_rebuild_used > 0 && g_rt_rebuild_used + t > g_rt_rebuild_max) return 0;   /* (one always fits) */
    g_rt_rebuild_used += t;
    return 1;
}
static rhi_blas *mesh_blas(G3DMesh *m, const Mat4 *w) {
    if (!m->vertices || !m->indices || m->vertex_count < 3 || m->index_count < 3) return NULL;
    int gpu = m->skinned && m->skin_gpu;
    if (m->rt_blas && m->rt_deform && m->rt_dirty == 2) {   /* a dent split triangles: rebuilt when the budget allows */
        if (!rt_rebuild_ok(m)) return (rhi_blas *)m->rt_blas;
        rhi_vk_blas_destroy((rhi_blas *)m->rt_blas); m->rt_blas = NULL;
    }
    if (!m->rt_blas) {
        if (gpu) g3d_skin_rt_positions(m);
        m->rt_blas = rhi_vk_blas_create(&m->vertices[0].position[0], &m->vertices[0].texcoord[0], sizeof(G3DVertex), m->vertex_count, m->indices, m->index_count, m->skinned || m->wld_dynamic || m->rt_deform);
        m->rt_stamp = g_rt_frame; m->rt_dirty = 0;
    } else if ((m->wld_dynamic || m->rt_deform) && m->rt_dirty) {   /* a .wld door or lift that moved, a dent that only moved vertices: refitted (same triangles) */
        rhi_vk_blas_update((rhi_blas *)m->rt_blas, &m->vertices[0].position[0], sizeof(G3DVertex));
        m->rt_stamp = g_rt_frame; m->rt_dirty = 0;
    } else if (m->skinned && m->rt_stamp != g_rt_frame) {
        if (gpu) {
            if (g_rt_piel_cada < 0) {
                const char *e = getenv("G3D_RT_SKIN_CADA"); g_rt_piel_cada = e ? atoi(e) : 2; if (g_rt_piel_cada < 1) g_rt_piel_cada = 1;
                e = getenv("G3D_RT_SKIN_CERCA"); if (e) g_rt_piel_cerca = (float)atof(e);
            }
            unsigned cada = (unsigned)g_rt_piel_cada;
            const G3DCamera *cam = g3d_renderer_get_camera();
            if (cam) {
                float dx = w->m[12] - cam->position.x, dy = w->m[13] - cam->position.y, dz = w->m[14] - cam->position.z;
                float d2 = dx * dx + dy * dy + dz * dz, c2 = g_rt_piel_cerca * g_rt_piel_cerca;
                if (d2 > 4.0f * c2) cada *= 4; else if (d2 > c2) cada *= 2;
            }
            unsigned turno = (unsigned)((uintptr_t)m >> 6) * 2654435761u >> 16;   /* the spread: fixed for each mesh */
            if ((g_rt_frame + turno) % cada != 0 && g_rt_frame - m->rt_stamp < cada)
                return (rhi_blas *)m->rt_blas;
            g3d_skin_rt_positions(m);
        }
        rhi_vk_blas_update((rhi_blas *)m->rt_blas, &m->vertices[0].position[0], sizeof(G3DVertex));
        m->rt_stamp = g_rt_frame;
    }
    return (rhi_blas *)m->rt_blas;
}
#endif

/* Matrix usable as an instance: finite, no huge values and non-zero scale. For each ray the GPU uses its inverse:
   a nearly singular one (scale ~1e-44, seen in animated parts whose node has no pose) makes the traversal of all
   rays explode (from 1 ms to 50 ms in the Karts selection screen) even if the part is not visible. */
static int g_rt_malas;
static int rt_matriz_sana(const float *m) {
    for (int k = 0; k < 16; k++) { float x = m[k]; if (!(x == x) || x > 1e6f || x < -1e6f) return 0; }
    float det = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
    if (!(det > 1e-9f || det < -1e-9f)) return 0;
    return 1;
}
/* Before the main pass: this frame's TLAS with the entities of the active scene. */
void g3d_rt_frame(void) {
#ifdef G3D_HAVE_VULKAN
    if (!g3d_rt_enabled()) return;
    g_rt_frame++;
    rhi_vk_tlas_begin();
    int n = 0;
    int *ents = g3d_scene_impl_get_entities(&n);
    for (int i = 0; i < n; i++) {
        G3DEntity *e = g3d_entity_impl_get(ents[i]);
        if (!e || !e->active || !e->mesh) continue;
        if (e->opacity < 0.8f) continue;                 /* translucent things (decals, smoke, glass) cast no shadow */
        if (e->mesh && ((G3DMesh *)e->mesh)->blend_alpha > 0.0f) continue;   /* glass: the sun goes through it */
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 w = g3d_entity_impl_get_world_matrix(ents[i]);
        if (m->anim_node >= 0 && e->anim_model) {        /* part with node animation: as in the main pass */
            G3DModel *am = (G3DModel *)e->anim_model;
            if (am->node_global && m->anim_node < am->node_count) {
                Mat4 offm = mat4_translate(am->skin_offset[0], am->skin_offset[1], am->skin_offset[2]);
                w = mat4_multiply(w, mat4_multiply(offm, am->node_global[m->anim_node]));
            }
        }
        if (!rt_matriz_sana(w.m)) { g_rt_malas++; continue; }   /* a degenerate matrix breaks the traversal of ALL rays */
        rhi_blas *b = mesh_blas(m, &w);
        if (!b) continue;
        /* what reflections need from the material: color texture, color (with the entity tint) and whether it is a screen */
        int tex = -1; uint32_t rgba = 0xFFFFFFFFu, fl = 0;
        {   G3DMaterial *mt = e->material_id >= 0 ? g3d_material_impl_get(e->material_id) : NULL;
            float c[3] = { 1, 1, 1 };
            if (mt) {
                for (int k = 0; k < 3; k++) c[k] = mt->color[k];
                G3DTexture *at = (G3DTexture *)mt->albedo_texture;
                if (at && at->rhi) tex = rhi_vk_rt_texture_slot(at->rhi);
                if (mt->screen) fl |= 1;
            }
            rgba = 0xFF000000u;
            for (int k = 0; k < 3; k++) {
                float v = c[k] * e->tint[k]; v = v < 0 ? 0 : v > 1 ? 1 : v;
                rgba |= (uint32_t)(sqrtf(v) * 255.0f + 0.5f) << (8 * k);
            }
        }
        rhi_vk_tlas_add(b, w.m, 0xFF, tex, rgba, fl, m->emissive);
    }
    rhi_vk_tlas_build();
    g_rt_ninst = rhi_vk_rt_stats(&g_rt_nblas, &g_rt_nrefit);
    {   static int dbg = -1; static unsigned int k; if (dbg < 0) dbg = getenv("G3D_RT_DEBUG") != NULL;
        if (dbg && (k++ % 120) == 0) fprintf(stderr, "G3D-RT: instances=%d new_blas=%d refits=%d dropped(matrix)=%d\n", g_rt_ninst, g_rt_nblas, g_rt_nrefit, g_rt_malas); }
    g_rt_malas = 0;
#endif
}
