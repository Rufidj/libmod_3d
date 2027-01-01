/* g3d.h - public C API of the 3D engine, without BennuGD dependencies.

   Every G3D_XXX function of the .prg has its g3d_xxx here with the same parameters in
   the same order. Differences from the .prg:
     - angles are in RADIANS (the .prg uses thousandths of a degree; the module converts);
     - strings are plain char * and resources (models, meshes, textures) are pointers
       where the C function already used them that way (e.g. G3DMesh *).
   The functions the .prg calls by another name (G3D_SKY_ENABLE -> g3d_sky_set_enabled,
   G3D_JOLT_GROUND -> g3d_jolt_set_ground) are in libmod_3d_exports.h, the name table.

   Use without BennuGD (see tools/g3d_demo/cubos.c):
     1. create a window with an OpenGL context (SDL or other);
     2. g3d_engine_init(width, height) and g3d_renderer_set_viewport_physical(0, 0, width, height)
        (the renderer registers the GL backend of the RHI itself);
     3. every frame: g3d_engine_render() and present.
   The BennuGD module (libmod_3d.c) does exactly that and also syncs the processes
   (locals x/y/z/angle...) with the entities. */
#ifndef G3D_H
#define G3D_H

#include <stdint.h>
#include "libmod_3d_renderer.h"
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
#include "libmod_3d_replay.h"
#include "libmod_3d_obj.h"
#include "libmod_3d_wld.h"
#include "libmod_3d_fbx.h"
#include "libmod_3d_flow.h"
#include "libmod_3d_particles.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_occlusion.h"
#include "libmod_3d_smaa.h"
#include "libmod_3d_fsr.h"
#include "libmod_3d_fsr3.h"
#include "libmod_3d_dlss.h"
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
#include "libmod_3d_animator.h"
#include "libmod_3d_sprite.h"
#include "libmod_3d_handle.h"     /* g3d_last_error, g3d_set_strict */
#include "libmod_3d_log.h"        /* g3d_set_log_level */

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_MD2RAD(md) ((float)((md) * 0.00001745329252))
#define G3D_RAD2MD(r)  ((float)((r) * 57295.7795131))

int g3d_engine_init(int width, int height);
int g3d_engine_shutdown(void);
int g3d_engine_render(void);
int g3d_engine_initialized(void);
G3DCamera *g3d_bgd_camera_get(int id);

#ifdef USE_JOLT   /* Jolt only (libmod_3d_jolt.cpp) */
void  g3d_jolt_set_ground(int on);
float g3d_jolt_ray_dist(float ox, float oy, float oz, float dx, float dy, float dz, float maxd);
#endif

