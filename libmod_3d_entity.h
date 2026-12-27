/*
 * libmod_3d_entity.h - Entity Management
 *
 * Manages game objects with transforms, meshes, and materials
 */

#ifndef __LIBMOD_3D_ENTITY_H
#define __LIBMOD_3D_ENTITY_H

#include "libmod_3d_math.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int id;
    char name[64];
    int scene_id;
    int model_id;
    int material_id;
    int parent_id;
    unsigned char has_child; /* alguna vez tuvo hijos: si no, ni se buscan */
    unsigned char tree_ok;   /* bits 1=alpha 2=color 4=mezcla: los hijos ya tienen mi valor (ver tree_*) */
    int active;

    /* Direct mesh pointer (set via g3d_entity_set_mesh) - avoids storing a
       64-bit pointer in the 32-bit model_id field */
    void *mesh;

    /* Node animation: when this entity's mesh is a node-animated submesh
       (mesh->anim_node >= 0), anim_model points back to its G3DModel so the
       renderer can fetch node_global[anim_node] each frame. NULL for static. */
    void *anim_model;

    /* Transform */
    Vec3 position;
    Quat rotation;
    Vec3 scale;

    /* Cached matrix */
    Mat4 world_matrix;
    int world_matrix_dirty;
    unsigned int world_stamp;      /* PS Vita: fotograma en el que se calculo world_matrix */

    /* Collision: 1 = solid box collider (uses the mesh world AABB) */
    int collider;

    /* Occlusion culling (libmod_3d_occlusion.c). occ_visible is one frame old:
       the query issued after the opaque pass is read back without blocking.
       Defaults to visible, so an untested entity is always drawn. */
    unsigned int occ_query;    /* GL query object, 0 = not created yet */
    int occ_pending;           /* a query is in flight */
    int occ_visible;           /* 0 = fully behind other geometry */
    float occ_lastpos[3];      /* web: donde estaba al ultimo fotograma (lo que se mueve no entra en el reparto de consultas) */
    int occ_moving;            /* web: fotogramas que quedan de "se esta moviendo" */

    /* Model far-LOD: on a g3d_model_spawn root, a single merged+decimated mesh
       drawn (with lod_material) when the model is beyond g3d_set_lod distance,
       replacing all its submesh children (61 draws -> 1). lod_far = this frame's
       state, read by the children to skip themselves. */
    void *lod_mesh;
    int lod_material;
    int lod_far;

    /* Opt out of the automatic per-mesh LOD decimation. Terrain tiles set this:
       their borders must stay full-res so neighbouring tiles keep matching
       (decimating them opens cracks along the tile grid at distance). */
    int lod_exempt;

    /* Opacity 0..1 (1 = opaque). < 1 -> drawn in the transparent pass (alpha
       blended). Set from BennuGD's 0..255 `alpha` local via g3d_entity_set_alpha. */
    float opacity;

    /* Nieve cuajada en esta entidad: snow_set = 1 -> la de G3D_WEATHER_SNOW por snow_mul (0 = nada: un interior). */
    int snow_set; float snow_mul;

    /* RGB tint 0..1 multiplied into the albedo (1,1,1 = no tint). Like BennuGD's
       per-graphic colour. Set via g3d_entity_set_color (0..255). */
    float tint[3];

    /* Blend mode (G3D_BLEND_* below, values match BennuGD's blendmode local).
       Non-normal modes force the transparent pass. */
    int blend_mode;
    /* Factors for G3D_BLEND_CUSTOM (raw GL enums, like BennuGD's custom_blendmode):
       [0]src_rgb [1]dst_rgb [2]src_alpha [3]dst_alpha [4]eq_rgb [5]eq_alpha */
    int blend_custom[6];

    /* X-ray (ver-a-traves): una entidad marcada se vuelve translucida cuando se interpone entre la camara y el objetivo
       (g3d_xray_update). xray_base es su opacidad normal; xray_fade el factor actual (1 = sin efecto). */
    int xray;
    float xray_fade;
    float xray_base;

    /* Marcada para proyectar sombra (en la raiz de un g3d_model_spawn vale para todo el modelo). En PS Vita, si en la
       escena hay alguna marcada, SOLO las marcadas proyectan sombra del sol. */
    int sombra_marcada;
} G3DEntity;

/* Blend modes - values MATCH BennuGD's g_blit.h so the process `blendmode` local
   maps 1:1 (0/NONE, 1/NORMAL, ... up to CUSTOM which reads custom_blendmode). */
#define G3D_BLEND_CUSTOM              (-2)
#define G3D_BLEND_DISABLED           (-1)
#define G3D_BLEND_NONE                 0
#define G3D_BLEND_NORMAL               1
#define G3D_BLEND_PREMULTIPLIED_ALPHA  2
#define G3D_BLEND_MULTIPLY             3
#define G3D_BLEND_ADD                  4
#define G3D_BLEND_SUBTRACT             5
#define G3D_BLEND_MOD_ALPHA            6
#define G3D_BLEND_SET_ALPHA            7
#define G3D_BLEND_SET                  8
#define G3D_BLEND_NORMAL_KEEP_ALPHA    9
#define G3D_BLEND_NORMAL_ADD_ALPHA    10
#define G3D_BLEND_NORMAL_FACTOR_ALPHA 11
#define G3D_BLEND_ALPHA_MASK          12

