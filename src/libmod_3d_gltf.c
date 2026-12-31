/*
 * libmod_3d_gltf.c - glTF 2.0 model loader (cgltf)
 *
 * Loads .gltf/.glb into a single merged G3DMesh plus the base-colour texture.
 * Textures are read whether embedded (.glb buffer view / data URI) or external
 * files, decoded with SDL2_image. Indices are uint16 (models are capped at 65k
 * merged vertices).
 */

#define CGLTF_IMPLEMENTATION
static double g3d_prof_now(void);
#include "../third_party/cgltf.h"
#include "libmod_3d_log.h"
#include "libmod_3d_mem.h"
#include "libmod_3d_handle.h"

#include "libmod_3d_gltf.h"
#include "libmod_3d_anim.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_math.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#include <SDL.h>
#include <SDL_image.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

/* GL block-compressed formats (DDS). Defined here in case glext.h is old. */
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_RG_RGTC2
#define GL_COMPRESSED_RG_RGTC2 0x8DBD
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C   /* BC7 */
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#endif

/* Load a DDS image (DXT1/DXT3/DXT5/ATI2 block compression) straight to a GL
   texture with glCompressedTexImage2D - the GPU reads these natively, so no CPU
   decode. Returns a G3DTexture with its gl_handle set (data stays NULL). */
static G3DTexture *load_dds_from_memory(const uint8_t *d, size_t size) {
#ifdef VITA
    (void)d; (void)size; return NULL;
#else
    if (size < 128 || memcmp(d, "DDS ", 4) != 0) return NULL;
    #define RDU32(o) ((uint32_t)d[o] | ((uint32_t)d[(o)+1]<<8) | ((uint32_t)d[(o)+2]<<16) | ((uint32_t)d[(o)+3]<<24))
    uint32_t height = RDU32(12);
    uint32_t width  = RDU32(16);
    uint32_t mips   = RDU32(28);
    #undef RDU32
    if (mips == 0) mips = 1;
    const uint8_t *fc = d + 84;   /* pixel-format FourCC */

    rhi_format rfmt; size_t data_off = 128;
    if      (!memcmp(fc, "DXT1", 4)) { rfmt = RHI_FMT_BC1;  }
    else if (!memcmp(fc, "DXT3", 4)) { rfmt = RHI_FMT_BC2; }
    else if (!memcmp(fc, "DXT5", 4)) { rfmt = RHI_FMT_BC3; }
    else if (!memcmp(fc, "ATI2", 4)) { rfmt = RHI_FMT_BC5; }
    else if (!memcmp(fc, "DX10", 4)) {
        /* DDS_HEADER_DXT10 follows (20 bytes) -> pixel data starts at 148. */
        if (size < 148) return NULL;
        uint32_t dxgi = (uint32_t)d[128] | ((uint32_t)d[129]<<8) | ((uint32_t)d[130]<<16) | ((uint32_t)d[131]<<24);
        data_off = 148;
        switch (dxgi) {
            case 98: case 99: rfmt = RHI_FMT_BC7; break; /* BC7 (/sRGB) */
            case 71: case 72: rfmt = RHI_FMT_BC1;  break; /* BC1 */
            case 74: case 75: rfmt = RHI_FMT_BC2; break; /* BC2 */
            case 77: case 78: rfmt = RHI_FMT_BC3; break; /* BC3 */
            case 83:          rfmt = RHI_FMT_BC5; break; /* BC5 */
            default: return NULL;
        }
    }
    else return NULL;   /* unsupported DDS variant */

    /* levels present in the file (counted first to create the texture with its final number of levels) */
    uint32_t done = 0;
    {
        uint32_t w = width, h = height; size_t left = size - data_off;
        for (uint32_t level = 0; level < mips; level++) {
            if (w == 0) w = 1;
            if (h == 0) h = 1;
            size_t lvl = rhi_format_level_size(rfmt, w, h);
            if (lvl > left) break;
            left -= lvl; done++;
            w /= 2; h /= 2;
        }
    }
    if (done == 0) return NULL;
    rhi_texture_desc td = { rfmt, width, height, done,
                            { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, (mips > 1) ? RHI_MIP_LINEAR : RHI_MIP_NONE, RHI_WRAP_REPEAT, RHI_WRAP_REPEAT } };
    rhi_texture *rt = rhi_texture_create(&td);
    if (!rt) return NULL;
    const uint8_t *p = d + data_off;
    uint32_t w = width, h = height;
    for (uint32_t level = 0; level < done; level++) {
        if (w == 0) w = 1;
        if (h == 0) h = 1;
        size_t lvl = rhi_format_level_size(rfmt, w, h);
        rhi_texture_upload_level(rt, level, w, h, p, lvl);
        p += lvl;
        w /= 2; h /= 2;
    }
    if (done == 1 && mips > 1) rhi_texture_generate_mips(rt);

    G3DTexture *tex = (G3DTexture *)calloc(1, sizeof(G3DTexture));
    if (!tex) { rhi_texture_destroy(rt); return NULL; }
    g3d_handle_add(G3D_HT_G3DTexture, tex);
    tex->width = width; tex->height = height; tex->channels = 4;
    tex->rhi = rt; tex->gl_handle = rhi_gl_texture_id(rt); tex->gpu_uploaded = 1;
    return tex;
#endif
}

/* baseColorFactor of the material being loaded (linear, RGBA; 1,1,1,1 = no tint). glTF says the material color
   MULTIPLIES the texture: sand = gray texture x orange factor, and materials without a real texture (an 8x8 white
   texture) only have color through this factor. texture_from_surface() bakes it into the pixels. */
static float g_gltf_tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
static int gltf_tint_is_white(const float *t) {
    return t[0] >= 0.995f && t[1] >= 0.995f && t[2] >= 0.995f && t[3] >= 0.995f;
}
static float srgb_to_lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float lin_to_srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f; }

/* Build a G3DTexture (RGBA, uploaded) from an SDL_Surface. */
static G3DTexture *texture_from_surface(SDL_Surface *src) {
    if (!src)
        return NULL;
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_ABGR8888, 0);
    if (!rgba)
        return NULL;

    G3DTexture *tex = (G3DTexture *)calloc(1, sizeof(G3DTexture));
    if (!tex) { SDL_FreeSurface(rgba); return NULL; }
    g3d_handle_add(G3D_HT_G3DTexture, tex);
    tex->width = rgba->w;
    tex->height = rgba->h;
    tex->channels = 4;
    tex->data_size = (size_t)rgba->w * rgba->h * 4;
    tex->data = (uint8_t *)malloc(tex->data_size);
    if (!tex->data) { g3d_handle_del(tex); free(tex); SDL_FreeSurface(rgba); return NULL; }
    /* Copy row by row (respect pitch) */
    for (int y = 0; y < rgba->h; y++) {
        memcpy(tex->data + (size_t)y * rgba->w * 4,
               (uint8_t *)rgba->pixels + (size_t)y * rgba->pitch,
               (size_t)rgba->w * 4);
    }
    SDL_FreeSurface(rgba);
    tex->cutout = g3d_texture_detect_cutout(tex->data, tex->width, tex->height);
#ifdef __vita__
    /* PS Vita: little memory and a modest GPU -> textures are halved (box filter) until they are no larger than
       VITA_TEX_MAX pixels per side (512 by default) */
    {
        static int lim = 0, total_kb = 0;
        if (!lim) { const char *e = getenv("VITA_TEX_MAX"); lim = (e && atoi(e) >= 16) ? atoi(e) : 512; }
        uint32_t w0 = tex->width, h0 = tex->height;
        while (tex->width > (uint32_t)lim || tex->height > (uint32_t)lim) {
            uint32_t w = tex->width, h = tex->height, nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
            uint8_t *dst = (uint8_t *)malloc((size_t)nw * nh * 4);
            if (!dst) break;
            for (uint32_t y = 0; y < nh; y++) {
                uint32_t y0 = y * 2, y1 = y0 + 1 < h ? y0 + 1 : h - 1;
                for (uint32_t x = 0; x < nw; x++) {
                    uint32_t x0 = x * 2, x1 = x0 + 1 < w ? x0 + 1 : w - 1;
                    const uint8_t *a = tex->data + ((size_t)y0 * w + x0) * 4, *b = tex->data + ((size_t)y0 * w + x1) * 4;
                    const uint8_t *c = tex->data + ((size_t)y1 * w + x0) * 4, *d = tex->data + ((size_t)y1 * w + x1) * 4;
                    uint8_t *o = dst + ((size_t)y * nw + x) * 4;
                    for (int k = 0; k < 4; k++) o[k] = (uint8_t)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
                }
            }
            free(tex->data); tex->data = dst; tex->width = nw; tex->height = nh; tex->data_size = (size_t)nw * nh * 4;
        }
        total_kb += (int)(tex->data_size / 1024);
        g3d_log(G3D_LOG_DEBUG, "Vita: texture %ux%u -> %ux%u (total %d MB)\n", w0, h0, tex->width, tex->height, total_kb / 1024);
    }
#endif
    if (!gltf_tint_is_white(g_gltf_tint)) {
        /* table: 8-bit sRGB color -> sRGB after multiplying in linear by the channel factor */
        uint8_t lut[3][256];
        for (int c = 0; c < 3; c++)
            for (int v = 0; v < 256; v++) {
                float o = lin_to_srgb(srgb_to_lin(v / 255.0f) * g_gltf_tint[c]);
                lut[c][v] = (uint8_t)(o < 0.0f ? 0 : (o > 1.0f ? 255 : o * 255.0f + 0.5f));
            }
        for (size_t i = 0; i + 3 < tex->data_size; i += 4) {
            tex->data[i]     = lut[0][tex->data[i]];
            tex->data[i + 1] = lut[1][tex->data[i + 1]];
            tex->data[i + 2] = lut[2][tex->data[i + 2]];
            float a = tex->data[i + 3] * g_gltf_tint[3];
            tex->data[i + 3] = (uint8_t)(a > 255.0f ? 255 : a + 0.5f);
        }
    }
    g3d_texture_defer_upload(tex);   /* uploaded by g3d_texture_flush_pending() */
    return tex;
}