int64_t g3d_scene_create(const char *name);
int64_t g3d_scene_destroy(int scene_id);
int64_t g3d_scene_set_active(int scene_id);
int64_t g3d_entity_spawn(int scene_id, int model_id, float x, float y, float z);
int64_t g3d_entity_destroy(int entity_id);
int64_t g3d_model_despawn(int root_id);
int64_t g3d_entity_set_position(int entity_id, float x, float y, float z);
int64_t g3d_entity_set_rotation(int entity_id, float pitch, float yaw, float roll);
int64_t g3d_entity_set_scale(int entity_id, float sx, float sy, float sz);
int64_t g3d_entity_get_rotation(int entity_id, float *pitch, float *yaw, float *roll);
int64_t g3d_entity_get_position(int entity_id, float *x, float *y, float *z);
int64_t g3d_entity_set_material(int entity_id, int material_id);
int64_t g3d_entity_set_alpha(int entity_id, int64_t alpha);
int64_t g3d_entity_set_color(int entity_id, int64_t r, int64_t g, int64_t b);
int64_t g3d_entity_set_blend(int64_t entity_id, int64_t mode);
int64_t g3d_entity_set_xray(int64_t entity_id, int64_t on);
int64_t g3d_entity_set_parent(int entity_id, int parent_id);
int64_t g3d_entity_set_shadow(int64_t entity_id, int64_t enabled);
int64_t g3d_camera_create(void);
int64_t g3d_camera_release(int64_t camera_id);
int64_t g3d_camera_set_active(int64_t camera_id);
int64_t g3d_camera_set_position(int64_t camera_id, float x, float y, float z);
int64_t g3d_camera_look_at(int64_t camera_id, float tx, float ty, float tz, float ux, float uy, float uz);
int64_t g3d_entity_set_mesh(int entity_id, G3DMesh *mesh);
int64_t g3d_primitive_cube(void);
int64_t g3d_primitive_column(int64_t blocks);
int64_t g3d_lvl_planes(int64_t l);
int64_t g3d_lvl_w(int64_t l, int64_t plane);
int64_t g3d_lvl_h(int64_t l, int64_t plane);
int64_t g3d_set_spawn_parent(int64_t parent_id);
int64_t g3d_primitive_wedge(void);
int64_t g3d_primitive_sphere(int segments);
int64_t g3d_primitive_plane(void);
int64_t g3d_primitive_terrain(int grid, float world_size, float height, float tiling, unsigned int seed);
int64_t g3d_terrain_hole(G3DMesh *mesh, float wx, float wz, float radius, int64_t on);
int64_t g3d_primitive_cliffs(int grid, float world_size, float height, float tiling, unsigned int seed, float steepness, float water_floor);
int64_t g3d_primitive_mountain(int grid, float world_size, float peak, float tiling, unsigned int seed, float channel);
int64_t g3d_material_set_texture(int material_id, int texture_type, G3DTexture *texture);
int64_t g3d_material_set_outline(int64_t material_id, int64_t enabled);
int64_t g3d_material_set_map(int64_t material_id, int64_t map_type, int64_t map_texture);
int64_t g3d_material_set_parallax(int64_t material_id, float depth);   /* relief (POM) of the height map (type 4): depth in UV */
int64_t g3d_material_set_world_uv(int64_t material_id, float per_meter);   /* triplanar in world space (repeats per meter; 0 = the mesh's UVs) */
int64_t g3d_material_set_notile(int64_t material_id, float amount);        /* anti-repetition 0..1 */
int64_t g3d_material_set_translucency(int64_t material_id, float amount); /* 0..1 the sun through it against the light (leaves); < 0 = automatic */
int64_t g3d_texture_load(const char *filename);
int64_t g3d_load_tr(const char *filename);
int64_t g3d_model_load_gltf(const char *filename);
int64_t g3d_model_unload(int64_t model);
int64_t g3d_model_load_gltf_fractured(const char *filename);
int64_t g3d_model_load_obj(const char *filename);
int64_t g3d_model_load_fbx(const char *filename);
int64_t g3d_model_mesh(G3DModel *model);
int64_t g3d_model_texture(G3DModel *model);
int64_t g3d_model_submesh_count(G3DModel *model);
int64_t g3d_model_submesh_lod(G3DModel *model, int i, int grid);
int64_t g3d_model_anim_count(G3DModel *model);
float g3d_model_anim_duration(G3DModel *model, int anim);
int64_t g3d_model_lock_root(G3DModel *model, int64_t enable);
int64_t g3d_entity_set_collider(int64_t entity_id, int64_t enabled);
int64_t g3d_collide_move(float x, float y, float z, float radius, float height, float dx, float dz);
float g3d_collide_x(void);
float g3d_collide_z(void);
int64_t g3d_raycast(float ox, float oy, float oz, float dx, float dy, float dz, float maxd, void *hit_entity, void *hit_distance);
float g3d_ray_hit_x(void);
float g3d_ray_hit_y(void);
float g3d_ray_hit_z(void);
int64_t g3d_ray_entity(void);
float g3d_model_height(G3DModel *model);
float g3d_model_size(G3DModel *model);
int64_t g3d_model_submesh(G3DModel *model, int i);
int64_t g3d_model_submesh_map(G3DModel *model, int64_t submesh_index, int64_t map_type);
int64_t g3d_model_set_material_map(G3DModel *model, const char *name, int type, int64_t texture);   /* by material name (prefix); type 4 = height, texture 0 = from the color */
int64_t g3d_model_set_material_parallax(G3DModel *model, const char *name, float depth);
int64_t g3d_model_set_material_world_uv(G3DModel *model, const char *name, float per_meter);
int64_t g3d_model_set_material_notile(G3DModel *model, const char *name, float amount);
int64_t g3d_model_set_material_splat(G3DModel *model, const char *name, int64_t map, int64_t sand, int64_t grass, int64_t rock, int64_t snow, float scale);
int64_t g3d_model_set_terrain_rules(G3DModel *model, const char *name, float rock_deg, float snow_y, float snow_fade, float variation);   /* over its splat: rock on slopes, snow by height, tint */
const char *g3d_model_submesh_material_name(G3DModel *model, int i);
int64_t g3d_model_submesh_texture(G3DModel *model, int i);
int64_t g3d_model_submesh_is_water(G3DModel *model, int i);
int64_t g3d_model_node_find_ci(G3DModel *m, const char *name);
float g3d_model_node_x(int64_t model, int64_t node);
float g3d_model_node_y(int64_t model, int64_t node);
float g3d_model_node_z(int64_t model, int64_t node);
float g3d_model_submesh_cx(int64_t model, int64_t submesh);
float g3d_model_submesh_cy(int64_t model, int64_t submesh);
float g3d_model_submesh_cz(int64_t model, int64_t submesh);
float g3d_model_submesh_hx(int64_t model, int64_t submesh);
float g3d_model_submesh_hy(int64_t model, int64_t submesh);
float g3d_model_submesh_hz(int64_t model, int64_t submesh);
int64_t g3d_model_load_md3(const char *filename);
int64_t g3d_material_create(void);
int64_t g3d_material_set_color(int material_id, float r, float g, float b, float a);
int64_t g3d_material_set_metallic(int material_id, float value);
int64_t g3d_material_set_roughness(int material_id, float value);
int64_t g3d_material_set_emissive(int material_id, float r, float g, float b);
int64_t g3d_material_set_lava(int material_id, float amount);
int64_t g3d_entity_set_part_emissive(int64_t root, const char *name, float r, float g, float b);
int64_t g3d_entity_set_part_burnt(int64_t root, const char *name, float amount);
int64_t g3d_entity_follow_body(int64_t entity, int64_t body);
int64_t g3d_entity_set_part_turn(int64_t root, const char *name, float spin, float steer);
int64_t g3d_entity_set_part_axis(int64_t root, const char *name, float ox, float oy, float oz, float ax, float ay, float az, float ang);
int64_t g3d_entity_dent(int64_t root, const char *name, float x, float y, float z, float dx, float dy, float dz, float radius, float depth, float wrinkles);
int64_t g3d_entity_dent_reset(int64_t root);
int64_t g3d_entity_dent_prepare(int64_t root, const char *name);
int64_t g3d_entity_dent_local(int64_t root, const char *name, float x, float y, float z, float dx, float dy, float dz, float radius, float depth, float wrinkles);
int64_t g3d_physics_body_create(int64_t entity_id, int64_t shape, float mass, float radius);
int64_t g3d_physics_body_set_velocity(int64_t body_id, float vx, float vy, float vz);
int64_t g3d_physics_step(float delta_time);
int64_t g3d_set_clear_color(float r, float g, float b, float a);
int64_t g3d_set_ambient_light(float r, float g, float b, float intensity);
int64_t g3d_set_fog(int enabled, float r, float g, float b, float start, float end);
int64_t g3d_set_fog_sky(float amount);
/* Physically based sky (Rayleigh + Mie + ozone, multiple scattering) and aerial perspective: the far things take the
   color of the air. The sun is the scene's directional light. haze: aerosols x (1 clear, 3-6 hazy, 10+ smog);
   distance: x of the distances (1 = a unit is a meter); brightness: x of the sky. */
