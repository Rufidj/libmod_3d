/*
 * libmod_3d_fbx.h - FBX loader via ufbx (static + skinned + animations, e.g. Mixamo).
 */
#ifndef __LIBMOD_3D_FBX_H
#define __LIBMOD_3D_FBX_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load an .fbx into a G3DModel (meshes + textures + skeleton + baked animations).
   NULL on failure. Works with Mixamo character+animation exports. */
G3DModel *g3d_fbx_load(const char *filepath);

/* Recentering at load time: centers on X/Z and rests the base on Y=0 (ON by default).
   Turn it off (0) BEFORE loading skinned meshes whose BIND pose is not the real pose
   (lying-down bind, etc.): in those cases the bind AABB displaces the model from the
   entity, and the character is drawn away from its collision. */
void g3d_fbx_set_recenter(int enabled);

#ifdef __cplusplus
}
#endif

#endif
