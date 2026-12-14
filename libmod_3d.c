/*
 * libmod_3d.c - Modern 3D Engine for BennuGD2
 *
 * Core module initialization and lifecycle
 * Individual subsystems (camera, renderer, assets) are in separate modules
 */

#include "libmod_3d.h"
#include "libmod_3d_rhi.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"

#include "libmod_3d_material.h"
#include "libmod_3d_light.h"
#include "libmod_3d_primitives.h"
#include "libmod_3d_lvl.h"
#include "libmod_3d_terrain.h"
#include "libmod_3d_zone.h"
#include "libmod_3d_water.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_render.h"
#include "libmod_3d_water_splash.h"
#include "libmod_3d_scatter.h"
#include "libmod_3d_watersim.h"
#include "libmod_3d_fire.h"
#include "libmod_3d_fx.h"
#include "libmod_3d_weather.h"
#include "libmod_3d_obj.h"
#include "libmod_3d_fbx.h"
#include "libmod_3d_flow.h"
#include "libmod_3d_particles.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_occlusion.h"
#include "libmod_3d_smaa.h"
#include "libmod_3d_fsr.h"
#include "libmod_3d_trlevel.h"
#include "libmod_3d_physics.h"
#include "libmod_3d_anim.h"
#include "libmod_3d_collide.h"
#include "libmod_3d_mirror.h"
#include "libmod_3d_instance.h"
#include "libmod_3d_stream.h"
#include "libmod_3d_worldgen.h"
#include "libmod_3d_prefab.h"
#include "libmod_3d_scenefile.h"
#include "libmod_3d_road.h"
#include "libmod_3d_voxterrain.h"
#include "libmod_3d_pick.h"
#include "libmod_3d_paint.h"
#include "libmod_3d_cloth.h"
#include "libmod_3d_rope.h"
#include "libmod_3d_sprite.h"

#include <SDL.h>
#include "SDL_gpu.h"
#include "xstrings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <stddef.h>

/* ============================================================================
   GLOBAL STATE
   ============================================================================
 */

static int g_3d_initialized = 0;
static int64_t g3d_engine_obj_id = 0;

/* C_3D ctype value — must match the constant exported in libbggfx_exports.h */
#define C_3D_CTYPE 2

/* Indices into libmod_3d locals_fixup[] (same order as DLVARFIXUP in exports) */
enum {
    LOC3D_CSUBTYPE = 0,
    LOC3D_COORDX,
    LOC3D_COORDY,
    LOC3D_COORDZ,
    LOC3D_ANGLE_X,
    LOC3D_ANGLE_Y,
    LOC3D_ANGLE_Z,
    LOC3D_SIZE,
    LOC3D_SIZE_X,
    LOC3D_SIZE_Y,
    LOC3D_SIZE_Z,
    LOC3D_ENTITY,
    LOC3D_TARGET_X,
    LOC3D_TARGET_Y,
    LOC3D_TARGET_Z,
    LOC3D_FOV,
    LOC3D_INTENSITY,
    LOC3D_RANGE,
    LOC3D_CONE_ANGLE,
    LOC3D_WIND,
    LOC3D_DRAW_DIST,
    LOC3D_SOLID,
    LOC3D_W_WAVES,
    LOC3D_W_LEN,
    LOC3D_W_SPEED,
    LOC3D_W_FOAM,
    LOC3D_W_SURF,
    LOC3D_W_SPLASH,
    LOC3D_W_EVAP,
    LOC3D_W_FLOW,
    LOC3D_ALPHA,
    LOC3D_COLORR,
    LOC3D_COLORG,
    LOC3D_COLORB,
    LOC3D_BLENDMODE,
    LOC3D_BLEND_SRC_RGB,
    LOC3D_BLEND_DST_RGB,
    LOC3D_BLEND_SRC_ALPHA,
    LOC3D_BLEND_DST_ALPHA,
    LOC3D_BLEND_EQ_RGB,
    LOC3D_BLEND_EQ_ALPHA,
    LOC3D_FILE,
    LOC3D_GRAPH,
    LOC3D_FLAGS,
    LOC3D_SPR_COLS,
    LOC3D_SPR_ROWS,
    LOC3D_SPR_FRAME
};

DLVARFIXUP __bgdexport( libmod_3d, locals_fixup )[] = {
    { "csubtype"  , NULL, -1, -1 },
    { "x"         , NULL, -1, -1 },
    { "y"         , NULL, -1, -1 },
    { "z"         , NULL, -1, -1 },
    { "angle_x"   , NULL, -1, -1 },
    { "angle_y"   , NULL, -1, -1 },
    { "angle_z"   , NULL, -1, -1 },
    { "size"      , NULL, -1, -1 },
    { "size_x"    , NULL, -1, -1 },
    { "size_y"    , NULL, -1, -1 },
    { "size_z"    , NULL, -1, -1 },
    { "entity"    , NULL, -1, -1 },
    { "target_x"  , NULL, -1, -1 },
    { "target_y"  , NULL, -1, -1 },
    { "target_z"  , NULL, -1, -1 },
    { "fov"       , NULL, -1, -1 },
    { "intensity" , NULL, -1, -1 },
    { "range"     , NULL, -1, -1 },
    { "cone_angle", NULL, -1, -1 },
    { "wind"      , NULL, -1, -1 },
    { "draw_dist" , NULL, -1, -1 },
    { "solid"     , NULL, -1, -1 },
    { "water.waves"      , NULL, -1, -1 },
    { "water.wave_len"   , NULL, -1, -1 },
    { "water.wave_speed" , NULL, -1, -1 },
    { "water.foam"       , NULL, -1, -1 },
    { "water.surf"       , NULL, -1, -1 },
    { "water.splash"     , NULL, -1, -1 },
    { "water.evaporation", NULL, -1, -1 },
    { "water.flow"       , NULL, -1, -1 },
    /* BennuGD's per-graphic locals (declared by libbggfx) - resolved by NAME to
       the SAME process storage, so g3d entities can obey the standard alpha /
       color / blend locals with the normal LOCBYTE/LOCINT64 macros. */
    { "alpha"     , NULL, -1, -1 },
    { "color_r"   , NULL, -1, -1 },
    { "color_g"   , NULL, -1, -1 },
    { "color_b"   , NULL, -1, -1 },
    { "blendmode" , NULL, -1, -1 },
    { "custom_blendmode.src_rgb"       , NULL, -1, -1 },
    { "custom_blendmode.dst_rgb"       , NULL, -1, -1 },
    { "custom_blendmode.src_alpha"     , NULL, -1, -1 },
    { "custom_blendmode.dst_alpha"     , NULL, -1, -1 },
    { "custom_blendmode.equation_rgb"  , NULL, -1, -1 },
    { "custom_blendmode.equation_alpha", NULL, -1, -1 },
    /* Un sprite 3D se maneja con los locales de siempre: 'file' y 'graph' eligen
       el grafico (animar = cambiar graph) y 'flags' el espejo. */
    { "file"      , NULL, -1, -1 },
    { "graph"     , NULL, -1, -1 },
    { "flags"     , NULL, -1, -1 },
    /* Hoja de sprites: un solo grafico partido en celdas (cols x filas) del que
       se dibuja el fotograma 'sprite.frame'. Con 0 columnas se usa el grafico
       entero, que es el caso del FPG. */
    { "sprite.cols" , NULL, -1, -1 },
    { "sprite.rows" , NULL, -1, -1 },
    { "sprite.frame", NULL, -1, -1 },
    { NULL        , NULL, -1, -1 }
};

/* ============================================================================
   CORE INITIALIZATION
   ============================================================================
 */

int g3d_engine_init(int width, int height) {
    if (g_3d_initialized) {
        fprintf(stderr, "G3D: Engine already initialized\n");
        return 0;
    }

    printf("G3D: Initializing 3D engine\n");
    printf("G3D: Display: %dx%d\n", width, height);

    /* Initialize renderer */
    if (!g3d_renderer_init(width, height)) {
        fprintf(stderr, "G3D: Renderer initialization failed\n");
        return 0;
    }

    g_3d_initialized = 1;
    printf("G3D: Engine initialized successfully\n");
    {   /* dev tuning (g3d.cfg): fsr_height=<px> renders at that height and upscales with FSR 1 */
        extern int g3d_dev_cfg_pub(const char *key, int def);
        int fh = g3d_dev_cfg_pub("fsr_height", 0);
        if (fh > 0) {
            int sharp = g3d_dev_cfg_pub("fsr_sharp_pct", 20);
            uint32_t dw = 0, dh = 0;
            g3d_renderer_get_display_size(&dw, &dh);
            if (dh > 0) {
                float sc = (float)fh / (float)dh; if (sc > 1.0f) sc = 1.0f;
                g3d_fsr_set_enabled(1);
                g3d_fsr_set_sharpness(sharp / 100.0f);
                g3d_renderer_set_render_scale(sc);
                printf("G3D: cfg FSR on: render %d of %u (scale %.3f, sharp %.2f)\n", fh, dh, sc, sharp / 100.0f);
            }
        }
    }

    return 1;
}

int g3d_engine_shutdown(void) {
    if (!g_3d_initialized)
        return 0;

    printf("G3D: Shutting down engine\n");

    g3d_cloth_shutdown();
    g3d_sky_shutdown();
    g3d_mirror_shutdown();
    g3d_instances_shutdown();
    g3d_prefab_shutdown();
    g3d_renderer_shutdown();

    g_3d_initialized = 0;
    printf("G3D: Engine shutdown complete\n");

    return 1;
}

int g3d_engine_render(void) {
    if (!g_3d_initialized)
        return 0;

    g3d_renderer_render();
    return 1;
}

/* ============================================================================
   BGD WRAPPERS (Simple delegation to C API)
   ============================================================================
 */



static void g3d_ensure_init(void) {
    if (g_3d_initialized) return;
    if (renderer_scaled_width > 0 && renderer_scaled_height > 0) {
        g3d_engine_init((int)renderer_scaled_width, (int)renderer_scaled_height);
        g3d_renderer_set_viewport_physical((uint32_t)renderer_offset_x, (uint32_t)renderer_offset_y,
                                           (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);
    }
}

/* Scene wrappers */
int64_t g3d_scene_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *name = (const char *)string_get(params[0]);
    int64_t result = g3d_scene_impl_create(name);
    string_discard(params[0]);
    return result;
}

int64_t g3d_scene_destroy_bgd(INSTANCE *my, int64_t *params) {
    int scene_id = (int)params[0];
    return g3d_scene_impl_destroy(scene_id);
}

int64_t g3d_scene_set_active_bgd(INSTANCE *my, int64_t *params) {
    int scene_id = (int)params[0];
    return g3d_scene_impl_set_active(scene_id);
}

/* Entity wrappers */
int64_t g3d_entity_spawn_bgd(INSTANCE *my, int64_t *params) {
    int scene_id = (int)params[0];
    int model_id = (int)params[1];
    float x = *(float *)&params[2];
    float y = *(float *)&params[3];
    float z = *(float *)&params[4];
    return g3d_entity_impl_spawn(scene_id, model_id, x, y, z);
}

int64_t g3d_entity_destroy_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    return g3d_entity_impl_destroy(entity_id);
}

/* Despawn a model spawned with g3d_model_spawn: destroys the root, all its
   submesh children and releases their private materials. Also works on a
   single entity+material (e.g. a fracture chunk). Use this to avoid leaking
   entity/material pool slots when spawning/despawning constantly. */
int64_t g3d_model_despawn_bgd(INSTANCE *my, int64_t *params) {
    int root_id = (int)params[0];
    return g3d_entity_impl_destroy_tree(root_id, 1);
}

int64_t g3d_entity_set_position_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    float x = *(float *)&params[1];
    float y = *(float *)&params[2];
    float z = *(float *)&params[3];
    return g3d_entity_impl_set_position(entity_id, x, y, z);
}

/* BGD angles use BennuGD's unit (thousandths of a degree, like sin/cos/angle);
   the C core uses radians. Convert only at this boundary. */
#define G3D_MD2RAD(md) ((float)((md) * 0.00001745329252))
#define G3D_RAD2MD(r)  ((float)((r) * 57295.7795131))

int64_t g3d_entity_set_rotation_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    float pitch = G3D_MD2RAD(*(float *)&params[1]);
    float yaw   = G3D_MD2RAD(*(float *)&params[2]);
    float roll  = G3D_MD2RAD(*(float *)&params[3]);
    return g3d_entity_impl_set_rotation(entity_id, pitch, yaw, roll);
}

int64_t g3d_entity_set_scale_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    float sx = *(float *)&params[1];
    float sy = *(float *)&params[2];
    float sz = *(float *)&params[3];
    return g3d_entity_impl_set_scale(entity_id, sx, sy, sz);
}

int64_t g3d_entity_get_rotation_bgd(INSTANCE *my, int64_t *params) {
    float p = 0, y = 0, r = 0;
    int ok = g3d_entity_impl_get_rotation((int)params[0], &p, &y, &r);
    if (params[1]) *(float *)params[1] = G3D_RAD2MD(p);
    if (params[2]) *(float *)params[2] = G3D_RAD2MD(y);
    if (params[3]) *(float *)params[3] = G3D_RAD2MD(r);
    return ok;
}

int64_t g3d_entity_get_position_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    float *x = (float *)params[1];
    float *y = (float *)params[2];
    float *z = (float *)params[3];
    return g3d_entity_impl_get_position(entity_id, x, y, z);
}

int64_t g3d_entity_set_material_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    int material_id = (int)params[1];
    return g3d_entity_impl_set_material(entity_id, material_id);
}

/* Opacity from BennuGD's 0..255 `alpha` convention (255 = opaque). Applies to
   the whole model tree. Pass your process' `alpha` local straight in. */
int64_t g3d_entity_set_alpha_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    float a = (float)params[1] / 255.0f;
    return g3d_entity_impl_set_alpha(entity_id, a);
}

/* RGB tint from BennuGD's 0..255 color convention (255,255,255 = no tint). */
int64_t g3d_entity_set_color_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    return g3d_entity_impl_set_color(entity_id, (float)params[1] / 255.0f,
                                     (float)params[2] / 255.0f,
                                     (float)params[3] / 255.0f);
}

/* Blend mode, using BennuGD's blend_mode constants (BLEND_NORMAL, BLEND_ADD,
   BLEND_MULTIPLY, BLEND_SUBTRACT). Applies to the whole model tree. */
int64_t g3d_entity_set_blend_bgd(INSTANCE *my, int64_t *params) {
    return g3d_entity_impl_set_blend((int)params[0], (int)params[1]);
}

/* X-ray: g3d_entity_set_xray(entidad, 1) marca un muro; g3d_xray_update(camara, objetivo, radio, alfa_minimo, velocidad)
   se llama una vez por frame y desvanece los marcados que tapan al objetivo. */
int64_t g3d_entity_set_xray_bgd(INSTANCE *my, int64_t *params) {
    return g3d_entity_impl_set_xray((int)params[0], (int)params[1]);
}
int64_t g3d_xray_update_bgd(INSTANCE *my, int64_t *params) {
    float v[9];
    for (int i = 0; i < 9; i++) v[i] = *(float *)&params[i];
    g3d_xray_update(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    return 1;
}

int64_t g3d_entity_set_parent_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    int parent_id = (int)params[1];
    return g3d_entity_impl_set_parent(entity_id, parent_id);
}

int64_t g3d_entity_set_shadow_bgd(INSTANCE *my, int64_t *params) {
    G3DEntity *e = g3d_entity_impl_get((int)params[0]);
    if (!e) return 0;
    e->sombra_marcada = params[1] != 0;
    return 1;
}

/* Camera wrappers - backed by a small camera pool */
#define G3D_MAX_BGD_CAMERAS 16
static G3DCamera *g_bgd_cameras[G3D_MAX_BGD_CAMERAS] = {0};
static int g_bgd_camera_count = 0;

static G3DCamera *g3d_bgd_camera_get(int id) {
    if (id < 0 || id >= g_bgd_camera_count)
        return NULL;
    return g_bgd_cameras[id];
}