int64_t g3d_set_atmosphere(int on);
int64_t g3d_atmosphere_set_params(float haze, float distance, float brightness);
int64_t g3d_mouse_capture(int enable);
int64_t g3d_mouse_update(void);
int64_t g3d_mouse_dx(void);
int64_t g3d_mouse_dy(void);
int64_t g3d_set_auto_relief(float strength);
int64_t g3d_set_wireframe_mode(int enabled);
int64_t g3d_set_shadows(int enabled);
int64_t g3d_set_shadow_resolution(int64_t resolution);
int64_t g3d_set_hdr(int64_t enabled);
int64_t g3d_set_ibl(int64_t enable, float intensity);
int64_t g3d_set_occlusion(int64_t enable);
int64_t g3d_set_smaa(int64_t enable);
int64_t g3d_set_fsr(int on, float scale, float sharp);
int64_t g3d_set_fsr3(int on, float scale, float sharp);   /* FSR 3.1 temporal: escala 0.5..1, nitidez 0..1 */
int64_t g3d_set_dlss_model(int model);                     /* DLSS: 0 automatico, 1 ligero (CNN), 2 transformer */
int64_t g3d_set_dlss(int on, int quality);                /* DLSS: 0 DLAA .. 4 ultra performance; 1 = DLSS, 2 = FSR 3.1 instead */
int64_t g3d_set_output(int64_t width, int64_t height, int64_t refresh);
int64_t g3d_set_fsr_height(int on, int render_h, float sharp);
int64_t g3d_render_width(void);
int64_t g3d_render_height(void);
int64_t g3d_ibl_refresh(void);
int64_t g3d_set_exposure(float exposure);
int64_t g3d_set_bloom(int64_t enabled, float amount, float threshold);
int64_t g3d_set_raytracing(int64_t enabled);
int64_t g3d_set_auto_lights(float k);
int64_t g3d_set_sky_occlusion(float k);
int64_t g3d_raytracing_available(void);
int64_t g3d_gpu_integrated(void);              /* 1 = integrated or software GPU (to choose low quality) */
int64_t g3d_set_detail_cull(float px);           /* do not draw what covers less than px pixels (at 1080 lines); 0 = everything */
int64_t g3d_set_tonemap(int64_t mode);                       /* 0 clip, 1 ACES, 2 AgX, 3 Khronos PBR Neutral */
int64_t g3d_set_auto_exposure(int64_t on, float comp_ev, float speed);
int64_t g3d_set_exposure_range(float min_ev, float max_ev);
int64_t g3d_set_grading(float temperature, float tint, float contrast, float saturation);
int64_t g3d_set_lens(float vignette, float grain, float chromatic);
int64_t g3d_set_local_exposure(int64_t on, float shadow, float highlight);   /* zones pulled towards the average, detail kept (UE5 local exposure) */
int64_t g3d_set_color_balance(float sr, float sg, float sb, float hr, float hg, float hb, float vibrance);   /* tint of shadows / highlights, vibrance */
int64_t g3d_set_lut(const char *path, float strength);
int64_t g3d_set_dof(int64_t on, float focus_dist, float aperture, float max_blur);   /* foco <= 0: automatico */
int64_t g3d_set_motion_blur(int64_t on, float strength);                            /* 0.5 = 180 degree shutter */
int64_t g3d_set_volumetric_fog(int64_t on, float density, float height, float falloff, float anisotropy);   /* light shafts: sun with shadow and point lights */
int64_t g3d_set_volumetric_quality(int64_t fog_steps, int64_t cloud_steps);  /* steps per ray: fog 8..64 (24), clouds 16..160 (64); 0 = default */
int64_t g3d_set_volumetric_fog_noise(float amount, float size, float wind_x, float wind_z);  /* wisps: patches of `size` m dragged by the wind (m/s) */
int64_t g3d_set_grass(int64_t on, float density, float height, float radius);   /* dense GPU grass where the ground's blend map has grass */
int64_t g3d_grass_color(float rr, float rg, float rb, float tr, float tg, float tb);
int64_t g3d_grass_params(float max_slope_deg, float min_y, float max_y, float wind);
int64_t g3d_grass_ground(int64_t entity, float weight);
int64_t g3d_grass_refresh(void);
int64_t g3d_grass_pusher(int64_t entity, float radius);   /* tramples the grass around it (0 = no longer) */
int64_t g3d_grass_trail(float seconds);                   /* how long the trampled grass takes to stand up */
int64_t g3d_set_volumetric_fog_distance(float dist);                                  /* how far it reaches into the sky (120 m) */
int64_t g3d_set_volumetric_fog_light(float sun, float lights, float ambient);        /* how much each source scatters (1, 1, 1) */
int64_t g3d_set_ssao(int64_t enabled, float radius, float strength);
int64_t g3d_set_contact_shadows(int64_t enabled, float length);
int64_t g3d_set_terrain_detail(float relief, float distance, float blend);
int64_t g3d_set_ssr(int64_t enabled, float max_dist, float max_rough);   /* reflections: screen space + rays (Vulkan) */
int64_t g3d_set_underwater(int64_t on, float r, float g, float b, float strength);
int64_t g3d_water_set_surf(float amount, float wavelength, float speed, float runup);
int64_t g3d_water_set_surf_wave(float height, float direction_deg);
int64_t g3d_water_set_foam(float foam, float refraction);
int64_t g3d_water_set_splash(float amount, float speed);
int64_t g3d_draw_calls(void);
int64_t g3d_triangles(void);
int64_t g3d_culled(void);
int64_t g3d_watersim_set_viscosity(float scale);
int64_t g3d_water_set_caustics(float strength);
int64_t g3d_water_set_inland(float waves);
/* water styles (see g3d_water_style_* in libmod_3d_water_render.h) */
int64_t g3d_water_style_new(void);
int64_t g3d_water_style_free(int64_t style);
int64_t g3d_water_style_color(int64_t style, float ar, float ag, float ab, float sr, float sg, float sb, float roughness);
int64_t g3d_water_style_foam(int64_t style, float foam);
int64_t g3d_water_style_ripples(int64_t style, float strength, float scale);
int64_t g3d_water_style_texture(int64_t style, const char *normal_png, const char *foam_png);
int64_t g3d_water_set_styles(int64_t sea, int64_t lake, int64_t river);
int64_t g3d_water_style_zone_circle(int64_t style, float x, float z, float radius, float feather);
int64_t g3d_water_style_zone_box(int64_t style, float x0, float z0, float x1, float z1, float feather);
int64_t g3d_water_style_zones_clear(void);
int64_t g3d_water_set_underwater_look(float visibility, float shafts);
/* water box unknown to the field (aquarium tank underground): camera submerged inside and caustics */
int64_t g3d_water_volume_add(float x0, float z0, float x1, float z1, float top, float bot, float caustics, float wobble, float r, float g, float b);
int64_t g3d_water_volume_clear(void);
float g3d_weather_puddle(float x, float z);
int64_t g3d_weather_wetness(float wet, float puddles, float rain);
int64_t g3d_weather_wind(float wx, float wz);
int64_t g3d_weather_style(float size_mul, float speed_mul, float r, float g, float b, float area);
int64_t g3d_sprite_set_ppu(int64_t id, float ppu);
int64_t g3d_sprite_dir(int64_t sprite_id, float angle_rad, int64_t ndirs);
int64_t g3d_fluid_kind(int64_t kind);
int64_t g3d_fluid_style(float amp, float len, float speed, float dr, float dg, float db, float sr, float sg, float sb, float opacity);
int64_t g3d_mirror_set_distance(float dist);
int64_t g3d_set_lod(float d);
int64_t g3d_set_lod_screen(float fraction);
int64_t g3d_set_impostor_screen(float fraction);
int64_t g3d_set_shadow_lod(float dist);
int64_t g3d_set_culling(int64_t enabled);
int64_t g3d_set_backface_cull(int64_t enabled);
int64_t g3d_world_rebase(float dx, float dy, float dz);
float g3d_rope_x(int64_t rope, int64_t punto);
float g3d_rope_y(int64_t rope, int64_t punto);
float g3d_rope_z(int64_t rope, int64_t punto);
int64_t g3d_light_create_type(int64_t type);
int64_t g3d_light_create(int type, float r, float g, float b);
int64_t g3d_light_destroy(int light_id);
int64_t g3d_material_destroy(int material_id);
int64_t g3d_light_set_position(int light_id, float x, float y, float z);
int64_t g3d_light_set_direction(int light_id, float dx, float dy, float dz);
int64_t g3d_light_set_intensity(int light_id, float intensity);
int64_t g3d_light_set_color(int light_id, float r, float g, float b);
int64_t g3d_set_sun(float t);
int64_t g3d_light_set_range(int light_id, float range);
int64_t g3d_light_set_cone(int light_id, float angle);
int64_t g3d_light_enable_shadow(int light_id, int enabled);
int64_t g3d_light_set_shadow_quality(int light_id, int resolution);
int64_t g3d_camera_set_projection(int64_t camera_id, int64_t projection_type);
int64_t g3d_camera_set_fov(int64_t camera_id, float fov);
int64_t g3d_camera_set_clip(int64_t camera_id, float near_d, float far_d);

/* 3D screen with an external GL texture (in BennuGD2: the one of a GRAPH) */
int64_t g3d_screen_create(int scene_id, float x, float y, float z, float rx, float rz, float hh,
                          unsigned int gl_texture, int tex_w, int tex_h);

#ifdef __cplusplus
}
#endif

#endif /* G3D_H */