/* Entity lifecycle */
int g3d_entity_impl_spawn(int scene_id, int model_id, float x, float y, float z);
int g3d_entity_impl_destroy(int entity_id);
void g3d_entity_impl_destroy_all_in_scene(int scene_id);
int g3d_entity_impl_destroy_tree(int root_id, int free_materials);
void g3d_entity_impl_rebase(float dx, float dy, float dz);   /* floating origin */
G3DEntity *g3d_entity_impl_get(int entity_id);

/* Transform */
int g3d_entity_impl_set_position(int entity_id, float x, float y, float z);
int g3d_entity_impl_set_rotation(int entity_id, float pitch, float yaw, float roll);
int g3d_entity_impl_get_rotation(int entity_id, float *pitch, float *yaw, float *roll);
int g3d_entity_impl_set_scale(int entity_id, float sx, float sy, float sz);

/* Marca la entidad como solida (caja del AABB del mesh). Ademas de la colision,
   es lo que hace que el agua la vea: una roca solida en un rio lo desvia y
   salpica; una que no lo es, la atraviesa. */
int g3d_entity_impl_set_collider(int entity_id, int solid);
int g3d_entity_impl_get_position(int entity_id, float *x, float *y, float *z);
int g3d_entity_impl_set_parent(int entity_id, int parent_id);
void g3d_entity_impl_set_spawn_parent(int parent_id);

/* Material */
int g3d_entity_impl_set_material(int entity_id, int material_id);

/* Opacity 0..1 (applied to the entity and all its children, so it works on a
   whole g3d_model_spawn tree). 1 = opaque, < 1 = alpha blended. */
int g3d_entity_impl_set_alpha(int entity_id, float opacity);
int g3d_entity_impl_set_snow(int entity_id, float mul);

/* RGB tint 0..1 multiplied into the albedo (applied to the whole tree). */
int g3d_entity_impl_set_color(int entity_id, float r, float g, float b);

/* Blend mode (G3D_BLEND_* values), applied to the whole tree. */
int g3d_entity_impl_set_blend(int entity_id, int mode);
/* Custom blend factors (raw GL enums) for G3D_BLEND_CUSTOM, applied to the tree. */
int g3d_entity_impl_set_blend_custom(int entity_id, int src_rgb, int dst_rgb,
                                     int src_alpha, int dst_alpha,
                                     int eq_rgb, int eq_alpha);


/* X-ray: marca (on=1) o desmarca (on=0) una entidad como "se vuelve translucida si tapa al objetivo". */
int g3d_entity_impl_set_xray(int entity_id, int on);
/* Una vez por frame: las entidades marcadas cuya caja corta el segmento camara->objetivo (engordado por `radius`) se desvanecen
   hacia `min_alpha` (0..1) y vuelven a su opacidad al dejar de taparlo. `speed` (0..1) es la fraccion que se avanza por frame. */
void g3d_xray_update(float cx, float cy, float cz, float tx, float ty, float tz,
                     float radius, float min_alpha, float speed);

/* Matrix */
Mat4 g3d_entity_impl_get_world_matrix(int entity_id);

/* Spawn a whole model (every submesh) grouped under one empty root entity, with
   per-submesh materials (albedo + PBR maps) built automatically. Returns the
   root entity id; move/rotate/scale it to transform the whole model. `height`>0
   scales the model to that height (<=0 keeps 1:1). `roty` is in radians.
   `model` is a G3DModel* (the handle returned by g3d_load_gltf/obj/fbx). */
int g3d_model_spawn(int scene_id, void *model, float x, float y, float z,
                    float height, float roty);

/* Cleanup */
void g3d_entity_impl_shutdown(void);

int g3d_entity_impl_set_part_emissive(int root, const char *name, float r, float g, float b);

#ifdef __cplusplus
}
#endif

#ifdef __vita__
extern unsigned int g3d_entity_world_stamp;
#endif

int g3d_entity_impl_set_part_turn(int root, const char *name, float spin, float steer);
int g3d_entity_impl_set_part_axis(int root, const char *name, float ox, float oy, float oz, float ax, float ay, float az, float ang);
/* Abolladuras: hunde la chapa de las piezas de un modelo puesto (copia propia de la malla por pieza); ver entity.c */
int g3d_entity_impl_dent(int root, const char *nombre, float wx, float wy, float wz, float dx, float dy, float dz,
                         float radio, float prof, float arrugas);
int g3d_entity_impl_dent_reset(int root);
int g3d_entity_impl_dent_prepare(int root, const char *nombre);
int g3d_entity_impl_dent_copies(void);

#endif /* __LIBMOD_3D_ENTITY_H */
