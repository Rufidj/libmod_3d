/*
 * libmod_3d_rt.c - Trazado de rayos (Vulkan con VK_KHR_ray_query; en OpenGL no hay y todo sigue como siempre).
 *
 * Sombra del sol por rayos y reflejos (charcos, suelo mojado, superficies brillantes). Cada fotograma se rehace la TLAS con las mallas de las entidades (cada malla tiene
 * su BLAS, hecha una vez; las de piel por CPU se reajustan cuando se mueven) y el PBR lanza un rayo hacia el sol
 * (g3d_shader_load_phong_rt). La vegetacion por instancias y los sprites siguen en el mapa de sombras, que con el
 * trazado ya no lleva las entidades.
 *
 * Se enciende con g3d_rt_set(1), G3D_RT=1 en el entorno o raytracing=1 en g3d.cfg. Sin soporte, g3d_rt_enabled() es 0.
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

static int g_rt_want = -1;          /* -1: aun sin decidir (entorno / g3d.cfg) */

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
/* reflejos: con el trazado encendido, si el dispositivo los admite (G3D_RT_REFL=0 o g3d_rt_set_reflections(0) los quita) */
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
/* la BLAS de la malla (la crea la primera vez; si es de piel, la reajusta una vez por fotograma) */
/* Mallas con piel deformadas en la GPU: la BLAS se reajusta una vez cada g_rt_piel_cada fotogramas (G3D_RT_SKIN_CADA, 2 por
   omision) a menos de g_rt_piel_cerca unidades de la camara (G3D_RT_SKIN_CERCA, 30), el doble de espaciado hasta el doble de
   esa distancia y el cuadruple mas lejos; las mallas se reparten entre fotogramas y sus posiciones se calculan en la CPU solo
   entonces. Lo unico que lleva retraso es la postura de brazos y piernas en sombras y reflejos: la entidad esta donde toca. */
extern void g3d_skin_rt_positions(G3DMesh *mesh);
extern G3DCamera *g3d_renderer_get_camera(void);
static int g_rt_piel_cada = -1;
static float g_rt_piel_cerca = 30.0f;
static rhi_blas *mesh_blas(G3DMesh *m, const Mat4 *w) {
    if (!m->vertices || !m->indices || m->vertex_count < 3 || m->index_count < 3) return NULL;
    int gpu = m->skinned && m->skin_gpu;
    if (!m->rt_blas) {
        if (gpu) g3d_skin_rt_positions(m);
        m->rt_blas = rhi_vk_blas_create(&m->vertices[0].position[0], &m->vertices[0].texcoord[0], sizeof(G3DVertex), m->vertex_count, m->indices, m->index_count, m->skinned);
        m->rt_stamp = g_rt_frame;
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
            unsigned turno = (unsigned)((uintptr_t)m >> 6) * 2654435761u >> 16;   /* el reparto: fijo para cada malla */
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

/* Matriz utilizable como instancia: finita, sin valores enormes y con escala no nula. Para cada rayo la GPU usa su inversa:
   una casi singular (escala ~1e-44, vista en piezas animadas cuyo nodo no tiene pose) hace que el recorrido de todos los
   rayos se dispare (de 1 ms a 50 ms en la seleccion de Karts) aunque la pieza ni se vea. */
static int g_rt_malas;
static int rt_matriz_sana(const float *m) {
    for (int k = 0; k < 16; k++) { float x = m[k]; if (!(x == x) || x > 1e6f || x < -1e6f) return 0; }
    float det = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
    if (!(det > 1e-9f || det < -1e-9f)) return 0;
    return 1;
}
/* Antes de la pasada principal: la TLAS de este fotograma con las entidades de la escena activa. */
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
        if (e->opacity < 0.8f) continue;                 /* lo translucido (marcas, humo, cristales) no hace sombra */
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 w = g3d_entity_impl_get_world_matrix(ents[i]);
        if (m->anim_node >= 0 && e->anim_model) {        /* pieza con animacion de nodo: como en la pasada principal */
            G3DModel *am = (G3DModel *)e->anim_model;
            if (am->node_global && m->anim_node < am->node_count) {
                Mat4 offm = mat4_translate(am->skin_offset[0], am->skin_offset[1], am->skin_offset[2]);
                w = mat4_multiply(w, mat4_multiply(offm, am->node_global[m->anim_node]));
            }
        }
        if (!rt_matriz_sana(w.m)) { g_rt_malas++; continue; }   /* una matriz degenerada rompe el recorrido de TODOS los rayos */
        rhi_blas *b = mesh_blas(m, &w);
        if (!b) continue;
        /* lo que los reflejos necesitan del material: textura de color, color (con el tinte de la entidad) y si es pantalla */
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
        if (dbg && (k++ % 120) == 0) fprintf(stderr, "G3D-RT: instancias=%d blas_nuevas=%d reajustes=%d descartadas(matriz)=%d\n", g_rt_ninst, g_rt_nblas, g_rt_nrefit, g_rt_malas); }
    g_rt_malas = 0;
#endif
}