int64_t g3d_camera_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    if (g_bgd_camera_count >= G3D_MAX_BGD_CAMERAS)
        return -1;

    G3DCamera *cam = g3d_camera_impl_create(G3D_CAMERA_PERSPECTIVE);
    if (!cam)
        return -1;

    /* Sensible default perspective (aspect 16:9, 60 deg FOV) */
    g3d_camera_set_perspective(cam, 60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    g3d_camera_set_position_impl(cam, vec3_make(0, 0, 0));

    int id = g_bgd_camera_count++;
    g_bgd_cameras[id] = cam;
    return id;
}

int64_t g3d_camera_set_active_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    g3d_renderer_set_camera(cam);
    return 1;
}

int64_t g3d_camera_set_position_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    float x = *(float *)&params[1];
    float y = *(float *)&params[2];
    float z = *(float *)&params[3];
    g3d_camera_set_position_impl(cam, vec3_make(x, y, z));
    return 1;
}

int64_t g3d_camera_look_at_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    float tx = *(float *)&params[1];
    float ty = *(float *)&params[2];
    float tz = *(float *)&params[3];
    float ux = *(float *)&params[4];
    float uy = *(float *)&params[5];
    float uz = *(float *)&params[6];
    g3d_camera_look_at_impl(cam, vec3_make(tx, ty, tz), vec3_make(ux, uy, uz));
    return 1;
}

int64_t g3d_camera_free_bgd(INSTANCE *my, int64_t *params) { return 1; }
int64_t g3d_camera_update_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    g3d_camera_update(cam);
    return 1;
}

/* Entity mesh assignment */
int64_t g3d_entity_set_mesh_bgd(INSTANCE *my, int64_t *params) {
    int entity_id = (int)params[0];
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[1];

    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    /* Store full 64-bit pointer; flag model_id as "has mesh" */
    entity->mesh = (void *)mesh;
    entity->model_id = mesh ? 0 : -1;
    return 1;
}

/* Primitive mesh creation */
int64_t g3d_primitive_cube_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = g3d_primitive_create_cube();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* Columna de `blocks` bloques de alto con la textura repetida por bloque (ver g3d_primitive_create_column). */
int64_t g3d_primitive_column_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = g3d_primitive_create_column((int)params[0]);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* ---- Niveles binarios (.lvl): ver libmod_3d_lvl.h ---- */
int64_t g3d_lvl_load_bgd(INSTANCE *my, int64_t *params) {
    const char *path = (const char *)string_get(params[0]);
    G3DLvl *l = g3d_lvl_load(path);
    string_discard(params[0]);
    return l ? (int64_t)(intptr_t)l : 0;
}
int64_t g3d_lvl_free_bgd(INSTANCE *my, int64_t *params) { g3d_lvl_free((G3DLvl *)(intptr_t)params[0]); return 1; }
int64_t g3d_lvl_planes_bgd(INSTANCE *my, int64_t *params) { return g3d_lvl_plane_count((G3DLvl *)(intptr_t)params[0]); }
int64_t g3d_lvl_w_bgd(INSTANCE *my, int64_t *params) { return g3d_lvl_width((G3DLvl *)(intptr_t)params[0], (int)params[1]); }
int64_t g3d_lvl_h_bgd(INSTANCE *my, int64_t *params) { return g3d_lvl_height((G3DLvl *)(intptr_t)params[0], (int)params[1]); }
int64_t g3d_lvl_cell_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lvl_cell((G3DLvl *)(intptr_t)params[0], (int)params[1], (int)params[2], (int)params[3], (int)params[4]);
}

int64_t g3d_lvl_links_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_lvl_links((G3DLvl *)(intptr_t)params[0]));
    string_use(str);
    return str;
}

/* Padre de creacion: lo que se cree despues cuelga de esa entidad (-1 = nada). Ver g3d_entity_impl_set_spawn_parent. */
int64_t g3d_set_spawn_parent_bgd(INSTANCE *my, int64_t *params) { g3d_entity_impl_set_spawn_parent((int)params[0]); return 1; }

/* Cuña / rampa que sube hacia +x (ver g3d_primitive_create_wedge). */
int64_t g3d_primitive_wedge_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = g3d_primitive_create_wedge();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_sphere_bgd(INSTANCE *my, int64_t *params) {
    int segments = (int)params[0];
    G3DMesh *mesh = g3d_primitive_create_sphere(segments);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_plane_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = g3d_primitive_create_plane();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_terrain_bgd(INSTANCE *my, int64_t *params) {
    int grid = (int)params[0];
    float world_size = *(float *)&params[1];
    float height = *(float *)&params[2];
    float tiling = *(float *)&params[3];
    unsigned int seed = (unsigned int)params[4];
    G3DMesh *mesh =
        g3d_primitive_create_terrain(grid, world_size, height, tiling, seed);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_terrain_get_height_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float h = g3d_terrain_get_height(mesh, x, z);
    return (int64_t) * (int32_t *)&h;
}

int64_t g3d_terrain_raise_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float strength = *(float *)&params[4];
    return g3d_terrain_raise(mesh, x, z, radius, strength);
}

int64_t g3d_terrain_hole_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    return g3d_terrain_set_hole(mesh, *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], (int)params[4]);
}

int64_t g3d_terrain_smooth_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float amount = *(float *)&params[4];
    return g3d_terrain_smooth(mesh, x, z, radius, amount);
}

int64_t g3d_terrain_flatten_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float target = *(float *)&params[4];
    float amount = *(float *)&params[5];
    return g3d_terrain_flatten(mesh, x, z, radius, target, amount);
}

int64_t g3d_terrain_load_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    const char *path = (const char *)string_get(params[1]);
    int r = g3d_terrain_load(mesh, path);
    string_discard(params[1]);
    return r;
}

int64_t g3d_scene_set_terrain_collider_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = (G3DMesh *)(intptr_t)params[0];
    return g3d_scene_set_terrain_collider(mesh);
}

int64_t g3d_zone_init_bgd(INSTANCE *my, int64_t *params) {
    g3d_zone_init((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_zone_load_bgd(INSTANCE *my, int64_t *params) {
    const char *path = (const char *)string_get(params[0]);
    int r = g3d_zone_load(path);
    string_discard(params[0]);
    return r;
}
int64_t g3d_zone_blocked_bgd(INSTANCE *my, int64_t *params) {
    return g3d_zone_blocked(*(float *)&params[0], *(float *)&params[1], (int)params[2]);
}

int64_t g3d_primitive_cliffs_bgd(INSTANCE *my, int64_t *params) {
    int grid = (int)params[0];
    float world_size = *(float *)&params[1];
    float height = *(float *)&params[2];
    float tiling = *(float *)&params[3];
    unsigned int seed = (unsigned int)params[4];
    float steepness = *(float *)&params[5];
    float water_floor = *(float *)&params[6];
    G3DMesh *mesh = g3d_primitive_create_cliffs(grid, world_size, height, tiling,
                                                seed, steepness, water_floor);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_mountain_bgd(INSTANCE *my, int64_t *params) {
    int grid = (int)params[0];
    float world_size = *(float *)&params[1];
    float peak = *(float *)&params[2];
    float tiling = *(float *)&params[3];
    unsigned int seed = (unsigned int)params[4];
    float channel = *(float *)&params[5];
    G3DMesh *mesh = g3d_primitive_create_mountain(grid, world_size, peak, tiling,
                                                  seed, channel);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* Material texture assignment */
int64_t g3d_material_set_texture_bgd(INSTANCE *my, int64_t *params) {
    int material_id = (int)params[0];
    int texture_type = (int)params[1];
    G3DTexture *texture = (G3DTexture *)(intptr_t)params[2];

    G3DMaterial *material = g3d_material_impl_get(material_id);
    if (!material)
        return 0;

    /* Slot 0 = albedo: store the full 64-bit texture pointer */
    if (texture_type == 0) {
        material->albedo_texture = (void *)texture;
        material->albedo_texture_id = texture ? 0 : -1;
    } else {
        g3d_material_impl_set_map(material_id, texture_type, (void *)texture);
    }
    return 1;
}
/* Marca/desmarca un material como contorno toon (se dibuja con culling de caras
   frontales). Sirve para corregir la deteccion automatica del cargador glTF. */
int64_t g3d_material_set_outline_bgd(INSTANCE *my, int64_t *params) {
    G3DMaterial *material = g3d_material_impl_get((int)params[0]);
    if (!material) return 0;
    material->outline = (int)params[1] ? 1 : 0;
    return 1;
}

int64_t g3d_material_set_map_bgd(INSTANCE *my, int64_t *params) {
    /* (material, type 1=normal/2=metallic/3=roughness, texture handle) */
    g3d_material_impl_set_map((int)params[0], (int)params[1], (void *)(intptr_t)params[2]);
    return 1;
}

/* Texture & Model wrappers */
int64_t g3d_texture_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DTexture *tex = g3d_texture_load_impl(filename);
    string_discard(params[0]);
    if (!tex)
        return -1;
    g3d_texture_upload_gpu(tex);
    return (int64_t)(intptr_t)tex;
}

/* Load an original Tomb Raider level (.PHD/.TR2/.tr4/.TRC) with no conversion
   step. Returns the model handle, or -1. */
int64_t g3d_load_tr_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DModel *model = g3d_tr_load(filename);
    string_discard(params[0]);
    if (!model) return -1;
    return (int64_t)(intptr_t)model;
}

/* Which TR game a file is (1..5), 0 if it isn't a level. Doesn't load it. */
int64_t g3d_tr_probe_bgd(INSTANCE *my, int64_t *params) {
    const char *filename = (const char *)string_get(params[0]);
    int v = g3d_tr_probe(filename);
    string_discard(params[0]);
    return (int64_t)v;
}

int64_t g3d_model_load_gltf_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DModel *model = g3d_gltf_load_shared(filename);   /* static props shared */
    string_discard(params[0]);
    if (!model)
        return -1;
    return (int64_t)(intptr_t)model;
}

/* G3D_MODEL_UNLOAD(model): libera el modelo, sus mallas y sus texturas. Antes: destruir la escena y las colisiones que lo usan. */
int64_t g3d_model_unload_bgd(INSTANCE *my, int64_t *params) {
    if (params[0] == 0 || params[0] == -1) return 0;
    g3d_gltf_unload((G3DModel *)(intptr_t)params[0]);
    return 1;
}

int64_t g3d_gltf_set_recenter_bgd(INSTANCE *my, int64_t *params) {
    g3d_gltf_set_recenter((int)params[0]);
    return 1;
}

int64_t g3d_fbx_set_recenter_bgd(INSTANCE *my, int64_t *params) {
    g3d_fbx_set_recenter((int)params[0]);
    return 1;
}

/* Spatial chunking of map-scale models (-1 auto, 0 off, >0 cell size). */
int64_t g3d_gltf_set_chunking_bgd(INSTANCE *my, int64_t *params) {
    g3d_gltf_set_chunking(*(float *)&params[0]);
    return 1;
}

int64_t g3d_model_load_gltf_fractured_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DModel *model = g3d_gltf_load_fractured(filename);
    string_discard(params[0]);
    if (!model)
        return -1;
    return (int64_t)(intptr_t)model;
}

int64_t g3d_model_load_obj_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DModel *model = g3d_obj_load(filename);
    string_discard(params[0]);
    return model ? (int64_t)(intptr_t)model : -1;
}
int64_t g3d_model_load_fbx_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    G3DModel *model = g3d_fbx_load(filename);
    string_discard(params[0]);
    return model ? (int64_t)(intptr_t)model : -1;
}

int64_t g3d_model_mesh_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    if (!model || model->mesh_count == 0)
        return -1;
    return (int64_t)(intptr_t)&model->meshes[0];
}

int64_t g3d_model_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    if (!model || !model->albedo_texture)
        return -1;
    return (int64_t)(intptr_t)model->albedo_texture;
}

int64_t g3d_model_orient_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    float rx = *(float *)&params[1];
    float ry = *(float *)&params[2];
    float rz = *(float *)&params[3];
    g3d_model_orient(model, rx, ry, rz);
    return 1;
}

int64_t g3d_model_submesh_count_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    return model ? (int64_t)model->mesh_count : 0;
}

/* Build a simplified LOD copy of a submesh; returns a mesh handle usable in
   g3d_instances_create (for a distance LOD level). grid: cells along the longest
   axis (e.g. 10 aggressive .. 24 mild). */
int64_t g3d_model_submesh_lod_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int i = (int)params[1];
    int grid = (int)params[2];
    if (!model || i < 0 || i >= (int)model->mesh_count) return -1;
    G3DMesh *lod = g3d_mesh_simplify(&model->meshes[i], grid);
    return lod ? (int64_t)(intptr_t)lod : -1;
}

/* ---- Skeletal animation ---- */
int64_t g3d_model_anim_count_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    return (int64_t)g3d_model_animation_count(model);
}

int64_t g3d_model_anim_duration_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int anim = (int)params[1];
    float d = g3d_model_animation_duration(model, anim);
    return (int64_t) * (int32_t *)&d;
}

int64_t g3d_model_animate_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int anim = (int)params[1];
    float time = *(float *)&params[2];
    int loop = (int)params[3];
    g3d_model_animate(model, anim, time, loop);
    return 1;
}

int64_t g3d_model_animate_blend_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    g3d_model_animate_blend(model, (int)params[1], *(float *)&params[2],
                            (int)params[3], *(float *)&params[4],
                            *(float *)&params[5], (int)params[6]);
    return 1;
}

int64_t g3d_model_animate_all_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    float time = *(float *)&params[1];
    int loop = (int)params[2];
    g3d_model_animate_all(model, time, loop);
    return 1;
}

int64_t g3d_model_pose_begin_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_begin((G3DModel *)(intptr_t)params[0]);
    return 1;
}

int64_t g3d_model_pose_add_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_add((G3DModel *)(intptr_t)params[0], (int)params[1], *(float *)&params[2], (int)params[3]);
    return 1;
}

int64_t g3d_model_pose_apply_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_apply((G3DModel *)(intptr_t)params[0]);
    return 1;
}

int64_t g3d_model_rest_pose_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    g3d_model_rest_pose(model);
    return 1;
}

int64_t g3d_model_lock_root_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    g3d_model_set_lock_root(model, (int)params[1]);
    return 1;
}

/* ---- Collision ---- */
int64_t g3d_entity_set_collider_bgd(INSTANCE *my, int64_t *params) {
    G3DEntity *e = g3d_entity_impl_get((int)params[0]);
    if (e) e->collider = (int)params[1] ? 1 : 0;
    return 1;
}

int64_t g3d_collide_move_bgd(INSTANCE *my, int64_t *params) {
    float x = *(float *)&params[0];
    float y = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float height = *(float *)&params[4];
    float dx = *(float *)&params[5];
    float dz = *(float *)&params[6];
    return g3d_collide_move_character(x, y, z, radius, height, dx, dz);
}

int64_t g3d_collide_x_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_collide_result_x();
    return (int64_t) * (int32_t *)&v;
}

int64_t g3d_collide_z_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_collide_result_z();
    return (int64_t) * (int32_t *)&v;
}

int64_t g3d_collide_floor_bgd(INSTANCE *my, int64_t *params) {
    float x = *(float *)&params[0];
    float z = *(float *)&params[1];
    float radius = *(float *)&params[2];
    float feet = *(float *)&params[3];
    float v = g3d_collide_floor(x, z, radius, feet);
    return (int64_t) * (int32_t *)&v;
}

int64_t g3d_raycast_bgd(INSTANCE *my, int64_t *params) {
    float ox = *(float *)&params[0];
    float oy = *(float *)&params[1];
    float oz = *(float *)&params[2];
    float dx = *(float *)&params[3];
    float dy = *(float *)&params[4];
    float dz = *(float *)&params[5];
    float maxd = *(float *)&params[6];
    float v = g3d_collide_raycast(ox, oy, oz, dx, dy, dz, maxd);
    return (int64_t) * (int32_t *)&v;
}

int64_t g3d_ray_hit_x_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_collide_hit_x();
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_ray_hit_y_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_collide_hit_y();
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_ray_hit_z_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_collide_hit_z();
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_ray_entity_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_collide_hit_entity();
}

