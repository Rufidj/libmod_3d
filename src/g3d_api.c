/* g3d_api.c - C API of the 3D engine (nothing from BennuGD: no INSTANCE, no interpreter
   strings, no GRAPH). Split out of libmod_3d.c; the BennuGD module (libmod_3d.c) only
   converts the parameters and calls here. */
/*
 - Modern 3D Engine for BennuGD2
 *
 * Core module initialization and lifecycle
 * Individual subsystems (camera, renderer, assets) are in separate modules
 */

#include "g3d.h"
#include "libmod_3d_log.h"
#include "libmod_3d_handle.h"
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
#include "libmod_3d_atmosphere.h"
#include "libmod_3d_grass.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_occlusion.h"
#include "libmod_3d_smaa.h"
#include "libmod_3d_fsr.h"
#include "libmod_3d_fsr3.h"
#include "libmod_3d_post.h"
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
int g3d_engine_initialized(void) { return g_3d_initialized; }


/* ============================================================================
   CORE INITIALIZATION
   ============================================================================
 */

int g3d_engine_init(int width, int height) {
    if (g_3d_initialized) {
        g3d_log(G3D_LOG_WARN, "Engine already initialized\n");
        return 0;
    }

    g3d_log(G3D_LOG_INFO, "Initializing 3D engine\n");
    g3d_log(G3D_LOG_INFO, "Display: %dx%d\n", width, height);

    /* Initialize renderer */
    if (!g3d_renderer_init(width, height)) {
        g3d_log(G3D_LOG_ERROR, "Renderer initialization failed\n");
        return 0;
    }

    g_3d_initialized = 1;
    g3d_log(G3D_LOG_INFO, "Engine initialized successfully\n");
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
                g3d_log(G3D_LOG_INFO, "cfg FSR on: render %d of %u (scale %.3f, sharp %.2f)\n", fh, dh, sc, sharp / 100.0f);
            }
        }
    }

    return 1;
}

int g3d_engine_shutdown(void) {
    if (!g_3d_initialized)
        return 0;

    g3d_log(G3D_LOG_INFO, "Shutting down engine\n");

    g3d_cloth_shutdown();
    g3d_sky_shutdown();
    g3d_mirror_shutdown();
    g3d_instances_shutdown();
    g3d_grass_shutdown();
    g3d_prefab_shutdown();
    g3d_renderer_shutdown();

    g_3d_initialized = 0;
    g3d_log(G3D_LOG_INFO, "Engine shutdown complete\n");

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


/* Scene wrappers */
int64_t g3d_scene_create(const char *name) {
    
    int64_t result = g3d_scene_impl_create(name);
    return result;
}

int64_t g3d_scene_destroy(int scene_id) {
    return g3d_scene_impl_destroy(scene_id);
}

int64_t g3d_scene_set_active(int scene_id) {
    return g3d_scene_impl_set_active(scene_id);
}

/* Entity wrappers */
int64_t g3d_entity_spawn(int scene_id, int model_id, float x, float y, float z) {
    return g3d_entity_impl_spawn(scene_id, model_id, x, y, z);
}

int64_t g3d_entity_destroy(int entity_id) {
    return g3d_entity_impl_destroy(entity_id);
}

/* Despawn a model spawned with g3d_model_spawn: destroys the root, all its
   submesh children and releases their private materials. Also works on a
   single entity+material (e.g. a fracture chunk). Use this to avoid leaking
   entity/material pool slots when spawning/despawning constantly. */
int64_t g3d_model_despawn(int root_id) {
    return g3d_entity_impl_destroy_tree(root_id, 1);
}

int64_t g3d_entity_set_position(int entity_id, float x, float y, float z) {
    return g3d_entity_impl_set_position(entity_id, x, y, z);
}

/* BGD angles use BennuGD's unit (thousandths of a degree, like sin/cos/angle);
   the C core uses radians. Convert only at this boundary. */
#define G3D_MD2RAD(md) ((float)((md) * 0.00001745329252))
#define G3D_RAD2MD(r)  ((float)((r) * 57295.7795131))

int64_t g3d_entity_set_rotation(int entity_id, float pitch, float yaw, float roll) {
    return g3d_entity_impl_set_rotation(entity_id, pitch, yaw, roll);
}

int64_t g3d_entity_set_scale(int entity_id, float sx, float sy, float sz) {
    return g3d_entity_impl_set_scale(entity_id, sx, sy, sz);
}

int64_t g3d_entity_get_rotation(int entity_id, float *pitch, float *yaw, float *roll) {
    float p = 0, y = 0, r = 0;
    int ok = g3d_entity_impl_get_rotation(entity_id, &p, &y, &r);
    if (pitch) *pitch = p;
    if (yaw)   *yaw = y;
    if (roll)  *roll = r;
    return ok;
}

int64_t g3d_entity_get_position(int entity_id, float *x, float *y, float *z) {
    return g3d_entity_impl_get_position(entity_id, x, y, z);
}

int64_t g3d_entity_set_material(int entity_id, int material_id) {
    return g3d_entity_impl_set_material(entity_id, material_id);
}

/* Opacity from BennuGD's 0..255 `alpha` convention (255 = opaque). Applies to
   the whole model tree. Pass your process' `alpha` local straight in. */
int64_t g3d_entity_set_alpha(int entity_id, int64_t alpha) {
    float a = (float)alpha / 255.0f;
    return g3d_entity_impl_set_alpha(entity_id, a);
}

/* RGB tint from BennuGD's 0..255 color convention (255,255,255 = no tint). */
int64_t g3d_entity_set_color(int entity_id, int64_t r, int64_t g, int64_t b) {
    return g3d_entity_impl_set_color(entity_id, (float)r / 255.0f,
                                     (float)g / 255.0f,
                                     (float)b / 255.0f);
}

/* Blend mode, using BennuGD's blend_mode constants (BLEND_NORMAL, BLEND_ADD,
   BLEND_MULTIPLY, BLEND_SUBTRACT). Applies to the whole model tree. */
int64_t g3d_entity_set_blend(int64_t entity_id, int64_t mode) {
    return g3d_entity_impl_set_blend((int)entity_id, (int)mode);
}

/* X-ray: g3d_entity_set_xray(entity, 1) marks a wall; g3d_xray_update(camera, target, radius, min_alpha, speed)
   is called once per frame and fades the marked walls that hide the target. */
int64_t g3d_entity_set_xray(int64_t entity_id, int64_t on) {
    return g3d_entity_impl_set_xray((int)entity_id, (int)on);
}


int64_t g3d_entity_set_parent(int entity_id, int parent_id) {
    return g3d_entity_impl_set_parent(entity_id, parent_id);
}

int64_t g3d_entity_set_shadow(int64_t entity_id, int64_t enabled) {
    G3DEntity *e = g3d_entity_impl_get((int)entity_id);
    if (!e) return 0;
    e->sombra_marcada = enabled != 0;
    return 1;
}

/* Camera wrappers - backed by a small camera pool */
#define G3D_MAX_BGD_CAMERAS 16
static G3DCamera *g_bgd_cameras[G3D_MAX_BGD_CAMERAS] = {0};
static int g_bgd_camera_count = 0;   /* high-water mark */
static int g_bgd_camera_next  = 0;   /* circular hint */

G3DCamera *g3d_bgd_camera_get(int id) {
    if (id < 1 || id > g_bgd_camera_count)      /* public ids start at 1: 0 means no camera */
        return NULL;
    return g_bgd_cameras[id - 1];
}

int64_t g3d_camera_create(void) {
    
    /* Circular next-fit: start from the hint, wrap, try every slot once */
    int id = -1;
    for (int i = 0; i < G3D_MAX_BGD_CAMERAS; i++) {
        int candidate = (g_bgd_camera_next + i) % G3D_MAX_BGD_CAMERAS;
        if (!g_bgd_cameras[candidate]) { id = candidate; break; }
    }
    if (id < 0)
        return -1;

    G3DCamera *cam = g3d_camera_impl_create(G3D_CAMERA_PERSPECTIVE);
    if (!cam)
        return -1;

    /* Sensible default perspective (aspect 16:9, 60 deg FOV) */
    g3d_camera_set_perspective(cam, 60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    g3d_camera_set_position_impl(cam, vec3_make(0, 0, 0));

    g_bgd_cameras[id] = cam;
    g_bgd_camera_next = (id + 1) % G3D_MAX_BGD_CAMERAS;
    if (id >= g_bgd_camera_count)
        g_bgd_camera_count = id + 1;
    return id + 1;
}

int64_t g3d_camera_release(int64_t camera_id) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam)
        return 0;
    if (g3d_renderer_get_camera() == cam)
        g3d_renderer_set_camera(NULL);   /* never leave the renderer with a freed camera */
    g3d_camera_free(cam);
    g_bgd_cameras[camera_id - 1] = NULL;
    while (g_bgd_camera_count > 0 && !g_bgd_cameras[g_bgd_camera_count - 1])
        g_bgd_camera_count--;
    return 1;
}

