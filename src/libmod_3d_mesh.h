/*
 * libmod_3d_mesh.h - Mesh Structures and GPU Buffer Management
 *
 * Defines mesh data structures and GPU buffer objects (VAO, VBO, EBO)
 * Handles vertex data, indices, and GPU memory
 */

#ifndef __LIBMOD_3D_MESH_H
#define __LIBMOD_3D_MESH_H

#include <stdint.h>
#include "libmod_3d_math.h"
#include "libmod_3d_rhi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
   SKELETAL ANIMATION (glTF) — CPU skinning
   ============================================================================
 */

typedef struct {
    int node;          /* target node index in the model's node array */
    int path;          /* 0 = translation, 1 = rotation, 2 = scale */
    int interp;        /* 0 = linear, 1 = step (cubic falls back to linear) */
    int key_count;
    float *times;      /* key_count timestamps (seconds) */
    float *values;     /* key_count * (3 for T/S, 4 for R) */
} G3DAnimChannel;

typedef struct {
    char name[64];
    float duration;            /* seconds */
    int channel_count;
    G3DAnimChannel *channels;
} G3DAnimation;

/* ============================================================================
   VERTEX STRUCTURE
   ============================================================================
 */

typedef struct {
    float position[3];    /* x, y, z */
    float normal[3];      /* nx, ny, nz */
    float texcoord[2];    /* u, v */
    /* Total: 32 bytes per vertex (tight packing for GPU) */
} G3DVertex;

/* ============================================================================
   MESH STRUCTURES
   ============================================================================
 */

typedef struct {
    uint32_t id;                /* Unique mesh ID */
    char name[64];              /* Mesh name (for debugging) */

    /* Vertex data */
    G3DVertex *vertices;        /* Vertex array */
    uint32_t vertex_count;      /* Number of vertices */

    /* Index data */
    uint32_t *indices;          /* Index array (uint32: large/detailed meshes) */
    uint32_t index_count;       /* Number of indices */

    /* Material */
    int material_id;            /* References G3D_Material by ID */

    /* GPU Objects */
    uint32_t vao;               /* Vertex Array Object */
    uint32_t vbo;               /* Vertex Buffer Object */
    uint32_t ebo;               /* Element Buffer Object */
    int gpu_uploaded;           /* 1 if VAO/VBO/EBO are uploaded to GPU */
    /* RHI (libmod_3d_rhi.h): the real resources. vao/vbo/ebo above are a TRANSIENT MIRROR of the GL ids for the code
       that still uses GL directly (renderer, instance, ...); it will be removed when those callers move to the RHI. */
    rhi_buffer *rhi_vb;
    rhi_buffer *rhi_ib;
    rhi_geometry *rhi_geo;

    /* Bounds (for culling) */
    float aabb_min[3];          /* Bounding box min */
    float aabb_max[3];          /* Bounding box max */

    /* Terrain grid metadata (terrain_side == 0 means "not a terrain").
       A terrain is a regular (terrain_side x terrain_side) heightmap on XZ,
       centered at origin, spanning terrain_world_size units. Enables editing. */
    int terrain_side;
    float terrain_world_size;
    /* Optional per-cell hole mask ((side-1)*(side-1) bytes, 1 = hole). NULL when
       the terrain has no holes. A hole drops that cell's two triangles from the
       EBO so you can see through the ground (e.g. into a voxel cave below). */
    unsigned char *terrain_holes;

    /* Skinning (CPU). All NULL / 0 when the mesh is not skinned. */
    int skinned;
    int piel_lista;             /* PS Vita: it has already been moved once (the first time is done without threads) */
    float *bind_pos;            /* vertex_count*3 — raw bind positions */
    float *bind_nrm;            /* vertex_count*3 — raw bind normals */
    uint16_t *vjoints;          /* vertex_count*4 — joint indices (skin-relative) */
    float *vweights;            /* vertex_count*4 — joint weights */
    /* GPU skinning (libmod_3d_anim.c / renderer): the mesh is uploaded ONCE in its rest pose with bones and weights
       (skin_vb, 64 bytes per vertex) and the shader deforms it with the model matrices; the CPU no longer moves vertices.
       skin_model = the model whose matrices move it; skin_gpu = 1 if its last pose was done that way (0 = CPU vertices). */
    void *skin_model;
    int skin_gpu;
    rhi_buffer *skin_vb;
    rhi_geometry *skin_geo, *skin_geo_pos;
    float *skin_jrad;           /* per bone: radius of the vertices it moves (culling box without touching vertices) */

    /* Node animation (non-skinned TRS). >=0 means this submesh is one animated
       glTF node kept in LOCAL space: the renderer multiplies the entity matrix
       by model->node_global[anim_node] (+ skin_offset) each frame, so the part
       moves with its node's animation (awnings, fans, doors...). -1 = static. */
    int anim_node;
    /* Only in animated submeshes (anim_node >= 0): positions of their vertices in the REST pose, already in model space
       (node transform + the same recentering as the static geometry), vertex_count*3. The static collision
       (g3d_physics_submesh_geom) uses this copy: the mesh vertices are in the node's LOCAL space and, used as they
       are, piled the collision of all the animated pieces at the model origin. */
    float *phys_pos;

    void *lod;                  /* auto-generated low-poly copy (lazy); for entity LOD */
    /* PS Vita: chunk of a big map that is only in GPU memory while the camera is near (sectors) */
    unsigned char sector;
    unsigned int ultimo_uso;    /* last frame in which it was within reach */
    /* Ray tracing (libmod_3d_rt.c): its BLAS (rhi_blas*, Vulkan) and the frame in which it was refit (skin) */
    void *rt_blas;
    /* Emissive light of the material (glTF emissiveFactor x emissiveStrength, linear): street lamps, signs, neons. 0 = does not glow */
    float emissive[3];
    /* Polished glTF material (ice, glass, steel): gloss[0] = roughness, gloss[1] = metalness; gloss[0] = 0 = matte
       (map geometry is drawn matte except for this: with ray tracing it reflects the scene) */
    float gloss[2];
    /* 0 = opaque. Otherwise the mesh is drawn blended with this opacity, in the transparent pass, and casts no
       shadow: the glass of a .wld map (its entity's own opacity still multiplies it) */
    float blend_alpha;
    /* 1 = its texture ripples as a Quake liquid's (lava, water, slime, teleports) */
    int turb;
    /* 1 = its vertices change at run time (a door or a lift of a .wld map): not in the static collision nor in the
       ray tracing structures */
    int wld_dynamic;
    int rt_dirty;                 /* its vertices were changed on the CPU (a .wld door or lift): the ray tracing BLAS is refitted;
                                     2 = its triangles changed too (a dent that split them): rebuilt */
    int rt_deform;                /* deformed on the CPU now and then (a dented copy): its BLAS allows refits, and rebuilds
                                     are spread over frames (the old one is used meanwhile) */
    /* Automatic lights (libmod_3d_light.c): one point light per compact glowing piece (street lamp bulb...);
       auto_l = auto_n * 7 floats (local x, y, z, r, g, b, strength); auto_n 0 and auto_l NULL = not computed; -1 = no lights */
    int auto_n;
    float *auto_l;
    unsigned int rt_stamp;
    /* Baked light (a Quake or Half-Life map's lightmaps): lm_uv = vertex_count * 2 coordinates in `lightmap` (a
       G3DTexture the mesh does not own). Drawn with it in place of the sky's ambient and the sun; the lights of the game
       still add. NULL = none */
    float *lm_uv;
    void *lightmap;
    float lm_scale;             /* how bright: its texels times this (0 = 1) */
    rhi_buffer *lm_vb;
    rhi_geometry *lm_geo;
} G3DMesh;