/* Full model height (max Y extent across all submeshes), as a float */
int64_t g3d_model_height_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    float h = 0.0f;
    if (model && model->mesh_count > 0) {
        float ymin = model->meshes[0].aabb_min[1];
        float ymax = model->meshes[0].aabb_max[1];
        for (uint32_t i = 1; i < model->mesh_count; i++) {
            if (model->meshes[i].aabb_min[1] < ymin) ymin = model->meshes[i].aabb_min[1];
            if (model->meshes[i].aabb_max[1] > ymax) ymax = model->meshes[i].aabb_max[1];
        }
        h = ymax - ymin;
    }
    return (int64_t) * (int32_t *)&h;
}

/* Largest overall extent (max of width/height/depth) across ALL submeshes.
   Use it to frame a whole model with a free camera regardless of its scale. */
int64_t g3d_model_size_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    float s = 0.0f;
    if (model && model->mesh_count > 0) {
        float mn[3], mx[3];
        for (int k = 0; k < 3; k++) { mn[k] = model->meshes[0].aabb_min[k]; mx[k] = model->meshes[0].aabb_max[k]; }
        for (uint32_t i = 1; i < model->mesh_count; i++)
            for (int k = 0; k < 3; k++) {
                if (model->meshes[i].aabb_min[k] < mn[k]) mn[k] = model->meshes[i].aabb_min[k];
                if (model->meshes[i].aabb_max[k] > mx[k]) mx[k] = model->meshes[i].aabb_max[k];
            }
        float ex = mx[0] - mn[0], ey = mx[1] - mn[1], ez = mx[2] - mn[2];
        s = ex; if (ey > s) s = ey; if (ez > s) s = ez;
    }
    return (int64_t) * (int32_t *)&s;
}

int64_t g3d_model_submesh_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int i = (int)params[1];
    if (!model || i < 0 || i >= (int)model->mesh_count)
        return -1;
    return (int64_t)(intptr_t)&model->meshes[i];
}

int64_t g3d_model_submesh_map_bgd(INSTANCE *my, int64_t *params) {
    /* (model, submesh, type 1=normal/2=metallic/3=roughness) -> texture handle or -1 */
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int i = (int)params[1], type = (int)params[2];
    if (!model || i < 0 || i >= (int)model->mesh_count) return -1;
    void **arr = (type == 1) ? model->mesh_normal : (type == 2) ? model->mesh_metallic :
                 (type == 3) ? model->mesh_roughness : NULL;
    if (!arr || !arr[i]) return -1;
    return (int64_t)(intptr_t)arr[i];
}

int64_t g3d_model_submesh_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int i = (int)params[1];
    if (!model || i < 0 || i >= (int)model->mesh_count || !model->mesh_textures ||
        !model->mesh_textures[i])
        return -1;
    return (int64_t)(intptr_t)model->mesh_textures[i];
}

/* 1 if submesh i is a TR water room (set by the Tomb Raider loader), else 0. */
int64_t g3d_model_submesh_is_water_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = (G3DModel *)(intptr_t)params[0];
    int i = (int)params[1];
    if (!model || i < 0 || i >= (int)model->mesh_count || !model->submesh_water) return 0;
    return (int64_t)model->submesh_water[i];
}

/* Case-insensitive substring (so "hand_r" finds "mixamorig:RightHand"). */
static int g3d_str_has_ci(const char *hay, const char *needle) {
    if (!hay || !needle) return 0;
    size_t nl = strlen(needle);
    if (nl == 0) return 0;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

/* Find a skeleton node (bone) by name (case-insensitive substring). -1 if none.
   For attaching weapons/props to a bone: find it once, then read its world
   position each frame (after g3d_model_animate) with G3D_MODEL_NODE_X/Y/Z. */
int64_t g3d_model_node_find_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *m = (G3DModel *)(intptr_t)params[0];
    const char *name = (const char *)string_get(params[1]);
    int r = -1;
    if (m && m->node_name && name) {
        for (int i = 0; i < m->node_count; i++)
            if (g3d_str_has_ci(m->node_name[i], name)) { r = i; break; }
    }
    string_discard(params[1]);
    return (int64_t)r;
}

/* Bone position in MODEL space (its animated global translation + skin offset),
   updated by the last g3d_model_animate. World = char_pos + Ry(scale*this). */
static float g3d_node_axis(void *mp, int node, int comp) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || !m->node_global || node < 0 || node >= m->node_count) return 0.0f;
    return m->node_global[node].m[12 + comp] + m->skin_offset[comp];
}
int64_t g3d_model_node_x_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_node_axis((void *)(intptr_t)params[0], (int)params[1], 0);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_model_node_y_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_node_axis((void *)(intptr_t)params[0], (int)params[1], 1);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_model_node_z_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_node_axis((void *)(intptr_t)params[0], (int)params[1], 2);
    return (int64_t) * (int32_t *)&v;
}

/* Per-submesh AABB in model space (centre + half-extents), for fracture chunks:
   each chunk = one submesh -> its own rigid body sized/placed from these. */
static float g3d_submesh_aabb(void *mp, int i, int comp, int half) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || i < 0 || i >= (int)m->mesh_count) return 0.0f;
    float lo = m->meshes[i].aabb_min[comp], hi = m->meshes[i].aabb_max[comp];
    return half ? (hi - lo) * 0.5f : (hi + lo) * 0.5f;
}
/* Expose a submesh's CPU vertex positions (+ triangle indices) so the physics
   backend can build convex hulls and static mesh colliders. Returns the vertex
   count (0 on failure); *pos -> first position, *stride_floats = floats between
   consecutive vertices. Declared in libmod_3d_physics.h and used by the Jolt
   backend. */
/* Cuantas submallas tiene un modelo. Lo pide la fisica para montar la colision
   del modelo ENTERO (una silla son asiento, patas y respaldo). */
int g3d_physics_submesh_count(void *mp) {
    G3DModel *m = (G3DModel *)mp;
    return m ? (int)m->mesh_count : 0;
}

/* 1 si la submalla es una pieza animada (puerta, roca que se rompe, mazo...). */
int g3d_physics_submesh_animated(void *mp, int i) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || i < 0 || i >= (int)m->mesh_count) return 0;
    return m->meshes[i].anim_node >= 0;
}

int g3d_physics_submesh_geom(void *mp, int i, const float **pos, int *stride_floats,
                             const unsigned int **indices, int *icount) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || i < 0 || i >= (int)m->mesh_count) return 0;
    G3DMesh *mesh = &m->meshes[i];
    if (!mesh->vertices || mesh->vertex_count == 0) return 0;
    if (m->mesh_outline && m->mesh_outline[i] == 2) return 0;        /* agua: no hace de suelo ni de pared */
    if (mesh->anim_node >= 0) {
        /* pieza animada: sus vertices estan en el espacio LOCAL del nodo; la colision (estatica) usa su pose de
           reposo ya colocada. Sin esa copia no colisiona (antes se apilaba, invisible, en el origen del modelo). */
        if (!mesh->phys_pos) return 0;
        if (pos)           *pos = mesh->phys_pos;
        if (stride_floats) *stride_floats = 3;
        if (indices)       *indices = mesh->indices;
        if (icount)        *icount = (int)mesh->index_count;
        return (int)mesh->vertex_count;
    }
    if (pos)           *pos = mesh->vertices[0].position;
    if (stride_floats) *stride_floats = (int)(sizeof(G3DVertex) / sizeof(float));
    if (indices)       *indices = mesh->indices;
    if (icount)        *icount = (int)mesh->index_count;
    return (int)mesh->vertex_count;
}

int64_t g3d_model_submesh_cx_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 0, 0); return (int64_t)*(int32_t*)&v; }
int64_t g3d_model_submesh_cy_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 1, 0); return (int64_t)*(int32_t*)&v; }
int64_t g3d_model_submesh_cz_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 2, 0); return (int64_t)*(int32_t*)&v; }
int64_t g3d_model_submesh_hx_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 0, 1); return (int64_t)*(int32_t*)&v; }
int64_t g3d_model_submesh_hy_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 1, 1); return (int64_t)*(int32_t*)&v; }
int64_t g3d_model_submesh_hz_bgd(INSTANCE *my, int64_t *params) { float v = g3d_submesh_aabb((void*)(intptr_t)params[0], (int)params[1], 2, 1); return (int64_t)*(int32_t*)&v; }

int64_t g3d_rigidbody_set_model_offset_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_model_offset((int)params[0], *(float*)&params[1], *(float*)&params[2], *(float*)&params[3]);
    return 1;
}

/* Merge ALL of a model's submeshes into one mesh (positions scaled by s), then
   decimate it -> a single low-poly mesh for the far-LOD of detailed multi-part
   models (e.g. a 61-submesh ship: 61 draws -> 1 far away). One texture only
   (the model albedo); fine at distance. Returns NULL if not worth it. */
static G3DMesh *build_model_merged_lod(G3DModel *model, float s) {
    if (!model || model->mesh_count < 4) return NULL;
    uint32_t tv = 0, ti = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++) { tv += model->meshes[i].vertex_count; ti += model->meshes[i].index_count; }
    if (tv < 48 || ti < 3) return NULL;
    /* Skip environment-scale models (whole maps): merging them would (a) alloc a
       giant temporary buffer and (b) collapse the ENTIRE map to one blob whenever
       the camera is far from the model origin -- which is always, inside a map.
       Such models keep per-submesh culling + per-mesh LOD instead. */
    if (tv > 1000000u || model->mesh_count > 512) return NULL;
    G3DVertex *verts = (G3DVertex *)malloc((size_t)tv * sizeof(G3DVertex));
    uint32_t *idx = (uint32_t *)malloc((size_t)ti * sizeof(uint32_t));
    if (!verts || !idx) { free(verts); free(idx); return NULL; }
    uint32_t vo = 0, io = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        G3DMesh *sm = &model->meshes[i];
        for (uint32_t v = 0; v < sm->vertex_count; v++) {
            verts[vo + v] = sm->vertices[v];
            verts[vo + v].position[0] *= s; verts[vo + v].position[1] *= s; verts[vo + v].position[2] *= s;
        }
        for (uint32_t k = 0; k < sm->index_count; k++) idx[io + k] = sm->indices[k] + vo;
        vo += sm->vertex_count; io += sm->index_count;
    }
    G3DMesh *merged = g3d_mesh_create("merged", verts, tv, idx, ti);
    free(verts); free(idx);
    if (!merged) return NULL;
    G3DMesh *lod = g3d_mesh_simplify(merged, 16);   /* decimate the whole thing */
    g3d_mesh_free(merged);
    return lod;
}

/* Spawn a whole model (all submeshes) under one empty root entity; returns the
   root id. Move/rotate/scale the root to move the entire model. */
int g3d_model_spawn(int scene_id, void *model_ptr, float x, float y, float z,
                    float height, float roty) {
    G3DModel *model = (G3DModel *)model_ptr;
    if (!model || model->mesh_count == 0) return -1;

    /* uniform scale so the model stands `height` tall (height<=0 keeps 1:1) */
    float s = 1.0f;
    if (height > 0.0f) {
        float ymin = model->meshes[0].aabb_min[1], ymax = model->meshes[0].aabb_max[1];
        for (uint32_t i = 1; i < model->mesh_count; i++) {
            if (model->meshes[i].aabb_min[1] < ymin) ymin = model->meshes[i].aabb_min[1];
            if (model->meshes[i].aabb_max[1] > ymax) ymax = model->meshes[i].aabb_max[1];
        }
        float mh = ymax - ymin;
        if (mh > 1e-6f) s = height / mh;
    }

    int root = g3d_entity_impl_spawn(scene_id, 0, x, y, z);   /* empty root (no mesh -> not drawn) */
    if (root < 0) return -1;
    g3d_entity_impl_set_rotation(root, 0.0f, roty, 0.0f);

    /* Submeshes that share the same maps share ONE material. Spatial chunking
       splits a submesh into many chunks that all keep the source's textures, so
       a material each would burn through the pool (a 158-unit map chunked at 1
       unit made 9073 submeshes and hit "Max materials reached" 4984 times -
       every one of those rendered untextured). Reusing also cuts state changes. */
    void **key_alb = (void **)calloc(model->mesh_count, sizeof(void *));
    void **key_nrm = (void **)calloc(model->mesh_count, sizeof(void *));
    void **key_met = (void **)calloc(model->mesh_count, sizeof(void *));
    void **key_rgh = (void **)calloc(model->mesh_count, sizeof(void *));
    int *key_mat = (int *)calloc(model->mesh_count, sizeof(int));
    unsigned char *key_out = (unsigned char *)calloc(model->mesh_count, 1);
    float *key_gl = (float *)calloc(model->mesh_count * 2, sizeof(float));   /* material pulido del glTF (G3DMesh.gloss) */
    int key_count = 0;

    for (uint32_t j = 0; j < model->mesh_count; j++) {
        void *alb = model->mesh_textures ? model->mesh_textures[j] : NULL;
        void *nrm = model->mesh_normal ? model->mesh_normal[j] : NULL;
        void *met = model->mesh_metallic ? model->mesh_metallic[j] : NULL;
        void *rgh = model->mesh_roughness ? model->mesh_roughness[j] : NULL;
        /* La cascara de contorno no lleva texturas, igual que otros materiales
           planos, asi que entra en la clave: si no, se fusionarian y el contorno
           acabaria aplicandose a piezas que no lo son (o al reves). */
        unsigned char outl = (model->mesh_outline && model->mesh_outline[j] == 1) ? 1 : 0;   /* 2 = agua (sin colision), no es contorno */
        const float *gl = model->meshes[j].gloss;

        int mat = -1;
        if (key_mat) {
            for (int k = 0; k < key_count; k++) {
                if (key_alb[k] == alb && key_nrm[k] == nrm &&
                    key_met[k] == met && key_rgh[k] == rgh &&
                    (!key_out || key_out[k] == outl) &&
                    (!key_gl || (key_gl[k*2] == gl[0] && key_gl[k*2+1] == gl[1]))) {
                    mat = key_mat[k];
                    break;
                }
            }
        }
        if (mat < 0) {
            mat = g3d_material_impl_create();
            G3DMaterial *m = g3d_material_impl_get(mat);
            if (m) {
                m->from_spawn = 1;
                m->albedo_texture = alb;
                m->albedo_texture_id = alb ? 0 : -1;
                /* Static map/prop geometry is matte: a glossy default (0.5) puts a
                   grazing specular sheen on flat ground toward the horizon that reads
                   as a bright "seam". High roughness keeps it flat and even. */
                m->roughness = 0.9f;
                m->metallic  = 0.0f;
                if (gl[0] > 0.0f) { m->roughness = gl[0]; m->metallic = gl[1]; }   /* hielo, cristal, acero pulido: brillan (y reflejan con rayos) */
                m->outline   = outl;
                if (nrm) g3d_material_impl_set_map(mat, 1, nrm);
                if (met) g3d_material_impl_set_map(mat, 2, met);
                if (rgh) g3d_material_impl_set_map(mat, 3, rgh);
            }
            if (key_mat && mat >= 0) {
                key_alb[key_count] = alb; key_nrm[key_count] = nrm;
                key_met[key_count] = met; key_rgh[key_count] = rgh;
                key_mat[key_count] = mat;
                if (key_out) key_out[key_count] = outl;
                if (key_gl) { key_gl[key_count*2] = gl[0]; key_gl[key_count*2+1] = gl[1]; }
                key_count++;
            }
        }
        int ent = g3d_entity_impl_spawn(scene_id, 0, 0.0f, 0.0f, 0.0f);
        if (ent < 0) continue;
        G3DEntity *e = g3d_entity_impl_get(ent);
        if (e) {
            e->mesh = &model->meshes[j];
            /* Node-animated submesh: keep a back-pointer so the renderer can
               apply model->node_global[anim_node] every frame. */
            e->anim_model = (model->meshes[j].anim_node >= 0) ? (void *)model : NULL;
        }
        g3d_entity_impl_set_material(ent, mat);
        g3d_entity_impl_set_scale(ent, s, s, s);
        g3d_entity_impl_set_parent(ent, root);               /* child of the root -> moves with it */
    }
    if (model->mesh_count > (uint32_t)key_count)
        printf("G3D: model spawn: %u submeshes sharing %d materials\n",
               model->mesh_count, key_count);
    free(key_alb); free(key_nrm); free(key_met); free(key_rgh); free(key_mat); free(key_out); free(key_gl);

    /* Far-LOD: one merged, decimated mesh drawn (with the model albedo) instead
       of all the submesh children when the model is beyond g3d_set_lod distance. */
    G3DMesh *mlod = (model->spawn_lod && model->spawn_lod_s == s) ? model->spawn_lod : NULL;
    int lod_nuevo = 0;
    if (!mlod) {
        mlod = build_model_merged_lod(model, s);
        lod_nuevo = 1;
    }
    if (mlod) {
        G3DEntity *re = g3d_entity_impl_get(root);
        if (re) {
            re->lod_mesh = mlod;
            int lmat = g3d_material_impl_create();
            G3DMaterial *lm = g3d_material_impl_get(lmat);
            if (lm) {
                lm->from_spawn = 1;
                /* The merged mesh mixes many UV spaces, so a single texture can't
                   map right -> flat-shade it with the AVERAGE colour of the model's
                   main texture (clean coloured low-poly instead of white). */
                lm->albedo_texture = NULL;
                lm->albedo_texture_id = -1;
                unsigned long long r = 0, g = 0, b = 0, n = 0;
                if (!lod_nuevo) { lm->color[0] = model->spawn_lod_rgb[0]; lm->color[1] = model->spawn_lod_rgb[1]; lm->color[2] = model->spawn_lod_rgb[2]; lm->color[3] = 1.0f; }
                else if (model->mesh_textures) {
                    for (uint32_t i = 0; i < model->mesh_count; i++) {
                        G3DTexture *t = (G3DTexture *)model->mesh_textures[i];
                        if (!t || !t->data || t->data_size < 4) continue;
                        int ch = (t->channels >= 3) ? (int)t->channels : 4;
                        size_t step = (size_t)ch * 16;   /* sparse sample: fast + representative */
                        for (size_t p = 0; p + 2 < t->data_size; p += step) { r += t->data[p]; g += t->data[p+1]; b += t->data[p+2]; n++; }
                    }
                }
                if (n) { lm->color[0] = (float)r/n/255.0f; lm->color[1] = (float)g/n/255.0f; lm->color[2] = (float)b/n/255.0f; lm->color[3] = 1.0f; }
                if (lod_nuevo && !model->spawn_lod) {   /* se guarda para las siguientes copias */
                    model->spawn_lod = mlod; model->spawn_lod_s = s;
                    model->spawn_lod_rgb[0] = lm->color[0]; model->spawn_lod_rgb[1] = lm->color[1]; model->spawn_lod_rgb[2] = lm->color[2];
                }
            }
            re->lod_material = lmat;
        }
    }
    /* fuegos marcados en el modelo (empties "Antorcha_fuego_N", "hoguera"...): llama + luz, se van con la raiz */
    for (int i = 0; i < model->fire_n; i++) {
        const float *p = model->fire_pts + i * 4;
        g3d_fire_add_owned(p[0] * s, p[1] * s, p[2] * s, p[3] * s, root);
    }
    return root;
}