int64_t g3d_camera_set_active(int64_t camera_id) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam)
        return 0;
    g3d_renderer_set_camera(cam);
    return 1;
}

int64_t g3d_camera_set_position(int64_t camera_id, float x, float y, float z) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam)
        return 0;
    g3d_camera_set_position_impl(cam, vec3_make(x, y, z));
    return 1;
}

int64_t g3d_camera_look_at(int64_t camera_id, float tx, float ty, float tz, float ux, float uy, float uz) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam)
        return 0;
    g3d_camera_look_at_impl(cam, vec3_make(tx, ty, tz), vec3_make(ux, uy, uz));
    return 1;
}


/* Entity mesh assignment */
int64_t g3d_entity_set_mesh(int entity_id, G3DMesh *mesh) {

    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    /* Store full 64-bit pointer; flag model_id as "has mesh" */
    entity->mesh = (void *)mesh;
    entity->model_id = mesh ? 0 : -1;
    return 1;
}

/* Primitive mesh creation */
int64_t g3d_primitive_cube(void) {
    G3DMesh *mesh = g3d_primitive_create_cube();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* Column `blocks` blocks high with the texture repeated per block (see g3d_primitive_create_column). */
int64_t g3d_primitive_column(int64_t blocks) {
    G3DMesh *mesh = g3d_primitive_create_column((int)blocks);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* ---- Niveles binarios (.lvl): ver libmod_3d_lvl.h ---- */


int64_t g3d_lvl_planes(int64_t l) { return g3d_lvl_plane_count(G3D_AS(G3DLvl, l)); }
int64_t g3d_lvl_w(int64_t l, int64_t plane) { return g3d_lvl_width(G3D_AS(G3DLvl, l), (int)plane); }
int64_t g3d_lvl_h(int64_t l, int64_t plane) { return g3d_lvl_height(G3D_AS(G3DLvl, l), (int)plane); }


/* Spawn parent: what is created afterwards hangs from that entity (-1 = none). See g3d_entity_impl_set_spawn_parent. */
int64_t g3d_set_spawn_parent(int64_t parent_id) { g3d_entity_impl_set_spawn_parent((int)parent_id); return 1; }

/* Wedge / ramp rising towards +x (see g3d_primitive_create_wedge). */
int64_t g3d_primitive_wedge(void) {
    G3DMesh *mesh = g3d_primitive_create_wedge();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_sphere(int segments) {
    G3DMesh *mesh = g3d_primitive_create_sphere(segments);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_plane(void) {
    G3DMesh *mesh = g3d_primitive_create_plane();
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_terrain(int grid, float world_size, float height, float tiling, unsigned int seed) {
    G3DMesh *mesh =
        g3d_primitive_create_terrain(grid, world_size, height, tiling, seed);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}


int64_t g3d_terrain_hole(G3DMesh *mesh, float wx, float wz, float radius, int64_t on) {
    return g3d_terrain_set_hole(mesh, wx, wz,
                                radius, (int)on);
}


int64_t g3d_primitive_cliffs(int grid, float world_size, float height, float tiling, unsigned int seed, float steepness, float water_floor) {
    G3DMesh *mesh = g3d_primitive_create_cliffs(grid, world_size, height, tiling,
                                                seed, steepness, water_floor);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

int64_t g3d_primitive_mountain(int grid, float world_size, float peak, float tiling, unsigned int seed, float channel) {
    G3DMesh *mesh = g3d_primitive_create_mountain(grid, world_size, peak, tiling,
                                                  seed, channel);
    if (!mesh)
        return -1;
    g3d_mesh_upload_gpu(mesh);
    return (int64_t)(intptr_t)mesh;
}

/* Material texture assignment */
int64_t g3d_material_set_texture(int material_id, int texture_type, G3DTexture *texture) {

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
/* Marks/unmarks a material as a toon outline (drawn culling the front faces). Fixes the
   automatic detection of the glTF loader. */
int64_t g3d_material_set_outline(int64_t material_id, int64_t enabled) {
    G3DMaterial *material = g3d_material_impl_get((int)material_id);
    if (!material) return 0;
    material->outline = (int)enabled ? 1 : 0;
    return 1;
}

int64_t g3d_material_set_parallax(int64_t material_id, float depth) {
    return g3d_material_impl_set_parallax((int)material_id, depth);
}
int64_t g3d_material_set_world_uv(int64_t material_id, float per_meter) { return g3d_material_impl_set_world_uv((int)material_id, per_meter); }
int64_t g3d_material_set_translucency(int64_t material_id, float amount) {
    G3DMaterial *m = g3d_material_impl_get((int)material_id);
    if (!m) return 0;
    m->translucency = amount < 0.0f ? -1.0f : amount > 1.0f ? 1.0f : amount;
    return 1;
}
int64_t g3d_material_set_notile(int64_t material_id, float amount) { return g3d_material_impl_set_notile((int)material_id, amount); }
int64_t g3d_material_set_map(int64_t material_id, int64_t map_type, int64_t map_texture) {
    /* (material, type 1=normal/2=metallic/3=roughness/4=alturas (relieve), texture handle) */
    g3d_material_impl_set_map((int)material_id, (int)map_type, G3D_AS(G3DTexture, map_texture));
    return 1;
}

/* Texture & Model wrappers */
int64_t g3d_texture_load(const char *filename) {
    
    G3DTexture *tex = g3d_texture_load_impl(filename);
    if (!tex)
        return -1;
    g3d_texture_upload_gpu(tex);
    return (int64_t)(intptr_t)tex;
}

/* Load an original Tomb Raider level (.PHD/.TR2/.tr4/.TRC) with no conversion
   step. Returns the model handle, or -1. */
int64_t g3d_load_tr(const char *filename) {
    
    G3DModel *model = g3d_tr_load(filename);
    if (!model) return -1;
    return (int64_t)(intptr_t)model;
}

/* Which TR game a file is (1..5), 0 if it isn't a level. Doesn't load it. */


int64_t g3d_model_load_gltf(const char *filename) {
    
    G3DModel *model = g3d_gltf_load_shared(filename);   /* static props shared */
    if (!model)
        return -1;
    return (int64_t)(intptr_t)model;
}

/* G3D_MODEL_UNLOAD(model): frees the model, its meshes and its textures. Before: destroy the scene and the collisions that use it. */
int64_t g3d_model_unload(int64_t model) {
    if (model == 0 || model == -1) return 0;
    g3d_gltf_unload(G3D_AS(G3DModel, model));
    return 1;
}


/* Spatial chunking of map-scale models (-1 auto, 0 off, >0 cell size). */


int64_t g3d_model_load_gltf_fractured(const char *filename) {
    
    G3DModel *model = g3d_gltf_load_fractured(filename);
    if (!model)
        return -1;
    return (int64_t)(intptr_t)model;
}

int64_t g3d_model_load_obj(const char *filename) {
    
    G3DModel *model = g3d_obj_load(filename);
    return model ? (int64_t)(intptr_t)model : -1;
}
int64_t g3d_model_load_fbx(const char *filename) {
    
    G3DModel *model = g3d_fbx_load(filename);
    return model ? (int64_t)(intptr_t)model : -1;
}

int64_t g3d_model_mesh(G3DModel *model) {
    if (!model || model->mesh_count == 0)
        return -1;
    g3d_handle_add(G3D_HT_G3DMesh, &model->meshes[0]);
    return (int64_t)(intptr_t)&model->meshes[0];
}

int64_t g3d_model_texture(G3DModel *model) {
    if (!model || !model->albedo_texture)
        return -1;
    return (int64_t)(intptr_t)model->albedo_texture;
}


int64_t g3d_model_submesh_count(G3DModel *model) {
    return model ? (int64_t)model->mesh_count : 0;
}

/* Build a simplified LOD copy of a submesh; returns a mesh handle usable in
   g3d_instances_create (for a distance LOD level). grid: cells along the longest
   axis (e.g. 10 aggressive .. 24 mild). */
int64_t g3d_model_submesh_lod(G3DModel *model, int i, int grid) {
    if (!model || i < 0 || i >= (int)model->mesh_count) return -1;
    G3DMesh *lod = g3d_mesh_simplify(&model->meshes[i], grid);
    return lod ? (int64_t)(intptr_t)lod : -1;
}

/* ---- Skeletal animation ---- */
int64_t g3d_model_anim_count(G3DModel *model) {
    return (int64_t)g3d_model_animation_count(model);
}

float g3d_model_anim_duration(G3DModel *model, int anim) {
    float d = g3d_model_animation_duration(model, anim);
    return d;
}


int64_t g3d_model_lock_root(G3DModel *model, int64_t enable) {
    g3d_model_set_lock_root(model, (int)enable);
    return 1;
}

/* ---- Collision ---- */
int64_t g3d_entity_set_collider(int64_t entity_id, int64_t enabled) {
    G3DEntity *e = g3d_entity_impl_get((int)entity_id);
    if (e) e->collider = (int)enabled ? 1 : 0;
    return 1;
}

int64_t g3d_collide_move(float x, float y, float z, float radius, float height, float dx, float dz) {
    return g3d_collide_move_character(x, y, z, radius, height, dx, dz);
}

float g3d_collide_x(void) {
    float v = g3d_collide_result_x();
    return v;
}

float g3d_collide_z(void) {
    float v = g3d_collide_result_z();
    return v;
}


int64_t g3d_raycast(float ox, float oy, float oz, float dx, float dy, float dz, float maxd, void *hit_entity, void *hit_distance) {
    float v = g3d_collide_raycast(ox, oy, oz, dx, dy, dz, maxd);
    return (int64_t) * (int32_t *)&v;
}

float g3d_ray_hit_x(void) {
    float v = g3d_collide_hit_x();
    return v;
}
float g3d_ray_hit_y(void) {
    float v = g3d_collide_hit_y();
    return v;
}
float g3d_ray_hit_z(void) {
    float v = g3d_collide_hit_z();
    return v;
}
int64_t g3d_ray_entity(void) {
    return (int64_t)g3d_collide_hit_entity();
}

/* Full model height (max Y extent across all submeshes), as a float */
float g3d_model_height(G3DModel *model) {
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
    return h;
}

/* Largest overall extent (max of width/height/depth) across ALL submeshes.
   Use it to frame a whole model with a free camera regardless of its scale. */
float g3d_model_size(G3DModel *model) {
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
    return s;
}

int64_t g3d_model_submesh(G3DModel *model, int i) {
    if (!model || i < 0 || i >= (int)model->mesh_count)
        return -1;
    g3d_handle_add(G3D_HT_G3DMesh, &model->meshes[i]);
    return (int64_t)(intptr_t)&model->meshes[i];
}

int64_t g3d_model_submesh_map(G3DModel *model, int64_t submesh_index, int64_t map_type) {
    /* (model, submesh, type 1=normal/2=metallic/3=roughness) -> texture handle or -1 */
    int i = (int)submesh_index, type = (int)map_type;
    if (!model || i < 0 || i >= (int)model->mesh_count) return -1;
    void **arr = (type == 1) ? model->mesh_normal : (type == 2) ? model->mesh_metallic :
                 (type == 3) ? model->mesh_roughness : NULL;
    if (!arr || !arr[i]) return -1;
    return (int64_t)(intptr_t)arr[i];
}

/* Maps for the submeshes whose material (glTF name) starts with `name` (case-insensitive; "" = all):
   type 1 normal, 2 metallic, 3 roughness, 4 height (parallax relief; texture 0 = take it from the brightness of its color).
   Before G3D_MODEL_SPAWN. Returns how many submeshes were changed. */
static int name_starts_ci(const char *s, const char *pre) {
    if (!pre || !*pre) return 1;
    if (!s) return 0;
    for (; *pre; s++, pre++) { if (!*s) return 0; char a = *s, b = *pre; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) return 0; }
    return 1;
}
int64_t g3d_model_set_material_map(G3DModel *model, const char *name, int type, int64_t texture) {
    if (!model || model->mesh_count == 0 || type < 1 || type > 4) return 0;
    void ***arr = type == 1 ? &model->mesh_normal : type == 2 ? &model->mesh_metallic : type == 3 ? &model->mesh_roughness : &model->mesh_height;
    int n = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        if (!name_starts_ci(model->meshes[i].name, name)) continue;
        if (model->mesh_outline && model->mesh_outline[i]) continue;
        int given = texture != 0 && texture != -1;       /* not "> 0": on Android arm64 valid pointers are < 0 (tagged) */
        void *t = given ? G3D_AS(G3DTexture, texture) : NULL;
        if (!t && type == 4 && model->mesh_textures && model->mesh_textures[i]) t = g3d_texture_auto_height((G3DTexture *)model->mesh_textures[i]);
        if (!t && given) continue;
        if (!*arr) { *arr = (void **)calloc(model->mesh_count, sizeof(void *)); if (!*arr) return n; }
        (*arr)[i] = t;
        if (type == 4 && t) {
            if (!model->mesh_parallax) model->mesh_parallax = (float *)calloc(model->mesh_count, sizeof(float));
            if (model->mesh_parallax && model->mesh_parallax[i] <= 0.0f) model->mesh_parallax[i] = 0.04f;
        }
        if (t) n++;
    }
    return n;
}
/* Ground with several textures: the submeshes whose material starts with 'name' get a blend image
   (R sand, G grass, B rock, A = 1 - snow; their UVs) and four layers repeated every 1/scale meters.
   A layer at 0 is not used (its part keeps the material's own color). */
int64_t g3d_model_set_material_splat(G3DModel *model, const char *name, int64_t map, int64_t sand, int64_t grass,
                                     int64_t rock, int64_t snow, float scale) {
    if (!model || model->mesh_count == 0 || map <= 0) return 0;
    G3DSplatSet *set = (G3DSplatSet *)calloc(1, sizeof(G3DSplatSet));
    if (!set) return 0;
    set->map = G3D_AS(G3DTexture, map);
    if (!set->map) { free(set); return 0; }
    int64_t L[4] = { sand, grass, rock, snow };
    for (int k = 0; k < 4; k++) set->layer[k] = L[k] > 0 ? G3D_AS(G3DTexture, L[k]) : NULL;
    set->scale = scale > 0.0f ? scale : 0.1f;
    if (!model->mesh_splat) model->mesh_splat = (void **)calloc(model->mesh_count, sizeof(void *));
    if (!model->mesh_splat) { free(set); return 0; }
    int n = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++)
        if (name_starts_ci(model->meshes[i].name, name)) { model->mesh_splat[i] = set; n++; }
    if (!n) free(set);
    return n;
}
/* Rules over the blend map of those submeshes (set after G3D_MODEL_SET_MATERIAL_SPLAT): rock where steeper than
   rock_deg (0 = off), snow above snow_y with a ragged border of snow_fade m (0 = off), large scale tint 0..1. The grass
   (G3D_SET_GRASS) follows them too. Returns how many submeshes have them. */
int64_t g3d_model_set_terrain_rules(G3DModel *model, const char *name, float rock_deg, float snow_y, float snow_fade, float variation) {
    if (!model || !model->mesh_splat) return 0;
    int n = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        G3DSplatSet *set = (G3DSplatSet *)model->mesh_splat[i];
        if (!set || !name_starts_ci(model->meshes[i].name, name)) continue;
        set->rock_cos = rock_deg > 0.0f ? cosf((rock_deg > 89.0f ? 89.0f : rock_deg) * 0.01745329f) : 0.0f;
        set->snow_y = snow_y;
        set->snow_fade = snow_fade > 0.0f ? snow_fade : 0.0f;
        set->variation = variation < 0.0f ? 0.0f : variation > 1.0f ? 1.0f : variation;
        n++;
    }
    extern void g3d_grass_refresh_impl(void);
    g3d_grass_refresh_impl();
    return n;
}
/* Relief depth (UV) of those submeshes; 0 = no relief */
int64_t g3d_model_set_material_parallax(G3DModel *model, const char *name, float depth) {
    if (!model || model->mesh_count == 0) return 0;
    if (!model->mesh_parallax) model->mesh_parallax = (float *)calloc(model->mesh_count, sizeof(float));
    if (!model->mesh_parallax) return 0;
    int n = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++)
        if (name_starts_ci(model->meshes[i].name, name)) { model->mesh_parallax[i] = depth > 0.0f ? depth : 0.0f; n++; }
    return n;
}
/* Triplanar in world space (repeats per meter, 0 = the mesh's UVs) and anti-repetition (0..1) of those submeshes:
   a per-submesh value (a new array the first time). Before G3D_MODEL_SPAWN. */
static int64_t model_set_float(G3DModel *model, float **arr, const char *name, float v) {
    if (!model || model->mesh_count == 0) return 0;
    if (!*arr) *arr = (float *)calloc(model->mesh_count, sizeof(float));
    if (!*arr) return 0;
    int n = 0;
    for (uint32_t i = 0; i < model->mesh_count; i++)
        if (name_starts_ci(model->meshes[i].name, name)) { (*arr)[i] = v; n++; }
    return n;
}
int64_t g3d_model_set_material_world_uv(G3DModel *model, const char *name, float per_meter) {
    return model ? model_set_float(model, &model->mesh_world_uv, name, per_meter > 0.0f ? per_meter : 0.0f) : 0;
}
int64_t g3d_model_set_material_notile(G3DModel *model, const char *name, float amount) {
    return model ? model_set_float(model, &model->mesh_notile, name, amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount)) : 0;
}
/* Material name of submesh i ("" if none) */
const char *g3d_model_submesh_material_name(G3DModel *model, int i) {
    if (!model || i < 0 || i >= (int)model->mesh_count) return "";
    return model->meshes[i].name;
}

int64_t g3d_model_submesh_texture(G3DModel *model, int i) {
    if (!model || i < 0 || i >= (int)model->mesh_count || !model->mesh_textures ||
        !model->mesh_textures[i])
        return -1;
    return (int64_t)(intptr_t)model->mesh_textures[i];
}

/* 1 if submesh i is a TR water room (set by the Tomb Raider loader), else 0. */
int64_t g3d_model_submesh_is_water(G3DModel *model, int i) {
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
int64_t g3d_model_node_find_ci(G3DModel *m, const char *name) {
    int r = -1;
    if (m && m->node_name && name) {
        r = g3d_model_node_find(m, name);           /* exact first (also after "mixamorig:"), then partial */
        if (r < 0)
            for (int i = 0; i < m->node_count; i++)
                if (g3d_str_has_ci(m->node_name[i], name)) { r = i; break; }
    }
    return (int64_t)r;
}

/* Bone position in MODEL space (its animated global translation + skin offset),
   updated by the last g3d_model_animate. World = char_pos + Ry(scale*this). */
static float g3d_node_axis(void *mp, int node, int comp) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || !m->node_global || node < 0 || node >= m->node_count) return 0.0f;
    return m->node_global[node].m[12 + comp] + m->skin_offset[comp];
}
float g3d_model_node_x(int64_t model, int64_t node) {
    float v = g3d_node_axis(G3D_AS(G3DModel, model), (int)node, 0);
    return v;
}
float g3d_model_node_y(int64_t model, int64_t node) {
    float v = g3d_node_axis(G3D_AS(G3DModel, model), (int)node, 1);
    return v;
}
float g3d_model_node_z(int64_t model, int64_t node) {
    float v = g3d_node_axis(G3D_AS(G3DModel, model), (int)node, 2);
    return v;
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
/* How many submeshes a model has. Physics asks for it to build the collision of the
   WHOLE model (a chair is seat, legs and back). */
int g3d_physics_submesh_count(void *mp) {
    G3DModel *m = (G3DModel *)mp;
    return m ? (int)m->mesh_count : 0;
}

/* 1 if the submesh is an animated piece (door, breaking rock, hammer...). */
int g3d_physics_submesh_animated(void *mp, int i) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || i < 0 || i >= (int)m->mesh_count) return 0;
    return m->meshes[i].anim_node >= 0 || m->meshes[i].wld_dynamic;   /* a .wld door or lift: its own collision boxes */
}