/* Pick the albedo texture from a material, trying the common slots so models
   that don't use the standard PBR base-colour slot still get textured. */
static cgltf_texture *pick_albedo_texture(cgltf_material *mat) {
    if (!mat)
        return NULL;
    if (mat->has_pbr_metallic_roughness &&
        mat->pbr_metallic_roughness.base_color_texture.texture)
        return mat->pbr_metallic_roughness.base_color_texture.texture;
    if (mat->has_pbr_specular_glossiness &&
        mat->pbr_specular_glossiness.diffuse_texture.texture)
        return mat->pbr_specular_glossiness.diffuse_texture.texture;
    if (mat->emissive_texture.texture)
        return mat->emissive_texture.texture;
    return NULL;
}

/* Load one texture FILE: DDS (block-compressed, GPU-native) or anything
   SDL2_image can decode (PNG/JPG/...). Returns NULL if the file is missing or
   its format is unsupported. */
static G3DTexture *load_file_texture(const char *path) {
    size_t fsz = 0;
    void *fdata = SDL_LoadFile(path, &fsz);
    if (fdata) {
        G3DTexture *tex = NULL;
        if (fsz >= 4 && memcmp(fdata, "DDS ", 4) == 0)
            tex = load_dds_from_memory((const uint8_t *)fdata, fsz);
        SDL_free(fdata);
        if (tex) return tex;
    }
    SDL_Surface *surf = IMG_Load(path);
    if (!surf) return NULL;
    G3DTexture *tex = texture_from_surface(surf);
    SDL_FreeSurface(surf);
    return tex;
}

/* Load a cgltf image to a G3DTexture, handling DDS (block-compressed, GPU-native)
   and everything SDL2_image can decode (PNG/JPG/...), embedded or external. */
static G3DTexture *load_image_texture_uncached(cgltf_image *img, const char *gltf_path);

/* Texture cache for glTF images: the same model is often loaded several times
   (scatter, scenes), and each load used to decode and upload every texture again.
   Textures are never freed by g3d_gltf_free, so sharing them is safe. Only
   successful loads are cached. Key: the image source (embedded: file + byte
   offset/size; external: file + uri). */
#define GLTF_TEX_CACHE_MAX 512
typedef struct { char key[1024]; G3DTexture *tex; } GltfTexCacheEntry;
static GltfTexCacheEntry g_gltf_tex_cache[GLTF_TEX_CACHE_MAX];
static int g_gltf_tex_cache_count = 0;

static G3DTexture *load_image_texture(cgltf_image *img, const char *gltf_path) {
    if (!img) return NULL;
    char key[1024];
    if (img->buffer_view) {
        cgltf_buffer_view *bv = img->buffer_view;
        /* no %zu: the PS Vita printf does not understand it (it wrote "zu") and every image of a .glb got the same key */
        snprintf(key, sizeof(key), "E|%s|%lu|%lu|%.3f,%.3f,%.3f,%.3f", gltf_path ? gltf_path : "", (unsigned long)bv->offset, (unsigned long)bv->size,
                 g_gltf_tint[0], g_gltf_tint[1], g_gltf_tint[2], g_gltf_tint[3]);
    } else if (img->uri && strncmp(img->uri, "data:", 5) != 0) {
        snprintf(key, sizeof(key), "F|%s|%s|%.3f,%.3f,%.3f,%.3f", gltf_path ? gltf_path : "", img->uri,
                 g_gltf_tint[0], g_gltf_tint[1], g_gltf_tint[2], g_gltf_tint[3]);
    } else {
        return load_image_texture_uncached(img, gltf_path);
    }
    for (int i = 0; i < g_gltf_tex_cache_count; i++)
        if (strcmp(g_gltf_tex_cache[i].key, key) == 0) return g_gltf_tex_cache[i].tex;
    G3DTexture *tex = load_image_texture_uncached(img, gltf_path);
    if (tex && g_gltf_tex_cache_count < GLTF_TEX_CACHE_MAX) {
        snprintf(g_gltf_tex_cache[g_gltf_tex_cache_count].key, sizeof(g_gltf_tex_cache[0].key), "%s", key);
        g_gltf_tex_cache[g_gltf_tex_cache_count].tex = tex;
        g_gltf_tex_cache_count++;
    }
    return tex;
}

static G3DTexture *load_image_texture_uncached(cgltf_image *img, const char *gltf_path) {
    if (!img) return NULL;

    /* Embedded in the .glb buffer: we have the raw bytes directly. */
    if (img->buffer_view) {
        cgltf_buffer_view *bv = img->buffer_view;
        const uint8_t *bytes = (const uint8_t *)bv->buffer->data + bv->offset;
        if (bv->size >= 4 && memcmp(bytes, "DDS ", 4) == 0)
            return load_dds_from_memory(bytes, bv->size);
        SDL_RWops *rw = SDL_RWFromConstMem(bytes, (int)bv->size);
        if (!rw) return NULL;
        SDL_Surface *surf = IMG_Load_RW(rw, 1);
        if (!surf) return NULL;
        G3DTexture *tex = texture_from_surface(surf);
        SDL_FreeSurface(surf);
        return tex;
    }

    /* External file. */
    if (img->uri && strncmp(img->uri, "data:", 5) != 0) {
        char dir[512];
        strncpy(dir, gltf_path ? gltf_path : "", sizeof(dir) - 1);
        dir[sizeof(dir) - 1] = '\0';
        char *slash = strrchr(dir, '/');
        if (slash) slash[1] = '\0'; else dir[0] = '\0';
        char path[800];
        snprintf(path, sizeof(path), "%s%s", dir, img->uri);

        G3DTexture *tex = load_file_texture(path);
        if (tex) return tex;

        /* The URI file is missing or its format unsupported. Many exports
           (MSFT_texture_dds and friends) reference one extension but ship the
           sibling: e.g. cgltf hands us a .png that isn't on disk while the real
           texture next to it is a .dds (BC7/DXT, now supported). Try swapping
           .png/.jpg <-> .dds and load the sibling that actually exists. */
        size_t plen = strlen(path);
        if (plen > 4 && path[plen-4] == '.') {
            const char *ext = path + plen - 3;
            char alt[800];
            alt[0] = '\0';
            if (!strcasecmp(ext, "png") || !strcasecmp(ext, "jpg") || !strcasecmp(ext, "jpeg"))
                snprintf(alt, sizeof(alt), "%.*sdds", (int)(plen - 3), path);
            else if (!strcasecmp(ext, "dds"))
                snprintf(alt, sizeof(alt), "%.*spng", (int)(plen - 3), path);
            if (alt[0]) return load_file_texture(alt);
        }
        return NULL;
    }
    return NULL;
}

/* Detects the cel shading "outline shell": a slightly bigger copy of the model, in
   pure black, that must be drawn culling the front faces so it only shows at the
   edge. Drawn normally it hides the model. It is recognized by the material name
   (toon/outline/contour/cel) or by being pure black without a base color texture,
   which is the usual signature. If it detects too much, fix it with
   g3d_material_set_outline(). */
/* 1 = the material is WATER (name with "agua" or "water"): its surface must have no solid collision. A lake or an oasis is
   only the visible layer; the real ground is below (a tunnel under the water, a ford). Marked with value 2 in mesh_outline. */
static int gltf_is_water_material(cgltf_material *mat) {
    if (!mat || !mat->name) return 0;
    char low[128]; size_t n = 0;
    for (const char *c = mat->name; *c && n < sizeof(low) - 1; c++, n++)
        low[n] = (*c >= 'A' && *c <= 'Z') ? (char)(*c + 32) : *c;
    low[n] = 0;
    return strstr(low, "agua") != NULL || strstr(low, "water") != NULL;
}

static int gltf_is_outline_material(cgltf_material *mat) {
    if (!mat) return 0;

    if (mat->name) {
        char low[128]; size_t n = 0;
        for (const char *c = mat->name; *c && n < sizeof(low) - 1; c++, n++)
            low[n] = (*c >= 'A' && *c <= 'Z') ? (char)(*c + 32) : *c;
        low[n] = 0;
        if (strstr(low, "toon") || strstr(low, "outline") ||
            strstr(low, "contour") || strstr(low, "_cel"))
            return 1;
    }

    if (mat->has_pbr_metallic_roughness &&
        !mat->pbr_metallic_roughness.base_color_texture.texture) {
        const cgltf_float *c = mat->pbr_metallic_roughness.base_color_factor;
        if (c[0] <= 0.02f && c[1] <= 0.02f && c[2] <= 0.02f && c[3] >= 0.9f)
            return 1;   /* pure, opaque black, no texture */
    }
    return 0;
}