/* G3D_SCREEN_CREATE(scene, x, y, z, rx, rz, hh, file, graph): a flat screen showing a BennuGD2 graph (e.g. VIDEO_GRAPH), unlit.
   Centre (x,y,z); (rx,rz) = half-width vector pointing to the right of the picture as seen by the viewer; hh = half height.
   The graph's own GL texture is used, so the picture keeps updating by itself. Returns the entity, or -1. */
int64_t g3d_screen_create_bgd(INSTANCE *my, int64_t *params) {
#ifdef USE_SDL2_GPU
    enum { MAX_SCREENS = 64 };
    static G3DTexture screen_tex[G3D_MAX_MATERIALS];
    static struct { float rx, rz, hh; G3DMesh *mesh; } shape[MAX_SCREENS];   /* meshes are kept and reused: scenes are rebuilt */
    static int shapes = 0;
    int scene_id = (int)params[0];
    float x = *(float *)&params[1], y = *(float *)&params[2], z = *(float *)&params[3];
    float rx = *(float *)&params[4], rz = *(float *)&params[5], hh = *(float *)&params[6];
    GRAPH *gr = bitmap_get(params[7], params[8]);
    float len = sqrtf(rx * rx + rz * rz);
    if (!gr || !gr->tex || len <= 0.0f || hh <= 0.0f) return -1;
    G3DMesh *mesh = NULL;
    for (int i = 0; i < shapes; i++)
        if (shape[i].rx == rx && shape[i].rz == rz && shape[i].hh == hh) { mesh = shape[i].mesh; break; }
    if (!mesh) {
        if (shapes >= MAX_SCREENS) return -1;
        float nx = -rz / len, nz = rx / len;                     /* right x up */
        G3DVertex v[4] = {
            { { -rx,  hh, -rz }, { nx, 0.0f, nz }, { 0.0f, 0.0f } },
            { { -rx, -hh, -rz }, { nx, 0.0f, nz }, { 0.0f, 1.0f } },
            { {  rx, -hh,  rz }, { nx, 0.0f, nz }, { 1.0f, 1.0f } },
            { {  rx,  hh,  rz }, { nx, 0.0f, nz }, { 1.0f, 0.0f } } };
        uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
        mesh = g3d_mesh_create("screen", v, 4, idx, 6);
        if (!mesh) return -1;
        g3d_mesh_upload_gpu(mesh);
        shape[shapes].rx = rx; shape[shapes].rz = rz; shape[shapes].hh = hh; shape[shapes].mesh = mesh; shapes++;
    }
    int mat = g3d_material_impl_create();
    G3DMaterial *m = g3d_material_impl_get(mat);
    if (!m) return -1;
    int ent = g3d_entity_impl_spawn(scene_id, 0, x, y, z);
    G3DEntity *e = g3d_entity_impl_get(ent);
    if (!e) { g3d_material_impl_destroy(mat); return -1; }
    G3DTexture *t = &screen_tex[m->id];
    t->gl_handle = (uint32_t)GPU_GetTextureHandle(gr->tex);
    t->width = (uint32_t)gr->width; t->height = (uint32_t)gr->height; t->channels = 4; t->gpu_uploaded = 1;
    m->from_spawn = 1; m->screen = 1; m->roughness = 1.0f;
    m->albedo_texture = t; m->albedo_texture_id = 0;
    e->mesh = mesh;
    g3d_entity_impl_set_material(ent, mat);
    return ent;
#else
    (void)my; (void)params;
    return -1;
#endif
}

int64_t g3d_model_spawn_bgd(INSTANCE *my, int64_t *params) {
    int scene_id = (int)params[0];
    void *model = (void *)(intptr_t)params[1];
    return g3d_model_spawn(scene_id, model, *(float *)&params[2], *(float *)&params[3],
                           *(float *)&params[4], *(float *)&params[5], G3D_MD2RAD(*(float *)&params[6]));
}

int64_t g3d_model_load_md3_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    string_discard(params[0]);
    return -1;
}

/* Material wrappers */
int64_t g3d_material_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    return g3d_material_impl_create();
}

int64_t g3d_material_set_color_bgd(INSTANCE *my, int64_t *params) {
    int material_id = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    float a = *(float *)&params[4];
    return g3d_material_impl_set_color(material_id, r, g, b, a);
}

int64_t g3d_material_set_metallic_bgd(INSTANCE *my, int64_t *params) {
    int material_id = (int)params[0];
    float value = *(float *)&params[1];
    return g3d_material_impl_set_metallic(material_id, value);
}

int64_t g3d_material_set_roughness_bgd(INSTANCE *my, int64_t *params) {
    int material_id = (int)params[0];
    float value = *(float *)&params[1];
    return g3d_material_impl_set_roughness(material_id, value);
}

/* OBSOLETAS: una API de fisica antigua que quedo como stubs (no hacen nada). La
   fisica de verdad es G3D_RIGIDBODY_*: crear -> G3D_RIGIDBODY_CREATE[_SPHERE/...],
   velocidad -> G3D_RIGIDBODY_SET_VELOCITY, avanzar el mundo -> G3D_RIGIDBODY_STEP.
   Se mantienen exportadas para no romper programas viejos que las nombren, pero no
   deberian usarse. (Borrado real: cuando se cierre la fusion con BennuGD2.) */
int64_t g3d_physics_body_create_bgd(INSTANCE *my, int64_t *params) { return -1; }
int64_t g3d_physics_body_set_velocity_bgd(INSTANCE *my, int64_t *params) { return 1; }
int64_t g3d_physics_step_bgd(INSTANCE *my, int64_t *params) { return 1; }

/* Renderer wrappers */
int64_t g3d_renderer_set_camera_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = (G3DCamera *)(intptr_t)params[0];
    g3d_renderer_set_camera(cam);
    return 1;
}

int64_t g3d_set_clear_color_bgd(INSTANCE *my, int64_t *params) {
    float r = *(float *)&params[0];
    float g = *(float *)&params[1];
    float b = *(float *)&params[2];
    float a = *(float *)&params[3];
    g3d_renderer_set_clear_color(r, g, b, a);
    return 1;
}

int64_t g3d_set_ambient_light_bgd(INSTANCE *my, int64_t *params) {
    float r = *(float *)&params[0];
    float g = *(float *)&params[1];
    float b = *(float *)&params[2];
    float intensity = *(float *)&params[3];
    g3d_renderer_set_ambient_light(vec3_make(r, g, b), intensity);
    return 1;
}
int64_t g3d_set_fog_bgd(INSTANCE *my, int64_t *params) {
    int enabled = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    float start = *(float *)&params[4];
    float end = *(float *)&params[5];
    g3d_renderer_set_fog(enabled, vec3_make(r, g, b), start, end);
    return 1;
}

/* Sky / skybox */
int64_t g3d_sky_set_gradient_bgd(INSTANCE *my, int64_t *params) {
    float tr = *(float *)&params[0];
    float tg = *(float *)&params[1];
    float tb = *(float *)&params[2];
    float hr = *(float *)&params[3];
    float hg = *(float *)&params[4];
    float hb = *(float *)&params[5];
    g3d_sky_set_gradient(tr, tg, tb, hr, hg, hb);
    return 1;
}

int64_t g3d_sky_set_clouds_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_clouds(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}

int64_t g3d_sky_set_low_clouds_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_low_clouds(*(float *)&params[0], *(float *)&params[1],
                           *(float *)&params[2], *(float *)&params[3]);
    return 1;
}

int64_t g3d_sky_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = (G3DTexture *)(intptr_t)params[0];
    g3d_sky_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}

int64_t g3d_sky_set_enabled_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_enabled((int)params[0]);
    return 1;
}

/* Relative mouse (FPS mouse-look): clean deltas, locked/hidden cursor, no edge
   stop. Call g3d_mouse_capture(1) once, then g3d_mouse_update() each frame and
   read g3d_mouse_dx()/g3d_mouse_dy(). */
static int g_mouse_dx = 0;
static int g_mouse_dy = 0;

int64_t g3d_mouse_capture_bgd(INSTANCE *my, int64_t *params) {
    int enable = (int)params[0];
    SDL_SetRelativeMouseMode(enable ? SDL_TRUE : SDL_FALSE);
    SDL_GetRelativeMouseState(NULL, NULL);  /* flush pending delta */
    g_mouse_dx = 0;
    g_mouse_dy = 0;
    return 1;
}

int64_t g3d_mouse_update_bgd(INSTANCE *my, int64_t *params) {
    SDL_GetRelativeMouseState(&g_mouse_dx, &g_mouse_dy);
    return 1;
}

int64_t g3d_mouse_dx_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g_mouse_dx;
}

int64_t g3d_mouse_dy_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g_mouse_dy;
}
int64_t g3d_set_wireframe_mode_bgd(INSTANCE *my, int64_t *params) {
    int enabled = (int)params[0];
    g3d_renderer_set_wireframe_mode(enabled);
    return 1;
}

int64_t g3d_set_shadows_bgd(INSTANCE *my, int64_t *params) {
    int enabled = (int)params[0];
    g3d_renderer_set_shadows(enabled);
    return 1;
}

int64_t g3d_set_shadow_resolution_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_shadow_resolution((uint32_t)params[0]);
    return 1;
}

/* HDR post pipeline */
int64_t g3d_set_hdr_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_hdr((int)params[0]);
    return 1;
}
/* Image based lighting: real reflections/ambient captured from the sky.
   intensity scales it (1.0 = the sky's own radiance). */
int64_t g3d_set_ibl_bgd(INSTANCE *my, int64_t *params) {
    g3d_ibl_set_enabled((int)params[0]);
    g3d_ibl_set_intensity(*(float *)&params[1]);
    return 1;
}
/* Occlusion culling: skip geometry fully hidden behind other geometry. */
int64_t g3d_set_occlusion_bgd(INSTANCE *my, int64_t *params) {
    g3d_occlusion_set_enabled((int)params[0]);
    return 1;
}
/* SMAA 1x anti-aliasing (also the prerequisite for a spatial upscaler). */
int64_t g3d_set_smaa_bgd(INSTANCE *my, int64_t *params) {
    g3d_smaa_set_enabled((int)params[0]);
    return 1;
}
/* FSR 1 upscaling: render at `scale` of the display and upscale back.
   scale 1.0 = native (nothing to upscale). 0.667 = "quality" 1080p<-720p. */
int64_t g3d_set_fsr_bgd(INSTANCE *my, int64_t *params) {
    int on = (int)params[0];
    float scale = *(float *)&params[1];
    float sharp = *(float *)&params[2];
    g3d_fsr_set_enabled(on);
    g3d_fsr_set_sharpness(sharp);
    g3d_renderer_set_render_scale(on ? scale : 1.0f);
    return 1;
}

/* Same, but say the render resolution in pixels instead of a fraction: you
   think "render at 720p and upscale to whatever the window is", not "0.5".
   Survives a set_mode change, which a fixed fraction wouldn't. The height
   drives it (the aspect ratio comes from the display). */
/* g3d_set_output(ancho, alto, hz): salida de video de la consola (PS5 con Vulkan). Solo vale ANTES del primer set_mode:
   lo leen libbggfx (escala del juego) y el backend Vulkan (modo de pantalla) al abrir el video. En PC no hace nada. */
int64_t g3d_set_output_bgd(INSTANCE *my, int64_t *params) {
    (void)my;
#ifdef __PROSPERO__
    char v[32];
    if (params[0] > 0 && params[1] > 0) { snprintf(v, sizeof v, "%dx%d", (int)params[0], (int)params[1]); setenv("G3D_PS5_RES", v, 1); }
    if (params[2] > 0) { snprintf(v, sizeof v, "%d", (int)params[2]); setenv("G3D_PS5_HZ", v, 1); }
    return 1;
#else
    (void)params;
    return 0;
#endif
}
int64_t g3d_set_fsr_height_bgd(INSTANCE *my, int64_t *params) {
    int on = (int)params[0];
    int render_h = (int)params[1];
    float sharp = *(float *)&params[2];
    uint32_t dw = 0, dh = 0;
    g3d_renderer_get_display_size(&dw, &dh);
    g3d_fsr_set_enabled(on);
    g3d_fsr_set_sharpness(sharp);
    if (!on || render_h <= 0 || dh == 0) {
        g3d_renderer_set_render_scale(1.0f);
        return 1;
    }
    float scale = (float)render_h / (float)dh;
    if (scale > 1.0f) scale = 1.0f;   /* never render above the display */
    g3d_renderer_set_render_scale(scale);
    return 1;
}
/* Actual internal render size, so a demo can show what is really happening
   instead of what it asked for. */