int g3d_physics_submesh_geom(void *mp, int i, const float **pos, int *stride_floats,
                             const unsigned int **indices, int *icount) {
    G3DModel *m = (G3DModel *)mp;
    if (!m || i < 0 || i >= (int)m->mesh_count) return 0;
    G3DMesh *mesh = &m->meshes[i];
    if (!mesh->vertices || mesh->vertex_count == 0) return 0;
    if (m->mesh_outline && m->mesh_outline[i] == 2) return 0;        /* water: neither floor nor wall */
    if (mesh->anim_node >= 0) {
        /* animated piece: its vertices are in the LOCAL space of the node; the (static) collision uses its rest pose
           already placed. Without that copy it does not collide (it used to pile up, invisible, at the model origin). */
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

float g3d_model_submesh_cx(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 0, 0); return v; }
float g3d_model_submesh_cy(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 1, 0); return v; }
float g3d_model_submesh_cz(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 2, 0); return v; }
float g3d_model_submesh_hx(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 0, 1); return v; }
float g3d_model_submesh_hy(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 1, 1); return v; }
float g3d_model_submesh_hz(int64_t model, int64_t submesh) { float v = g3d_submesh_aabb(G3D_AS(G3DModel, model), (int)submesh, 2, 1); return v; }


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
    float *key_gl = (float *)calloc(model->mesh_count * 2, sizeof(float));   /* polished glTF material (G3DMesh.gloss) */
    int key_count = 0;
    void **key_hgt = (void **)calloc(model->mesh_count, sizeof(void *));   /* parallax occlusion mapping */
    void **key_spl = (void **)calloc(model->mesh_count, sizeof(void *));   /* ground with blended layers */
    float *key_par = (float *)calloc(model->mesh_count, sizeof(float));
    float *key_wuv = (float *)calloc(model->mesh_count * 2, sizeof(float));   /* triplanar and anti-repetition */

    for (uint32_t j = 0; j < model->mesh_count; j++) {
        void *alb = model->mesh_textures ? model->mesh_textures[j] : NULL;
        void *nrm = model->mesh_normal ? model->mesh_normal[j] : NULL;
        void *met = model->mesh_metallic ? model->mesh_metallic[j] : NULL;
        void *rgh = model->mesh_roughness ? model->mesh_roughness[j] : NULL;
        void *hgt = model->mesh_height ? model->mesh_height[j] : NULL;
        float par = (hgt && model->mesh_parallax) ? model->mesh_parallax[j] : 0.0f;
        void *spl = model->mesh_splat ? model->mesh_splat[j] : NULL;
        float wuv = model->mesh_world_uv ? model->mesh_world_uv[j] : 0.0f, ntl = model->mesh_notile ? model->mesh_notile[j] : 0.0f;
        if (par <= 0.0f) hgt = NULL;
        /* The outline shell has no textures, like other flat materials, so it is part
           of the key: otherwise they would be merged and the outline would end up
           applied to pieces that are not outlines (or the other way round). */
        unsigned char outl = (model->mesh_outline && model->mesh_outline[j] == 1) ? 1 : 0;   /* 2 = water (no collision), not an outline */
        const float *gl = model->meshes[j].gloss;

        int mat = -1;
        if (key_mat) {
            for (int k = 0; k < key_count; k++) {
                if (key_alb[k] == alb && key_nrm[k] == nrm &&
                    key_met[k] == met && key_rgh[k] == rgh &&
                    (!key_out || key_out[k] == outl) &&
                    (!key_gl || (key_gl[k*2] == gl[0] && key_gl[k*2+1] == gl[1])) &&
                    (!key_hgt || (key_hgt[k] == hgt && key_par[k] == par)) &&
                    (!key_spl || key_spl[k] == spl) &&
                    (!key_wuv || (key_wuv[k*2] == wuv && key_wuv[k*2+1] == ntl))) {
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
                if (gl[0] > 0.0f) { m->roughness = gl[0]; m->metallic = gl[1]; }   /* ice, glass, polished steel: shiny (and reflect with ray tracing) */
                m->outline   = outl;
                if (nrm) g3d_material_impl_set_map(mat, 1, nrm);
                if (met) g3d_material_impl_set_map(mat, 2, met);
                if (rgh) g3d_material_impl_set_map(mat, 3, rgh);
                if (hgt) { g3d_material_impl_set_map(mat, 4, hgt); g3d_material_impl_set_parallax(mat, par); }
                m->splat = spl;
                m->world_uv = wuv; m->notile = ntl;
            }
            if (key_mat && mat >= 0) {
                key_alb[key_count] = alb; key_nrm[key_count] = nrm;
                key_met[key_count] = met; key_rgh[key_count] = rgh;
                key_mat[key_count] = mat;
                if (key_out) key_out[key_count] = outl;
                if (key_gl) { key_gl[key_count*2] = gl[0]; key_gl[key_count*2+1] = gl[1]; }
                if (key_hgt) { key_hgt[key_count] = hgt; key_par[key_count] = par; }
                if (key_spl) key_spl[key_count] = spl;
                if (key_wuv) { key_wuv[key_count*2] = wuv; key_wuv[key_count*2+1] = ntl; }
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
        g3d_log(G3D_LOG_DEBUG, "model spawn: %u submeshes sharing %d materials\n",
               model->mesh_count, key_count);
    free(key_alb); free(key_nrm); free(key_met); free(key_rgh); free(key_mat); free(key_out); free(key_gl); free(key_hgt); free(key_par); free(key_spl); free(key_wuv);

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
                if (lod_nuevo && !model->spawn_lod) {   /* kept for the next copies */
                    model->spawn_lod = mlod; model->spawn_lod_s = s;
                    model->spawn_lod_rgb[0] = lm->color[0]; model->spawn_lod_rgb[1] = lm->color[1]; model->spawn_lod_rgb[2] = lm->color[2];
                }
            }
            re->lod_material = lmat;
        }
    }
    /* fires marked in the model (empties "Antorcha_fuego_N", "hoguera"...): flame + light, removed with the root */
    for (int i = 0; i < model->fire_n; i++) {
        const float *p = model->fire_pts + i * 4;
        g3d_fire_add_owned(p[0] * s, p[1] * s, p[2] * s, p[3] * s, root);
    }
    return root;
}

