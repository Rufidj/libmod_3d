/*
 * libmod_3d_texture.h - Texture Loading and Management
 *
 * Loads PNG, JPG, and other formats via SDL2_image
 * Manages GPU texture objects and texture caching
 */

#ifndef __LIBMOD_3D_TEXTURE_H
#define __LIBMOD_3D_TEXTURE_H

#include <stdint.h>
#include "libmod_3d_rhi.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
   TEXTURE STRUCTURES
   ============================================================================
 */

typedef enum {
    G3D_TEXTURE_FORMAT_RGB,      /* 3 channels */
    G3D_TEXTURE_FORMAT_RGBA,     /* 4 channels */
} G3DTextureFormat;

typedef struct {
    uint32_t id;                 /* Unique texture ID */
    char name[64];               /* Texture name (for debugging) */
    char filepath[256];          /* Source file path */

    /* Dimensions */
    uint32_t width;
    uint32_t height;
    uint32_t channels;           /* 3 or 4 */

    /* GPU Object */
    uint32_t gl_handle;          /* OpenGL texture handle (TRANSITIONAL MIRROR of rhi; other modules also fill it in by hand) */
    rhi_texture *rhi;            /* RHI resource (NULL if the GL handle comes from outside) */
    int gpu_uploaded;            /* 1 if uploaded to GPU */

    /* Pixel data (CPU-side) */
    uint8_t *data;               /* Raw pixel data (RGBA) */
    size_t data_size;            /* Data size in bytes */
    int cutout;                  /* 1 = alpha cut out (leaves, grass cards): set on load; foliage translucency by default */
    int solid;                   /* 1 = checked on upload: no texel below alpha 128, the PBR without alpha test can draw it */
} G3DTexture;

/* ============================================================================
   TEXTURE API
   ============================================================================
 */

/* Load texture from file (PNG, JPG, etc) */
G3DTexture *g3d_texture_load_impl(const char *filepath);

/* Load a texture from an in-memory encoded image (PNG/JPG bytes), e.g. embedded
   in an FBX. NULL on failure. */
/* Does this RGBA picture have cut out parts (some texels transparent, most of the rest solid)? A leaf, a fern, a
   grass card: what the alpha test drops. Sampled, cheap. */
int g3d_texture_detect_cutout(const uint8_t *rgba, uint32_t w, uint32_t h);
G3DTexture *g3d_texture_load_mem(const char *name, const void *data, unsigned long size);

/* Create texture from raw pixel data */
G3DTexture *g3d_texture_create_from_data(const char *name, uint32_t width,
                                          uint32_t height, uint32_t channels,
                                          uint8_t *data);

/* Upload texture to GPU */
int g3d_texture_upload_gpu(G3DTexture *texture);

/* Batched upload: queue a texture now, upload it on g3d_texture_flush_pending().
   The mip chains are built on worker threads. Until the flush the texture has
   no GL handle. */
void g3d_texture_defer_upload(G3DTexture *texture);
void g3d_texture_flush_pending(void);

/* Bind texture for rendering */
void g3d_texture_bind(G3DTexture *texture, int texture_unit);

/* Free texture (GPU and CPU memory) */
void g3d_texture_free(G3DTexture *texture);

/* Normal map generated from the color texture (relief from luminance).
   Cached per texture; NULL if the texture is flat, compressed or the feature is off.
   The strength (1 = default, 0 = off) applies to what is loaded afterwards;
   the G3D_AUTO_NORMAL environment variable sets it if the script does not change it. */
G3DTexture *g3d_texture_auto_normal(G3DTexture *albedo);
G3DTexture *g3d_texture_auto_height(G3DTexture *albedo);   /* height for POM from the color brightness (remembered) */
void g3d_texture_auto_normal_set(float strength);
float g3d_texture_auto_normal_get(void);

/* Generate default white/normal textures */
G3DTexture *g3d_texture_create_default_white(void);
G3DTexture *g3d_texture_create_default_normal(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_TEXTURE_H */