int64_t g3d_render_width_bgd(INSTANCE *my, int64_t *params) {
    uint32_t w = 0, h = 0;
    g3d_renderer_get_render_size(&w, &h);
    return (int64_t)w;
}
int64_t g3d_render_height_bgd(INSTANCE *my, int64_t *params) {
    uint32_t w = 0, h = 0;
    g3d_renderer_get_render_size(&w, &h);
    return (int64_t)h;
}
/* Force a re-capture (day/night cycles, a sun that moves at runtime). */
int64_t g3d_ibl_refresh_bgd(INSTANCE *my, int64_t *params) {
    g3d_ibl_invalidate();
    return 1;
}
int64_t g3d_set_exposure_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_exposure(*(float *)&params[0]);
    return 1;
}
int64_t g3d_set_bloom_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_bloom((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
/* Trazado de rayos (Vulkan con ray_query): G3D_SET_RAYTRACING(1/0) devuelve si queda encendido (0 si no hay soporte). */
extern int g3d_rt_available(void); extern int g3d_rt_enabled(void); extern void g3d_rt_set(int on);
int64_t g3d_set_raytracing_bgd(INSTANCE *my, int64_t *params) { g3d_rt_set((int)params[0]); return g3d_rt_enabled(); }
/* G3D_SET_AUTO_LIGHTS(fuerza): las luces que salen solas de las piezas que brillan (bombillas de farola...); 0 = apagadas */
extern void g3d_auto_lights_set(float k);
int64_t g3d_set_auto_lights_bgd(INSTANCE *my, int64_t *params) { g3d_auto_lights_set(*(float *)&params[0]); return 1; }
int64_t g3d_raytracing_available_bgd(INSTANCE *my, int64_t *params) { return g3d_rt_available(); }
int64_t g3d_set_tonemap_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_tonemap((int)params[0]);
    return 1;
}
int64_t g3d_set_ssao_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_ssao((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_water_set_ssr_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_ssr((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_set_underwater_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_underwater((int)params[0], *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_water_set_ocean_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_ocean(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
/* Beach surf + swash, from a script. Exported mainly so a running game can be
   tuned -- and diagnosed -- without rebuilding the engine: setting `amount` to 0
   turns the whole shore-wave path off in one line, which is the quickest way to
   tell whether a shoreline artefact comes from it or from somewhere else. */
int64_t g3d_water_set_surf_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_surf(*(float *)&params[0], *(float *)&params[1],
                              *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_water_set_surf_wave_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_surf_wave(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}
/* Espuma y salpicaduras. Existian los ajustes pero no habia por donde tocarlos:
   el deslizador de espuma del editor iba al sistema viejo de flujo, no al agua
   nueva, asi que el unico valor posible era el que trae por defecto. */
int64_t g3d_water_set_foam_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_detail(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_water_set_splash_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_splash_set_amount(*(float *)&params[0]);
    g3d_water_splash_set_threshold(*(float *)&params[1]);
    return 1;
}
/* La simulacion del agua tenia ajustes que NINGUN script podia tocar: existian
   en C pero no estaban exportados. El editor los usaba (asienta 60 s al colocar
   agua, y pone la evaporacion a 0) y el juego no, asi que lo que se componia no
   era lo que luego se jugaba -- un rio alimentado por un manantial salia seco
   porque en el juego empezaba de cero y tardaba minutos en bajar. */
/* Vegetacion sembrada. Una linea carga el fichero entero y monta los grupos de
   instancias: emitir miles de llamadas de colocacion en el codigo generado
   haria un main.prg inmanejable. */
/* Contadores del renderer. Existian en C pero ningun script podia leerlos, asi
   que para saber por que un juego va lento habia que mirar la consola del
   editor -- y el motor los imprimia en CADA frame, que ademas cuesta. */
int64_t g3d_draw_calls_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_renderer_get_draw_calls();
}
int64_t g3d_triangles_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_renderer_get_triangle_count();
}
int64_t g3d_culled_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_renderer_get_culled_entities();
}
int64_t g3d_scatter_group_bgd(INSTANCE *my, int64_t *params) {
    const char *a = string_get(params[0]);
    int k = a ? g3d_scatter_group(a) : -1;
    string_discard(params[0]);
    return k;
}
int64_t g3d_scatter_load_bgd(INSTANCE *my, int64_t *params) {
    const char *path = string_get(params[0]);
    int n = path ? g3d_scatter_load(path, *(float *)&params[1]) : 0;
    string_discard(params[0]);
    return n;
}
/* Manantiales. Existian en el editor pero NO se emitian al juego: un rio nacido
   de un manantial se veia al componer y desaparecia al jugar. */
int64_t g3d_watersim_add_source_bgd(INSTANCE *my, int64_t *params) {
    return g3d_watersim_add_source(*(float *)&params[0], *(float *)&params[1],
                                   *(float *)&params[2]);
}
int64_t g3d_watersim_set_viscosity_bgd(INSTANCE *my, int64_t *params) {
    g3d_waterfield_set_viscosity(*(float *)&params[0]);
    return 1;
}
int64_t g3d_watersim_settle_bgd(INSTANCE *my, int64_t *params) {
    g3d_watersim_settle(*(float *)&params[0]);
    return 1;
}
int64_t g3d_watersim_set_evaporation_bgd(INSTANCE *my, int64_t *params) {
    g3d_watersim_set_evaporation(*(float *)&params[0]);
    return 1;
}
int64_t g3d_water_set_caustics_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_caustics(*(float *)&params[0]);
    return 1;
}
int64_t g3d_water_set_underwater_look_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_underwater(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_water_set_tessellation_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_tessellation((int)params[0]);
    return 1;
}
/* Fire */
int64_t g3d_fire_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_fire_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_fx_emit_bgd(INSTANCE *my, int64_t *params) {
    g3d_fx_emit((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                *(float *)&params[6], *(float *)&params[7], *(float *)&params[8], *(float *)&params[9], *(float *)&params[10],
                *(float *)&params[11], *(float *)&params[12], *(float *)&params[13], *(float *)&params[14], *(float *)&params[15]);
    return 1;
}
int64_t g3d_fx_clear_bgd(INSTANCE *my, int64_t *params) { g3d_fx_clear(); return 1; }

/* Clima: nieve y lluvia (ver libmod_3d_weather.h). */
int64_t g3d_weather_puddle_bgd(INSTANCE *my, int64_t *params) { float v = g3d_weather_puddle_at(*(float *)&params[0], *(float *)&params[1]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_weather_wetness_bgd(INSTANCE *my, int64_t *params) { g3d_weather_set_wetness(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); return 1; }
/* 0..1: cuanto esta a cubierto (techo, tunel, puente) el punto (x, y, z) / la camara. Solo se sabe mientras llueve, nieva o esta mojado. */
int64_t g3d_weather_cover_bgd(INSTANCE *my, int64_t *params) { float v = g3d_weather_cover(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_weather_shelter_bgd(INSTANCE *my, int64_t *params) { float v = g3d_weather_shelter(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_weather_set_bgd(INSTANCE *my, int64_t *params) { g3d_weather_set((int)params[0], *(float *)&params[1]); return 1; }
int64_t g3d_weather_wind_bgd(INSTANCE *my, int64_t *params) { g3d_weather_set_wind(*(float *)&params[0], *(float *)&params[1]); return 1; }
int64_t g3d_weather_style_bgd(INSTANCE *my, int64_t *params) {
    g3d_weather_set_style(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_fire_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_fire_clear();
    return 1;
}

int64_t g3d_collider_set_box_bgd(INSTANCE *my, int64_t *params) {
    g3d_collider_set_box((int)params[0], *(float *)&params[1], *(float *)&params[2],
                         *(float *)&params[3], *(float *)&params[4],
                         *(float *)&params[5], *(float *)&params[6]);
    return 1;
}
int64_t g3d_collider_remove_box_bgd(INSTANCE *my, int64_t *params) {
    g3d_collider_remove_box((int)params[0]);
    return 1;
}

/* ---- Sprites 2D dentro del mundo 3D (personajes estilo HD-2D) -------------
   El sprite se dibuja solo (pase opaco con recorte alfa); lo que hace el
   proceso de BennuGD2 es lo de siempre: poner x/y/z, angle, size, alpha y
   sobre todo file/graph, que son los que eligen el fotograma. */
int64_t g3d_sprite_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    return g3d_sprite_create((int)params[0], *(float *)&params[1],
                             *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_sprite_destroy_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_destroy((int)params[0]);
    return 1;
}
int64_t g3d_sprite_set_height_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_height((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sprite_set_ppu_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_pixels_per_unit((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sprite_set_anchor_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_anchor((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_sprite_set_billboard_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_billboard((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_cutout_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_cutout((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sprite_set_shadow_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_shadow((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_smooth_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_smooth((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_lit_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_lit((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_snap_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_snap((int)params[0], (int)params[1]);
    return 1;
}
/* Recorte a mano dentro del grafico, para hojas irregulares (el editor saca
   estas medidas al detectar los fotogramas). */
int64_t g3d_sprite_set_cell_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_cell((int)params[0], (int)params[1], (int)params[2],
                        (int)params[3], (int)params[4]);
    return 1;
}
/* Postura que toca dibujar (0 = de frente a la camara). El angulo va en
   milesimas de grado, como el local 'angle'. */
int64_t g3d_sprite_dir_bgd(INSTANCE *my, int64_t *params) {
    float ang = G3D_MD2RAD(*(float *)&params[1]);
    return g3d_sprite_direction((int)params[0], ang, (int)params[2],
                                g3d_renderer_get_camera());
}

/* Water */
int64_t g3d_water_create_bgd(INSTANCE *my, int64_t *params) {
    float level = *(float *)&params[0];
    float size = *(float *)&params[1];
    int subdiv = (int)params[2];
    return g3d_water_create(level, size, subdiv);
}

/* Positioned water pool (a "fluid zone"): a localized animated surface at (cx,cz),
   size_x*size_z wide, its surface at `level`, `depth` deep. For TR water rooms.
   Several can coexist (unlike the single global g3d_water_create). */
int64_t g3d_fluid_add_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_fluid_add(*(float *)&params[0], *(float *)&params[1],
                                  *(float *)&params[2], *(float *)&params[3],
                                  *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_fluid_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_fluid_clear();
    return 1;
}

/* Estilo de TODAS las zonas de fluido: olas (amp,len,speed), color profundo (rgb)
   y de orilla (rgb), y opacidad (0=transparente..1=opaco). Sin textura. */
int64_t g3d_river_begin_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_begin(*(float *)&params[0], *(float *)&params[1]);
}
int64_t g3d_river_point_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_point(*(float *)&params[0], *(float *)&params[1]);
}
int64_t g3d_river_end_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_end();
}
int64_t g3d_water_level_at_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_water_level_at(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_lake_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lake_add(*(float *)&params[0], *(float *)&params[1],
                        *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_lake_add_r_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lake_add_r(*(float *)&params[0], *(float *)&params[1],
                          *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_lake_spill_level_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_lake_spill_level(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
/* Zona de fluido desde un fichero de malla (agua que sigue la orilla del terreno). */
int64_t g3d_fluid_add_file_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    int r = g3d_fluid_add_file(filename, *(float *)&params[1]);
    string_discard(params[0]);
    return (int64_t)r;
}
/* Material de TODAS las zonas de fluido: 0 = agua, 1 = lava (brillante, espesa, opaca, sin reflejo). */
int64_t g3d_fluid_kind_bgd(INSTANCE *my, int64_t *params) {
    g3d_fluid_set_kind((int)params[0]);
    return 1;
}
int64_t g3d_fluid_style_bgd(INSTANCE *my, int64_t *params) {
    g3d_fluid_set_style(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                        *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                        *(float *)&params[6], *(float *)&params[7], *(float *)&params[8],
                        0, *(float *)&params[9]);
    return 1;
}

int64_t g3d_water_set_waves_bgd(INSTANCE *my, int64_t *params) {
    float amp = *(float *)&params[0];
    float len = *(float *)&params[1];
    float speed = *(float *)&params[2];
    g3d_water_set_waves(amp, len, speed);
    return 1;
}

int64_t g3d_water_set_color_bgd(INSTANCE *my, int64_t *params) {
    float dr = *(float *)&params[0];
    float dg = *(float *)&params[1];
    float db = *(float *)&params[2];
    float sr = *(float *)&params[3];
    float sg = *(float *)&params[4];
    float sb = *(float *)&params[5];
    g3d_water_set_color(dr, dg, db, sr, sg, sb);
    return 1;
}

int64_t g3d_water_set_enabled_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_enabled((int)params[0]);
    return 1;
}

int64_t g3d_water_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = (G3DTexture *)(intptr_t)params[0];
    g3d_water_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}
int64_t g3d_fluid_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = (G3DTexture *)(intptr_t)params[0];
    g3d_fluid_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}

int64_t g3d_water_set_reflection_bgd(INSTANCE *my, int64_t *params) {
    int enable = (int)params[0];
    float strength = *(float *)&params[1];
    g3d_water_set_reflection(enable, strength);
    return 1;
}

int64_t g3d_water_set_reflection_flip_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_reflection_flip((int)params[0]);
    return 1;
}

int64_t g3d_water_ripple_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_ripple(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}

int64_t g3d_water_add_ripple_source_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_add_ripple_source(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}

int64_t g3d_water_clear_ripple_sources_bgd(INSTANCE *my, int64_t *params) {
    (void)params;
    g3d_water_clear_ripple_sources();
    return 1;
}

int64_t g3d_water_splash_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_splash(*(float *)&params[0], *(float *)&params[1],
                     *(float *)&params[2], *(float *)&params[3]);
    return 1;
}

int64_t g3d_fluid_block_reset_bgd(INSTANCE *my, int64_t *params) {
    (void)params; g3d_fluid_block_reset(); return 1;
}

int64_t g3d_river_block_bgd(INSTANCE *my, int64_t *params) {
    (void)params; return g3d_river_block();
}

int64_t g3d_river_falls_bgd(INSTANCE *my, int64_t *params) {
    (void)params; return g3d_river_falls();
}

/* Mirror */
int64_t g3d_mirror_create_bgd(INSTANCE *my, int64_t *params) {
    float px = *(float *)&params[0];
    float py = *(float *)&params[1];
    float pz = *(float *)&params[2];
    float nx = *(float *)&params[3];
    float ny = *(float *)&params[4];
    float nz = *(float *)&params[5];
    float w = *(float *)&params[6];
    float h = *(float *)&params[7];
    return (int64_t)g3d_mirror_create(px, py, pz, nx, ny, nz, w, h);
}

int64_t g3d_mirror_set_flip_bgd(INSTANCE *my, int64_t *params) {
    g3d_mirror_set_flip((int)params[0], (int)params[1]);
    return 1;
}

int64_t g3d_mirror_set_tint_bgd(INSTANCE *my, int64_t *params) {
    int idx = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    g3d_mirror_set_tint(idx, r, g, b);
    return 1;
}

int64_t g3d_mirror_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_mirror_clear();
    return 1;
}

int64_t g3d_mirror_set_distance_bgd(INSTANCE *my, int64_t *params) {
    g3d_mirror_set_max_distance(*(float *)&params[0]);
    return 1;
}

/* Instancing */
int64_t g3d_instances_create_bgd(INSTANCE *my, int64_t *params) {
    void *mesh = (params[0] > 0) ? (void *)(intptr_t)params[0] : NULL;
    void *tex = (params[1] > 0) ? (void *)(intptr_t)params[1] : NULL;
    return (int64_t)g3d_instances_create(mesh, tex);
}

int64_t g3d_instances_add_bgd(INSTANCE *my, int64_t *params) {
    int group = (int)params[0];
    float x = *(float *)&params[1];
    float y = *(float *)&params[2];
    float z = *(float *)&params[3];
    float yaw = *(float *)&params[4];
    float scale = *(float *)&params[5];
    return (int64_t)g3d_instances_add(group, x, y, z, yaw, scale);
}
int64_t g3d_instances_set_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set((int)params[0], (int)params[1], *(float *)&params[2],
                      *(float *)&params[3], *(float *)&params[4],
                      *(float *)&params[5], *(float *)&params[6]);
    return 1;
}
int64_t g3d_instances_create_skinned_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_instances_create_skinned((void *)(intptr_t)params[0],
                                                 (void *)(intptr_t)params[1],
                                                 (void *)(intptr_t)params[2]);
}
int64_t g3d_model_set_gpu_skin_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_set_gpu_skin((G3DModel *)(intptr_t)params[0], (int)params[1]);
    return 1;
}

int64_t g3d_instances_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_wind((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_instances_set_alpha_cut_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_alpha_cut((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_set_lod_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_lod_distance(*(float *)&params[0]);
    return 1;
}
int64_t g3d_set_culling_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_frustum_culling((int)params[0]);
    return 1;
}
int64_t g3d_set_backface_cull_bgd(INSTANCE *my, int64_t *params) {
    g3d_renderer_set_backface_cull((int)params[0]);
    return 1;
}
/* Floating origin: shift the whole world by (-dx,-dy,-dz) so coordinates stay
   small far from the origin (float precision). The game calls this when the
   camera drifts past a threshold, then offsets its own camera + bookkeeping. */
int64_t g3d_world_rebase_bgd(INSTANCE *my, int64_t *params) {
    g3d_entity_impl_rebase(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}

/* ---- world streaming (tile ring manager) ---- */
int64_t g3d_stream_init_bgd(INSTANCE *my, int64_t *params) {
    g3d_stream_init(*(float *)&params[0], (int)params[1]); return 1;
}
int64_t g3d_stream_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_stream_update(*(float *)&params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_stream_load_count_bgd(INSTANCE *my, int64_t *params)   { return (int64_t)g3d_stream_load_count(); }
int64_t g3d_stream_load_x_bgd(INSTANCE *my, int64_t *params)       { return (int64_t)g3d_stream_load_x((int)params[0]); }
int64_t g3d_stream_load_z_bgd(INSTANCE *my, int64_t *params)       { return (int64_t)g3d_stream_load_z((int)params[0]); }
int64_t g3d_stream_unload_count_bgd(INSTANCE *my, int64_t *params) { return (int64_t)g3d_stream_unload_count(); }
int64_t g3d_stream_unload_x_bgd(INSTANCE *my, int64_t *params)     { return (int64_t)g3d_stream_unload_x((int)params[0]); }
int64_t g3d_stream_unload_z_bgd(INSTANCE *my, int64_t *params)     { return (int64_t)g3d_stream_unload_z((int)params[0]); }
int64_t g3d_stream_loaded_count_bgd(INSTANCE *my, int64_t *params) { return (int64_t)g3d_stream_loaded_count(); }

/* ---- procedural world generation ---- */
int64_t g3d_worldgen_set_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_worldgen_height_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_worldgen_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_worldgen_tile_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_worldgen_tile((int)params[0], (int)params[1], (int)params[2],
                                      *(float *)&params[3], (int)params[4],
                                      *(float *)&params[5], *(float *)&params[6],
                                      (void *)(intptr_t)params[7]);
}
int64_t g3d_worldgen_tile_free_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_tile_free((int)params[0]); return 1;
}
int64_t g3d_worldgen_set_water_depth_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set_water_depth(*(float *)&params[0]); return 1;
}
int64_t g3d_worldgen_set_biome_textures_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set_biome_textures((void *)(intptr_t)params[0], (void *)(intptr_t)params[1],
                                    (void *)(intptr_t)params[2], (void *)(intptr_t)params[3],
                                    *(float *)&params[4]);
    return 1;
}

int64_t g3d_instances_set_distance_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_distance((int)params[0], *(float *)&params[1]);
    return 1;
}

int64_t g3d_instances_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_clear((int)params[0]);
    return 1;
}

int64_t g3d_instances_count_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_instances_count((int)params[0]);
}

int64_t g3d_scatter_model_bgd(INSTANCE *my, int64_t *params) {
    void *model = (params[0] > 0) ? (void *)(intptr_t)params[0] : NULL;
    void *terrain = (params[1] > 0) ? (void *)(intptr_t)params[1] : NULL;
    int count = (int)params[2];
    float area = *(float *)&params[3];
    float target_h = *(float *)&params[4];
    float scale_var = *(float *)&params[5];
    float wind = *(float *)&params[6];
    unsigned int seed = (unsigned int)params[7];
    return (int64_t)g3d_scatter_model(model, terrain, count, area, target_h,
                                      scale_var, wind, seed);
}

/* Prefabs */
int64_t g3d_prefab_create_bgd(INSTANCE *my, int64_t *params) {
    const char *name = (const char *)string_get(params[0]);
    int id = g3d_prefab_create(name);
    string_discard(params[0]);
    return id;
}

int64_t g3d_prefab_add_box_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    float px = *(float *)&params[1], py = *(float *)&params[2], pz = *(float *)&params[3];
    float sx = *(float *)&params[4], sy = *(float *)&params[5], sz = *(float *)&params[6];
    float rx = *(float *)&params[7], ry = *(float *)&params[8], rz = *(float *)&params[9];
    float r = *(float *)&params[10], g = *(float *)&params[11], b = *(float *)&params[12];
    int collider = (int)params[13];
    return g3d_prefab_add_box(prefab, px, py, pz, sx, sy, sz, rx, ry, rz, r, g, b, collider);
}

int64_t g3d_prefab_piece_texture_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    const char *path = (const char *)string_get(params[1]);
    g3d_prefab_piece_texture(prefab, path);
    string_discard(params[1]);
    return 1;
}

int64_t g3d_prefab_save_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    const char *file = (const char *)string_get(params[1]);
    int r = g3d_prefab_save(prefab, file);
    string_discard(params[1]);
    return r;
}

int64_t g3d_prefab_load_bgd(INSTANCE *my, int64_t *params) {
    const char *file = (const char *)string_get(params[0]);
    int id = g3d_prefab_load(file);
    string_discard(params[0]);
    return id;
}

int64_t g3d_prefab_instantiate_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    int scene = (int)params[1];
    float x = *(float *)&params[2], y = *(float *)&params[3], z = *(float *)&params[4];
    float yaw = *(float *)&params[5];
    return g3d_prefab_instantiate(prefab, scene, x, y, z, yaw);
}

int64_t g3d_prefab_count_bgd(INSTANCE *my, int64_t *params) {
    return g3d_prefab_count((int)params[0]);
}

int64_t g3d_scene_load_bgd(INSTANCE *my, int64_t *params) {
    const char *file = (const char *)string_get(params[0]);
    int id = g3d_scene_load(file);
    string_discard(params[0]);
    return id;
}

int64_t g3d_scene_terrain_height_bgd(INSTANCE *my, int64_t *params) {
    float h = g3d_scene_terrain_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&h;
}

int64_t g3d_scene_water_level_bgd(INSTANCE *my, int64_t *params) {
    float l = g3d_scene_water_level();
    return (int64_t) * (int32_t *)&l;
}

int64_t g3d_voxterrain_floor_bgd(INSTANCE *my, int64_t *params) {
    float f = g3d_voxterrain_floor(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return (int64_t) * (int32_t *)&f;
}
int64_t g3d_voxterrain_solid_bgd(INSTANCE *my, int64_t *params) {
    return g3d_voxterrain_solid(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_voxterrain_blocked_bgd(INSTANCE *my, int64_t *params) {
    return g3d_voxterrain_blocked(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                  *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_voxterrain_worldsize_bgd(INSTANCE *my, int64_t *params) {
    float w = g3d_voxterrain_worldsize();
    return (int64_t) * (int32_t *)&w;
}

int64_t g3d_voxterrain_walk_bgd(INSTANCE *my, int64_t *params) {
    g3d_voxterrain_walk(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                        *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                        *(float *)&params[6], *(float *)&params[7]);
    return 1;
}
int64_t g3d_voxterrain_walkx_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walkx(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_voxterrain_walky_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walky(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_voxterrain_walkz_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walkz(); return (int64_t) * (int32_t *)&v; }

int64_t g3d_scene_has_spawn_bgd(INSTANCE *my, int64_t *params) { return g3d_scene_has_spawn(); }
int64_t g3d_scene_spawn_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_x(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_spawn_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_y(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_spawn_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_z(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_radius_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_radius(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_height_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_height(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_climb_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_climb(); return (int64_t) * (int32_t *)&v; }

/* Mouse -> world picking */
int64_t g3d_pick_terrain_bgd(INSTANCE *my, int64_t *params) {
    extern G3DCamera *g3d_bgd_camera_get(int id);
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    float sx = *(float *)&params[1];
    float sy = *(float *)&params[2];
    float w = *(float *)&params[3];
    float h = *(float *)&params[4];
    G3DMesh *terrain = (params[5] > 0) ? (G3DMesh *)(intptr_t)params[5] : NULL;
    return g3d_pick_terrain(cam, sx, sy, w, h, terrain);
}
int64_t g3d_pick_entity_bgd(INSTANCE *my, int64_t *params) {
    extern G3DCamera *g3d_bgd_camera_get(int id);
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    float sx = *(float *)&params[1];
    float sy = *(float *)&params[2];
    float w = *(float *)&params[3];
    float h = *(float *)&params[4];
    return g3d_pick_entity(cam, sx, sy, w, h);   /* hit point via g3d_pick_x/y/z */
}
int64_t g3d_pick_x_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_x(); return (int64_t) * (int32_t *)&v;
}
int64_t g3d_pick_y_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_y(); return (int64_t) * (int32_t *)&v;
}
int64_t g3d_pick_z_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_z(); return (int64_t) * (int32_t *)&v;
}

/* Terrain texture painting */
int64_t g3d_paint_create_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = g3d_paint_create((int)params[0], (int)params[1]);
    return (int64_t)(intptr_t)c;
}
int64_t g3d_paint_fill_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = (G3DPaintCanvas *)(intptr_t)params[0];
    G3DTexture *src = (params[1] > 0) ? (G3DTexture *)(intptr_t)params[1] : NULL;
    float tiling = *(float *)&params[2];
    g3d_paint_fill(c, src, tiling);
    g3d_paint_upload(c);
    return 1;
}
int64_t g3d_terrain_paint_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *terrain = (G3DMesh *)(intptr_t)params[0];
    G3DPaintCanvas *c = (G3DPaintCanvas *)(intptr_t)params[1];
    G3DTexture *src = (params[2] > 0) ? (G3DTexture *)(intptr_t)params[2] : NULL;
    float st = *(float *)&params[3];
    float wx = *(float *)&params[4];
    float wz = *(float *)&params[5];
    float radius = *(float *)&params[6];
    float opacity = *(float *)&params[7];
    return g3d_terrain_paint(terrain, c, src, st, wx, wz, radius, opacity);
}
int64_t g3d_paint_get_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = (G3DPaintCanvas *)(intptr_t)params[0];
    return (int64_t)(intptr_t)g3d_paint_get_texture(c);
}
int64_t g3d_paint_save_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = (G3DPaintCanvas *)(intptr_t)params[0];
    const char *file = (const char *)string_get(params[1]);
    int r = g3d_paint_save(c, file);
    string_discard(params[1]);
    return r;
}

/* Cloth */
int64_t g3d_cloth_create_bgd(INSTANCE *my, int64_t *params) {
    float w = *(float *)&params[0], h = *(float *)&params[1];
    int nx = (int)params[2], ny = (int)params[3];
    float px = *(float *)&params[4], py = *(float *)&params[5], pz = *(float *)&params[6];
    return g3d_cloth_create(w, h, nx, ny, px, py, pz);
}
int64_t g3d_cloth_create_oriented_bgd(INSTANCE *my, int64_t *params) {
    float w = *(float *)&params[0], h = *(float *)&params[1];
    int nx = (int)params[2], ny = (int)params[3];
    float px = *(float *)&params[4], py = *(float *)&params[5], pz = *(float *)&params[6];
    float dirx = *(float *)&params[7], dirz = *(float *)&params[8];
    return g3d_cloth_create_oriented(w, h, nx, ny, px, py, pz, dirx, dirz);
}
int64_t g3d_cloth_pin_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_pin((int)params[0], (int)params[1]); return 1;
}
int64_t g3d_cloth_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_wind((int)params[0], *(float *)&params[1], *(float *)&params[2],
                       *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_cloth_set_collider_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_collider((int)params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_cloth_clear_collider_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_clear_collider((int)params[0]); return 1;
}
int64_t g3d_cloth_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *t = (params[1] > 0) ? (G3DTexture *)(intptr_t)params[1] : NULL;
    g3d_cloth_set_texture((int)params[0], t ? t->gl_handle : 0);
    return 1;
}
int64_t g3d_rope_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                           (int)params[6], *(float *)&params[7], *(float *)&params[8]);
}
int64_t g3d_rope_pin_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_pin((int)params[0], (int)params[1], (int)params[2]); return 1;
}
int64_t g3d_rope_pin_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_pin_move((int)params[0], (int)params[1],
                      *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_rope_set_texture_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_set_texture((int)params[0], (unsigned int)params[1]); return 1;
}
int64_t g3d_rope_points_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_points((int)params[0]);
}
/* Donde esta un punto de la cuerda. Se devuelve un eje por llamada, que es como
   se leen las cosas desde BennuGD2 sin punteros. */
int64_t g3d_rope_x_bgd(INSTANCE *my, int64_t *params) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)params[0], (int)params[1], &x, &y, &z);
    return (int64_t)*(int32_t *)&x;
}
int64_t g3d_rope_y_bgd(INSTANCE *my, int64_t *params) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)params[0], (int)params[1], &x, &y, &z);
    return (int64_t)*(int32_t *)&y;
}
int64_t g3d_rope_z_bgd(INSTANCE *my, int64_t *params) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)params[0], (int)params[1], &x, &y, &z);
    return (int64_t)*(int32_t *)&z;
}
int64_t g3d_rope_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_load((int)params[0], (int)params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_rope_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_update((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_rope_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_set_wind((int)params[0], *(float *)&params[1], *(float *)&params[2],
                      *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_rope_destroy_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_destroy((int)params[0]); return 1;
}
int64_t g3d_cloth_pin_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_pin_move((int)params[0], (int)params[1], (int)params[2],
                       *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_cloth_push_capsule_bgd(INSTANCE *my, int64_t *params) {
    return g3d_cloth_push_capsule(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                  *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                                  *(float *)&params[6]);
}
int64_t g3d_cloth_push_bgd(INSTANCE *my, int64_t *params) {
    return g3d_cloth_push(*(float *)&params[0], *(float *)&params[1],
                          *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_cloth_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_update((int)params[0], *(float *)&params[1]); return 1;
}

int64_t g3d_scatter_mesh_bgd(INSTANCE *my, int64_t *params) {
    void *mesh = (params[0] > 0) ? (void *)(intptr_t)params[0] : NULL;
    void *tex = (params[1] > 0) ? (void *)(intptr_t)params[1] : NULL;
    void *terrain = (params[2] > 0) ? (void *)(intptr_t)params[2] : NULL;
    int count = (int)params[3];
    float area = *(float *)&params[4];
    float smin = *(float *)&params[5];
    float smax = *(float *)&params[6];
    float wind = *(float *)&params[7];
    unsigned int seed = (unsigned int)params[8];
    return (int64_t)g3d_scatter_mesh(mesh, tex, terrain, count, area, smin, smax,
                                     wind, seed);
}

/* Flow (waterfalls / rivers) */
int64_t g3d_flow_add_bgd(INSTANCE *my, int64_t *params) {
    float tx = *(float *)&params[0];
    float ty = *(float *)&params[1];
    float tz = *(float *)&params[2];
    float bx = *(float *)&params[3];
    float by = *(float *)&params[4];
    float bz = *(float *)&params[5];
    float width = *(float *)&params[6];
    float speed = *(float *)&params[7];
    float tiling = *(float *)&params[8];
    return g3d_flow_add(tx, ty, tz, bx, by, bz, width, speed, tiling);
}

int64_t g3d_flow_add_river_bgd(INSTANCE *my, int64_t *params) {
    void *terrain = (void *)(intptr_t)params[0];
    float x0 = *(float *)&params[1];
    float z0 = *(float *)&params[2];
    float x1 = *(float *)&params[3];
    float z1 = *(float *)&params[4];
    float width = *(float *)&params[5];
    float y_offset = *(float *)&params[6];
    float speed = *(float *)&params[7];
    float tiling = *(float *)&params[8];
    return g3d_flow_add_river(terrain, x0, z0, x1, z1, width, y_offset, speed,
                              tiling);
}

int64_t g3d_flow_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = (G3DTexture *)(intptr_t)params[0];
    g3d_flow_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}

int64_t g3d_flow_set_color_bgd(INSTANCE *my, int64_t *params) {
    float r = *(float *)&params[0];
    float g = *(float *)&params[1];
    float b = *(float *)&params[2];
    g3d_flow_set_color(r, g, b);
    return 1;
}

int64_t g3d_flow_set_foam_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_set_foam(*(float *)&params[0]);
    return 1;
}

int64_t g3d_flow_set_speed_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_set_speed(*(float *)&params[0]);
    return 1;
}

int64_t g3d_waterfall_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_waterfall_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                             *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                             *(float *)&params[6]);
}