/* G3D_SCREEN_CREATE(scene, x, y, z, rx, rz, hh, file, graph): a flat screen showing a BennuGD2 graph (e.g. VIDEO_GRAPH), unlit.
   Centre (x,y,z); (rx,rz) = half-width vector pointing to the right of the picture as seen by the viewer; hh = half height.
   The graph's own GL texture is used, so the picture keeps updating by itself. Returns the entity, or -1. */


int64_t g3d_model_load_md3(const char *filename) {
    
    return -1;
}

/* Material wrappers */
int64_t g3d_material_destroy(int material_id) {
    return g3d_material_impl_destroy(material_id);
}

int64_t g3d_material_create(void) {
    
    return g3d_material_impl_create();
}

int64_t g3d_material_set_color(int material_id, float r, float g, float b, float a) {
    return g3d_material_impl_set_color(material_id, r, g, b, a);
}

int64_t g3d_material_set_metallic(int material_id, float value) {
    return g3d_material_impl_set_metallic(material_id, value);
}

int64_t g3d_material_set_roughness(int material_id, float value) {
    return g3d_material_impl_set_roughness(material_id, value);
}

/* Emissive light of the material (linear; 0,0,0 = off). Multiplied by its color/texture: a red tail light with
   (6,6,6) glows red even at night. Can be changed every frame (braking, headlights on). */