static G3DTexture *gltf_load_base_color(cgltf_material *mat,
                                        const char *gltf_path) {
    cgltf_texture *t = pick_albedo_texture(mat);
    /* material color (baseColorFactor): only counts if the texture is the base color one, not the fallback emissive */
    float f[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    int es_base = mat && mat->has_pbr_metallic_roughness;
    if (es_base)
        for (int k = 0; k < 4; k++) f[k] = mat->pbr_metallic_roughness.base_color_factor[k];
    if (!t || !t->image) {
        /* no texture but its own color: a single-color texture (cel shading outlines are left without it) */
        if (!es_base || gltf_tint_is_white(f) || gltf_is_outline_material(mat))
            return NULL;
        SDL_Surface *s1 = SDL_CreateRGBSurfaceWithFormat(0, 2, 2, 32, SDL_PIXELFORMAT_ABGR8888);
        if (!s1) return NULL;
        SDL_FillRect(s1, NULL, SDL_MapRGBA(s1->format, 255, 255, 255, 255));
        memcpy(g_gltf_tint, f, sizeof(f));
        G3DTexture *solid = texture_from_surface(s1);
        g_gltf_tint[0] = g_gltf_tint[1] = g_gltf_tint[2] = g_gltf_tint[3] = 1.0f;
        SDL_FreeSurface(s1);
        return solid;
    }
    if (mat->has_pbr_metallic_roughness && t == mat->pbr_metallic_roughness.base_color_texture.texture)
        memcpy(g_gltf_tint, f, sizeof(f));
    G3DTexture *tex = load_image_texture(t->image, gltf_path);
    g_gltf_tint[0] = g_gltf_tint[1] = g_gltf_tint[2] = g_gltf_tint[3] = 1.0f;
    if (!tex)
        g3d_log(G3D_LOG_WARN, "glTF base-colour texture could not be decoded\n");
    return tex;
}

/* Emissive light of the material: emissiveFactor x KHR_materials_emissive_strength (linear; the color texture modulates it in the shader) */
static int gltf_is_water_material(cgltf_material *mat);
/* Polished material (roughness < 0.35, not water: that one is separate): its roughness and metalness; otherwise matte (0) */
static void gltf_gloss(cgltf_material *mat, float out[2]) {
    out[0] = out[1] = 0.0f;
    if (!mat || !mat->has_pbr_metallic_roughness || gltf_is_water_material(mat)) return;
    float r = mat->pbr_metallic_roughness.roughness_factor;
    if (r >= 0.35f) return;
    out[0] = r < 0.02f ? 0.02f : r; out[1] = mat->pbr_metallic_roughness.metallic_factor;
}
static void gltf_emissive(const cgltf_material *mat, float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    if (!mat) return;
    float k = mat->has_emissive_strength ? mat->emissive_strength.emissive_strength : 1.0f;
    for (int i = 0; i < 3; i++) out[i] = mat->emissive_factor[i] * k;
}

/* Optional per-material filter when build_submesh is used with only_node: an animated piece with several materials is split
   into one submesh per material (each with its texture). Without this the whole piece used the texture of its FIRST primitive. */
static int g_node_mat_filter = 0;
static cgltf_material *g_node_mat = NULL;

/* Build one submesh from every triangle primitive that uses `target` material
   (target == NULL collects primitives with no material). If only_node != NULL
   the material filter is ignored and only that node's primitives are collected
   (used by the fracture loader: one submesh per node/chunk). Returns NULL if
   none. */
static G3DMesh *build_submesh(cgltf_data *data, cgltf_material *target,
                              cgltf_node *only_node,
                              const char *skip_node, int force_local) {
    uint32_t cap_v = 4096;   /* grows as needed (uint32 indices, no hard cap) */
    G3DVertex *verts = (G3DVertex *)malloc(cap_v * sizeof(G3DVertex));
    uint32_t *indices = NULL;
    uint32_t vcount = 0, icap = 0, icount = 0;
    int any = 0;
    /* Per-vertex skinning data (filled only for skinned primitives) */
    uint16_t *sj = (uint16_t *)calloc((size_t)cap_v * 4, sizeof(uint16_t));
    float *sw = (float *)calloc((size_t)cap_v * 4, sizeof(float));
    int has_skin = 0;

    for (cgltf_size ni = 0; ni < data->nodes_count; ni++) {
        cgltf_node *node = &data->nodes[ni];
        if (!node->mesh)
            continue;
        if (only_node && node != only_node)
            continue;
        /* Animated nodes are pulled out into their own local-space submeshes;
           exclude them here so the static baked geometry doesn't draw them too. */
        if (skip_node && skip_node[ni])
            continue;

        /* Skinned meshes: the raw vertex positions are already the bind pose
           (jointWorld * inverseBind = identity at bind), so do NOT apply the
           node transform. force_local keeps a node-animated submesh in its own
           local space (the renderer applies node_global each frame). Otherwise
           bake the node's world transform (static geometry). */
        float M[16];
        if (node->skin || force_local) {
            for (int k = 0; k < 16; k++) M[k] = 0.0f;
            M[0] = M[5] = M[10] = M[15] = 1.0f;
        } else {
            cgltf_node_transform_world(node, M); /* column-major 4x4 */
        }

        cgltf_mesh *mesh = node->mesh;
        for (cgltf_size pi = 0; pi < mesh->primitives_count; pi++) {
            cgltf_primitive *prim = &mesh->primitives[pi];
            if (prim->type != cgltf_primitive_type_triangles)
                continue;
            if (only_node) {
                if (g_node_mat_filter && prim->material != g_node_mat) continue;
            } else if (prim->material != target)
                continue;

            cgltf_accessor *a_pos = NULL, *a_nrm = NULL, *a_uv = NULL, *a_col = NULL;
            cgltf_accessor *a_joint = NULL, *a_weight = NULL;
            for (cgltf_size ai = 0; ai < prim->attributes_count; ai++) {
                cgltf_attribute *at = &prim->attributes[ai];
                if (at->type == cgltf_attribute_type_position) a_pos = at->data;
                else if (at->type == cgltf_attribute_type_normal) a_nrm = at->data;
                else if (at->type == cgltf_attribute_type_texcoord && !a_uv) a_uv = at->data;
                else if (at->type == cgltf_attribute_type_color && !a_col) a_col = at->data;
                else if (at->type == cgltf_attribute_type_joints && !a_joint) a_joint = at->data;
                else if (at->type == cgltf_attribute_type_weights && !a_weight) a_weight = at->data;
            }
            if (!a_pos)
                continue;
            (void)a_col;

            uint32_t base = vcount;
            uint32_t nv = (uint32_t)a_pos->count;
            if (base + nv > cap_v) {
                /* grow vertex / skin buffers (no hard cap -> detailed meshes) */
                while (cap_v < base + nv) cap_v *= 2;
                verts = (G3DVertex *)G3D_XREALLOC(verts, cap_v * sizeof(G3DVertex));
                sj = (uint16_t *)G3D_XREALLOC(sj, (size_t)cap_v * 4 * sizeof(uint16_t));
                sw = (float *)G3D_XREALLOC(sw, (size_t)cap_v * 4 * sizeof(float));
            }

            for (uint32_t i = 0; i < nv; i++) {
                G3DVertex *v = &verts[base + i];
                float p[3] = {0, 0, 0}, n[3] = {0, 1, 0}, uv[2] = {0, 0};
                cgltf_accessor_read_float(a_pos, i, p, 3);
                if (a_nrm) cgltf_accessor_read_float(a_nrm, i, n, 3);
                if (a_uv) cgltf_accessor_read_float(a_uv, i, uv, 2);
                /* Bake the node's world transform into the vertex. cgltf returns
                   M in COLUMN-major order, so x' = M[0]px+M[4]py+M[8]pz+M[12]. */
                v->position[0] = M[0]*p[0] + M[4]*p[1] + M[8]*p[2]  + M[12];
                v->position[1] = M[1]*p[0] + M[5]*p[1] + M[9]*p[2]  + M[13];
                v->position[2] = M[2]*p[0] + M[6]*p[1] + M[10]*p[2] + M[14];
                float nx = M[0]*n[0] + M[4]*n[1] + M[8]*n[2];
                float ny = M[1]*n[0] + M[5]*n[1] + M[9]*n[2];
                float nz = M[2]*n[0] + M[6]*n[1] + M[10]*n[2];
                float nl = sqrtf(nx*nx + ny*ny + nz*nz);
                if (nl < 1e-6f) nl = 1.0f;
                v->normal[0] = nx/nl; v->normal[1] = ny/nl; v->normal[2] = nz/nl;
                /* glTF samples textures with UV origin top-left and NO flip
                   (matches three.js flipY=false); our upload already matches. */
                v->texcoord[0] = uv[0]; v->texcoord[1] = uv[1];

                /* Skinning attributes (joint indices are skin-relative) */
                if (a_joint && a_weight) {
                    cgltf_uint ji[4] = {0, 0, 0, 0};
                    float wj[4] = {0, 0, 0, 0};
                    cgltf_accessor_read_uint(a_joint, i, ji, 4);
                    cgltf_accessor_read_float(a_weight, i, wj, 4);
                    uint16_t *dj = &sj[(base + i) * 4];
                    float *dw = &sw[(base + i) * 4];
                    for (int k = 0; k < 4; k++) {
                        dj[k] = (uint16_t)ji[k];
                        dw[k] = wj[k];
                    }
                    has_skin = 1;
                }
            }
            vcount += nv;

            uint32_t prim_ic = prim->indices ? (uint32_t)prim->indices->count : nv;
            if (icount + prim_ic > icap) {
                icap = (icount + prim_ic) * 2;
                indices = (uint32_t *)G3D_XREALLOC(indices, icap * sizeof(uint32_t));
            }
            for (uint32_t i = 0; i < prim_ic; i++) {
                uint32_t idx = prim->indices
                                   ? (uint32_t)cgltf_accessor_read_index(prim->indices, i)
                                   : i;
                indices[icount++] = base + idx;
            }
            any = 1;
        }
    }

    G3DMesh *mesh = NULL;
    if (any && vcount > 0 && icount > 0) {
        /* Created on the CPU only; uploaded after the whole model is recentered */
        mesh = g3d_mesh_create("glTFsub", verts, vcount, indices, icount);
        if (mesh && has_skin) {
            /* Keep the raw bind pose + per-vertex joints/weights for CPU skinning */
            mesh->skinned = 1;
            mesh->bind_pos = (float *)malloc((size_t)vcount * 3 * sizeof(float));
            mesh->bind_nrm = (float *)malloc((size_t)vcount * 3 * sizeof(float));
            mesh->vjoints = (uint16_t *)malloc((size_t)vcount * 4 * sizeof(uint16_t));
            mesh->vweights = (float *)malloc((size_t)vcount * 4 * sizeof(float));
            for (uint32_t v = 0; v < vcount; v++) {
                mesh->bind_pos[v * 3 + 0] = verts[v].position[0];
                mesh->bind_pos[v * 3 + 1] = verts[v].position[1];
                mesh->bind_pos[v * 3 + 2] = verts[v].position[2];
                mesh->bind_nrm[v * 3 + 0] = verts[v].normal[0];
                mesh->bind_nrm[v * 3 + 1] = verts[v].normal[1];
                mesh->bind_nrm[v * 3 + 2] = verts[v].normal[2];
            }
            memcpy(mesh->vjoints, sj, (size_t)vcount * 4 * sizeof(uint16_t));
            memcpy(mesh->vweights, sw, (size_t)vcount * 4 * sizeof(float));
        }
    }
    free(verts);
    free(indices);
    free(sj);
    free(sw);
    {   /* the submesh is named after its glTF material (G3D_MODEL_SET_MATERIAL_MAP looks it up by name) */
        cgltf_material *nm = g_node_mat_filter ? g_node_mat : target;
        if (mesh && nm && nm->name) { strncpy(mesh->name, nm->name, sizeof(mesh->name) - 1); mesh->name[sizeof(mesh->name) - 1] = 0; }
    }
    return mesh;
}

/* ============================================================================
   SPATIAL CHUNKING

   Submeshes are grouped by MATERIAL, which merges every node sharing it: one
   submesh ends up holding that material's geometry scattered across the whole
   map, so its AABB spans the map and no culling can ever reject it (measured on
   Bistro: average submesh AABB = 21% of the map, 40 of them > 50%).

   Splitting those by an XZ grid of triangle centroids gives each submesh
   spatial locality, which is what makes frustum (and later occlusion) culling
   and distance LOD actually mean something. Small, already-local submeshes are
   left alone so props don't get shredded into extra draw calls.
   ============================================================================
 */

/* Chunk cell size: -1 = auto (map-scale models only), 0 = off, >0 = explicit.
   Auto by default. Measured with TEST_FLYBENCH over a full pass through Bistro,
   in a real window (average FPS of the whole route):

     chunking  occlusion   FPS
     off       off         731.7
     off       ON          736.2   (+0.6%  - occlusion has nothing to reject)
     auto      off         710.1   (-3%    - the extra draws, no payoff alone)
     auto      ON          794.7   (+11.9% over its own baseline, +8.6% overall)

   Chunking barely pays on its own, but it is what lets occlusion culling work
   at all: unchunked, a submesh's AABB spans the map, so something in it is
   always visible and the test can never reject it (+0.6%). Chunked, the same
   test is worth +11.9%. The pair is the win, neither half alone. */
static float g_gltf_chunk_cell = -1.0f;
void g3d_gltf_set_chunking(float cell) { g_gltf_chunk_cell = cell; }

/* Build a mesh that TAKES OWNERSHIP of the buffers: no extra copy, and no
   per-chunk log line (a map can produce thousands). */
static void mesh_own_buffers(G3DMesh *m, const char *name, G3DVertex *v,
                             uint32_t vc, uint32_t *idx, uint32_t ic) {
    memset(m, 0, sizeof(*m));
    m->id = 1;
    strncpy(m->name, name, sizeof(m->name) - 1);
    m->vertices = v;
    m->vertex_count = vc;
    m->indices = idx;
    m->index_count = ic;
    m->material_id = -1;
    m->anim_node = -1;
    g3d_mesh_calculate_bounds(m);
}

/* Split src into an XZ grid of `cell`-sized chunks by triangle centroid,
   appending each non-empty cell to the list (all sharing src's texture).
   Returns the number of chunks appended, or 0 if it wasn't worth splitting. */
static int split_into_chunks(const G3DMesh *src, void *tex, float cell,
                             G3DMesh **list, void ***tlist, int *count, int *cap) {
    uint32_t ntri = src->index_count / 3;
    if (ntri == 0 || cell <= 0.0f)
        return 0;

    float minx = src->aabb_min[0], minz = src->aabb_min[2];
    float ex = src->aabb_max[0] - minx, ez = src->aabb_max[2] - minz;
    int gx = (int)ceilf(ex / cell), gz = (int)ceilf(ez / cell);
    if (gx < 1) gx = 1;
    if (gz < 1) gz = 1;
    if (gx * gz <= 1)
        return 0;                       /* already fits one cell */
    if ((long)gx * gz > 8192)           /* pathological: don't explode */
        return 0;
    int ncells = gx * gz;

    /* Bucket triangles by cell with a counting sort. */
    int *tricell = (int *)malloc((size_t)ntri * sizeof(int));
    int *cnt = (int *)calloc((size_t)ncells + 1, sizeof(int));
    if (!tricell || !cnt) { free(tricell); free(cnt); return 0; }
    for (uint32_t t = 0; t < ntri; t++) {
        const float *p0 = src->vertices[src->indices[t*3+0]].position;
        const float *p1 = src->vertices[src->indices[t*3+1]].position;
        const float *p2 = src->vertices[src->indices[t*3+2]].position;
        float cx = (p0[0] + p1[0] + p2[0]) / 3.0f;
        float cz = (p0[2] + p1[2] + p2[2]) / 3.0f;
        int ix = (int)((cx - minx) / cell); if (ix < 0) ix = 0; if (ix >= gx) ix = gx - 1;
        int iz = (int)((cz - minz) / cell); if (iz < 0) iz = 0; if (iz >= gz) iz = gz - 1;
        int c = iz * gx + ix;
        tricell[t] = c;
        cnt[c]++;
    }
    int used = 0;
    for (int c = 0; c < ncells; c++) if (cnt[c]) used++;
    if (used <= 1) { free(tricell); free(cnt); return 0; }   /* all in one cell */

    int *off = (int *)malloc(((size_t)ncells + 1) * sizeof(int));
    if (!off) { free(tricell); free(cnt); return 0; }
    off[0] = 0;
    for (int c = 0; c < ncells; c++) off[c+1] = off[c] + cnt[c];
    int *cur = (int *)malloc((size_t)ncells * sizeof(int));
    uint32_t *order = (uint32_t *)malloc((size_t)ntri * sizeof(uint32_t));
    if (!cur || !order) { free(tricell); free(cnt); free(off); free(cur); free(order); return 0; }
    memcpy(cur, off, (size_t)ncells * sizeof(int));
    for (uint32_t t = 0; t < ntri; t++) order[cur[tricell[t]]++] = t;

    /* Per-cell vertex remap, stamped so it doesn't need clearing per cell. */
    uint32_t *remap = (uint32_t *)malloc((size_t)src->vertex_count * sizeof(uint32_t));
    int *stamp = (int *)calloc((size_t)src->vertex_count, sizeof(int));
    if (!remap || !stamp) { free(tricell); free(cnt); free(off); free(cur); free(order); free(remap); free(stamp); return 0; }

    int made = 0;
    for (int c = 0; c < ncells; c++) {
        int n = cnt[c];
        if (!n) continue;
        G3DVertex *cv = (G3DVertex *)malloc((size_t)n * 3 * sizeof(G3DVertex));
        uint32_t *ci = (uint32_t *)malloc((size_t)n * 3 * sizeof(uint32_t));
        if (!cv || !ci) { free(cv); free(ci); break; }
        uint32_t vc = 0, ic = 0;
        int gen = c + 1;
        for (int k = off[c]; k < off[c] + n; k++) {
            uint32_t t = order[k];
            for (int e = 0; e < 3; e++) {
                uint32_t vi = src->indices[t*3+e];
                if (stamp[vi] != gen) {
                    stamp[vi] = gen;
                    remap[vi] = vc;
                    cv[vc++] = src->vertices[vi];
                }
                ci[ic++] = remap[vi];
            }
        }
        cv = (G3DVertex *)G3D_XREALLOC(cv, (size_t)vc * sizeof(G3DVertex));
        if (*count >= *cap) {
            *cap = *cap ? *cap * 2 : 64;
            *list = (G3DMesh *)G3D_XREALLOC(*list, (size_t)*cap * sizeof(G3DMesh));
            *tlist = (void **)G3D_XREALLOC(*tlist, (size_t)*cap * sizeof(void *));
        }
        mesh_own_buffers(&(*list)[*count], src->name, cv, vc, ci, ic);   /* keeps the material name */
        memcpy((*list)[*count].emissive, src->emissive, sizeof(src->emissive));
        memcpy((*list)[*count].gloss, src->gloss, sizeof(src->gloss));
        (*tlist)[*count] = tex;      /* chunks share the material's texture */
        (*count)++;
        made++;
    }

    free(tricell); free(cnt); free(off); free(cur); free(order); free(remap); free(stamp);
    return made;
}

/* Chunk every oversized submesh. Replaces the arrays with the new (larger) set.
   cell <= 0 disables. */
static void chunk_model(G3DMesh **pmeshes, void ***ptex, int *psub, float cell, unsigned char **poutline) {
    G3DMesh *src = *pmeshes;
    void **stex = *ptex;
    int n = *psub;
    /* origin of each chunk: which original submesh it comes from (to spread the outline flag, which is per submesh) */
    int *origin = NULL; int origin_cap = 0;

    G3DMesh *list = NULL; void **tlist = NULL;
    int count = 0, cap = 0;
    int split_count = 0;

    for (int s = 0; s < n; s++) {
        int made = 0;
        int count_before = count;
        if (cell > 0.0f) {
            float dx = src[s].aabb_max[0] - src[s].aabb_min[0];
            float dz = src[s].aabb_max[2] - src[s].aabb_min[2];
            /* Only bother when it actually spans more than a cell or so. */
            if (dx > cell * 1.5f || dz > cell * 1.5f)
                made = split_into_chunks(&src[s], stex[s], cell, &list, &tlist, &count, &cap);
        }
        if (made) {
            split_count++;
            free(src[s].vertices);      /* replaced by its chunks */
            free(src[s].indices);
        } else {
            if (count >= cap) {
                cap = cap ? cap * 2 : 64;
                list = (G3DMesh *)G3D_XREALLOC(list, (size_t)cap * sizeof(G3DMesh));
                tlist = (void **)G3D_XREALLOC(tlist, (size_t)cap * sizeof(void *));
            }
            list[count] = src[s];       /* keep as-is (takes ownership) */
            tlist[count] = stex[s];
            count++;
        }
        if (origin_cap < count) {
            origin_cap = count * 2 + 16;
            origin = (int *)G3D_XREALLOC(origin, (size_t)origin_cap * sizeof(int));
        }
        for (int q = count_before; q < count; q++) origin[q] = s;
    }

    /* The outline flag is per submesh: after chunking there are more submeshes than materials, so it is rebuilt in the
       same order. Without this g3d_model_spawn read past the end of the array and marked random chunks as outline
       (drawn with the front faces culled: invisible from outside, holes in the map). */
    if (poutline && *poutline) {
        unsigned char *old_out = *poutline;
        unsigned char *new_out = (unsigned char *)calloc((size_t)count + 1, 1);
        if (new_out) {
            for (int q = 0; q < count; q++) new_out[q] = old_out[origin[q]];
            free(old_out);
            *poutline = new_out;
        }
    }
    free(origin);

    free(src);
    free(stex);
    *pmeshes = list;
    *ptex = tlist;
    *psub = count;
    if (split_count)
        g3d_log(G3D_LOG_DEBUG, "spatial chunking: %d/%d submeshes split (cell %.1f) -> %d submeshes\n",
               split_count, n, cell, count);
}

/* Center the model on X/Z, rest it on Y=0 (feet at origin) and (re)upload all
   submeshes. Shared by load and orient. If out_off != NULL it receives the
   applied offset (used by skinned models, whose bind_pos stays un-offset). */
/* When 0, loaded models keep their ORIGINAL vertex coordinates instead of being
   re-centered on X/Z and dropped to Y=0. Streamed world/map sectors need this:
   their geometry is baked at absolute world positions, so re-centering each
   sector to the origin would pile every sector on top of each other. */
static double g3d_prof_now(void);
#include <time.h>
static double g3d_prof_now(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}
static int g_gltf_recenter = 1;
void g3d_gltf_set_recenter(int on) { g_gltf_recenter = on ? 1 : 0; }

static void model_recenter_upload_off(G3DMesh *meshes, int sub, float *out_off) {
    if (sub <= 0)
        return;
    Uint32 r0 = SDL_GetTicks();
    /* Recompute bounds first (vertices may have just been rotated by orient) */
    for (int s = 0; s < sub; s++)
        g3d_mesh_calculate_bounds(&meshes[s]);
    g3d_log(G3D_LOG_DEBUG, "TIMING recenter.bounds1=%ums\n", (unsigned)(SDL_GetTicks() - r0));
    float mn[3], mx[3];
    for (int k = 0; k < 3; k++) { mn[k] = meshes[0].aabb_min[k]; mx[k] = meshes[0].aabb_max[k]; }
    for (int s = 1; s < sub; s++) {
        for (int k = 0; k < 3; k++) {
            if (meshes[s].aabb_min[k] < mn[k]) mn[k] = meshes[s].aabb_min[k];
            if (meshes[s].aabb_max[k] > mx[k]) mx[k] = meshes[s].aabb_max[k];
        }
    }
    float off[3] = { -0.5f * (mn[0] + mx[0]), -mn[1], -0.5f * (mn[2] + mx[2]) };
    if (!g_gltf_recenter) { off[0] = off[1] = off[2] = 0.0f; }   /* keep absolute coords (sectors) */
    g3d_log(G3D_LOG_DEBUG, "TIMING recenter.bounds_and_range=%ums\n", (unsigned)(SDL_GetTicks() - r0));
    double pt_add = 0, pt_bnd = 0, pt_up = 0; uint64_t pt_verts = 0;
    for (int s = 0; s < sub; s++) {
        G3DMesh *m = &meshes[s];
        double q0 = g3d_prof_now();
        for (uint32_t v = 0; v < m->vertex_count; v++) {
            m->vertices[v].position[0] += off[0];
            m->vertices[v].position[1] += off[1];
            m->vertices[v].position[2] += off[2];
        }
        double q1 = g3d_prof_now();
        g3d_mesh_calculate_bounds(m);
        double q2 = g3d_prof_now();
#ifdef __vita__
        /* kilometer-sized map: its chunks are uploaded by sectors, as you get close (libmod_3d_mesh.c) */
        if (!m->gpu_uploaded && !m->skinned && (mx[0] - mn[0]) * (mx[0] - mn[0]) + (mx[2] - mn[2]) * (mx[2] - mn[2]) > 1000.0f * 1000.0f) {
            m->sector = 1;
        } else
#endif
        if (m->gpu_uploaded)
            g3d_mesh_update_gpu(m);   /* orient(): re-upload edited vertices */
        else
            g3d_mesh_upload_gpu(m);
        double q3 = g3d_prof_now();
        pt_add += q1 - q0; pt_bnd += q2 - q1; pt_up += q3 - q2; pt_verts += m->vertex_count;
    }
    g3d_log(G3D_LOG_DEBUG, "PROF recenter: %d meshes %llu verts: add=%.1fms bounds=%.1fms upload=%.1fms\n",
           sub, (unsigned long long)pt_verts, pt_add, pt_bnd, pt_up);
    g3d_log(G3D_LOG_DEBUG, "TIMING recenter.offset_and_upload=%ums\n", (unsigned)(SDL_GetTicks() - r0));
    if (out_off) { out_off[0] = off[0]; out_off[1] = off[1]; out_off[2] = off[2]; }
}

static void model_recenter_upload(G3DMesh *meshes, int sub) {
    model_recenter_upload_off(meshes, sub, NULL);
}

/* Bake an orientation correction (Euler radians) into a model's vertices, then
   re-ground it. Lets a script fix models whose authored bind pose is tilted,
   keeping them standing on the floor and spinnable in place. */
void g3d_model_orient(G3DModel *model, float rx, float ry, float rz) {
    if (!model || model->mesh_count == 0)
        return;
    Mat4 R = mat4_trs(vec3_make(0, 0, 0), quat_from_euler(rx, ry, rz),
                      vec3_make(1, 1, 1));
    for (uint32_t s = 0; s < model->mesh_count; s++) {
        G3DMesh *m = &model->meshes[s];
        for (uint32_t v = 0; v < m->vertex_count; v++) {
            float *p = m->vertices[v].position;
            float *n = m->vertices[v].normal;
            float x = p[0], y = p[1], z = p[2];
            p[0] = R.m[0]*x + R.m[4]*y + R.m[8]*z + R.m[12];
            p[1] = R.m[1]*x + R.m[5]*y + R.m[9]*z + R.m[13];
            p[2] = R.m[2]*x + R.m[6]*y + R.m[10]*z + R.m[14];
            float nx = n[0], ny = n[1], nz = n[2];
            n[0] = R.m[0]*nx + R.m[4]*ny + R.m[8]*nz;
            n[1] = R.m[1]*nx + R.m[5]*ny + R.m[9]*nz;
            n[2] = R.m[2]*nx + R.m[6]*ny + R.m[10]*nz;
        }
    }
    model_recenter_upload(model->meshes, (int)model->mesh_count);
}

/* Decompose a column-major TRS matrix into translation/rotation/scale. */
static void decompose_matrix(const float *m, Vec3 *t, Quat *r, Vec3 *s) {
    t->x = m[12]; t->y = m[13]; t->z = m[14];
    float sx = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
    float sy = sqrtf(m[4]*m[4] + m[5]*m[5] + m[6]*m[6]);
    float sz = sqrtf(m[8]*m[8] + m[9]*m[9] + m[10]*m[10]);
    s->x = sx; s->y = sy; s->z = sz;
    Mat4 R = mat4_identity();
    if (sx > 1e-8f) { R.m[0]=m[0]/sx; R.m[1]=m[1]/sx; R.m[2]=m[2]/sx; }
    if (sy > 1e-8f) { R.m[4]=m[4]/sy; R.m[5]=m[5]/sy; R.m[6]=m[6]/sy; }
    if (sz > 1e-8f) { R.m[8]=m[8]/sz; R.m[9]=m[9]/sz; R.m[10]=m[10]/sz; }
    *r = mat4_get_rotation(R);
}

/* Empty nodes marked as fire (torches, bonfires): their world positions are stored so G3D_MODEL_SPAWN lights a fire
   with a light there. No mesh: the modeler puts an "empty" where the flame goes. */
static int gltf_name_is_fire(const char *n) {
    static const char *k[] = { "fuego", "fire", "flame", "hoguera", "fogata", NULL };
    if (!n) return 0;
    char low[128]; size_t i = 0;
    for (; n[i] && i < sizeof(low) - 1; i++) low[i] = (char)tolower((unsigned char)n[i]);
    low[i] = 0;
    for (int j = 0; k[j]; j++) if (strstr(low, k[j])) return 1;
    return 0;
}
static void gltf_fire_points(cgltf_data *data, G3DModel *model, const float off[3]) {
    int n = 0;
    for (cgltf_size i = 0; i < data->nodes_count; i++)
        if (!data->nodes[i].mesh && gltf_name_is_fire(data->nodes[i].name)) n++;
    if (!n) return;
    model->fire_pts = (float *)malloc((size_t)n * 4 * sizeof(float));
    if (!model->fire_pts) return;
    for (cgltf_size i = 0; i < data->nodes_count; i++) {
        cgltf_node *nd = &data->nodes[i];
        if (nd->mesh || !gltf_name_is_fire(nd->name)) continue;
        float M[16]; cgltf_node_transform_world(nd, M);
        float *p = model->fire_pts + model->fire_n * 4;
        p[0] = M[12] + off[0]; p[1] = M[13] + off[1]; p[2] = M[14] + off[2];
        float sc = sqrtf(M[0]*M[0] + M[1]*M[1] + M[2]*M[2]);   /* scale of the empty = size: 1 = torch, 3 = bonfire */
        p[3] = 0.75f * (sc > 0.01f ? sc : 1.0f);
        model->fire_n++;
    }
    g3d_log(G3D_LOG_INFO, "glTF: %d fires marked in the model\n", model->fire_n);
}

/* Read the node hierarchy, the first skin's joints/inverse-binds and all the
   animations into the model. Must run while cgltf `data` (and its buffers) are
   still alive. Returns 1 if the model is skinned. */
static int build_skeleton(cgltf_data *data, G3DModel *model) {
    /* Load the node hierarchy + animations whenever the model has nodes and
       animations, even with NO skin: a Bistro-style scene animates plain nodes
       (awnings, fans, a basket) via TRS channels, no bones involved. */
    if (data->nodes_count == 0 ||
        (data->skins_count == 0 && data->animations_count == 0))
        return 0;

    int nc = (int)data->nodes_count;
    model->node_count = nc;
    model->node_parent = (int *)malloc(nc * sizeof(int));
    model->node_base_t = (Vec3 *)malloc(nc * sizeof(Vec3));
    model->node_base_r = (Quat *)malloc(nc * sizeof(Quat));
    model->node_base_s = (Vec3 *)malloc(nc * sizeof(Vec3));
    model->node_cur_t = (Vec3 *)malloc(nc * sizeof(Vec3));
    model->node_cur_r = (Quat *)malloc(nc * sizeof(Quat));
    model->node_cur_s = (Vec3 *)malloc(nc * sizeof(Vec3));
    model->node_global = (Mat4 *)malloc(nc * sizeof(Mat4));
    model->node_name = (char **)calloc((size_t)nc, sizeof(char *));   /* for G3D_MODEL_NODE_FIND (weapons in hand, IK) */

    for (int i = 0; i < nc; i++) {
        cgltf_node *nd = &data->nodes[i];
        if (model->node_name && nd->name) model->node_name[i] = strdup(nd->name);
        model->node_parent[i] = nd->parent ? (int)(nd->parent - data->nodes) : -1;
        Vec3 t, s; Quat r;
        if (nd->has_matrix) {
            decompose_matrix(nd->matrix, &t, &r, &s);
        } else {
            t = vec3_make(nd->translation[0], nd->translation[1], nd->translation[2]);
            r = quat_make(nd->rotation[0], nd->rotation[1], nd->rotation[2], nd->rotation[3]);
            s = vec3_make(nd->scale[0], nd->scale[1], nd->scale[2]);
        }
        model->node_base_t[i] = t; model->node_cur_t[i] = t;
        model->node_base_r[i] = r; model->node_cur_r[i] = r;
        model->node_base_s[i] = s; model->node_cur_s[i] = s;
    }

    int skinned = (data->skins_count > 0);
    if (skinned) {
        cgltf_skin *skin = &data->skins[0];
        int jc = (int)skin->joints_count;
        model->joint_count = jc;
        model->joint_node = (int *)malloc(jc * sizeof(int));
        model->inverse_bind = (Mat4 *)malloc(jc * sizeof(Mat4));
        model->joint_matrix = (Mat4 *)malloc(jc * sizeof(Mat4));
        for (int j = 0; j < jc; j++) {
            model->joint_node[j] = (int)(skin->joints[j] - data->nodes);
            Mat4 ib = mat4_identity();
            if (skin->inverse_bind_matrices) {
                float f[16];
                cgltf_accessor_read_float(skin->inverse_bind_matrices, j, f, 16);
                for (int k = 0; k < 16; k++) ib.m[k] = f[k];
            }
            model->inverse_bind[j] = ib;
        }

        /* Topmost joint = the joint whose parent is not itself a joint. Used to
           strip root motion (keep the character animating in place). */
        char *is_joint = (char *)calloc(nc, 1);
        for (int j = 0; j < jc; j++) is_joint[model->joint_node[j]] = 1;
        model->root_node = -1;
        for (int j = 0; j < jc; j++) {
            int nd = model->joint_node[j];
            int p = model->node_parent[nd];
            if (p < 0 || !is_joint[p]) { model->root_node = nd; break; }
        }
        free(is_joint);
        model->lock_root = 1;   /* default: in-place preview */
    }

    int ac = (int)data->animations_count;
    model->animation_count = ac;
    model->animations = ac ? (G3DAnimation *)calloc(ac, sizeof(G3DAnimation)) : NULL;
    for (int a = 0; a < ac; a++) {
        cgltf_animation *ga = &data->animations[a];
        G3DAnimation *A = &model->animations[a];
        if (ga->name) strncpy(A->name, ga->name, sizeof(A->name) - 1);
        int cc = (int)ga->channels_count;
        A->channel_count = cc;
        A->channels = (G3DAnimChannel *)calloc(cc, sizeof(G3DAnimChannel));
        float dur = 0.0f;
        for (int c = 0; c < cc; c++) {
            cgltf_animation_channel *gc = &ga->channels[c];
            G3DAnimChannel *C = &A->channels[c];
            if (!gc->target_node ||
                gc->target_path == cgltf_animation_path_type_weights) {
                C->node = -1;
                continue;
            }
            C->node = (int)(gc->target_node - data->nodes);
            C->path = (gc->target_path == cgltf_animation_path_type_translation) ? 0
                    : (gc->target_path == cgltf_animation_path_type_rotation) ? 1 : 2;
            cgltf_animation_sampler *gs = gc->sampler;
            int cubic = (gs->interpolation == cgltf_interpolation_type_cubic_spline);
            C->interp = (gs->interpolation == cgltf_interpolation_type_step) ? 1 : 0;
            int kc = (int)gs->input->count;
            C->key_count = kc;
            C->times = (float *)malloc(kc * sizeof(float));
            for (int k = 0; k < kc; k++)
                cgltf_accessor_read_float(gs->input, k, &C->times[k], 1);
            int comps = (C->path == 1) ? 4 : 3;
            C->values = (float *)malloc((size_t)kc * comps * sizeof(float));
            for (int k = 0; k < kc; k++) {
                /* cubic spline stores [inTangent, value, outTangent] per key;
                   take the value and treat it as linear. */
                cgltf_size oi = cubic ? (cgltf_size)(k * 3 + 1) : (cgltf_size)k;
                cgltf_accessor_read_float(gs->output, oi, &C->values[k * comps], comps);
            }
            if (kc > 0 && C->times[kc - 1] > dur) dur = C->times[kc - 1];
        }
        A->duration = dur;
    }

    model->skinned = skinned;   /* 0 for node-only animation (no bones) */
    return 1;
}

/* Shared models for scene placement: a map repeats the same prop hundreds of
   times (MODEL / SCATTER lines), and each placement used to parse, decode and
   upload the whole file again. Placement only reads meshes and textures, and
   nothing on that path frees the model, so one load per path is enough. Do NOT
   use this for models that carry per-instance animation state. */
#define GLTF_SHARED_MAX 256
static struct { char path[512]; G3DModel *model; } g_gltf_shared[GLTF_SHARED_MAX];
static int g_gltf_shared_count = 0;

G3DModel *g3d_gltf_load_impl_timed(const char *filepath);
static void gltf_attach_auto_normals(G3DModel *model);
G3DModel *g3d_gltf_load(const char *filepath) {
    if (!filepath) return NULL;
    for (int i = 0; i < g_gltf_shared_count; i++)
        if (strcmp(g_gltf_shared[i].path, filepath) == 0) return g_gltf_shared[i].model;
    Uint32 t0 = SDL_GetTicks();
    G3DModel *m = g3d_gltf_load_impl_timed(filepath);
    g3d_log(G3D_LOG_DEBUG, "TIMING gltf %s total=%ums\n", filepath, (unsigned)(SDL_GetTicks() - t0));
    /* Automatic lights only for scenery: a model with a skeleton (character, kart) glows but does not light. Its LEDs, eyes or
       screens gave a dozen strong lights glued to the ground that travelled with it. Scenery with node animations
       (windmills, doors) keeps its street lamps. auto_n = -1 is "already computed, none". */
    if (m && m->joint_count > 0)
        for (uint32_t i = 0; i < m->mesh_count; i++) { m->meshes[i].auto_n = -1; m->meshes[i].auto_l = NULL; }
    /* Only static props are shared: an animated model keeps per-model playback
       state, so two instances would fight over it. Those load fresh each time. */
    if (m && m->animation_count == 0 && m->joint_count == 0 && g_gltf_shared_count < GLTF_SHARED_MAX) {
        snprintf(g_gltf_shared[g_gltf_shared_count].path, sizeof(g_gltf_shared[0].path), "%s", filepath);
        g_gltf_shared[g_gltf_shared_count].model = m;
        g_gltf_shared_count++;
    }
    return m;
}

/* Removes a model from the shared model cache and returns it (NULL if it was not there): the next load of that path
   reads the file again. Used by the editor with the previews, which rewrite the same .glb. */
G3DModel *g3d_gltf_unshare(const char *filepath) {
    if (!filepath) return NULL;
    for (int i = 0; i < g_gltf_shared_count; i++)
        if (strcmp(g_gltf_shared[i].path, filepath) == 0) {
            G3DModel *m = g_gltf_shared[i].model;
            g_gltf_shared[i] = g_gltf_shared[g_gltf_shared_count - 1];
            g_gltf_shared_count--;
            return m;
        }
    return NULL;
}

static Uint32 g_ph_last = 0;
static void gltf_ph_reset(void) { g_ph_last = SDL_GetTicks(); }
static void gltf_ph(const char *name) {
    Uint32 n = SDL_GetTicks();
    g3d_log(G3D_LOG_DEBUG, "TIMING gltf.%s=%ums\n", name, (unsigned)(n - g_ph_last));
    g_ph_last = n;
}

G3DModel *g3d_gltf_load_impl_timed(const char *filepath) {
    gltf_ph_reset();
    if (!filepath)
        return NULL;

    cgltf_options options;
    memset(&options, 0, sizeof(options));
    cgltf_data *data = NULL;

    if (cgltf_parse_file(&options, filepath, &data) != cgltf_result_success) {
        g3d_log(G3D_LOG_ERROR, "glTF parse failed: %s\n", filepath);
        return NULL;
    }
    gltf_ph("parse");
    if (cgltf_load_buffers(&options, data, filepath) != cgltf_result_success) {
        g3d_log(G3D_LOG_ERROR, "glTF buffer load failed: %s\n", filepath);
        cgltf_free(data);
        return NULL;
    }

    /* Mark the nodes an animation drives, then flag every mesh-carrying node in
       their SUBTREES: animating a node moves its whole hierarchy (glTF
       semantics), and the mesh often sits on a child (e.g. a basket whose
       animated parent is an empty). Each such node becomes its own local-space
       submesh (animated via its node_global, which composes the parent chain),
       so the static material-grouped build must skip them. */
    size_t ncnt = data->nodes_count ? data->nodes_count : 1;
    char *anim_root = (char *)calloc(ncnt, 1);
    char *anim_flag = (char *)calloc(ncnt, 1);
    int anim_node_meshes = 0;
    for (cgltf_size a = 0; a < data->animations_count; a++) {
        cgltf_animation *ga = &data->animations[a];
        for (cgltf_size c = 0; c < ga->channels_count; c++) {
            cgltf_node *tn = ga->channels[c].target_node;
            if (!tn) continue;
            cgltf_size ni = (cgltf_size)(tn - data->nodes);
            if (ni < data->nodes_count) anim_root[ni] = 1;
        }
    }
    for (cgltf_size ni = 0; ni < data->nodes_count; ni++) {
        if (!data->nodes[ni].mesh) continue;
        /* Is this node itself, or any ancestor, animation-driven? */
        int under = 0;
        for (cgltf_node *p = &data->nodes[ni]; p; p = p->parent) {
            if (anim_root[(cgltf_size)(p - data->nodes)]) { under = 1; break; }
        }
        if (under) { anim_flag[ni] = 1; anim_node_meshes += (int)data->nodes[ni].mesh->primitives_count; }   /* at most one piece per material */
    }
    free(anim_root);

    /* One submesh per material (+ one for material-less primitives) so each part
       keeps its own base-colour texture, plus room for one submesh per animated
       node. */
    int max_sub = (int)data->materials_count + 1 + anim_node_meshes;
    G3DMesh *meshes = (G3DMesh *)calloc(max_sub, sizeof(G3DMesh));
    void **textures = (void **)calloc(max_sub, sizeof(void *));
    unsigned char *outline = (unsigned char *)calloc(max_sub, 1);
    int sub = 0;

    gltf_ph("buffers");
    double pf_build = 0, pf_tex = 0;
    for (cgltf_size m = 0; m < data->materials_count; m++) {
        double z0 = g3d_prof_now();
        G3DMesh *sm = build_submesh(data, &data->materials[m], NULL, anim_flag, 0);
        pf_build += g3d_prof_now() - z0;
        if (!sm)
            continue;
        gltf_emissive(&data->materials[m], sm->emissive);
        gltf_gloss(&data->materials[m], sm->gloss);
        meshes[sub] = *sm;           /* copy mesh struct into the array */
        free(sm);
        z0 = g3d_prof_now();
        textures[sub] = gltf_load_base_color(&data->materials[m], filepath);
        pf_tex += g3d_prof_now() - z0;
        if (outline) outline[sub] = (unsigned char)(gltf_is_outline_material(&data->materials[m]) ? 1 : (gltf_is_water_material(&data->materials[m]) ? 2 : 0));
        sub++;
    }
    /* Primitives without a material */
    {
        G3DMesh *sm = build_submesh(data, NULL, NULL, anim_flag, 0);
        if (sm) {
            meshes[sub] = *sm;
            free(sm);
            textures[sub] = NULL;
            sub++;
        }
    }

    /* A model whose ONLY pieces hang from an animated node (a spinning box, a shell) has no fixed meshes: sub == 0 here, but
       the animated pieces are added further down. It is only an error if there are no animated pieces either. */
    if (sub == 0 && anim_node_meshes == 0) {
        g3d_log(G3D_LOG_ERROR, "glTF has no triangle geometry: %s\n", filepath);
        free(anim_flag); free(meshes); free(textures); cgltf_free(data);
        return NULL;
    }

    /* Split map-scale submeshes into spatial chunks so culling/LOD have
       something local to work with (see SPATIAL CHUNKING above). Runs before
       the recenter/upload so it only moves CPU buffers around. */
    {
        float mn[3], mx[3];
        for (int k = 0; k < 3; k++) { mn[k] = meshes[0].aabb_min[k]; mx[k] = meshes[0].aabb_max[k]; }
        for (int s = 1; s < sub; s++)
            for (int k = 0; k < 3; k++) {
                if (meshes[s].aabb_min[k] < mn[k]) mn[k] = meshes[s].aabb_min[k];
                if (meshes[s].aabb_max[k] > mx[k]) mx[k] = meshes[s].aabb_max[k];
            }
        float dx = mx[0] - mn[0], dz = mx[2] - mn[2];
        float diag = sqrtf(dx*dx + dz*dz);
        float cell = g_gltf_chunk_cell;
        /* Clamp: a cell far smaller than the map shatters it into thousands of
           submeshes. Each one spawns an entity, and the pools are finite - at 1
           unit on this 158-unit map that meant 9073 submeshes and the material
           pool running dry, leaving thousands of chunks rendering untextured.
           A 32x32 grid over the model is already far finer than culling needs. */
        if (cell > 0.0f && diag > 0.0f && cell < diag / 32.0f) {
            g3d_log(G3D_LOG_WARN, "chunk cell %.2f too small for a %.1f model: clamped to %.2f\n",
                   cell, diag, diag / 32.0f);
            cell = diag / 32.0f;
        }
        if (cell < 0.0f) {
            /* Auto: only map-scale models. A prop or a character must NOT be
               shredded into extra draw calls - splitting only pays off when the
               camera can be inside the model's extent.
               diag/6 measured on Bistro at street level: finer cells buy almost
               no extra triangle savings (-16% at diag/6 vs -20% at diag/12) but
               cost far more draw calls (341 vs 586). Coarse wins. */
            /* Threshold raised from 40 to 150: props this size (pirate_ship,
               medieval_house) were chunked into 6x6 pieces and each piece was
               uploaded separately, which dominated load time on PS5. */
            cell = (diag > 150.0f) ? (diag / 6.0f) : 0.0f;
#ifdef __vita__
            /* a kilometer-sized map (the story mode one): 128 m chunks, so fog and the camera can discard them */
            if (diag > 1000.0f) cell = (diag / 32.0f > 128.0f) ? diag / 32.0f : 128.0f;
#endif
        }
        if (cell > 0.0f) {
            chunk_model(&meshes, &textures, &sub, cell, &outline);
            /* The chunked arrays are sized exactly: make room for the animated
               node submeshes appended after the recenter. */
            if (anim_node_meshes > 0) {
                meshes = (G3DMesh *)G3D_XREALLOC(meshes, (size_t)(sub + anim_node_meshes) * sizeof(G3DMesh));
                textures = (void **)G3D_XREALLOC(textures, (size_t)(sub + anim_node_meshes) * sizeof(void *));
                if (outline) {
                    outline = (unsigned char *)G3D_XREALLOC(outline, (size_t)(sub + anim_node_meshes) + 1);
                    if (outline) memset(outline + sub, 0, (size_t)anim_node_meshes + 1);
                }
            }
        }
    }

    g3d_log(G3D_LOG_DEBUG, "PROF gltf %s: build_submesh=%.1fms base_color_textures=%.1fms\n", filepath, pf_build, pf_tex);
    gltf_ph("submeshes_and_chunk");
    /* Center on X/Z, rest on Y=0, upload. Capture the offset so skinned models
       (whose bind_pos stays un-offset) can re-apply it after skinning. */
    float off[3] = {0, 0, 0};
    model_recenter_upload_off(meshes, sub, off);

    gltf_ph("recenter_upload");
    /* Build one LOCAL-space submesh per animated node (after recenter so it is
       NOT baked/offset). Its AABB is stored in model space (rest node world +
       off) so frustum culling still works; the renderer applies node_global
       each frame. */
    for (cgltf_size ni = 0; ni < data->nodes_count; ni++) {
        if (!anim_flag[ni]) continue;
        cgltf_node *node = &data->nodes[ni];
        /* distinct materials of the primitives of this node (one submesh for each) */
        cgltf_material *mats_n[64]; int nm_n = 0;
        for (cgltf_size pi = 0; pi < node->mesh->primitives_count && nm_n < 64; pi++) {
            cgltf_material *pm = node->mesh->primitives[pi].material;
            int ya = 0;
            for (int q = 0; q < nm_n; q++) if (mats_n[q] == pm) { ya = 1; break; }
            if (!ya) mats_n[nm_n++] = pm;
        }
        for (int mi = 0; mi < nm_n; mi++) {
            g_node_mat_filter = 1; g_node_mat = mats_n[mi];
            G3DMesh *sm = build_submesh(data, NULL, node, NULL, 1);
            g_node_mat_filter = 0;
            if (!sm) continue;
        sm->anim_node = (int)ni;
        float M[16];
        cgltf_node_transform_world(node, M);   /* rest world transform */
        float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
        float *pp = (float *)malloc((size_t)sm->vertex_count * 3 * sizeof(float));   /* rest pose for the collision */
        for (uint32_t v = 0; v < sm->vertex_count; v++) {
            float *p = sm->vertices[v].position;
            float w[3] = {
                M[0]*p[0] + M[4]*p[1] + M[8]*p[2]  + M[12] + off[0],
                M[1]*p[0] + M[5]*p[1] + M[9]*p[2]  + M[13] + off[1],
                M[2]*p[0] + M[6]*p[1] + M[10]*p[2] + M[14] + off[2],
            };
            if (pp) { pp[v*3+0] = w[0]; pp[v*3+1] = w[1]; pp[v*3+2] = w[2]; }
            for (int k = 0; k < 3; k++) {
                if (w[k] < mn[k]) mn[k] = w[k];
                if (w[k] > mx[k]) mx[k] = w[k];
            }
        }
        for (int k = 0; k < 3; k++) { sm->aabb_min[k] = mn[k]; sm->aabb_max[k] = mx[k]; }
        sm->phys_pos = pp;
        gltf_emissive(mats_n[mi], sm->emissive);
        gltf_gloss(mats_n[mi], sm->gloss);
        g3d_mesh_upload_gpu(sm);
        meshes[sub] = *sm;
        free(sm);
        textures[sub] = mats_n[mi] ? gltf_load_base_color(mats_n[mi], filepath) : NULL;
        if (outline && gltf_is_water_material(mats_n[mi])) outline[sub] = 2;      /* animated water: no collision */
        sub++;
        }
    }
    free(anim_flag);

    G3DModel *model = (G3DModel *)calloc(1, sizeof(G3DModel));
    if (!model) { free(meshes); free(textures); cgltf_free(data); return NULL; }
    g3d_handle_add(G3D_HT_G3DModel, model);
    model->meshes = meshes;
    model->mesh_count = (uint32_t)sub;
    model->mesh_textures = textures;
    model->mesh_outline = outline;
    model->albedo_texture = textures[0];
    strncpy(model->filepath, filepath, sizeof(model->filepath) - 1);

    /* Skeleton + animations (while cgltf data is still alive) */
    gltf_ph("anim_nodes_pre_skeleton");
    if (build_skeleton(data, model)) {
        model->skin_offset[0] = off[0];
        model->skin_offset[1] = off[1];
        model->skin_offset[2] = off[2];
        /* Model with node animation but no skeleton (doors, blades...): node_global starts uninitialized and the renderer
           applies it to the animated pieces, which came out invisible until the first animation. The rest pose is computed. */
        if (!model->skinned)
            g3d_model_rest_pose(model);
    }

    g3d_log(G3D_LOG_INFO, "glTF loaded: %s (%d submeshes, images=%d materials=%d, h=%.2f, anims=%d, joints=%d)\n",
           filepath, sub, (int)data->images_count, (int)data->materials_count,
           meshes[0].aabb_max[1] - meshes[0].aabb_min[1],
           model->animation_count, model->joint_count);

    gltf_fire_points(data, model, off);

    gltf_ph("skeleton_and_nodes");
    gltf_attach_auto_normals(model);
    g3d_texture_flush_pending();   /* GL handles for every texture queued above */
    gltf_ph("texture_flush");
    cgltf_free(data);
    return model;
}

/* Automatic relief: each submesh with a color texture and no normal map gets the one generated from that texture
   (see g3d_texture_auto_normal). Outline and water submeshes (mesh_outline 1/2) stay smooth. Before the flush:
   the normal maps are uploaded in the same batch as the rest. */
static void gltf_attach_auto_normals(G3DModel *model) {
    if (!model || !model->mesh_textures || g3d_texture_auto_normal_get() <= 0.0f) return;
    if (!model->mesh_normal) model->mesh_normal = (void **)calloc(model->mesh_count, sizeof(void *));
    if (!model->mesh_normal) return;
    int made = 0;
    double t0 = g3d_prof_now();
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        if (model->mesh_normal[i] || !model->mesh_textures[i]) continue;
        if (model->mesh_outline && model->mesh_outline[i]) continue;
        model->mesh_normal[i] = g3d_texture_auto_normal((G3DTexture *)model->mesh_textures[i]);
        if (model->mesh_normal[i]) made++;
    }
    g3d_log(G3D_LOG_DEBUG, "automatic relief: %d of %u submeshes (%.1f ms)\n", made, model->mesh_count, g3d_prof_now() - t0);
}