int64_t g3d_flow_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_clear();
    return 1;
}

int64_t g3d_flow_set_clip_bgd(INSTANCE *my, int64_t *params) {
    float y = *(float *)&params[0];
    g3d_flow_set_clip(y);
    return 1;
}

/* Particles */
int64_t g3d_particles_create_bgd(INSTANCE *my, int64_t *params) {
    float x = *(float *)&params[0];
    float y = *(float *)&params[1];
    float z = *(float *)&params[2];
    float ex = *(float *)&params[3];
    float ey = *(float *)&params[4];
    float ez = *(float *)&params[5];
    float vx = *(float *)&params[6];
    float vy = *(float *)&params[7];
    float vz = *(float *)&params[8];
    float spread = *(float *)&params[9];
    float gravity = *(float *)&params[10];
    float size = *(float *)&params[11];
    float life = *(float *)&params[12];
    int count = (int)params[13];
    return g3d_particles_create(x, y, z, ex, ey, ez, vx, vy, vz, spread, gravity,
                                size, life, count);
}

int64_t g3d_particles_set_color_bgd(INSTANCE *my, int64_t *params) {
    int id = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    g3d_particles_set_color(id, r, g, b);
    return 1;
}

int64_t g3d_particles_set_floor_bgd(INSTANCE *my, int64_t *params) {
    int id = (int)params[0];
    float y = *(float *)&params[1];
    g3d_particles_set_floor(id, y);
    return 1;
}