int64_t g3d_material_set_emissive(int material_id, float r, float g, float b) {
    return g3d_material_impl_set_emissive(material_id, r, g, b);
}
/* Live lava (0..1, 0 = off): the surface becomes molten rock that flows slowly, with glowing cracks between plates
   of dark crust that form and break. Procedural in world space (no textures, nothing stretches when scaled), so a
   box that grows reads as one body of lava. Its light follows the amount; the colour texture adds detail to the crust. */
int64_t g3d_material_set_lava(int material_id, float amount) {
    return g3d_material_impl_set_lava(material_id, amount);
}
/* The same for the pieces of a spawned model (headlights, tail lights...), by material name: see entity.c */
int64_t g3d_entity_set_part_emissive(int64_t root, const char *name, float r, float g, float b) {
    return g3d_entity_impl_set_part_emissive((int)root, name, r, g, b);
}
/* The entity takes the place and orientation of a rigid body (render position + quaternion): one call per frame,
   and no Euler angles, which near 90 degrees of pitch wobble (a long thing lying on its side). */
int64_t g3d_entity_follow_body(int64_t entity, int64_t body) {
    float p[3], q[4];
    if (!g3d_rigidbody_get_transform((int)body, p, q)) return 0;
    g3d_entity_impl_set_position((int)entity, p[0], p[1], p[2]);
    return g3d_entity_impl_set_rotation_quat((int)entity, q[0], q[1], q[2], q[3]);
}
/* Charring of those pieces after a fire or an explosion (0 = as they were .. 1 = soot); see entity.c */
int64_t g3d_entity_set_part_burnt(int64_t root, const char *name, float amount) {
    return g3d_entity_impl_set_part_burnt((int)root, name, amount);
}
/* Wheels: spin (rolling) and steering of the pieces of a spawned model, in radians; see entity.c */
/* Rotation of pieces around any axis and pivot (steering wheel, gauge needles...), in radians; see entity.c */
int64_t g3d_entity_set_part_axis(int64_t root, const char *name, float ox, float oy, float oz, float ax, float ay, float az, float ang) {
    return g3d_entity_impl_set_part_axis((int)root, name, ox, oy, oz, ax, ay, az, ang);
}
/* Dents (real deformation of the bodywork): see g3d_entity_impl_dent in entity.c */
int64_t g3d_entity_dent(int64_t root, const char *name, float x, float y, float z, float dx, float dy, float dz, float radius, float depth, float wrinkles) {
    return g3d_entity_impl_dent((int)root, name, x, y, z, dx, dy, dz, radius, depth, wrinkles);
}
/* The same with the point and direction in the model's own space (unscaled): the nose, the roof... works the same
   even if the car is upside down, and a replay can apply the hits again wherever the cars are. */
int64_t g3d_entity_dent_local(int64_t root, const char *name, float x, float y, float z, float dx, float dy, float dz, float radius, float depth, float wrinkles) {
    Mat4 W = g3d_entity_impl_get_world_matrix((int)root);
    Vec3 p = mat4_transform_point(W, (Vec3){ x, y, z });
    Vec4 d = mat4_mul_vec4(W, (Vec4){ dx, dy, dz, 0.0f });
    float s = sqrtf(W.m[0] * W.m[0] + W.m[1] * W.m[1] + W.m[2] * W.m[2]);
    return g3d_entity_impl_dent((int)root, name, p.x, p.y, p.z, d.x, d.y, d.z, radius * s, depth * s, wrinkles);
}
/* Copies of the pieces prepared at load time (the first hit does not create them in the middle of the game) */
int64_t g3d_entity_dent_prepare(int64_t root, const char *name) { return g3d_entity_impl_dent_prepare((int)root, name); }
int64_t g3d_entity_dent_reset(int64_t root) { return g3d_entity_impl_dent_reset((int)root); }
int64_t g3d_entity_set_part_turn(int64_t root, const char *name, float spin, float steer) {
    return g3d_entity_impl_set_part_turn((int)root, name, spin, steer);
}

/* OBSOLETE: an old physics API left as stubs (they do nothing). The real physics is
   G3D_RIGIDBODY_*: create -> G3D_RIGIDBODY_CREATE[_SPHERE/...], velocity ->
   G3D_RIGIDBODY_SET_VELOCITY, step the world -> G3D_RIGIDBODY_STEP.
   They stay exported so old programs that name them do not break, but they should
   not be used. */
int64_t g3d_physics_body_create(int64_t entity_id, int64_t shape, float mass, float radius) { return -1; }
int64_t g3d_physics_body_set_velocity(int64_t body_id, float vx, float vy, float vz) { return 1; }
int64_t g3d_physics_step(float delta_time) { return 1; }

/* 3D screen: a vertical rectangle (rx, rz = half width on the ground plane, hh = half height) at x,y,z showing an
   external GL texture (in BennuGD2, the one of a GRAPH: what is drawn in the graphic is seen in the world). Returns the entity. */
int64_t g3d_screen_create(int scene_id, float x, float y, float z, float rx, float rz, float hh,
                          unsigned int gl_texture, int tex_w, int tex_h) {
    enum { MAX_SCREENS = 64 };
    static G3DTexture screen_tex[G3D_MAX_MATERIALS];
    static struct { float rx, rz, hh; G3DMesh *mesh; } shape[MAX_SCREENS];   /* meshes are kept and reused: scenes are rebuilt */
    static int shapes = 0;
    float len = sqrtf(rx * rx + rz * rz);
    if (!gl_texture || len <= 0.0f || hh <= 0.0f) return -1;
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
    g3d_handle_add(G3D_HT_G3DTexture, t);
    t->gl_handle = (uint32_t)gl_texture;
    t->width = (uint32_t)tex_w; t->height = (uint32_t)tex_h; t->channels = 4; t->gpu_uploaded = 1;
    m->from_spawn = 1; m->screen = 1; m->roughness = 1.0f;
    m->albedo_texture = t; m->albedo_texture_id = 0;
    e->mesh = mesh;
    g3d_entity_impl_set_material(ent, mat);
    return ent;
}

/* Renderer wrappers */


int64_t g3d_set_clear_color(float r, float g, float b, float a) {
    g3d_renderer_set_clear_color(r, g, b, a);
    return 1;
}

int64_t g3d_set_ambient_light(float r, float g, float b, float intensity) {
    g3d_renderer_set_ambient_light(vec3_make(r, g, b), intensity);
    return 1;
}
int64_t g3d_set_fog(int enabled, float r, float g, float b, float start, float end) {
    g3d_renderer_set_fog(enabled, vec3_make(r, g, b), start, end);
    return 1;
}
int64_t g3d_set_fog_sky(float amount) {
    g3d_renderer_set_fog_sky(amount);
    return 1;
}
/* Physically based sky + aerial perspective (libmod_3d_atmosphere.c). The sun is the scene's directional light. */
int64_t g3d_set_atmosphere(int on) {
    g3d_atmosphere_set(on);
    if (on) g3d_sky_set_enabled(1);
    return 1;
}
int64_t g3d_atmosphere_set_params(float haze, float distance, float brightness) {
    g3d_atmosphere_params(haze, distance, brightness);
    return 1;
}

/* Sky / skybox */


/* Relative mouse (FPS mouse-look): clean deltas, locked/hidden cursor, no edge
   stop. Call g3d_mouse_capture(1) once, then g3d_mouse_update() each frame and
   read g3d_mouse_dx()/g3d_mouse_dy(). */
