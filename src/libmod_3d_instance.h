/*
 * libmod_3d_instance.h - GPU instancing for open-world vegetation/props
 *
 * An instance group draws one mesh many times in a single draw call, with a
 * per-instance transform. Per frame it culls instances by distance + frustum
 * (cheap LOD) and uploads only the visible ones. Optional vertex-shader wind
 * sway lets a forest move without per-tree skeletal animation.
 */

#ifndef __LIBMOD_3D_INSTANCE_H
#define __LIBMOD_3D_INSTANCE_H

#include "libmod_3d_camera.h"
#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create an instance group from a mesh (G3DMesh*) and albedo texture
   (G3DTexture*, may be NULL). Returns a group id, or -1. */
int g3d_instances_create(void *mesh, void *texture);

/* Add one instance at (x,y,z), yaw degrees, uniform scale. */
int g3d_instances_add(int group, float x, float y, float z,
                      float yaw_deg, float scale);

/* Update instance `index` in place (own a stable slot per process). */
void g3d_instances_set(int group, int index, float x, float y, float z,
                       float yaw_deg, float scale);

/* Like g3d_instances_create but GPU-skinned: `mesh` is a skinned submesh (with
   bind pose + joints/weights) and `model` supplies the bone matrices. Call
   g3d_model_set_gpu_skin(model, 1) so animate only computes bones. */
int g3d_instances_create_skinned(void *mesh, void *texture, void *model);

void g3d_instances_set_wind(int group, float strength);
/* 1 = alpha-test discard (foliage/leaves); 0 = solid (creatures). Default 1. */
void g3d_instances_set_alpha_cut(int group, int enabled);
/* Global automatic LOD: beyond `d` world units every instanced object is drawn
   with an auto-generated low-poly (un-skinned) mesh. 0 = off. Fully automatic;
   no per-object code. */
void g3d_instances_set_lod_distance(float d);
float g3d_instances_get_lod_distance(void);   /* 0 = off */
/* LOD by size on screen: the simplified mesh once an instance covers less than `fraction` of the screen height
   (0 = off; ~0.1 is a good start). G3D_SET_LOD still caps it; a group's own distance replaces it. */
void g3d_instances_set_lod_screen(float fraction);
/* Shadows use the simplified mesh from this distance on (0 = the same as the camera). */
void g3d_instances_set_shadow_lod(float dist);
float g3d_instances_get_lod_screen(void);
/* Impostors: past where a model covers less than `fraction` of the screen height, each instance is one quad with the
   model baked from 8 sides (0 = off; ~0.04 is a good start). GPU-driven path only (Vulkan, GL 4.3). */
void g3d_instances_set_impostor_screen(float fraction);
float g3d_instances_get_impostor_screen(void);
/* Before the scene pass of each frame (the renderer calls it): bakes the impostors still missing. */
void g3d_instances_prepare(void);
void g3d_instances_set_distance(int group, float dist);
void g3d_instances_set_lod(int group, float dist);
/* How far from the camera the group casts shadows: 0 = never (grass: the shadow map is the costliest thing it draws,
   and the eye does not miss it), < 0 = as far as it is drawn (default). It still receives shadows. */
void g3d_instances_set_shadow(int group, float dist);

/* Reuses the culling of `src` instead of computing its own. Only valid when both
   groups have the SAME transforms -- the case of the pieces of an instanced model,
   which are all in the same place. */
void g3d_instances_share_cull(int group, int src);
void g3d_instances_clear(int group);      /* empties it, but the slot is kept */
void g3d_instances_destroy(int group);    /* returns the slot to the pool */
int  g3d_instances_free_slots(void);      /* cuantos quedan libres */
int g3d_instances_count(int group);

/* Data-driven population (what an editor configures): scatter `count` copies of
   a mesh/model across a square of half-size `area` on the terrain, with random
   yaw and scale in [smin,smax] (mesh) or base*(1±scale_var) (model). `seed`
   makes it reproducible. Returns the (first) instance group id. */
int g3d_scatter_mesh(void *mesh, void *texture, void *terrain, int count,
                     float area, float smin, float smax, float wind,
                     unsigned int seed);
int g3d_scatter_model(void *model, void *terrain, int count, float area,
                      float target_h, float scale_var, float wind,
                      unsigned int seed);

/* Draw all instance groups (called by the renderer, opaque pass). */
void g3d_instances_render_all(G3DCamera *camera, int flip_y);

/* Render all instances' depth into the current shadow FBO (so they cast). */
void g3d_instances_render_depth(Mat4 light_space);

void g3d_instances_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_INSTANCE_H */