int64_t g3d_particles_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_clear();
    return 1;
}

/* Lighting wrappers */
/* g3d_light_create(tipo) -- sin color.
   El color de una luz llevada por un PROCESS sale de color_r/g/b, que el hook
   vuelca cada frame: los tres flotantes de la version larga los pisaba el
   propio hook en el primer frame, asi que eran ruido en el codigo generado.
   La firma de cuatro sigue existiendo para quien la use. */
int64_t g3d_light_create_type_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    /* Blanco de partida: si el proceso no toca color_r/g/b, BennuGD ya los deja
       en 255 y el hook envia blanco de todos modos. */
    return g3d_light_impl_create((int)params[0], 1.0f, 1.0f, 1.0f);
}

int64_t g3d_light_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    int type = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    return g3d_light_impl_create(type, r, g, b);
}

int64_t g3d_light_set_position_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float x = *(float *)&params[1];
    float y = *(float *)&params[2];
    float z = *(float *)&params[3];
    return g3d_light_impl_set_position(light_id, x, y, z);
}

int64_t g3d_light_set_direction_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float dx = *(float *)&params[1];
    float dy = *(float *)&params[2];
    float dz = *(float *)&params[3];
    return g3d_light_impl_set_direction(light_id, dx, dy, dz);
}

int64_t g3d_light_set_intensity_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float intensity = *(float *)&params[1];
    return g3d_light_impl_set_intensity(light_id, intensity);
}

int64_t g3d_light_set_color_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    return g3d_light_impl_set_color(light_id, r, g, b);
}

/* ----------------------------------------------------------------------------
   DAY / NIGHT CYCLE

   g3d_set_sun(t): t in [0,1) is the time of day. Drives the scene's main
   directional light (direction + color + intensity), the ambient light and the
   sky (clear) colour through sunrise -> noon -> sunset -> night. Encapsulated in
   C so a script only has to advance t.
   ---------------------------------------------------------------------------- */

static float g3d_clampf(float v, float a, float b) {
    return v < a ? a : (v > b ? b : v);
}
static float g3d_lerpf(float a, float b, float t) { return a + (b - a) * t; }

int64_t g3d_set_sun_bgd(INSTANCE *my, int64_t *params) {
    float t = *(float *)&params[0];
    float a = t * 6.2831853f; /* full circle */
    float ca = cosf(a);
    float sa = sinf(a); /* sun elevation: >0 day, <0 night */

    /* Light travel direction (from sun toward ground), with a constant Z tilt
       so shadows have some depth. */
    float dx = -ca, dy = -sa, dz = 0.35f;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len < 1e-6f) len = 1.0f;
    dx /= len; dy /= len; dz /= len;

    float day = g3d_clampf(sa, 0.0f, 1.0f);            /* 0 night .. 1 noon */
    float warmth = 1.0f - g3d_clampf(sa / 0.30f, 0.0f, 1.0f); /* 1 near horizon */

    /* Sun colour: warm orange near the horizon, near-white at noon */
    float lr = 1.0f;
    float lg = g3d_lerpf(0.97f, 0.45f, warmth);
    float lb = g3d_lerpf(0.92f, 0.22f, warmth);
    float intensity = day * 1.6f;

    /* Ambient: dim blue at night, bright at midday */
    float ar = g3d_lerpf(0.05f, 0.40f, day);
    float ag = g3d_lerpf(0.06f, 0.42f, day);
    float ab = g3d_lerpf(0.12f, 0.46f, day);

    /* Sky: dark blue night -> light blue day, with warm horizon at dawn/dusk */
    float skr = g3d_lerpf(0.02f, 0.45f, day);
    float skg = g3d_lerpf(0.03f, 0.65f, day);
    float skb = g3d_lerpf(0.07f, 0.95f, day);
    float wf = warmth * g3d_clampf(sa * 3.0f, 0.0f, 1.0f);
    skr = g3d_lerpf(skr, 0.85f, wf);
    skg = g3d_lerpf(skg, 0.50f, wf);
    skb = g3d_lerpf(skb, 0.32f, wf);

    /* Apply to the active scene's main directional light */
    int lc = 0;
    int *lids = g3d_scene_impl_get_lights(&lc);
    for (int i = 0; i < lc; i++) {
        G3DLight *l = g3d_light_impl_get(lids[i]);
        if (l && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
            g3d_light_impl_set_direction(lids[i], dx, dy, dz);
            g3d_light_impl_set_color(lids[i], lr, lg, lb);
            g3d_light_impl_set_intensity(lids[i], intensity);
            break;
        }
    }
    g3d_renderer_set_ambient_light(vec3_make(ar, ag, ab), 1.0f);
    g3d_renderer_set_clear_color(skr, skg, skb, 1.0f);
    return 1;
}

int64_t g3d_light_set_range_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float range = *(float *)&params[1];
    return g3d_light_impl_set_range(light_id, range);
}

int64_t g3d_light_set_cone_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    float angle = *(float *)&params[1];
    return g3d_light_impl_set_cone(light_id, angle);
}

int64_t g3d_light_enable_shadow_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    int enabled = (int)params[1];
    return g3d_light_impl_enable_shadow(light_id, enabled);
}

int64_t g3d_light_set_shadow_quality_bgd(INSTANCE *my, int64_t *params) {
    int light_id = (int)params[0];
    int resolution = (int)params[1];
    /* La resolucion por-luz que guardaba esto NO la mira la pasada de sombra
       direccional (usa la del renderer). Era un mando muerto: subias la calidad y
       no cambiaba nada. Ahora ademas ajusta la del renderer, que es la que manda.
       Para el caso normal (una luz de sol) hace lo que uno espera.
       [equivale a G3D_SET_SHADOW_RESOLUTION] */
    g3d_light_impl_set_shadow_quality(light_id, resolution);   /* se conserva por compatibilidad */
    g3d_renderer_set_shadow_resolution((uint32_t)resolution);
    return 1;
}

/* OBSOLETA: no hacia nada (stub). La proyeccion de la camara se controla con
   G3D_CAMERA_SET_FOV. Se mantiene para no romper programas que la llamen. */
int64_t g3d_camera_set_projection_bgd(INSTANCE *my, int64_t *params) { return 1; }
int64_t g3d_camera_set_fov_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    float fov = *(float *)&params[1];
    g3d_camera_set_perspective(cam, fov, 16.0f / 9.0f, 0.1f, 1000.0f);
    return 1;
}