static int g_mouse_dx = 0;
static int g_mouse_dy = 0;

int64_t g3d_mouse_capture(int enable) {
    SDL_SetRelativeMouseMode(enable ? SDL_TRUE : SDL_FALSE);
    SDL_GetRelativeMouseState(NULL, NULL);  /* flush pending delta */
    g_mouse_dx = 0;
    g_mouse_dy = 0;
    return 1;
}

int64_t g3d_mouse_update(void) {
    SDL_GetRelativeMouseState(&g_mouse_dx, &g_mouse_dy);
    return 1;
}

int64_t g3d_mouse_dx(void) {
    return (int64_t)g_mouse_dx;
}

int64_t g3d_mouse_dy(void) {
    return (int64_t)g_mouse_dy;
}
/* G3D_SET_AUTO_RELIEF(strength): automatic relief (normal map derived from the color texture) for the models
   loaded AFTERWARDS. 1.0 = default, 0 = no relief, 2.0 = twice as marked. */
int64_t g3d_set_auto_relief(float strength) {
    g3d_texture_auto_normal_set(strength);
    return 1;
}
int64_t g3d_set_wireframe_mode(int enabled) {
    g3d_renderer_set_wireframe_mode(enabled);
    return 1;
}

int64_t g3d_set_shadows(int enabled) {
    g3d_renderer_set_shadows(enabled);
    return 1;
}

int64_t g3d_set_shadow_resolution(int64_t resolution) {
    g3d_renderer_set_shadow_resolution((uint32_t)resolution);
    return 1;
}

/* HDR post pipeline */
int64_t g3d_set_hdr(int64_t enabled) {
    g3d_renderer_set_hdr((int)enabled);
    return 1;
}
/* Image based lighting: real reflections/ambient captured from the sky.
   intensity scales it (1.0 = the sky's own radiance). */
int64_t g3d_set_ibl(int64_t enable, float intensity) {
    g3d_ibl_set_enabled((int)enable);
    g3d_ibl_set_intensity(intensity);
    return 1;
}
/* Occlusion culling: skip geometry fully hidden behind other geometry. */
int64_t g3d_set_occlusion(int64_t enable) {
    g3d_occlusion_set_enabled((int)enable);
    return 1;
}
/* SMAA 1x anti-aliasing (also the prerequisite for a spatial upscaler). */
int64_t g3d_set_smaa(int64_t enable) {
    g3d_smaa_set_enabled((int)enable);
    return 1;
}
/* FSR 1 upscaling: render at `scale` of the display and upscale back.
   scale 1.0 = native (nothing to upscale). 0.667 = "quality" 1080p<-720p. */
/* FSR 3.1 (temporal upscaling, replaces TAA and FSR 1): render scale and sharpness (0 = no RCAS) */
int64_t g3d_set_fsr3(int on, float scale, float sharp) {
    g3d_fsr3_set(on, scale, sharp);
    if (on) g3d_fsr_set_enabled(0);
    g3d_renderer_set_render_scale(on ? g3d_fsr3_scale() : 1.0f);
    return 1;
}
/* DLSS (NVIDIA RTX with Vulkan and the libg3d_dlss plugin): quality 0 = DLAA, 1 = quality, 2 = balanced, 3 = performance,
   4 = ultra performance. Where there is no DLSS, FSR 3.1 is used with a similar scale. Returns 1 = DLSS, 2 = FSR 3.1, 0 = off. */
int64_t g3d_set_dlss(int on, int quality) {
    static int fsr3_fallback = 0;
    g3d_dlss_set(on, quality);
    if (!on) {
        if (fsr3_fallback) { g3d_fsr3_set(0, 0.0f, 0.0f); fsr3_fallback = 0; g3d_renderer_set_render_scale(1.0f); }
        else if (!g3d_fsr3_enabled()) g3d_renderer_set_render_scale(1.0f);
        return 0;
    }
    g3d_fsr_set_enabled(0);
    if (g3d_dlss_available()) {
        if (fsr3_fallback) { g3d_fsr3_set(0, 0.0f, 0.0f); fsr3_fallback = 0; }
        g3d_renderer_set_render_scale(g3d_dlss_quality_scale(quality));   /* the renderer adjusts it to the exact DLSS one */
        return 1;
    }
    g3d_fsr3_set(1, g3d_dlss_quality_scale(quality), 0.2f); fsr3_fallback = 1;
    g3d_renderer_set_render_scale(g3d_fsr3_scale());
    return 2;
}
int64_t g3d_set_dlss_model(int model) { g3d_dlss_set_model(model); return 1; }
int64_t g3d_set_fsr(int on, float scale, float sharp) {
    g3d_fsr_set_enabled(on);
    g3d_fsr_set_sharpness(sharp);
    g3d_renderer_set_render_scale(on ? scale : 1.0f);
    return 1;
}

/* Same, but say the render resolution in pixels instead of a fraction: you
   think "render at 720p and upscale to whatever the window is", not "0.5".
   Survives a set_mode change, which a fixed fraction wouldn't. The height
   drives it (the aspect ratio comes from the display). */
/* g3d_set_output(width, height, hz): video output of the console (PS5 with Vulkan). Only valid BEFORE the first set_mode:
   libbggfx (game scale) and the Vulkan backend (display mode) read it when the video opens. Does nothing on PC. */
int64_t g3d_set_output(int64_t width, int64_t height, int64_t refresh) {
#ifdef __PROSPERO__
    char v[32];
    if (width > 0 && height > 0) { snprintf(v, sizeof v, "%dx%d", (int)width, (int)height); setenv("G3D_PS5_RES", v, 1); }
    if (refresh > 0) { snprintf(v, sizeof v, "%d", (int)refresh); setenv("G3D_PS5_HZ", v, 1); }
    return 1;
#else
    return 0;
#endif
}
/* on = 2: the same render height, scaled up by the tone map pass itself (bilinear) instead of FSR: two passes less at
   screen resolution, for phones with very dense screens */
