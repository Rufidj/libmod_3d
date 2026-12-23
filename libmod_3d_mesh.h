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
    /* RHI (libmod_3d_rhi.h): los recursos reales. vao/vbo/ebo de arriba son un ESPEJO TRANSITORIO de los ids GL para el
       codigo que aun usa GL directo (renderer, instance, ...); se borrara cuando esos llamantes migren al RHI. */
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
    int piel_lista;             /* PS Vita: ya se ha movido alguna vez (la primera se hace sin hilos) */
    float *bind_pos;            /* vertex_count*3 — raw bind positions */
    float *bind_nrm;            /* vertex_count*3 — raw bind normals */
    uint16_t *vjoints;          /* vertex_count*4 — joint indices (skin-relative) */
    float *vweights;            /* vertex_count*4 — joint weights */
    /* Skinning por GPU (libmod_3d_anim.c / renderer): la malla se sube UNA vez en su pose de reposo con huesos y pesos
       (skin_vb, 64 bytes por vertice) y el shader la deforma con las matrices del modelo; la CPU ya no mueve vertices.
       skin_model = el modelo cuyas matrices la mueven; skin_gpu = 1 si su ultima pose se hizo asi (0 = vertices de CPU). */
    void *skin_model;
    int skin_gpu;
    rhi_buffer *skin_vb;
    rhi_geometry *skin_geo, *skin_geo_pos;
    float *skin_jrad;           /* por hueso: radio de los vertices que mueve (caja de recorte sin tocar vertices) */

    /* Node animation (non-skinned TRS). >=0 means this submesh is one animated
       glTF node kept in LOCAL space: the renderer multiplies the entity matrix
       by model->node_global[anim_node] (+ skin_offset) each frame, so the part
       moves with its node's animation (awnings, fans, doors...). -1 = static. */
    int anim_node;
    /* Solo en las submallas animadas (anim_node >= 0): posiciones de sus vertices en la pose de REPOSO, ya en el
       espacio del modelo (transform del nodo + el mismo recentrado que la geometria estatica), vertex_count*3.
       La colision estatica (g3d_physics_submesh_geom) usa esta copia: los vertices de la malla estan en el espacio
       LOCAL del nodo y, usados tal cual, apilaban la colision de todas las piezas animadas en el origen del modelo. */
    float *phys_pos;

    void *lod;                  /* auto-generated low-poly copy (lazy); for entity LOD */
    /* PS Vita: trozo de un mapa grande que solo esta en la memoria grafica mientras la camara anda cerca (sectores) */
    unsigned char sector;
    unsigned int ultimo_uso;    /* ultimo fotograma en el que estuvo a tiro */
    /* Trazado de rayos (libmod_3d_rt.c): su BLAS (rhi_blas*, Vulkan) y el fotograma en que se reajusto (piel) */
    void *rt_blas;
    /* Luz propia del material (glTF emissiveFactor x emissiveStrength, lineal): farolas, letreros, neones. 0 = no brilla */
    float emissive[3];
    /* Material pulido del glTF (hielo, cristal, acero): gloss[0] = rugosidad, gloss[1] = metal; gloss[0] = 0 = mate
       (la geometria de los mapas se pinta mate salvo esto: con trazado de rayos refleja la escena) */
    float gloss[2];
    /* Luces automaticas (libmod_3d_light.c): una luz puntual por cada pieza compacta que brilla (bombilla de farola...);
       auto_l = auto_n * 7 floats (x, y, z locales, r, g, b, fuerza); auto_n 0 y auto_l NULL = sin calcular; -1 = sin luces */
    int auto_n;
    float *auto_l;
    unsigned int rt_stamp;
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
    void **mesh_height;      /* per-submesh: mapa de alturas para el relieve por paralaje (NULL si ninguno) */
    void **mesh_splat;       /* per-submesh: G3DSplatSet* de G3D_MODEL_SET_MATERIAL_SPLAT (NULL si ninguno) */
    float *mesh_parallax;    /* per-submesh: profundidad del relieve (0 = sin relieve) */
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

    /* malla unica simplificada para el LOD lejano de G3D_MODEL_SPAWN: se fabrica una vez y la comparten las copias */
    G3DMesh *spawn_lod;
    float spawn_lod_s, spawn_lod_rgb[3];

    /* fuegos marcados en el glTF: nodos VACIOS cuyo nombre lleva fuego/fire/flame/hoguera/fogata.
       G3D_MODEL_SPAWN enciende uno en cada punto (x,y,z,tamano por punto, en espacio del modelo). */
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
/* Skinning por GPU: geometria de la malla en reposo con huesos y pesos (atributos 0,1,2,7,8; solo_pos = sin normal ni uv,
   para sombras). NULL si la malla no tiene piel o no se pudo crear. */
rhi_geometry *g3d_mesh_skin_geometry(G3DMesh *m, int solo_pos);
/* Maximo de huesos que deforma el shader (un modelo con mas sigue moviendose en la CPU) */
#if defined(__PROSPERO__) || defined(G3D_PS5_SHADERS)
#define G3D_SKIN_MAX_BONES 60
#else
#define G3D_SKIN_MAX_BONES 128
#endif
void g3d_mesh_update_indices_gpu(G3DMesh *mesh);   /* re-upload the EBO (for terrain holes) */

/* Build a lower-poly copy of a mesh (vertex clustering). grid = cells along the
   longest axis; smaller = more aggressive. GPU-uploaded. For distance LOD. */
G3DMesh *g3d_mesh_simplify(const G3DMesh *src, int grid);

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