/* ---- physics: collision + character controller ---- */
int64_t g3d_char_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_char_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_char_destroy_bgd(INSTANCE *my, int64_t *params) { g3d_char_destroy((int)params[0]); return 1; }
int64_t g3d_char_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_move((int)params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_jump_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_jump((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_char_set_water_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_water((int)params[0], (int)params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_update((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_char_set_push_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_push((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_char_set_position_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_position((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_char_set_tuning_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_tuning((int)params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_grounded_bgd(INSTANCE *my, int64_t *params) { return g3d_char_grounded((int)params[0]); }
int64_t g3d_physics_set_gravity_bgd(INSTANCE *my, int64_t *params) { g3d_physics_set_gravity(*(float *)&params[0]); return 1; }
int64_t g3d_camera_safe_distance_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_camera_safe_distance(*(float *)&params[0], *(float *)&params[1],
                                       *(float *)&params[2], *(float *)&params[3],
                                       *(float *)&params[4], *(float *)&params[5],
                                       *(float *)&params[6], *(float *)&params[7]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_collider_add_box_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_box(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_collider_clear_bgd(INSTANCE *my, int64_t *params) { g3d_collider_clear(); return 1; }
/* La colision del modelo entero: exacta (fija) o su envolvente (se mueve).
   Ambas son solo-Jolt (implementadas en libmod_3d_jolt.cpp); con USE_JOLT
   apagado (hoy PS5, mientras se porta Jolt por separado) no hay a que
   llamar, asi que degradan a "no se pudo" en vez de dejar sin definir. */
#ifdef USE_JOLT
extern void g3d_jolt_set_ground(int on);
int64_t g3d_jolt_ground_bgd(INSTANCE *my, int64_t *params) { g3d_jolt_set_ground((int)params[0]); return 1; }
extern float g3d_jolt_ray_dist(float ox, float oy, float oz, float dx, float dy, float dz, float maxd);
int64_t g3d_wall_ray_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_jolt_ray_dist(*(float*)&params[0], *(float*)&params[1], *(float*)&params[2], *(float*)&params[3], *(float*)&params[4], *(float*)&params[5], *(float*)&params[6]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_collider_add_model_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_model((void*)(intptr_t)params[0], *(float*)&params[1],
                                  *(float*)&params[2], *(float*)&params[3], *(float*)&params[4]);
}
int64_t g3d_collider_add_model_yaw_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_model_yaw((void*)(intptr_t)params[0], *(float*)&params[1], *(float*)&params[2],
                                      *(float*)&params[3], *(float*)&params[4], *(float*)&params[5]);
}
int64_t g3d_rigidbody_create_convex_model_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_convex_model(*(float*)&params[0], *(float*)&params[1],
                                             *(float*)&params[2], (void*)(intptr_t)params[3],
                                             *(float*)&params[4], *(float*)&params[5]);
}
#else
int64_t g3d_jolt_ground_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return 0; }
int64_t g3d_wall_ray_bgd(INSTANCE *my, int64_t *params) { (void)my; float v = *(float*)&params[6]; return (int64_t) * (int32_t *)&v; }
int64_t g3d_collider_add_model_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
int64_t g3d_collider_add_model_yaw_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
int64_t g3d_rigidbody_create_convex_model_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
#endif
/* ---- Deshacer una escena para montar otra ----
   Estas cuatro existian en C pero no estaban en la lista de BennuGD2, asi que un
   juego que cambia de mapa no podia soltar la vegetacion, las zonas pintadas, los
   manantiales ni los personajes de la anterior: se quedaban puestos encima de la
   nueva. */
int64_t g3d_scatter_clear_bgd(INSTANCE *my, int64_t *params) { g3d_scatter_clear(); return 1; }
int64_t g3d_zone_clear_bgd(INSTANCE *my, int64_t *params) { g3d_zone_clear(); return 1; }
int64_t g3d_watersim_clear_sources_bgd(INSTANCE *my, int64_t *params) { g3d_watersim_clear_sources(); return 1; }
int64_t g3d_char_clear_all_bgd(INSTANCE *my, int64_t *params) { g3d_char_clear_all(); return 1; }

/* ---- raycast vehicle ---- */
int64_t g3d_vehicle_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_vehicle_create(*(float *)&params[0], *(float *)&params[1],
                              *(float *)&params[2], G3D_MD2RAD(*(float *)&params[3]));
}
int64_t g3d_vehicle_destroy_bgd(INSTANCE *my, int64_t *params) { g3d_vehicle_destroy((int)params[0]); return 1; }
int64_t g3d_vehicle_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_update((int)params[0], *(float *)&params[1], *(float *)&params[2],
                       *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_vehicle_set_geometry_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_set_geometry((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_vehicle_set_tuning_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_set_tuning((int)params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_vehicle_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_yaw_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_yaw((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_pitch_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_pitch((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_roll_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_roll((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_speed_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_speed((int)params[0]); return (int64_t) * (int32_t *)&v; }
/* ---- rigid bodies ---- */
int64_t g3d_rigidbody_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                                *(float *)&params[6]);
}
int64_t g3d_rigidbody_create_sphere_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_sphere(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                       *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_rigidbody_create_capsule_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_capsule(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                        *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_create_cylinder_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_cylinder(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                         *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_create_convex_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_convex(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                       (void *)(intptr_t)params[3], (int)params[4],
                                       *(float *)&params[5], *(float *)&params[6]);
}
int64_t g3d_rigidbody_set_ccd_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_ccd((int)params[0], (int)params[1]); return 1;
}
int64_t g3d_collider_add_mesh_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_mesh((void *)(intptr_t)params[0], (int)params[1],
                                 *(float *)&params[2], *(float *)&params[3],
                                 *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_destroy_bgd(INSTANCE *my, int64_t *params) { g3d_rigidbody_destroy((int)params[0]); return 1; }
int64_t g3d_rigidbody_clear_bgd(INSTANCE *my, int64_t *params) { g3d_rigidbody_clear(); return 1; }
int64_t g3d_rigidbody_step_bgd(INSTANCE *my, int64_t *params) { g3d_rigidbody_step(*(float *)&params[0]); return 1; }
int64_t g3d_rigidbody_apply_impulse_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_apply_impulse((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_buoyancy_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_buoyancy((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_set_upright_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_upright((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_rigidbody_apply_angular_impulse_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_apply_angular_impulse((int)params[0], *(float *)&params[1],
                                        *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_damping_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_damping((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_set_velocity_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_velocity((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_bounce_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_bounce((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_grounded_bgd(INSTANCE *my, int64_t *params) { return g3d_rigidbody_grounded((int)params[0]); }
int64_t g3d_rigidbody_set_angular_velocity_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_angular_velocity((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_angle_x_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_x((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_angle_y_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_y((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_angle_z_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_z((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_z((int)params[0]); return (int64_t) * (int32_t *)&v; }


extern void g3d_prof_mark_pub(const char *name);
static int g3d_object_info(void *what, REGION *clip, int64_t *key, int64_t *ready) {
    g3d_prof_mark_pub("A_script_exec+frame_start");
    *key = INT64_MAX; /* Highest Z -> draws first / at the bottom */
    *ready = 1;
    { static int n = 0; if (n < 4) { n++; printf("G3D: object_info #%d scaled=%dx%d init=%d\n", n, (int)renderer_scaled_width, (int)renderer_scaled_height, g_3d_initialized); } }

    if (!renderer_scaled_width || !renderer_scaled_height)
        return 0;

    /* Initialize the engine on the first frame if not done yet */
    if (!g_3d_initialized) {
        g3d_engine_init(renderer_scaled_width, renderer_scaled_height);
    }

    /* Keep the 3D viewport in sync with BGD's scaled physical viewport */
    g3d_renderer_set_viewport_physical((uint32_t)renderer_offset_x, (uint32_t)renderer_offset_y,
                                       (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);

    return 1;
}

extern int gr_defer_clear;
static void g3d_object_draw(void *what, REGION *clip) {
    g3d_prof_mark_pub("B_info_to_draw(2d_below)");
    { static int n = 0; if (n < 4) { n++; printf("G3D: object_draw #%d init=%d\n", n, g_3d_initialized); } }
    if (g_3d_initialized) {
        /* Flush any queued 2D rendering (e.g. GPU_Clear or background map) */
        GPU_FlushBlitBuffer();

        /* Render directly into FBO 0 */
        g3d_engine_render();

        /* Reset SDL_gpu state so 2D sprites can draw correctly on top */
        GPU_ResetRendererState();
#if defined(__PROSPERO__) || defined(__vita__)
        gr_defer_clear = 1;   /* next frame: the 3D resolve clears the screen late (see g_frame.c) */
#endif
    }
    g3d_prof_mark_pub("C_after_3d_reset");
}

/* ============================================================================
   PROCESS INSTANCE HOOK — called by libbggfx for every C_3D process each frame
   (during the info phase, before draw). Syncs 3D transforms from local vars.
   ============================================================================
 */

static void g3d_process_instance_hook( INSTANCE * i ) {
    int64_t csubtype = LOCQWORD( libmod_3d, i, LOC3D_CSUBTYPE );
    int entity_id = (int) LOCQWORD( libmod_3d, i, LOC3D_ENTITY );

    /* La local 'entity' vale -1 mientras el proceso no ata ninguna entidad. Ojo:
       NO se puede usar 0 como "sin atar", porque las camaras, luces y entidades
       empiezan a numerar en 0, y la PRIMERA de cada tipo tiene id 0 legitimo. Con
       el 0 como centinela, esa primera camara/luz no se dibujaba (pantalla negra
       con la camara como proceso). */
    if ( entity_id < 0 ) return;

    /* World-space position from standard x/y/z BGD locals */
    float px = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDX );
    float py = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDY );
    float pz = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDZ );

    /* Rotation — stored as BGD millidegrees, convert to radians */
    float rx = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_X ) );
    float ry = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_Y ) );
    float rz = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_Z ) );

    /* Scale — same priority logic as 2D: scale_x/y/z > size_x/size_y > size */
    double size = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE );  /* "size"   */
    double sx = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_X );
    double sy = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_Y );
    double sz = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_Z );
    sx = ( sx != 100.0 ) ? sx : size;
    sy = ( sy != 100.0 ) ? sy : size;
    sz = ( sz != 100.0 ) ? sz : size;
    /* Convert percentage to factor (100 = 1.0) */
    float fsx = (float)( sx * 0.01 );
    float fsy = (float)( sy * 0.01 );
    float fsz = (float)( sz * 0.01 );

    /* Target for Lights / Cameras */
    float tx = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X );
    float ty = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y );
    float tz = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z );

    switch ( csubtype ) {
        case 1: { /* C3D_ENTITY */
            g3d_entity_impl_set_position( entity_id, px, py, pz );
            g3d_entity_impl_set_rotation( entity_id, rx, ry, rz );
            g3d_entity_impl_set_scale(    entity_id, fsx, fsy, fsz );
            /* Standard BennuGD per-graphic locals -> obeyed automatically. */
            g3d_entity_impl_set_alpha( entity_id, LOCBYTE( libmod_3d, i, LOC3D_ALPHA ) / 255.0f );
            g3d_entity_impl_set_color( entity_id,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f );
            int bmode = (int) LOCINT64( libmod_3d, i, LOC3D_BLENDMODE );
            g3d_entity_impl_set_blend( entity_id, bmode );
            if ( bmode == G3D_BLEND_CUSTOM )
                g3d_entity_impl_set_blend_custom( entity_id,
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_SRC_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_DST_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_SRC_ALPHA ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_DST_ALPHA ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_EQ_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_EQ_ALPHA ) );
            break;
        }
        case 6: { /* C3D_SPRITE: un grafico 2D de BennuGD2 plantado en el mundo 3D */
            g3d_sprite_set_position( entity_id, px, py, pz );
            g3d_sprite_set_scale( entity_id, fsy );      /* el local 'size' */
            g3d_sprite_set_tint( entity_id,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_ALPHA ) / 255.0f );
            g3d_sprite_set_flip( entity_id, ( LOCINT64( libmod_3d, i, LOC3D_FLAGS ) & 1 ) ? 1 : 0 );

            g3d_sprite_set_grid( entity_id,
                                 (int) LOCINT64( libmod_3d, i, LOC3D_SPR_COLS ),
                                 (int) LOCINT64( libmod_3d, i, LOC3D_SPR_ROWS ) );
            g3d_sprite_set_frame( entity_id, (int) LOCINT64( libmod_3d, i, LOC3D_SPR_FRAME ) );

            /* El grafico manda, igual que en 2D: se coge el GRAPH ya cargado por
               BennuGD2 (fpg_load/map_load) y se usa SU MISMA textura de OpenGL,
               sin cargar nada dos veces. Cambiar 'graph' = cambiar de fotograma. */
            int64_t gfile  = LOCINT64( libmod_3d, i, LOC3D_FILE );
            int64_t ggraph = LOCINT64( libmod_3d, i, LOC3D_GRAPH );
            if ( ggraph ) {
                GRAPH * gr = bitmap_get( gfile, ggraph );
#ifdef USE_SDL2_GPU
                /* gr->tex is SDL_gpu's GPU_Image (w/h/texture_w/texture_h and
                   GPU_GetTextureHandle) - only exists in that representation
                   when BennuGD2 itself renders through SDL_gpu. On a plain
                   USE_SDL2 build gr->tex is a different, opaque type, so this
                   C3D_SPRITE texture bridge has nothing to attach to there;
                   the sprite still gets position/scale/tint/frame above, it
                   just renders untextured instead of using its 2D graphic. */
                if ( gr && gr->tex ) {
                    /* La textura puede ser mayor que el grafico (relleno a
                       potencia de dos), asi que el recorte va en proporcion. */
                    float uw = gr->tex->texture_w ? (float)gr->tex->w / (float)gr->tex->texture_w : 1.0f;
                    float vh = gr->tex->texture_h ? (float)gr->tex->h / (float)gr->tex->texture_h : 1.0f;
                    g3d_sprite_set_texture( entity_id,
                                            (unsigned int) GPU_GetTextureHandle( gr->tex ),
                                            (int) gr->width, (int) gr->height, uw, vh );
                    /* El punto de control 0 (center_set) es el que se planta en
                       x,y,z: si lo pones en los pies, el personaje se apoya en el
                       suelo. Sin el, centro-abajo. */
                    if ( gr->ncpoints > 0 && gr->cpoints &&
                         gr->cpoints[0].x != CPOINT_UNDEFINED && gr->width && gr->height )
                        g3d_sprite_set_anchor( entity_id,
                                               (float) gr->cpoints[0].x / (float) gr->width,
                                               (float) gr->cpoints[0].y / (float) gr->height );
                }
#else
                (void) gr;
#endif
            }
            break;
        }
        case 5: { /* C3D_WATER: el proceso ES el agua del mundo */
            /* Todos estos ajustes son escrituras baratas -- guardan un valor que
               el shader lee. Si alguno pasara a disparar trabajo pesado habria
               que comparar antes: un local que reconstruye algo en cada frame es
               una trampa de rendimiento (lo aprendimos con el cielo). */
            g3d_water_render_set_waves((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_WAVES ),
                                       (float) LOCDOUBLE( libmod_3d, i, LOC3D_W_LEN ),
                                       (float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SPEED ),
                                       1.0f);
            g3d_water_render_set_detail((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_FOAM ), 1.0f);
            g3d_water_render_set_surf_wave((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SURF ),
                                           (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ));
            g3d_water_splash_set_amount((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SPLASH ));
            /* La simulacion solo si el proceso la fija: -1 significa "no toques
               lo que la escena haya dejado puesto", para que un proceso de agua
               no pise sin querer los ajustes con los que se compuso. */
            double ev = LOCDOUBLE( libmod_3d, i, LOC3D_W_EVAP );
            if ( ev >= 0.0 ) g3d_waterfield_set_evaporation( (float) ev );
            double fl = LOCDOUBLE( libmod_3d, i, LOC3D_W_FLOW );
            if ( fl >= 0.0 ) g3d_waterfield_set_viscosity( (float) fl );
            break;
        }

        case 7: { /* C3D_CLOTH: el proceso ES la tela (bandera, cortina, toldo) */
            /* El viento sale de las locales: 'wind' la fuerza y target_x/y/z la
               direccion, igual que en la vegetacion. Cambiarlas en marcha (una
               racha, una tormenta) se nota al frame siguiente. */
            g3d_cloth_set_wind( entity_id,
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ) );
            /* Y se avanza la simulacion. El paso se mide aqui porque el hook no
               recibe el tiempo de frame: si dos telas caen en el mismo
               milisegundo, la segunda reusa el paso de la primera (que es lo
               correcto: es el mismo frame). Se limita a 50 ms para que un tiron
               no reviente la tela. */
            {
                static Uint32 ultimo = 0;
                static float  paso   = 1.0f / 60.0f;
                Uint32 ahora = SDL_GetTicks();
                if ( ahora != ultimo ) {
                    if ( ultimo ) {
                        paso = ( ahora - ultimo ) / 1000.0f;
                        if ( paso > 0.05f ) paso = 0.05f;
                        if ( paso <= 0.0f ) paso = 1.0f / 60.0f;
                    }
                    ultimo = ahora;
                }
                g3d_cloth_update( entity_id, paso );
            }
            break;
        }

        case 8: { /* C3D_ROPE: el proceso ES la cuerda */
            g3d_rope_set_wind( entity_id,
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ) );
            {   /* el mismo paso de tiempo que las telas: medido aqui, una vez por frame */
                static Uint32 ultimo = 0;
                static float  paso   = 1.0f / 60.0f;
                Uint32 ahora = SDL_GetTicks();
                if ( ahora != ultimo ) {
                    if ( ultimo ) {
                        paso = ( ahora - ultimo ) / 1000.0f;
                        if ( paso > 0.05f ) paso = 0.05f;
                        if ( paso <= 0.0f ) paso = 1.0f / 60.0f;
                    }
                    ultimo = ahora;
                }
                g3d_rope_update( entity_id, paso );
            }
            break;
        }

        case 4: { /* C3D_SCATTER: el proceso ES la especie sembrada entera */
            g3d_scatter_kind_apply(entity_id,
                                   (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ),
                                   (float) LOCDOUBLE( libmod_3d, i, LOC3D_DRAW_DIST ),
                                   (int)   LOCINT64(  libmod_3d, i, LOC3D_SOLID ));
            break;
        }

        case 2: { /* C3D_LIGHT */
            g3d_light_impl_set_position( entity_id, px, py, pz );

            float dx = tx - px;
            float dy = ty - py;
            float dz = tz - pz;
            if ( dx != 0.0f || dy != 0.0f || dz != 0.0f ) {
                g3d_light_impl_set_direction( entity_id, dx, dy, dz );
            }

            float intensity = (float) LOCDOUBLE( libmod_3d, i, LOC3D_INTENSITY );
            g3d_light_impl_set_intensity( entity_id, intensity );

            float range = (float) LOCDOUBLE( libmod_3d, i, LOC3D_RANGE );
            g3d_light_impl_set_range( entity_id, range );

            float cone = (float) LOCDOUBLE( libmod_3d, i, LOC3D_CONE_ANGLE );
            g3d_light_impl_set_cone( entity_id, cone );

            float r = LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f;
            float g = LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f;
            float b = LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f;
            g3d_light_impl_set_color( entity_id, r, g, b );
            break;
        }
        case 3: { /* C3D_CAMERA */
            G3DCamera *cam = g3d_bgd_camera_get( entity_id );
            if ( cam ) {
                g3d_camera_set_position_impl( cam, vec3_make( px, py, pz ) );
                g3d_camera_look_at_impl( cam, vec3_make( tx, ty, tz ), vec3_make( 0.0f, 1.0f, 0.0f ) );

                float fov = (float) LOCDOUBLE( libmod_3d, i, LOC3D_FOV );
                g3d_camera_set_perspective( cam, fov, 16.0f / 9.0f, 0.1f, 1000.0f );
            }
            break;
        }
        default:
            break;
    }

}

void __bgdexport( libmod_3d, module_initialize )() {
    printf("G3D: module_initialize\n");
    /* El RHI vive en libbggfx; su backend GL esta aqui. Si el 2D ya arranco con Vulkan, este no se elige (rhi_register_backend
       solo lo pone por omision cuando aun no hay ninguno). */
    { extern const rhi_backend_ops rhi_gl_ops; rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops); }
    g3d_engine_obj_id = gr_new_object(INT64_MAX, g3d_object_info, g3d_object_draw, NULL);
    /* Register per-process hook for all C_3D instances */
    gr_register_instance_ctype_hook( C_3D_CTYPE, g3d_process_instance_hook );
}

void __bgdexport( libmod_3d, module_finalize )() {
    if (g3d_engine_obj_id) {
        gr_destroy_object(g3d_engine_obj_id);
        g3d_engine_obj_id = 0;
    }
    g3d_engine_shutdown();
}


/* ---- Carreteras (libmod_3d_road.c): solo por donde se puede circular ---- */
#define G3D_RF(x) ({ float _v = (x); (int64_t) * (int32_t *)&_v; })
int64_t g3d_road_create_bgd(INSTANCE *my, int64_t *params)  { return g3d_road_create((int)params[0]); }
int64_t g3d_road_destroy_bgd(INSTANCE *my, int64_t *params) { g3d_road_destroy((int)params[0]); return 1; }
int64_t g3d_road_clear_bgd(INSTANCE *my, int64_t *params)   { g3d_road_clear(); return 1; }
int64_t g3d_road_add_node_bgd(INSTANCE *my, int64_t *params) {
    return g3d_road_add_node((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                             *(float *)&params[4], *(float *)&params[5], (int)params[6], *(float *)&params[7], (int)params[8]);
}
int64_t g3d_road_set_tangent_bgd(INSTANCE *my, int64_t *params) { g3d_road_set_tangent((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }
int64_t g3d_road_build_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_build((int)params[0]); }
int64_t g3d_road_count_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_count(); }
int64_t g3d_road_nodes_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_nodes((int)params[0]); }
int64_t g3d_road_closed_bgd(INSTANCE *my, int64_t *params)  { return g3d_road_closed((int)params[0]); }
int64_t g3d_road_length_bgd(INSTANCE *my, int64_t *params)  { return G3D_RF(g3d_road_length((int)params[0])); }
int64_t g3d_road_x_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_x((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_y_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_y((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_z_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_z((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_yaw_bgd(INSTANCE *my, int64_t *params)     { return G3D_RF(G3D_RAD2MD(g3d_road_yaw((int)params[0], *(float *)&params[1]))); }
int64_t g3d_road_width_bgd(INSTANCE *my, int64_t *params)   { return G3D_RF(g3d_road_width((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_surface_bgd(INSTANCE *my, int64_t *params) { return g3d_road_surface((int)params[0], *(float *)&params[1]); }
int64_t g3d_road_nearest_near_bgd(INSTANCE *my, int64_t *params) { return g3d_road_nearest_near((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]); }
int64_t g3d_road_nearest_bgd(INSTANCE *my, int64_t *params) { return g3d_road_nearest(*(float *)&params[0], *(float *)&params[1]); }
int64_t g3d_road_near_dist_bgd(INSTANCE *my, int64_t *params)    { return G3D_RF(g3d_road_near_dist()); }
int64_t g3d_road_near_offset_bgd(INSTANCE *my, int64_t *params)  { return G3D_RF(g3d_road_near_offset()); }
int64_t g3d_road_near_y_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_near_y()); }
int64_t g3d_road_near_width_bgd(INSTANCE *my, int64_t *params)   { return G3D_RF(g3d_road_near_width()); }
int64_t g3d_road_near_surface_bgd(INSTANCE *my, int64_t *params) { return g3d_road_near_surface(); }
int64_t g3d_road_near_on_bgd(INSTANCE *my, int64_t *params)      { return g3d_road_near_on(); }
int64_t g3d_road_near_yaw_bgd(INSTANCE *my, int64_t *params)     { return G3D_RF(G3D_RAD2MD(g3d_road_near_yaw())); }
int64_t g3d_road_show_bgd(INSTANCE *my, int64_t *params)       { return g3d_road_show((int)params[0], (int)params[1]); }
int64_t g3d_road_set_ground_bgd(INSTANCE *my, int64_t *params) { g3d_road_set_ground((int)params[0], (int)params[1]); return 1; }
int64_t g3d_road_hide_bgd(INSTANCE *my, int64_t *params)       { g3d_road_hide((int)params[0]); return 1; }
int64_t g3d_road_entity_bgd(INSTANCE *my, int64_t *params)     { return g3d_road_entity((int)params[0], (int)params[1]); }
int64_t g3d_road_set_color_bgd(INSTANCE *my, int64_t *params)  { g3d_road_set_color((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }

#include "libmod_3d_exports.h"