int64_t g3d_set_fsr_height(int on, int render_h, float sharp) {
    uint32_t dw = 0, dh = 0;
    g3d_renderer_get_display_size(&dw, &dh);
    g3d_fsr_set_enabled(on && on != 2);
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
int64_t g3d_render_width(void) {
    uint32_t w = 0, h = 0;
    g3d_renderer_get_render_size(&w, &h);
    return (int64_t)w;
}
int64_t g3d_render_height(void) {
    uint32_t w = 0, h = 0;
    g3d_renderer_get_render_size(&w, &h);
    return (int64_t)h;
}
/* Force a re-capture (day/night cycles, a sun that moves at runtime). */
int64_t g3d_ibl_refresh(void) {
    g3d_ibl_invalidate();
    return 1;
}
int64_t g3d_set_exposure(float exposure) {
    g3d_renderer_set_exposure(exposure);
    return 1;
}
int64_t g3d_set_bloom(int64_t enabled, float amount, float threshold) {
    g3d_renderer_set_bloom((int)enabled, amount, threshold);
    return 1;
}
/* Ray tracing (Vulkan with ray_query): G3D_SET_RAYTRACING(1/0) returns whether it stays on (0 if unsupported). */
extern int g3d_rt_available(void); extern int g3d_rt_enabled(void); extern void g3d_rt_set(int on);
int64_t g3d_set_raytracing(int64_t enabled) { g3d_rt_set((int)enabled); return g3d_rt_enabled(); }
/* G3D_SET_AUTO_LIGHTS(strength): the lights created automatically from glowing pieces (street lamp bulbs...); 0 = off */
extern void g3d_auto_lights_set(float k);
int64_t g3d_set_auto_lights(float k) { g3d_auto_lights_set(k); return 1; }
/* sky occlusion under a roof (tunnels, bridges): 0 = off, 1 = no sky light at all under a roof; 0.75 by default */
extern void g3d_weather_set_sky_occlusion(float k);
int64_t g3d_set_sky_occlusion(float k) { g3d_weather_set_sky_occlusion(k); return 1; }
int64_t g3d_raytracing_available(void) { return g3d_rt_available(); }
extern int g3d_gpu_is_integrated(void);
int64_t g3d_gpu_integrated(void) { return g3d_gpu_is_integrated(); }
/* G3D_SET_DETAIL_CULL(px): culling of distant entities by size on screen (0 = off) */
extern void g3d_renderer_set_detail_cull(float px);
int64_t g3d_set_detail_cull(float px) { g3d_renderer_set_detail_cull(px); return 1; }
int64_t g3d_set_tonemap(int64_t mode) {
    g3d_renderer_set_tonemap((int)mode);
    return 1;
}
/* Camera post-processing (libmod_3d_post.c) */
int64_t g3d_set_auto_exposure(int64_t on, float comp_ev, float speed) { g3d_post_set_auto_exposure((int)on, comp_ev, speed); return 1; }
int64_t g3d_set_exposure_range(float min_ev, float max_ev) { g3d_post_set_exposure_range(min_ev, max_ev); return 1; }
int64_t g3d_set_grading(float temperature, float tint, float contrast, float saturation) { g3d_post_set_grading(temperature, tint, contrast, saturation); return 1; }
int64_t g3d_set_lens(float vignette, float grain, float chromatic) { g3d_post_set_lens(vignette, grain, chromatic); return 1; }
int64_t g3d_set_local_exposure(int64_t on, float shadow, float highlight) { g3d_post_set_local_exposure((int)on, shadow, highlight); return 1; }
int64_t g3d_set_color_balance(float sr, float sg, float sb, float hr, float hg, float hb, float vibrance) { g3d_post_set_color_balance(sr, sg, sb, hr, hg, hb, vibrance); return 1; }
int64_t g3d_set_lut(const char *path, float strength) { return g3d_post_set_lut(path, strength); }
int64_t g3d_set_dof(int64_t on, float focus_dist, float aperture, float max_blur) { g3d_post_set_dof((int)on, focus_dist, aperture, max_blur); return 1; }
int64_t g3d_set_motion_blur(int64_t on, float strength) { g3d_post_set_motion_blur((int)on, strength); return 1; }
int64_t g3d_set_volumetric_fog(int64_t on, float density, float height, float falloff, float anisotropy) {
    g3d_renderer_set_volumetric_fog((int)on, density, height, falloff, anisotropy); return 1; }
int64_t g3d_set_volumetric_quality(int64_t fog_steps, int64_t cloud_steps) { g3d_renderer_set_volumetric_quality((int)fog_steps, (int)cloud_steps); return 1; }
int64_t g3d_set_volumetric_fog_noise(float amount, float size, float wind_x, float wind_z) { g3d_renderer_set_volumetric_fog_noise(amount, size, wind_x, wind_z); return 1; }
int64_t g3d_set_grass(int64_t on, float density, float height, float radius) { g3d_grass_set((int)on, density, height, radius); return 1; }
int64_t g3d_grass_color(float rr, float rg, float rb, float tr, float tg, float tb) { g3d_grass_color_impl(rr, rg, rb, tr, tg, tb); return 1; }
int64_t g3d_grass_params(float max_slope_deg, float min_y, float max_y, float wind) { g3d_grass_params_impl(max_slope_deg, min_y, max_y, wind); return 1; }
int64_t g3d_grass_ground(int64_t entity, float weight) { return g3d_grass_ground_impl((int)entity, weight); }
int64_t g3d_grass_refresh(void) { g3d_grass_refresh_impl(); return 1; }
int64_t g3d_grass_pusher(int64_t entity, float radius) { return g3d_grass_pusher_impl((int)entity, radius); }
int64_t g3d_grass_trail(float seconds) { g3d_grass_trail_impl(seconds); return 1; }
int64_t g3d_set_volumetric_fog_distance(float dist) { g3d_renderer_set_volumetric_fog_distance(dist); return 1; }
int64_t g3d_set_volumetric_fog_light(float sun, float lights, float ambient) { g3d_renderer_set_volumetric_fog_light(sun, lights, ambient); return 1; }
int64_t g3d_set_ssao(int64_t enabled, float radius, float strength) {
    g3d_renderer_set_ssao((int)enabled, radius, strength);
    return 1;
}
int64_t g3d_set_contact_shadows(int64_t enabled, float length) {
    g3d_renderer_set_contact_shadows((int)enabled, length);
    return 1;
}
int64_t g3d_set_terrain_detail(float relief, float distance, float blend) {
    g3d_renderer_set_terrain_detail(relief, distance, blend);
    return 1;
}
int64_t g3d_set_ssr(int64_t enabled, float max_dist, float max_rough) {
    g3d_renderer_set_ssr((int)enabled, max_dist, max_rough);
    return g3d_renderer_ssr_active() || !enabled;
}

int64_t g3d_set_underwater(int64_t on, float r, float g, float b, float strength) {
    g3d_renderer_set_underwater((int)on, r, g,
                                b, strength);
    return 1;
}

/* Beach surf + swash, from a script. Exported mainly so a running game can be
   tuned -- and diagnosed -- without rebuilding the engine: setting `amount` to 0
   turns the whole shore-wave path off in one line, which is the quickest way to
   tell whether a shoreline artefact comes from it or from somewhere else. */
int64_t g3d_water_set_surf(float amount, float wavelength, float speed, float runup) {
    g3d_water_render_set_surf(amount, wavelength,
                              speed, runup);
    return 1;
}
int64_t g3d_water_set_surf_wave(float height, float direction_deg) {
    g3d_water_render_set_surf_wave(height, direction_deg);
    return 1;
}
/* Foam and splashes. The settings existed but nothing could reach them: the
   editor's foam slider went to the old flow system, not to the new water, so the
   only possible value was the default. */
int64_t g3d_water_set_foam(float foam, float refraction) {
    g3d_water_render_set_detail(foam, refraction);
    return 1;
}
int64_t g3d_water_set_splash(float amount, float speed) {
    g3d_water_splash_set_amount(amount);
    g3d_water_splash_set_threshold(speed);
    return 1;
}
/* The water simulation had settings that NO script could change: they existed
   in C but were not exported. The editor used them (settles 60 s when placing
   water, and sets evaporation to 0) and the game did not, so what was composed was
   not what was then played -- a river fed by a spring came out dry because in the
   game it started from zero and took minutes to flow down. */
/* Scattered vegetation. One line loads the whole file and builds the instance
   groups: emitting thousands of placement calls in the generated code would make
   an unmanageable main.prg. */
/* Renderer counters. They existed in C but no script could read them, so to
   know why a game runs slow you had to look at the editor console -- and the
   engine printed them EVERY frame, which also costs time. */
int64_t g3d_draw_calls(void) {
    return (int64_t)g3d_renderer_get_draw_calls();
}
int64_t g3d_triangles(void) {
    return (int64_t)g3d_renderer_get_triangle_count();
}
int64_t g3d_culled(void) {
    return (int64_t)g3d_renderer_get_culled_entities();
}


/* Springs. They existed in the editor but were NOT emitted to the game: a river
   born from a spring was seen while composing and vanished when playing. */

int64_t g3d_watersim_set_viscosity(float scale) {
    g3d_waterfield_set_viscosity(scale);
    return 1;
}


int64_t g3d_water_set_caustics(float strength) {
    g3d_water_render_set_caustics(strength);
    return 1;
}
int64_t g3d_water_set_inland(float waves) {
    g3d_water_render_set_inland(waves);
    return 1;
}
int64_t g3d_water_style_new(void) {
    return g3d_water_style_create();
}
int64_t g3d_water_style_free(int64_t style) {
    return (g3d_water_style_destroy((int)style), 1);
}
int64_t g3d_water_style_color(int64_t style, float ar, float ag, float ab, float sr, float sg, float sb, float roughness) {
    return g3d_water_style_set_optics((int)style, ar, ag, ab, sr, sg, sb, roughness);
}
int64_t g3d_water_style_foam(int64_t style, float foam) {
    return g3d_water_style_set_foam((int)style, foam);
}
int64_t g3d_water_style_ripples(int64_t style, float strength, float scale) {
    return g3d_water_style_set_ripples((int)style, strength, scale);
}
int64_t g3d_water_style_texture(int64_t style, const char *normal_png, const char *foam_png) {
    return g3d_water_style_set_texture((int)style, normal_png, foam_png);
}
int64_t g3d_water_set_styles(int64_t sea, int64_t lake, int64_t river) {
    return g3d_water_style_set_classes((int)sea, (int)lake, (int)river);
}
int64_t g3d_water_style_zone_circle(int64_t style, float x, float z, float radius, float feather) {
    return g3d_water_style_zone((int)style, x, z, radius, feather);
}
int64_t g3d_water_style_zone_box(int64_t style, float x0, float z0, float x1, float z1, float feather) {
    return g3d_water_style_zone_rect((int)style, x0, z0, x1, z1, feather);
}
int64_t g3d_water_style_zones_clear(void) {
    return (g3d_water_style_clear_zones(), 1);
}
int64_t g3d_water_set_underwater_look(float visibility, float shafts) {
    g3d_water_render_set_underwater(visibility, shafts);
    return 1;
}
int64_t g3d_water_volume_add(float x0, float z0, float x1, float z1, float top, float bot, float caustics, float wobble, float r, float g, float b) {
    return g3d_water_render_volume_add(x0, z0, x1, z1, top, bot, caustics, wobble, r, g, b);
}
int64_t g3d_water_volume_clear(void) { g3d_water_render_volume_clear(); return 1; }

/* Fire */


/* Weather: snow and rain (see libmod_3d_weather.h). */
float g3d_weather_puddle(float x, float z) { float v = g3d_weather_puddle_at(x, z); return v; }
int64_t g3d_weather_wetness(float wet, float puddles, float rain) { g3d_weather_set_wetness(wet, puddles, rain); return 1; }
/* 0..1: how covered (roof, tunnel, bridge) the point (x, y, z) / the camera is. Only known while it rains, snows or is wet. */


int64_t g3d_weather_wind(float wx, float wz) { g3d_weather_set_wind(wx, wz); return 1; }
int64_t g3d_weather_style(float size_mul, float speed_mul, float r, float g, float b, float area) {
    g3d_weather_set_style(size_mul, speed_mul, r, g, b, area);
    return 1;
}


/* ---- 2D sprites inside the 3D world (HD-2D style characters) -------------
   The sprite draws itself (opaque pass with alpha cutout); the BennuGD2
   process does the usual: set x/y/z, angle, size, alpha and above all
   file/graph, which choose the frame. */


int64_t g3d_sprite_set_ppu(int64_t id, float ppu) {
    g3d_sprite_set_pixels_per_unit((int)id, ppu);
    return 1;
}


/* Manual cut inside the graphic, for irregular sheets (the editor gets these
   measures when it detects the frames). */

/* Pose to draw (0 = facing the camera). The angle is in thousandths of a
   degree, like the 'angle' local. */
int64_t g3d_sprite_dir(int64_t sprite_id, float angle_rad, int64_t ndirs) {
    return g3d_sprite_direction((int)sprite_id, angle_rad, (int)ndirs,
                                g3d_renderer_get_camera());
}

/* Water */


/* Positioned water pool (a "fluid zone"): a localized animated surface at (cx,cz),
   size_x*size_z wide, its surface at `level`, `depth` deep. For TR water rooms.
   Several can coexist (unlike the single global g3d_water_create). */


/* Style of ALL the fluid zones: waves (amp,len,speed), deep color (rgb)
   and shore color (rgb), and opacity (0=transparent..1=opaque). No texture. */


/* Fluid zone from a mesh file (water that follows the terrain shore). */

/* Material of ALL the fluid zones: 0 = water, 1 = lava (bright, thick, opaque, no reflection). */
int64_t g3d_fluid_kind(int64_t kind) {
    g3d_fluid_set_kind((int)kind);
    return 1;
}
int64_t g3d_fluid_style(float amp, float len, float speed, float dr, float dg, float db, float sr, float sg, float sb, float opacity) {
    g3d_fluid_set_style(amp, len, speed,
                        dr, dg, db,
                        sr, sg, sb,
                        0, opacity);
    return 1;
}


/* Mirror */


int64_t g3d_mirror_set_distance(float dist) {
    g3d_mirror_set_max_distance(dist);
    return 1;
}

/* Instancing */


int64_t g3d_set_lod(float d) {
    g3d_instances_set_lod_distance(d);
    return 1;
}
int64_t g3d_set_lod_screen(float fraction) {
    g3d_instances_set_lod_screen(fraction);
    return 1;
}
int64_t g3d_set_impostor_screen(float fraction) {
    g3d_instances_set_impostor_screen(fraction);
    return 1;
}
int64_t g3d_set_shadow_lod(float dist) {
    g3d_instances_set_shadow_lod(dist);
    return 1;
}
int64_t g3d_set_culling(int64_t enabled) {
    g3d_renderer_set_frustum_culling((int)enabled);
    return 1;
}
int64_t g3d_set_backface_cull(int64_t enabled) {
    g3d_renderer_set_backface_cull((int)enabled);
    return 1;
}
/* Floating origin: shift the whole world by (-dx,-dy,-dz) so coordinates stay
   small far from the origin (float precision). The game calls this when the
   camera drifts past a threshold, then offsets its own camera + bookkeeping. */
int64_t g3d_world_rebase(float dx, float dy, float dz) {
    g3d_entity_impl_rebase(dx, dy, dz);
    return 1;
}

/* ---- world streaming (tile ring manager) ---- */


/* ---- procedural world generation ---- */


/* Prefabs */


/* Mouse -> world picking */


/* Terrain texture painting */


/* Cloth */


/* Where a point of the rope is. One axis per call, which is how things are read
   from BennuGD2 without pointers. */
float g3d_rope_x(int64_t rope, int64_t punto) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)rope, (int)punto, &x, &y, &z);
    return x;
}
float g3d_rope_y(int64_t rope, int64_t punto) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)rope, (int)punto, &x, &y, &z);
    return y;
}
float g3d_rope_z(int64_t rope, int64_t punto) {
    float x = 0, y = 0, z = 0; g3d_rope_point((int)rope, (int)punto, &x, &y, &z);
    return z;
}