typedef struct {
    uint32_t id;                /* Unique model ID */
    char name[64];              /* Model name */
    char filepath[256];         /* Source file path */

    /* Meshes */
    G3DMesh *meshes;            /* Array of meshes */
    uint32_t mesh_count;        /* Number of meshes */

    /* Base-colour (albedo) texture, G3DTexture* (NULL if none). For multi-
       material models, mesh_textures[i] is the albedo for meshes[i]. */
    void *albedo_texture;
    void **mesh_textures;
    /* Per-submesh flag: 1 = this submesh is a TOON OUTLINE shell (a slightly
       enlarged pure-black copy of the model). It must be drawn with FRONT-face
       culling so only the silhouette rim shows; drawn normally it just covers
       the model in black. NULL when the model has no outline submesh. */
    unsigned char *mesh_outline;
    void **mesh_normal;      /* per-submesh normal / metallic / roughness maps (NULL if none) */
    void **mesh_metallic;
    void **mesh_roughness;
    void **mesh_height;      /* per-submesh: height map for parallax relief (NULL if none) */
    void **mesh_splat;       /* per-submesh: G3DSplatSet* from G3D_MODEL_SET_MATERIAL_SPLAT (NULL if none) */
    float *mesh_parallax;    /* per-submesh: relief depth (0 = no relief) */
    float *mesh_world_uv;    /* per-submesh: triplanar in world space, repeats per meter (0 = the mesh's UVs) */
    float *mesh_notile;      /* per-submesh: anti-repetition 0..1 */
    unsigned char *submesh_water;  /* per-submesh: 1 if this room is a TR water room (NULL if N/A) */

    /* ---- Skeletal animation (glTF) ---- */
    int skinned;                /* 1 if the model has a skin + skinned meshes */
    int gpu_skin;               /* 1 = skip CPU skinning; skin on the GPU (bone matrices only) */
    float skin_offset[3];       /* center/ground offset applied after skinning */

    /* Node hierarchy (all glTF nodes) */
    int node_count;
    int *node_parent;           /* parent node index, -1 = root */
    Vec3 *node_base_t;          /* base local TRS per node */
    Quat *node_base_r;
    Vec3 *node_base_s;
    Vec3 *node_cur_t;           /* working TRS (animated each frame) */
    Quat *node_cur_r;
    Vec3 *node_cur_s;
    Mat4 *node_global;          /* computed global transform per node */
    char **node_name;           /* node names (for attaching weapons to a bone) */

    /* Skin joints */
    int joint_count;
    int *joint_node;            /* node index for each joint */
    Mat4 *inverse_bind;         /* per joint */
    Mat4 *joint_matrix;         /* per joint, recomputed each frame */
    int root_node;              /* topmost joint node (-1 none); for root-motion lock */
    int lock_root;              /* 1 = animate in place (strip root translation) */

    /* Animations */
    int animation_count;
    G3DAnimation *animations;

    /* Bounds */
    float aabb_min[3];          /* Model bounding box min */
    float aabb_max[3];          /* Model bounding box max */

    /* single simplified mesh for the far LOD of G3D_MODEL_SPAWN: built once and shared by the copies */
    G3DMesh *spawn_lod;
    float spawn_lod_s, spawn_lod_rgb[3];

    /* fires marked in the glTF: EMPTY nodes whose name contains fuego/fire/flame/hoguera/fogata.
       G3D_MODEL_SPAWN lights one at each point (x,y,z,size per point, in model space). */
    int fire_n;
    float *fire_pts;
} G3DModel;

