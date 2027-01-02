/*
 * libmod_3d_animator.h - Character animator: smooth transitions, masked layers, synchronized blending,
 * root motion and IK (two bones and look-at). One animator per model; the game says WHAT it wants (run,
 * shoot with the torso, plant the foot here) and the animator blends it all and closes the pose once per frame.
 *
 *   an = g3d_animator_create(model);
 *   g3d_animator_set_entity(an, entity);           // to give IK targets and root motion in world space
 *   g3d_animator_play(an, 0, walk, 0.25, 1);       // layer 0 (body): walk, fading in over 0.25 s
 *   g3d_animator_blend(an, 0, run, v / vmax);      // walk<->run with synchronized steps
 *   g3d_animator_mask(an, 1, g3d_model_node_find(model, "spine"));   // layer 1 only from the torso up
 *   g3d_animator_play(an, 1, shoot, 0.1, 0);
 *   g3d_animator_ik(an, 0, left_foot, x, y, z, 1.0);   // the foot on the ground
 *   g3d_animator_update(an, dt);                   // once per frame: sample, blend, IK and skin
 */
#ifndef __LIBMOD_3D_ANIMATOR_H
#define __LIBMOD_3D_ANIMATOR_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_ANIMATOR_LAYERS 4
#define G3D_ANIMATOR_IK    24

int   g3d_animator_create(G3DModel *model);              /* -1 if not possible (model without nodes) */
void  g3d_animator_destroy(int an);
void  g3d_animator_set_entity(int an, int entity);       /* -1 = no entity: targets and root motion in model space */
int   g3d_animator_find(int an, const char *name);       /* animation by name (part of the name, case-insensitive); -1 */
/* Changes the animation of a layer blending from the current one over `fade` seconds. The same animation already playing
   does not restart (unless it was one-shot and ended). anim = -1 turns the layer off (with its fade). */
void  g3d_animator_play(int an, int layer, int anim, float fade, int loop);
void  g3d_animator_set_speed(int an, int layer, float speed);   /* 1 = normal; negativa = hacia atras */
/* Synchronized blend: the layer plays its animation and anim_b at once with the same step (the feet match even if
   their durations differ), weight 0 = only its own, 1 = only anim_b. anim_b = -1 removes it. */
void  g3d_animator_blend(int an, int layer, int anim_b, float weight);
void  g3d_animator_mask(int an, int layer, int node);    /* the layer only moves that node and its children; -1 = the whole body */
void  g3d_animator_weight(int an, int layer, float weight, float fade);   /* layer weight (not layer 0), with fade */
void  g3d_animator_update(int an, float dt);
float g3d_animator_time(int an, int layer);              /* seconds into the current animation */
int   g3d_animator_finished(int an, int layer);          /* 1 = the one-shot animation has reached its end */
int   g3d_animator_current(int an, int layer);
/* Root motion: 1 = the horizontal displacement of the root bone is removed from the pose and delivered as movement
   (g3d_animator_root_delta, in the world if there is an entity) so the game moves the character with it. */
void  g3d_animator_root_motion(int an, int on);
float g3d_animator_root_delta(int an, int comp);         /* what moved in the last update: 0 = x, 1 = y, 2 = z */
/* Two-bone IK: takes the node (foot, hand) to the point bending its parent (knee, elbow) and grandparent (hip, shoulder). */
void  g3d_animator_ik(int an, int slot, int node, float x, float y, float z, float weight);
void  g3d_animator_ik_pole(int an, int slot, float x, float y, float z);  /* where the knee/elbow bends towards */
/* Look at a point: rotates the node (head, neck) towards it, at most max_angle radians. */
void  g3d_animator_look_at(int an, int slot, int node, float x, float y, float z, float weight, float max_angle);
/* turns a bone so that it points at (x, y, z): the line from the node to its first child (a hand and its fingers) */
void  g3d_animator_aim(int an, int slot, int node, float x, float y, float z, float weight);
/* The hand 'node' with its fingers along 'fingers' and the palm towards 'palm' (world directions), the fingers closed
 * curl1 radians at the knuckles and curl2 halfway; the arm behind it is set to match (see the guide). After the IK */
void  g3d_animator_hand(int an, int slot, int node, const float *fingers, const float *palm,
                        float curl1, float curl2, float max_bend, float weight);
void  g3d_animator_ik_off(int an, int slot);
/* Where a bone is in the world, as the last update left it: axis 0 = x, 1 = y, 2 = z. */
float g3d_animator_node_pos(int an, int node, int axis);
void  g3d_animator_destroy_model(G3DModel *model);       /* when a model is freed: its animators stop using it */

#ifdef __cplusplus
}
#endif

#endif
