/*
 * libmod_3d_anim.h - Skeletal animation playback (glTF), CPU skinning
 */

#ifndef __LIBMOD_3D_ANIM_H
#define __LIBMOD_3D_ANIM_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Number of animations the model carries. */
int g3d_model_animation_count(G3DModel *model);

/* 1 si el modelo tiene esqueleto (skin): solo esos necesitan animarse cada frame. */
int g3d_model_is_skinned(G3DModel *model);

/* Name of animation `i` ("" if out of range). */
const char *g3d_model_animation_name(G3DModel *model, int i);

/* Combined AABB of the model's meshes into out_min/out_max (float[3]). 1 = ok. */
int g3d_model_bounds(G3DModel *model, float *out_min, float *out_max);

/* Find a node/bone by case-insensitive substring of its name (-1 if none). */
int g3d_model_node_find(G3DModel *model, const char *name);
/* Lista de huesos/nodos, para que el editor pueda mostrarlos. */
int g3d_model_node_count(G3DModel *model);
const char *g3d_model_node_name(G3DModel *model, int i);

/* Animated model-space translation component (0=x,1=y,2=z) of a node/bone. */
float g3d_model_node_axis(G3DModel *model, int node, int comp);

/* Duration (seconds) of an animation, or 0. */
float g3d_model_animation_duration(G3DModel *model, int anim);

/* Evaluate animation `anim` at `time` seconds (loop wraps it to the duration),
   recompute the joint matrices and re-skin every skinned mesh on the GPU. A
   no-op for models without a skin. */
void g3d_model_animate(G3DModel *model, int anim, float time, int loop);

/* Play ALL of a model's animations at once at `time` seconds and recompute the
   node world transforms. For scenes (Bistro-style) whose many independent parts
   each have their own clip on disjoint nodes: awnings, fans, a swinging basket,
   an orbiting light. Works on non-skinned models (node TRS only); also drives
   skinning when the model has a skin. */
void g3d_model_animate_all(G3DModel *model, float time, int loop);

/* Enable GPU skinning for a model: g3d_model_animate then only computes bone
   matrices (cheap) and the instanced skinned shader does the per-vertex work.
   Use with g3d_instances_create_skinned. */
void g3d_model_set_gpu_skin(G3DModel *model, int enable);

/* Cross-fade two animations (weight 0 = a0, 1 = a1). Blends per bone: lerp
   translation/scale, slerp rotation. For smooth idle<->walk<->run transitions. */
void g3d_model_animate_blend(G3DModel *model, int a0, float t0,
                             int a1, float t1, float weight, int loop);

/* Restore the bind pose (skin all meshes with identity joints). */
void g3d_model_rest_pose(G3DModel *model);
/* Capas: varias animaciones a la vez (begin -> add... -> apply). Ver libmod_3d_anim.c. */
void g3d_model_pose_begin(G3DModel *model);
void g3d_model_pose_add(G3DModel *model, int anim, float time, int loop);
void g3d_model_pose_apply(G3DModel *model);

/* Root-motion lock: 1 (default) keeps the character in place, 0 lets the root
   bone translate (e.g. a walk cycle that moves forward). */
void g3d_model_set_lock_root(G3DModel *model, int enable);
/* Piezas internas para el animador (libmod_3d_animator.c) */
void g3d_anim_sample(G3DModel *model, int anim, float time, int loop, Vec3 *T, Quat *R, Vec3 *S);
Vec3 g3d_anim_node_translation(G3DModel *model, int anim, int node, float time);
void g3d_anim_globals(G3DModel *model);
void g3d_anim_finish(G3DModel *model);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_ANIM_H */