/* ============================================================================
   MESH API
   ============================================================================
 */

/* Create a mesh from vertex/index data */
G3DMesh *g3d_mesh_create(const char *name, G3DVertex *vertices,
                         uint32_t vertex_count, uint32_t *indices,
                         uint32_t index_count);

/* Upload mesh to GPU (create VAO/VBO/EBO) */
int g3d_mesh_upload_gpu(G3DMesh *mesh);

/* Re-upload vertex data to an already-uploaded mesh (after CPU edits) */
void g3d_mesh_update_gpu(G3DMesh *mesh);
/* GPU skinning: geometry of the mesh at rest with bones and weights (attributes 0,1,2,7,8; solo_pos = no normal nor uv,
   for shadows). NULL if the mesh has no skin or it could not be created. */
rhi_geometry *g3d_mesh_skin_geometry(G3DMesh *m, int solo_pos);
/* its geometry with its lightmap coordinates (attribute 3), made the first time; NULL if it has none */
rhi_geometry *g3d_mesh_lm_geometry(G3DMesh *m);
/* Maximum number of bones the shader deforms (a model with more keeps moving on the CPU) */
#if defined(__PROSPERO__) || defined(G3D_PS5_SHADERS)
#define G3D_SKIN_MAX_BONES 60
#else
#define G3D_SKIN_MAX_BONES 128
#endif
void g3d_mesh_update_indices_gpu(G3DMesh *mesh);   /* re-upload the EBO (for terrain holes) */

/* Build a lower-poly copy of a mesh (vertex clustering). grid = cells along the
   longest axis; smaller = more aggressive. GPU-uploaded. For distance LOD. */
G3DMesh *g3d_mesh_simplify(const G3DMesh *src, int grid);
/* Lower-poly copy for FOLIAGE (alpha-cut leaves): keeps a random `keep` fraction of the leaves (connected islands)
   and grows them to cover the same area, instead of melting them into blobs. NULL if it is not foliage (fewer than 48
   islands): use g3d_mesh_simplify then. GPU-uploaded. */
G3DMesh *g3d_mesh_prune(const G3DMesh *src, float keep, unsigned int seed);

/* Return the mesh's cached low-poly LOD, generating it on first use (or the mesh
   itself if it's too small to simplify). For automatic distance LOD of entities. */
G3DMesh *g3d_mesh_lod(G3DMesh *mesh);

/* Free mesh (GPU and CPU memory) */
void g3d_mesh_free(G3DMesh *mesh);
void g3d_mesh_release(G3DMesh *mesh);

/* Render a mesh */
void g3d_mesh_render(G3DMesh *mesh);

/* Calculate AABB bounds */
void g3d_mesh_calculate_bounds(G3DMesh *mesh);

/* ============================================================================
   MODEL API
   ============================================================================
 */

/* Create model container */
G3DModel *g3d_model_create(const char *name, const char *filepath);

/* Add mesh to model */
void g3d_model_add_mesh(G3DModel *model, G3DMesh *mesh);

/* Free model (all meshes) */
void g3d_model_free(G3DModel *model);

/* Calculate model bounds from all meshes */
void g3d_model_calculate_bounds(G3DModel *model);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_MESH_H */