/* Fracture loader: one submesh PER NODE (not per material), so a pre-fractured
   model whose chunks all share one material still comes in as N separate
   submeshes. Each submesh keeps its chunk's baked world position, so its AABB
   centre is the chunk centroid the physics uses. Static geometry only (no
   skeleton/animation). */
G3DModel *g3d_gltf_load_fractured(const char *filepath) {
    if (!filepath)
        return NULL;

    cgltf_options options;
    memset(&options, 0, sizeof(options));
    cgltf_data *data = NULL;

    if (cgltf_parse_file(&options, filepath, &data) != cgltf_result_success) {
        g3d_log(G3D_LOG_ERROR, "glTF parse failed: %s\n", filepath);
        return NULL;
    }
    if (cgltf_load_buffers(&options, data, filepath) != cgltf_result_success) {
        g3d_log(G3D_LOG_ERROR, "glTF buffer load failed: %s\n", filepath);
        cgltf_free(data);
        return NULL;
    }

    /* Cache one texture per material so shared-material chunks don't re-upload
       (and don't create duplicate GPU handles to free). */
    int mc = (int)data->materials_count;
    void **mat_tex = mc ? (void **)calloc(mc, sizeof(void *)) : NULL;
    for (int m = 0; m < mc; m++)
        mat_tex[m] = gltf_load_base_color(&data->materials[m], filepath);

    int max_sub = (int)data->nodes_count + 1;
    G3DMesh *meshes = (G3DMesh *)calloc(max_sub, sizeof(G3DMesh));
    void **textures = (void **)calloc(max_sub, sizeof(void *));
    unsigned char *outline = (unsigned char *)calloc(max_sub, 1);
    int sub = 0;

    for (cgltf_size ni = 0; ni < data->nodes_count; ni++) {
        cgltf_node *node = &data->nodes[ni];
        if (!node->mesh)
            continue;
        G3DMesh *sm = build_submesh(data, NULL, node, NULL, 0);
        if (!sm)
            continue;
        meshes[sub] = *sm;
        free(sm);
        /* Texture from this node's first primitive material (cached). */
        void *tex = NULL;
        for (cgltf_size pi = 0; pi < node->mesh->primitives_count; pi++) {
            cgltf_material *pm = node->mesh->primitives[pi].material;
            if (pm) { tex = mat_tex[(int)(pm - data->materials)]; break; }
        }
        textures[sub] = tex;
        sub++;
    }
    free(mat_tex);

    if (sub == 0) {
        g3d_log(G3D_LOG_ERROR, "glTF (fractured) has no triangle geometry: %s\n", filepath);
        free(meshes); free(textures); cgltf_free(data);
        return NULL;
    }

    /* Recenter the whole assembled model as one group (chunks keep their
       relative offsets, so each submesh AABB is the chunk's placement). */
    float off[3] = {0, 0, 0};
    model_recenter_upload_off(meshes, sub, off);

    G3DModel *model = (G3DModel *)calloc(1, sizeof(G3DModel));
    if (!model) { free(meshes); free(textures); cgltf_free(data); return NULL; }
    g3d_handle_add(G3D_HT_G3DModel, model);
    model->meshes = meshes;
    model->mesh_count = (uint32_t)sub;
    model->mesh_textures = textures;
    model->albedo_texture = textures[0];
    strncpy(model->filepath, filepath, sizeof(model->filepath) - 1);

    g3d_log(G3D_LOG_INFO, "glTF loaded (fractured): %s (%d chunks, materials=%d)\n",
           filepath, sub, mc);

    gltf_attach_auto_normals(model);
    g3d_texture_flush_pending();   /* GL handles for every texture queued above */
    cgltf_free(data);
    return model;
}


