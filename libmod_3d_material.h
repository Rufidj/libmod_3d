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
    /* 1 = material de contorno toon: se dibuja con culling de caras FRONTALES,
       de modo que la cascara negra solo asoma por el borde de la silueta. */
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
    void *height_texture;      /* mapa de alturas para el relieve por paralaje (POM), .r: blanco = alto */
    float parallax;            /* profundidad del relieve en unidades de UV (0 = sin relieve) */
    void *wall_texture;   /* triplanar wall/rock texture for slopes & cave walls (G3DTexture*) */

    int triplanar;   /* 1 = voxel terrain: grass on flats, rock on slopes/walls */

    int   biome;      /* 1 = procedural height/slope terrain biomes (streamed terrain) */
    float biome_amp;  /* world height amplitude (band scale) */
    float biome_sea;  /* sea level (world Y) */
    void *biome_tex[4];    /* optional textures: [0]sand [1]grass [2]rock [3]snow (G3DTexture*) */
    float biome_tex_scale; /* world-space UV tiling for the biome textures */

    /* MEZCLA POR MAPA (splat): una imagen RGBA, con las UV de la malla, dice cuanto hay de cada capa
       (R arena, G hierba, B roca, A nieve); lo que no sume 1 se queda con el albedo del material. Las capas se
       repiten en coordenadas del mundo (biome_tex / biome_tex_scale). Sirve para cualquier suelo de un glb. */
    void *splat;    /* G3DSplatSet* (compartido por las submallas que lo usan) */

    int screen;     /* 1 = pantalla (G3D_SCREEN_GRAPH): muestra su textura tal cual, sin luces ni sombras */
    int active;
    int from_spawn; /* 1 = creado por g3d_model_spawn: se libera al destruir la escena de sus entidades */
    float emissive[3]; /* luz propia (lineal, se suma a la de la malla): faros, pilotos, neones */
    int emis_own;      /* 1 = copia propia de una pieza (g3d_entity_impl_set_part_emissive) */
} G3DMaterial;

typedef struct G3DSplatSet { void *map; void *layer[4]; float scale; } G3DSplatSet;

/* Material lifecycle */
int g3d_material_impl_create(void);
int g3d_material_impl_destroy(int material_id);
G3DMaterial *g3d_material_impl_get(int material_id);
int g3d_material_impl_set_parallax(int material_id, float depth);   /* profundidad del relieve (POM) en UV */

/* Material properties */
int g3d_material_impl_set_color(int material_id, float r, float g, float b, float a);
int g3d_material_impl_set_metallic(int material_id, float value);
int g3d_material_impl_set_roughness(int material_id, float value);
int g3d_material_impl_set_emissive(int material_id, float r, float g, float b);
int g3d_material_impl_set_texture(int material_id, int texture_type, int texture_id);
/* Set a PBR map by pointer (type 1=normal, 2=metallic, 3=roughness). */
int g3d_material_impl_set_map(int material_id, int type, void *texture);
int g3d_material_impl_set_triplanar(int material_id, int on);
int g3d_material_impl_set_biome(int material_id, int on, float amplitude, float sea_level);
int g3d_material_impl_set_biome_textures(int material_id, void *sand, void *grass, void *rock, void *snow, float scale);

/* Cleanup */
void g3d_material_impl_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_MATERIAL_H */