/* Flow (waterfalls / rivers) */


/* Particles */


/* Lighting wrappers */
/* g3d_light_create(type) -- no color.
   The color of a light carried by a PROCESS comes from color_r/g/b, which the hook
   writes every frame: the three floats of the long version were overwritten by the
   hook itself on the first frame, so they were noise in the generated code.
   The four-argument signature still exists for whoever uses it. */
int64_t g3d_light_create_type(int64_t type) {
    
    /* Starting white: if the process does not touch color_r/g/b, BennuGD leaves them
       at 255 and the hook sends white anyway. */
    return g3d_light_impl_create((int)type, 1.0f, 1.0f, 1.0f);
}

int64_t g3d_light_create(int type, float r, float g, float b) {
    
    return g3d_light_impl_create(type, r, g, b);
}

int64_t g3d_light_destroy(int light_id) {
    return g3d_light_impl_destroy(light_id);
}

int64_t g3d_light_set_position(int light_id, float x, float y, float z) {
    return g3d_light_impl_set_position(light_id, x, y, z);
}

int64_t g3d_light_set_direction(int light_id, float dx, float dy, float dz) {
    return g3d_light_impl_set_direction(light_id, dx, dy, dz);
}

int64_t g3d_light_set_intensity(int light_id, float intensity) {
    return g3d_light_impl_set_intensity(light_id, intensity);
}

int64_t g3d_light_set_color(int light_id, float r, float g, float b) {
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

int64_t g3d_set_sun(float t) {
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

int64_t g3d_light_set_range(int light_id, float range) {
    return g3d_light_impl_set_range(light_id, range);
}

int64_t g3d_light_set_cone(int light_id, float angle) {
    return g3d_light_impl_set_cone(light_id, angle);
}

int64_t g3d_light_enable_shadow(int light_id, int enabled) {
    return g3d_light_impl_enable_shadow(light_id, enabled);
}

int64_t g3d_light_set_shadow_quality(int light_id, int resolution) {
    /* The per-light resolution stored here is NOT used by the directional shadow
       pass (it uses the renderer's one). It was a dead control: raising the quality
       changed nothing. Now it also sets the renderer's one, which is what counts.
       For the normal case (one sun light) it does what one expects.
       [same as G3D_SET_SHADOW_RESOLUTION] */
    g3d_light_impl_set_shadow_quality(light_id, resolution);   /* kept for compatibility */
    g3d_renderer_set_shadow_resolution((uint32_t)resolution);
    return 1;
}

/* OBSOLETE: did nothing (stub). The camera projection is controlled with
   G3D_CAMERA_SET_FOV. Kept so programs that call it do not break. */
int64_t g3d_camera_set_projection(int64_t camera_id, int64_t projection_type) { return 1; }
int64_t g3d_camera_set_fov(int64_t camera_id, float fov) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam)
        return 0;
    /* keeps the camera clip planes (G3D_CAMERA_SET_CLIP): it used to reset them to 0,1 and 1000 on every call
       and everything beyond 1 km disappeared (mountains that "drew themselves in" as you got closer) */
    g3d_camera_set_perspective(cam, fov, 16.0f / 9.0f, cam->near_plane, cam->far_plane);
    return 1;
}
int64_t g3d_camera_set_clip(int64_t camera_id, float near_d, float far_d) {
    G3DCamera *cam = g3d_bgd_camera_get((int)camera_id);
    if (!cam || !(near_d > 0.0f) || !(far_d > near_d)) return 0;
    g3d_camera_set_perspective(cam, cam->fov, cam->aspect_ratio, near_d, far_d);
    return 1;
}

/* ---- physics: collision + character controller ---- */


/* The collision of the whole model: exact (static) or its hull (moving).
   Both are Jolt-only (implemented in libmod_3d_jolt.cpp); with USE_JOLT off
   there is nothing to call, so they degrade to "could not" instead of leaving
   the symbol undefined. */
/* ---- Undoing a scene to build another ----
   These four existed in C but were not in the BennuGD2 list, so a game that
   changes map could not release the vegetation, painted zones, springs or
   characters of the previous one: they stayed on top of the new one. */


/* ---- raycast vehicle ---- */


/* ---- rigid bodies ---- */


/* ---- Roads (libmod_3d_road.c): only where vehicles can drive ---- */