G3DModel *g3d_gltf_load_shared(const char *filepath) { return g3d_gltf_load(filepath); }

/* Frees a WHOLE model (meshes and textures), for consoles where not all the tracks fit at once. The scene that uses
   it and its collision must have been destroyed first, and there can be no other loaded copy of the same file (they
   share textures). */
void g3d_gltf_unload(G3DModel *model) {
    if (!model) return;
#ifdef __vita__
    {   extern void g3d_skin_terminar(void); g3d_skin_terminar(); }
#endif
    /* out of the shared model cache: otherwise the next load would return this already freed pointer */
    for (int i = g_gltf_shared_count - 1; i >= 0; i--)
        if (g_gltf_shared[i].model == model) g_gltf_shared[i] = g_gltf_shared[--g_gltf_shared_count];
    g3d_handle_del_meshes(model);
    for (uint32_t i = 0; i < model->mesh_count; i++) g3d_mesh_release(&model->meshes[i]);
    free(model->meshes); model->meshes = NULL; model->mesh_count = 0;
    char marca[300];
    snprintf(marca, sizeof(marca), "|%s|", model->filepath);
    int n = 0;
    for (int i = 0; i < g_gltf_tex_cache_count; i++) {
        if (model->filepath[0] && strstr(g_gltf_tex_cache[i].key, marca)) g3d_texture_free(g_gltf_tex_cache[i].tex);
        else { if (n != i) g_gltf_tex_cache[n] = g_gltf_tex_cache[i]; n++; }
    }
    g3d_log(G3D_LOG_DEBUG, "model freed: %s (%d textures)\n", model->filepath, g_gltf_tex_cache_count - n);
    g_gltf_tex_cache_count = n;
    free(model->mesh_textures); free(model->mesh_outline); free(model->mesh_normal); free(model->mesh_height);
    if (model->mesh_splat) {                         /* layer sets are shared: free each one once */
        for (uint32_t i = 0; i < model->mesh_count; i++) {
            void *sp = model->mesh_splat[i]; if (!sp) continue;
            for (uint32_t k = i; k < model->mesh_count; k++) if (model->mesh_splat[k] == sp) model->mesh_splat[k] = NULL;
            free(sp);
        }
        free(model->mesh_splat); model->mesh_splat = NULL;
    } free(model->mesh_parallax);
    free(model->mesh_world_uv); model->mesh_world_uv = NULL;
    free(model->mesh_notile); model->mesh_notile = NULL;
    free(model->mesh_metallic); free(model->mesh_roughness); free(model->submesh_water);
    g3d_gltf_free(model);
}

void g3d_gltf_free(G3DModel *model) {
    if (!model)
        return;
    g3d_handle_del(model);
#ifdef __vita__
    {   extern void g3d_skin_terminar(void); g3d_skin_terminar(); }
#endif
    if (model->spawn_lod) { g3d_mesh_free(model->spawn_lod); model->spawn_lod = NULL; }
    /* Animation channels */
    for (int a = 0; a < model->animation_count; a++) {
        G3DAnimation *A = &model->animations[a];
        for (int c = 0; c < A->channel_count; c++) {
            free(A->channels[c].times);
            free(A->channels[c].values);
        }
        free(A->channels);
    }
    free(model->animations);
    /* Skeleton */
    free(model->node_parent);
    free(model->node_base_t); free(model->node_base_r); free(model->node_base_s);
    free(model->node_cur_t); free(model->node_cur_r); free(model->node_cur_s);
    free(model->node_global);
    if (model->node_name) { for (int i = 0; i < model->node_count; i++) free(model->node_name[i]); free(model->node_name); }
    free(model->joint_node); free(model->inverse_bind); free(model->joint_matrix);
    g3d_handle_del_meshes(model);
    if (model->meshes)
        g3d_mesh_free(model->meshes);
    free(model);
}
