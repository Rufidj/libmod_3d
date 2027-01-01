/*
 * libmod_3d_material.h - Material Management
 *
 * Manages material properties (color, metallic, roughness, textures)
 */

#ifndef __LIBMOD_3D_MATERIAL_H
#define __LIBMOD_3D_MATERIAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int id;
    char name[64];

    /* Color */
    float color[4];  /* RGBA */

    /* Metallic/Roughness PBR */
    float metallic;
    /* 1 = toon outline material: drawn culling the FRONT faces, so the black shell
       only shows at the edge of the silhouette. */
    int outline;
    float roughness;

    /* Texture IDs */
    int albedo_texture_id;
    int normal_texture_id;
    int metallic_roughness_texture_id;

    /* Direct texture pointer (G3DTexture*) for the albedo map - avoids storing
       a 64-bit pointer in the 32-bit albedo_texture_id field */
    void *albedo_texture;
    void *normal_texture;      /* tangent-space normal map (G3DTexture*) */
    void *metallic_texture;    /* metallic map (uses .r) */
    void *roughness_texture;   /* roughness map (uses .r) */
    void *height_texture;      /* height map for parallax relief (POM), .r: white = high */
    float parallax;            /* relief depth in UV units (0 = no relief) */
    void *wall_texture;   /* triplanar wall/rock texture for slopes & cave walls (G3DTexture*) */

    int triplanar;   /* 1 = voxel terrain: grass on flats, rock on slopes/walls */
    float world_uv;  /* > 0: the maps projected in world space on the 3 axis planes (triplanar), repeated this many times per meter */
    float notile;    /* > 0: anti-repetition (each zone reads the texture at another offset), 0..1 */

    int   biome;      /* 1 = procedural height/slope terrain biomes (streamed terrain) */
    float biome_amp;  /* world height amplitude (band scale) */
    float biome_sea;  /* sea level (world Y) */
    void *biome_tex[4];    /* optional textures: [0]sand [1]grass [2]rock [3]snow (G3DTexture*) */
    float biome_tex_scale; /* world-space UV tiling for the biome textures */

    /* BLEND BY MAP (splat): an RGBA image, with the mesh UVs, says how much there is of each layer
       (R sand, G grass, B rock, A snow); what does not add up to 1 keeps the material albedo. The layers repeat
       in world coordinates (biome_tex / biome_tex_scale). Works for any ground of a glb. */
    void *splat;    /* G3DSplatSet* (shared by the submeshes that use it) */

    float translucency;   /* 0..1: the sun comes through it seen against the light (leaves); < 0 = not set (automatic) */
    int screen;     /* 1 = screen (G3D_SCREEN_GRAPH): shows its texture as is, without lights or shadows */
    int active;
    int from_spawn; /* 1 = created by g3d_model_spawn: freed when the scene of its entities is destroyed */
    float emissive[3]; /* emissive light (linear, added to the mesh's): headlights, tail lights, neons */
    int emis_own;      /* 1 = a piece's own copy (g3d_entity_impl_set_part_emissive / _burnt) */
    float orig_color[3], orig_metallic, orig_roughness;   /* that copy's values before any burn */
    float lava;        /* live lava 0..1 (G3D_MATERIAL_SET_LAVA): molten rock that flows, glows and crusts over, procedural in world space */
} G3DMaterial;

/* rules (G3D_MODEL_SET_TERRAIN_RULES): rock where it is steeper than rock_cos (cos of the angle; 0 = off), snow above
   snow_y with a border of snow_fade m (0 = off), variation = large scale tint 0..1 */
typedef struct G3DSplatSet { void *map; void *layer[4]; float scale; float rock_cos, snow_y, snow_fade, variation; } G3DSplatSet;

/* Material lifecycle */
int g3d_material_impl_create(void);
int g3d_material_impl_destroy(int material_id);
G3DMaterial *g3d_material_impl_get(int material_id);
int g3d_material_impl_set_parallax(int material_id, float depth);   /* relief depth (POM) in UV */

/* Material properties */
int g3d_material_impl_set_color(int material_id, float r, float g, float b, float a);
int g3d_material_impl_set_metallic(int material_id, float value);
int g3d_material_impl_set_roughness(int material_id, float value);
int g3d_material_impl_set_emissive(int material_id, float r, float g, float b);
int g3d_material_impl_set_lava(int material_id, float amount);   /* live lava 0..1 (0 = off) */
int g3d_material_impl_set_texture(int material_id, int texture_type, int texture_id);
/* Set a PBR map by pointer (type 1=normal, 2=metallic, 3=roughness). */
int g3d_material_impl_set_map(int material_id, int type, void *texture);
int g3d_material_impl_set_triplanar(int material_id, int on);
int g3d_material_impl_set_world_uv(int material_id, float per_meter);   /* triplanar in world space; 0 = the mesh's UVs */
int g3d_material_impl_set_notile(int material_id, float amount);        /* anti-repetition 0..1 */
int g3d_material_impl_set_biome(int material_id, int on, float amplitude, float sea_level);
int g3d_material_impl_set_biome_textures(int material_id, void *sand, void *grass, void *rock, void *snow, float scale);

/* Cleanup */
void g3d_material_impl_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_MATERIAL_H */
