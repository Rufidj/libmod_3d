/* libmod_3d_rhi_gl.c - OpenGL backend of the RHI. Behaves exactly like the GL mesh.c used before. */
#include "libmod_3d_rhi.h"
#include <stdlib.h>

#include <stdio.h>
#include <string.h>
#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#else
#include "libmod_ray_vita_gl.h"
#endif

struct rhi_buffer { GLuint id; GLenum target; size_t size; rhi_usage usage; };
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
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
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#endif

struct rhi_texture { GLuint id; rhi_format format; uint32_t levels; int owned_by_target; int w, h; GLenum target; uint32_t layers; };
struct rhi_target { GLuint fbo, depth; rhi_texture *color, *depth_tex; uint32_t w, h; };
struct rhi_geometry { GLuint vao; rhi_index_type index_type; };

static GLenum gl_target(rhi_buffer_kind k) {
    switch (k) {
        case RHI_BUFFER_INDEX: return GL_ELEMENT_ARRAY_BUFFER;
#ifdef GL_UNIFORM_BUFFER
        case RHI_BUFFER_UNIFORM: return GL_UNIFORM_BUFFER;
#endif
#ifdef GL_SHADER_STORAGE_BUFFER
        case RHI_BUFFER_STORAGE: return GL_SHADER_STORAGE_BUFFER;
#endif
        default: return GL_ARRAY_BUFFER;
    }
}

/* Indices are loaded through GL_ELEMENT_ARRAY_BUFFER: WebGL does not allow binding as indices a buffer that has been
   on GL_ARRAY_BUFFER (they used to be loaded that way and in the browser no mesh was drawn). Binding it would change
   the EBO of the active VAO: it is loaded with VAO 0 and then the previous one is left. */
static GLint idx_begin(const rhi_buffer *b) {
    GLint vao = 0;
    if (b->target != GL_ELEMENT_ARRAY_BUFFER) return 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    if (vao) glBindVertexArray(0);
    return vao;
}
static void idx_end(const rhi_buffer *b, GLint vao) {
    if (b->target != GL_ELEMENT_ARRAY_BUFFER) return;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (vao) glBindVertexArray((GLuint)vao);
}

static rhi_buffer *gl_buffer_create(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data) {
    rhi_buffer *b = (rhi_buffer *)calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->target = gl_target(kind); b->size = size; b->usage = usage;
    glGenBuffers(1, &b->id);
    GLint vao = idx_begin(b);
    glBindBuffer(b->target, b->id);
    glBufferData(b->target, (GLsizeiptr)size, data, usage >= RHI_USAGE_DYNAMIC ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    idx_end(b, vao);
    return b;
}

static void gl_buffer_update(rhi_buffer *b, size_t offset, size_t size, const void *data) {
    GLenum t = b->target;
    GLint vao = idx_begin(b);
    glBindBuffer(t, b->id);
#ifdef __vita__
    /* in vitaGL, SubData on a buffer in use first copies all the old content: a whole new one is requested */
    if (offset == 0 && size == b->size) glBufferData(t, (GLsizeiptr)size, data, GL_DYNAMIC_DRAW);
    else
#endif
    glBufferSubData(t, (GLintptr)offset, (GLsizeiptr)size, data);
    if (t != GL_ELEMENT_ARRAY_BUFFER) glBindBuffer(t, 0);
    idx_end(b, vao);
}

static void gl_buffer_destroy(rhi_buffer *b) {
    if (b->id) glDeleteBuffers(1, &b->id);
    free(b);
}

static GLenum gl_attr_type(uint8_t t) {
    switch (t) { case RHI_ATTR_UBYTE: return GL_UNSIGNED_BYTE; case RHI_ATTR_USHORT: return GL_UNSIGNED_SHORT;
                 case RHI_ATTR_UINT: return GL_UNSIGNED_INT; default: return GL_FLOAT; }
}

static rhi_geometry *gl_geometry_create_multi(const rhi_vertex_layout *layouts, rhi_buffer *const *vbs, int n, rhi_buffer *ib, rhi_index_type it) {
    rhi_geometry *g = (rhi_geometry *)calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->index_type = it;
    glGenVertexArrays(1, &g->vao);
    glBindVertexArray(g->vao);
    for (int b = 0; b < n; b++) {
        const rhi_vertex_layout *l = &layouts[b];
        glBindBuffer(GL_ARRAY_BUFFER, vbs[b]->id);
        for (int i = 0; i < l->attr_count; i++) {
            const rhi_vertex_attr *a = &l->attrs[i];
            glEnableVertexAttribArray(a->location);
            glVertexAttribPointer(a->location, a->components, gl_attr_type(a->type), a->normalized ? GL_TRUE : GL_FALSE,
                                  (GLsizei)l->stride, (void *)(uintptr_t)a->offset);
#ifndef VITA
            if (l->per_instance) glVertexAttribDivisor(a->location, 1);
#endif
        }
    }
    if (ib) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib->id);
    glBindVertexArray(0);
    return g;
}

static rhi_geometry *gl_geometry_create(const rhi_vertex_layout *l, rhi_buffer *vb, rhi_buffer *ib, rhi_index_type it) {
    return gl_geometry_create_multi(l, &vb, 1, ib, it);
}

static void gl_buffer_respecify(rhi_buffer *b, size_t size, const void *data) {
    GLint vao = idx_begin(b);
    glBindBuffer(b->target, b->id);
    glBufferData(b->target, (GLsizeiptr)size, data, b->usage >= RHI_USAGE_DYNAMIC ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    idx_end(b, vao);
    b->size = size;
}

static void gl_geometry_destroy(rhi_geometry *g) {
    if (g->vao) glDeleteVertexArrays(1, &g->vao);
    free(g);
}

#ifndef GL_PATCHES
#define GL_PATCHES 0x000E
#endif
#ifndef GL_PATCH_VERTICES
#define GL_PATCH_VERTICES 0x8E72
#endif
static GLenum gl_topo(rhi_topology t) {
#ifndef VITA
    if (t == RHI_TOPO_PATCH3 || t == RHI_TOPO_PATCH4) {
        glPatchParameteri(GL_PATCH_VERTICES, t == RHI_TOPO_PATCH3 ? 3 : 4);
        return GL_PATCHES;
    }
#endif
    switch (t) { case RHI_TOPO_LINES: return GL_LINES; case RHI_TOPO_POINTS: return GL_POINTS;
                 case RHI_TOPO_TRIANGLE_STRIP: return GL_TRIANGLE_STRIP; default: return GL_TRIANGLES; }
}

static int glpq_draws;   /* draws (for G3D_GL_GPUPASS) */
static void gl_draw_indexed(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first) { glpq_draws++;
    const size_t isz = g->index_type == RHI_INDEX_U16 ? 2 : 4;
    glBindVertexArray(g->vao);
    glDrawElements(gl_topo(t), (GLsizei)n, g->index_type == RHI_INDEX_U16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
                   (const void *)(uintptr_t)(first * isz));
}

static void gl_draw_indexed_instanced(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first, uint32_t inst) { glpq_draws++;
    const size_t isz = g->index_type == RHI_INDEX_U16 ? 2 : 4;
    glBindVertexArray(g->vao);
#ifndef VITA
    glDrawElementsInstanced(gl_topo(t), (GLsizei)n, g->index_type == RHI_INDEX_U16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
                            (const void *)(uintptr_t)(first * isz), (GLsizei)inst);
#else
    (void)isz; (void)first; (void)inst; (void)n; (void)t;
#endif
}

static void gl_draw(rhi_geometry *g, rhi_topology t, uint32_t first, uint32_t n) { glpq_draws++;
    glBindVertexArray(g->vao);
    glDrawArrays(gl_topo(t), (GLint)first, (GLsizei)n);
}
static void gl_geometry_unbind(void) { glBindVertexArray(0); }

static GLenum gl_filter(rhi_filter f, rhi_mip_mode m, int is_min) {
    if (is_min && m == RHI_MIP_LINEAR) return f == RHI_FILTER_LINEAR ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
    return f == RHI_FILTER_LINEAR ? GL_LINEAR : GL_NEAREST;
}
/* Anisotropic filtering (x16 or whatever the GPU allows; G3D_ANISO=n): textures seen edge-on do not blur. */
#ifndef GL_TEXTURE_MAX_ANISOTROPY
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#endif
static void gl_aniso(GLenum T, rhi_filter f, rhi_mip_mode m) {
#if !defined(VITA) && !defined(__vita__) && !defined(__EMSCRIPTEN__)
    static float a = -1.0f;
    if (a < 0.0f) {
        float mx = 0.0f; glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &mx);
        while (glGetError() != GL_NO_ERROR) {}
        const char *e = getenv("G3D_ANISO"); a = e ? (float)atof(e) : 16.0f;
        if (a > mx) a = mx;
    }
    if (a > 1.0f && f == RHI_FILTER_LINEAR && m == RHI_MIP_LINEAR) glTexParameterf(T, GL_TEXTURE_MAX_ANISOTROPY, a);
#else
    (void)T; (void)f; (void)m;
#endif
}
static GLenum gl_wrap(rhi_wrap w) { return w == RHI_WRAP_CLAMP ? GL_CLAMP_TO_EDGE : w == RHI_WRAP_BORDER_WHITE ? GL_CLAMP_TO_BORDER : GL_REPEAT; }
static GLenum gl_compressed(rhi_format f) {
    switch (f) { case RHI_FMT_BC1: return GL_COMPRESSED_RGB_S3TC_DXT1_EXT; case RHI_FMT_BC2: return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
                 case RHI_FMT_BC3: return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT; case RHI_FMT_BC5: return GL_COMPRESSED_RG_RGTC2;
                 default: return GL_COMPRESSED_RGBA_BPTC_UNORM; }
}

#ifndef VITA
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_R32UI
#define GL_R32UI 0x8236
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_RGB16F
#define GL_RGB16F 0x881B
#endif
/* data format (float): internal, external and type of the uploaded pixels; 0 if it is not one */
static int gl_data_format(rhi_format f, GLenum *in, GLenum *ex) {
    switch (f) {
        case RHI_FMT_R16F:    *in = GL_R16F;    *ex = GL_RED;  return 1;
        case RHI_FMT_R32F:    *in = GL_R32F;    *ex = GL_RED;  return 1;
        case RHI_FMT_RG16F:   *in = GL_RG16F;   *ex = GL_RG;   return 1;
        case RHI_FMT_RGB16F:  *in = GL_RGB16F;  *ex = GL_RGB;  return 1;
        case RHI_FMT_RGBA16F: *in = GL_RGBA16F; *ex = GL_RGBA; return 1;
        case RHI_FMT_RGBA32F: *in = GL_RGBA32F; *ex = GL_RGBA; return 1;
        case RHI_FMT_R32UI:   *in = GL_R32UI;   *ex = GL_RED_INTEGER; return 1;
        case RHI_FMT_D32F:    *in = GL_DEPTH_COMPONENT; *ex = GL_DEPTH_COMPONENT; return 1;
        default: return 0;
    }
}
#endif

static rhi_texture *gl_texture_create(const rhi_texture_desc *d) {
    rhi_texture *t = (rhi_texture *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->format = d->format; t->levels = d->mip_levels; t->w = (int)d->width; t->h = (int)d->height;
    t->layers = d->layers;
    t->target = d->cube ? GL_TEXTURE_CUBE_MAP : d->layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    GLenum T = t->target;
    glGenTextures(1, &t->id);
    glBindTexture(T, t->id);
    glTexParameteri(T, GL_TEXTURE_WRAP_S, gl_wrap(d->sampler.wrap_u));
    glTexParameteri(T, GL_TEXTURE_WRAP_T, gl_wrap(d->sampler.wrap_v));
    if (d->cube) glTexParameteri(T, GL_TEXTURE_WRAP_R, gl_wrap(d->sampler.wrap_u));
    glTexParameteri(T, GL_TEXTURE_MIN_FILTER, gl_filter(d->sampler.min_filter, d->sampler.mip_mode, 1));
    glTexParameteri(T, GL_TEXTURE_MAG_FILTER, gl_filter(d->sampler.mag_filter, RHI_MIP_NONE, 0));
    gl_aniso(T, d->sampler.min_filter, d->sampler.mip_mode);
    if (d->mip_levels > 0) glTexParameteri(T, GL_TEXTURE_MAX_LEVEL, (GLint)d->mip_levels - 1);
#ifndef VITA
    if (d->sampler.wrap_u == RHI_WRAP_BORDER_WHITE || d->sampler.wrap_v == RHI_WRAP_BORDER_WHITE) {
        float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        glTexParameterfv(T, GL_TEXTURE_BORDER_COLOR, border);
    }
    GLenum in, ex;
    if (gl_data_format(d->format, &in, &ex)) {
        /* Allocates ALL the levels: asking for a mipmapped filter on a texture that only has level 0 leaves it incomplete,
           and an incomplete texture does not only sample oddly: glGetTexImage returns garbage, which looks like a
           broken compute. */
        uint32_t lv = d->mip_levels ? d->mip_levels : 1;
        uint32_t w = d->width, h = d->height;
        GLenum ty = d->format == RHI_FMT_R32UI ? GL_UNSIGNED_INT : GL_FLOAT;
        for (uint32_t l = 0; l < lv; l++) {
            if (d->cube) {
                for (int f = 0; f < 6; f++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, (GLint)l, (GLint)in, (GLsizei)w, (GLsizei)h, 0, ex, ty, NULL);
            } else if (d->layers > 1) {
                glTexImage3D(GL_TEXTURE_2D_ARRAY, (GLint)l, (GLint)in, (GLsizei)w, (GLsizei)h, (GLsizei)d->layers, 0, ex, ty, NULL);
            } else {
                glTexImage2D(GL_TEXTURE_2D, (GLint)l, (GLint)in, (GLsizei)w, (GLsizei)h, 0, ex, ty, NULL);
            }
            w = w > 1 ? w >> 1 : 1; h = h > 1 ? h >> 1 : 1;
        }
        if (d->mip_levels > 0) glTexParameteri(T, GL_TEXTURE_BASE_LEVEL, 0);
    } else if (d->format == RHI_FMT_RGBA8 && d->layers > 1 && !d->cube) {
        /* an RGBA8 array is filled layer by layer with rhi_texture_update, so it must exist first (a plain RGBA8
           is allocated by upload_level instead) */
        uint32_t lv = d->mip_levels ? d->mip_levels : 1;
        uint32_t w = d->width, h = d->height;
        for (uint32_t l = 0; l < lv; l++) {
            glTexImage3D(GL_TEXTURE_2D_ARRAY, (GLint)l, GL_RGBA8, (GLsizei)w, (GLsizei)h, (GLsizei)d->layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            w = w > 1 ? w >> 1 : 1; h = h > 1 ? h >> 1 : 1;
        }
    }
#endif
    return t;
}

static void gl_texture_update(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data) {
#ifndef VITA
    if (!data) return;
    GLenum in, ex;
    GLenum ty = GL_FLOAT;
    if (!gl_data_format(t->format, &in, &ex)) { ex = GL_RGBA; ty = GL_UNSIGNED_BYTE; }
    else if (t->format == RHI_FMT_R32UI) ty = GL_UNSIGNED_INT;
    glBindTexture(t->target, t->id);
    if (t->target == GL_TEXTURE_CUBE_MAP) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer, (GLint)level, (GLint)x, (GLint)y, (GLsizei)w, (GLsizei)h, ex, ty, data);
    else if (t->target == GL_TEXTURE_2D_ARRAY) glTexSubImage3D(GL_TEXTURE_2D_ARRAY, (GLint)level, (GLint)x, (GLint)y, (GLint)layer, (GLsizei)w, (GLsizei)h, 1, ex, ty, data);
    else glTexSubImage2D(GL_TEXTURE_2D, (GLint)level, (GLint)x, (GLint)y, (GLsizei)w, (GLsizei)h, ex, ty, data);
#else
    (void)t; (void)level; (void)layer; (void)x; (void)y; (void)w; (void)h; (void)data;
#endif
}
static void gl_texture_bind_image(rhi_texture *t, int unit, rhi_access access, uint32_t level, int layered) {
#ifndef VITA
    GLenum in = 0, ex; gl_data_format(t->format, &in, &ex);
    glBindImageTexture((GLuint)unit, t->id, (GLint)level, layered ? GL_TRUE : GL_FALSE, 0,
                       access == RHI_ACCESS_READ ? GL_READ_ONLY : access == RHI_ACCESS_WRITE ? GL_WRITE_ONLY : GL_READ_WRITE, in);
#else
    (void)t; (void)unit; (void)access; (void)level; (void)layered;
#endif
}

static void gl_texture_upload_level(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size) {
    glBindTexture(GL_TEXTURE_2D, t->id);
    if (t->format == RHI_FMT_RGBA8)
        glTexImage2D(GL_TEXTURE_2D, (GLint)level, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
#ifndef VITA
    else if (t->format == RHI_FMT_RG8 || t->format == RHI_FMT_R8) {   /* data tables (SMAA): rows without padding */
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (t->format == RHI_FMT_RG8) glTexImage2D(GL_TEXTURE_2D, (GLint)level, GL_RG8, (GLsizei)w, (GLsizei)h, 0, GL_RG, GL_UNSIGNED_BYTE, data);
        else glTexImage2D(GL_TEXTURE_2D, (GLint)level, GL_R8, (GLsizei)w, (GLsizei)h, 0, GL_RED, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    }
#endif
    else
        glCompressedTexImage2D(GL_TEXTURE_2D, (GLint)level, gl_compressed(t->format), (GLsizei)w, (GLsizei)h, 0, (GLsizei)size, data);
}
static void gl_texture_generate_mips(rhi_texture *t) { GLenum T = t->target ? t->target : GL_TEXTURE_2D; glBindTexture(T, t->id); glGenerateMipmap(T); }
static void gl_texture_bind(rhi_texture *t, int unit) { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(t->target ? t->target : GL_TEXTURE_2D, t->id); }
/* GL id -> rhi_texture registry, so code that still handles loose ids can bind through the RHI. Filled in
   rhi_gl_texture_id() (the only point through which an id escapes) and cleared on destroy. */
static rhi_texture **g_reg; static uint32_t g_reg_n;
static void reg_set(uint32_t id, rhi_texture *t) {
    if (!id || id > (1u << 20)) return;
    if (id >= g_reg_n) { uint32_t n = g_reg_n ? g_reg_n : 256; while (n <= id) n *= 2;
        rhi_texture **q = (rhi_texture **)realloc(g_reg, n * sizeof(*q)); if (!q) return;
        memset(q + g_reg_n, 0, (n - g_reg_n) * sizeof(*q)); g_reg = q; g_reg_n = n; }
    g_reg[id] = t;
}
static void reg_clear(const rhi_texture *t) { if (t && t->id && t->id < g_reg_n && g_reg[t->id] == t) g_reg[t->id] = NULL; }
static void gl_texture_destroy(rhi_texture *t) { reg_clear(t); if (t->id) glDeleteTextures(1, &t->id); free(t); }

/* ============================ Render targets ============================ */
#ifndef VITA
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_RG8
#define GL_RG8 0x822B
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
static void gl_target_formats(rhi_format f, GLenum *internal, GLenum *fmt, GLenum *type) {
    switch (f) {
        case RHI_FMT_RG8:     *internal = GL_RG8;     *fmt = GL_RG;   *type = GL_UNSIGNED_BYTE; break;
        case RHI_FMT_R8:      *internal = GL_R8;      *fmt = GL_RED;  *type = GL_UNSIGNED_BYTE; break;
        case RHI_FMT_D32F:    *internal = GL_DEPTH_COMPONENT; *fmt = GL_DEPTH_COMPONENT; *type = GL_FLOAT; break;
        case RHI_FMT_RG16F:   *internal = GL_RG16F;   *fmt = GL_RG;   *type = GL_HALF_FLOAT;    break;
        case RHI_FMT_RGBA16F: *internal = GL_RGBA16F; *fmt = GL_RGBA; *type = GL_HALF_FLOAT;    break;
        default:              *internal = GL_RGBA8;   *fmt = GL_RGBA; *type = GL_UNSIGNED_BYTE; break;
    }
}

static rhi_target *gl_target_create(const rhi_target_desc *d) {
    rhi_target *t = (rhi_target *)calloc(1, sizeof(*t));
    rhi_texture *c = (rhi_texture *)calloc(1, sizeof(*c));
    if (!t || !c) { free(t); free(c); return NULL; }
    GLint prev = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    GLenum in, fmt, ty; gl_target_formats(d->color_format, &in, &fmt, &ty);
    t->w = d->width; t->h = d->height; t->color = c;
    c->format = d->color_format; c->levels = 1; c->owned_by_target = 1;
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glGenTextures(1, &c->id);
    glBindTexture(GL_TEXTURE_2D, c->id);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)in, (GLsizei)d->width, (GLsizei)d->height, 0, fmt, ty, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter(d->sampler.min_filter, RHI_MIP_NONE, 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter(d->sampler.mag_filter, RHI_MIP_NONE, 0));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl_wrap(d->sampler.wrap_u));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl_wrap(d->sampler.wrap_v));
    if (d->sampler.wrap_u == RHI_WRAP_BORDER_WHITE || d->sampler.wrap_v == RHI_WRAP_BORDER_WHITE) {
        float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, d->color_format == RHI_FMT_D32F ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->id, 0);
    if ((d->has_depth || d->depth_sampled) && d->depth_sampled && d->color_format != RHI_FMT_D32F) {
        rhi_texture *dt = (rhi_texture *)calloc(1, sizeof(*dt));
        if (dt) {
            dt->format = RHI_FMT_D32F; dt->levels = 1; dt->owned_by_target = 1; t->depth_tex = dt;
            glGenTextures(1, &dt->id);
            glBindTexture(GL_TEXTURE_2D, dt->id);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, (GLsizei)d->width, (GLsizei)d->height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dt->id, 0);
        }
    } else if (d->has_depth && d->color_format != RHI_FMT_D32F) {
        glGenRenderbuffers(1, &t->depth);
        glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)d->width, (GLsizei)d->height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        reg_clear(c); glDeleteTextures(1, &c->id); if (t->depth) glDeleteRenderbuffers(1, &t->depth); glDeleteFramebuffers(1, &t->fbo);
        if (t->depth_tex) { reg_clear(t->depth_tex); glDeleteTextures(1, &t->depth_tex->id); free(t->depth_tex); }
        free(c); free(t);
        return NULL;
    }
    return t;
}
static rhi_target *gl_target_create_view(void) {
    rhi_target *t = (rhi_target *)calloc(1, sizeof(*t));
    if (t) glGenFramebuffers(1, &t->fbo);
    return t;
}
static void gl_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer) {
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    if (tex->target == GL_TEXTURE_CUBE_MAP)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer, tex->id, (GLint)level);
    else if (tex->target == GL_TEXTURE_2D_ARRAY)
        glFramebufferTextureLayer(GL_FRAMEBUFFER, tex->format == RHI_FMT_D32F ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0, tex->id, (GLint)level, (GLint)layer);
    else
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex->id, (GLint)level);
}
static void gl_target_destroy(rhi_target *t) {
    if (!t->color) { if (t->fbo) glDeleteFramebuffers(1, &t->fbo); free(t); return; }
    reg_clear(t->color);
    if (t->color->id) glDeleteTextures(1, &t->color->id);
    if (t->depth) glDeleteRenderbuffers(1, &t->depth);
    if (t->depth_tex) { reg_clear(t->depth_tex); glDeleteTextures(1, &t->depth_tex->id); free(t->depth_tex); }
    if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
    free(t->color); free(t);
}
static void glpq_mark_fbo(GLuint fbo);
static void gl_target_bind(rhi_target *t) { glpq_mark_fbo(t ? t->fbo : 0); glBindFramebuffer(GL_FRAMEBUFFER, t ? t->fbo : 0); }
#else
static rhi_target *gl_target_create(const rhi_target_desc *d) { (void)d; return NULL; }
static rhi_target *gl_target_create_view(void) { return NULL; }
static void gl_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer) { (void)t; (void)tex; (void)level; (void)layer; }
static void gl_target_destroy(rhi_target *t) { (void)t; }
static void gl_target_bind(rhi_target *t) { (void)t; }
#endif
/* viewport, clear and binding raw framebuffers also exist on Vita (vitaGL) */
static void gl_viewport(int x, int y, int w, int h) { glViewport(x, y, w, h); }
static void gl_clear(int flags, float r, float g, float b, float a) {
    GLbitfield m = 0;
    if (flags & RHI_CLEAR_COLOR) { glClearColor(r, g, b, a); m |= GL_COLOR_BUFFER_BIT; }
    if (flags & RHI_CLEAR_DEPTH) m |= GL_DEPTH_BUFFER_BIT;
    glClear(m);
}
/* G3D_GL_GPUPASS=1 (desktop Linux): GPU timestamp at each framebuffer change, to compare with G3D_VK_GPUPASS.
   Each span lasts until the next change: what was drawn into that framebuffer. */
#if defined(__linux__) && !defined(VITA) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && defined(GL_TIMESTAMP)
#define GLPQ 96
static int glpq_on = -1, glpq_set, glpq_n[2], glpq_frames, glpq_d0; static GLuint glpq_q[2][GLPQ]; static char glpq_lab[2][GLPQ][40]; static GLuint glpq_last = 0xffffffffu;
static void glpq_mark(const char *lab) {
    if (glpq_on <= 0 || glpq_n[glpq_set] >= GLPQ) return;
    int k = glpq_n[glpq_set]++; snprintf(glpq_lab[glpq_set][k], 40, "%s", lab); glQueryCounter(glpq_q[glpq_set][k], GL_TIMESTAMP);
}
static void glpq_mark_fbo(GLuint fbo) {
    if (glpq_on <= 0 || fbo == glpq_last) return;
    char lab[40]; GLint w = 0, h = 0;
    if (glpq_last == 0) snprintf(lab, sizeof(lab), "screen");
    else {   /* the framebuffer being left (still bound): size of its color or, if it has none, of its depth */
        GLint ot = 0, nm = 0, att = GL_COLOR_ATTACHMENT0;
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &ot);
        if (ot == GL_NONE) { att = GL_DEPTH_ATTACHMENT; glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &ot); }
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &nm);
        if (ot == GL_TEXTURE && nm) { GLint lv = 0; glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &lv); glGetTextureLevelParameteriv((GLuint)nm, lv, GL_TEXTURE_WIDTH, &w); glGetTextureLevelParameteriv((GLuint)nm, lv, GL_TEXTURE_HEIGHT, &h); }
        snprintf(lab, sizeof(lab), "fbo %u %dx%d%s n=%d", glpq_last, w, h, att == GL_DEPTH_ATTACHMENT ? " prof" : "", glpq_draws - glpq_d0);
    }
    (void)w; (void)h; glpq_mark(lab); glpq_last = fbo; glpq_d0 = glpq_draws;
}
void rhi_gl_gpupass_frame(void) {
    if (glpq_on < 0) { glpq_on = getenv("G3D_GL_GPUPASS") != NULL; if (glpq_on) { glGenQueries(GLPQ, glpq_q[0]); glGenQueries(GLPQ, glpq_q[1]); } }
    if (glpq_on <= 0) return;
    glpq_mark_fbo(0xfffffffdu); glpq_set ^= 1;
    int n = glpq_n[glpq_set];
    if (n > 1 && ++glpq_frames % 240 == 0) {
        GLuint64 ts[GLPQ]; for (int i = 0; i < n; i++) glGetQueryObjectui64v(glpq_q[glpq_set][i], GL_QUERY_RESULT, &ts[i]);
        fprintf(stderr, "GL-GPUPASS total=%.2fms\n", (double)(ts[n - 1] - ts[0]) / 1e6);
        for (int i = 1; i < n; i++) { double ms = (double)(ts[i] - ts[i - 1]) / 1e6; if (ms >= 0.05) fprintf(stderr, "  %6.2fms %s\n", ms, glpq_lab[glpq_set][i]); }
    }
    glpq_n[glpq_set] = 0; { GLint cur = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &cur); glpq_mark("start"); glpq_last = (GLuint)cur; }
}
#else
static void glpq_mark_fbo(GLuint fbo) { (void)fbo; }
void rhi_gl_gpupass_frame(void) {}
#endif
static void gl_bind_fbo(uint32_t fbo) { glpq_mark_fbo(fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo); }
static uint32_t gl_current_fbo(void) { GLint v = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &v); return (uint32_t)v; }
static rhi_texture *gl_target_color(rhi_target *t) { return t ? t->color : NULL; }
static rhi_texture *gl_target_depth(rhi_target *t) { return t ? t->depth_tex : NULL; }
static uint32_t gl_target_fbo(const rhi_target *t) { return t ? t->fbo : 0; }

/* ============================ Shader programs ============================ */
#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER 0x91B9
#endif
#ifndef GL_TESS_CONTROL_SHADER
#define GL_TESS_CONTROL_SHADER 0x8E88
#endif
#ifndef GL_TESS_EVALUATION_SHADER
#define GL_TESS_EVALUATION_SHADER 0x8E87
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#endif
#ifndef GL_TEXTURE_UPDATE_BARRIER_BIT
#define GL_TEXTURE_UPDATE_BARRIER_BIT 0x00000100
#endif

/* Cache of uniform locations, one per program: a table with a list per bucket. The PBR program declares 68 uniforms and
   the indexed ones (uPLPos[i], uSpotShadowMap[k]...) are one name each. Misses (-1) are stored too. */
#define RHI_UNIFORM_BUCKETS 256     /* power of two */
typedef struct rhi_uniform { struct rhi_uniform *next; unsigned int hash; int location; char name[]; } rhi_uniform;
struct rhi_program {
    GLuint id;
    rhi_uniform *bucket[RHI_UNIFORM_BUCKETS];
};
unsigned int rhi_uloc_gl_calls = 0, rhi_uloc_full = 0;

#ifndef VITA
static GLuint gl_compile(GLenum type, const char *src, const char *label, char *err, size_t errn) {
    GLuint sh = glCreateShader(type);
    if (!sh) { snprintf(err, errn, "%s: failed to create shader object", label); return 0; }
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0; glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint len = 0; glGetShaderiv(sh, GL_INFO_LOG_LENGTH, &len);
        char *log = len > 0 ? (char *)malloc((size_t)len) : NULL;
        if (log) glGetShaderInfoLog(sh, len, NULL, log);
        snprintf(err, errn, "%s shader compilation failed:\n%s", label, log ? log : "(no log)");
        free(log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static void gl_park_samplers(GLuint prog);
static rhi_program *gl_program_create(const rhi_program_desc *d, char *err, size_t errn) {
    GLuint st[5]; int n = 0, i;
    const struct { GLenum t; const char *src, *label; } stages[5] = {
        { GL_VERTEX_SHADER, d->vertex, "Vertex" }, { GL_TESS_CONTROL_SHADER, d->tess_control, "Tess-control" },
        { GL_TESS_EVALUATION_SHADER, d->tess_eval, "Tess-eval" }, { GL_FRAGMENT_SHADER, d->fragment, "Fragment" },
        { GL_COMPUTE_SHADER, d->compute, "Compute" } };
    if (err && errn) err[0] = 0;
    for (i = 0; i < 5; i++) {
        if (!stages[i].src) continue;
        GLuint sh = gl_compile(stages[i].t, stages[i].src, stages[i].label, err, errn);
        if (!sh) { while (n) glDeleteShader(st[--n]); return NULL; }
        st[n++] = sh;
    }
    if (n == 0) { snprintf(err, errn, "No shader source provided"); return NULL; }
    rhi_program *p = (rhi_program *)calloc(1, sizeof(*p));
    if (!p) { while (n) glDeleteShader(st[--n]); return NULL; }
    p->id = glCreateProgram();
    for (i = 0; i < n; i++) glAttachShader(p->id, st[i]);
    glLinkProgram(p->id);
    GLint linked = 0; glGetProgramiv(p->id, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint len = 0; glGetProgramiv(p->id, GL_INFO_LOG_LENGTH, &len);
        char *log = len > 0 ? (char *)malloc((size_t)len) : NULL;
        if (log) glGetProgramInfoLog(p->id, len, NULL, log);
        snprintf(err, errn, "Program linking failed:\n%s", log ? log : "(no log)");
        free(log);
        glDeleteProgram(p->id);
        free(p);
        p = NULL;
    }
    if (p) gl_park_samplers(p->id);
    /* The shader objects are no longer needed once linked (or failed): they are deleted. */
    for (i = 0; i < n; i++) { if (p) glDetachShader(p->id, st[i]); glDeleteShader(st[i]); }
    return p;
}

/* Mesa (AMD/Intel) refuses a draw when two samplers of different types share a
 * texture unit, and every sampler uniform starts on unit 0. A shader that never
 * gets an explicit unit for an optional sampler (e.g. a samplerCube that is only
 * set when IBL is on) would then collide with a sampler2D on unit 0. After
 * linking, each sampler is parked on a high unit reserved for its type; the
 * explicit units set later override this. NVIDIA tolerated the collision. */
static void gl_park_samplers(GLuint prog) {
#ifndef VITA
    GLint maxu = 0, cur = 0, nu = 0, i;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxu);
    if (maxu < 32) return;                 /* the engine uses units up to ~22: no room to park safely */
    glGetProgramiv(prog, GL_ACTIVE_UNIFORMS, &nu);
    glGetIntegerv(GL_CURRENT_PROGRAM, &cur);
    if (cur) {                             /* a program deleted while current dies once unbound: do not restore it */
        GLint del = 0; glGetProgramiv((GLuint)cur, GL_DELETE_STATUS, &del);
        if (del) cur = 0;
    }
    glUseProgram(prog);
    for (i = 0; i < nu; i++) {
        char nm[128]; GLsizei l = 0; GLint sz = 0; GLenum ty = 0; int slot = -1;
        glGetActiveUniform(prog, (GLuint)i, sizeof(nm), &l, &sz, &ty, nm);
        switch (ty) {
            case GL_SAMPLER_2D:                slot = 0; break;
            case GL_SAMPLER_CUBE:              slot = 1; break;
#ifdef GL_SAMPLER_2D_ARRAY
            case GL_SAMPLER_2D_ARRAY:          slot = 2; break;
#endif
#ifdef GL_SAMPLER_3D
            case GL_SAMPLER_3D:                slot = 3; break;
#endif
#ifdef GL_SAMPLER_2D_SHADOW
            case GL_SAMPLER_2D_SHADOW:         slot = 4; break;
#endif
#ifdef GL_SAMPLER_2D_ARRAY_SHADOW
            case GL_SAMPLER_2D_ARRAY_SHADOW:   slot = 5; break;
#endif
#ifdef GL_INT_SAMPLER_2D
            case GL_INT_SAMPLER_2D:            slot = 6; break;
#endif
#ifdef GL_UNSIGNED_INT_SAMPLER_2D
            case GL_UNSIGNED_INT_SAMPLER_2D:   slot = 7; break;
#endif
            default: break;
        }
        if (slot < 0) continue;
        GLint loc = glGetUniformLocation(prog, nm);
        if (loc < 0) continue;
        GLint units[32], k, n = sz < 1 ? 1 : (sz > 32 ? 32 : sz);
        for (k = 0; k < n; k++) units[k] = maxu - 1 - slot;
        glUniform1iv(loc, n, units);
    }
    glUseProgram((GLuint)cur);
#else
    (void)prog;
#endif
}

static void gl_program_destroy(rhi_program *p) {
    if (p->id) glDeleteProgram(p->id);
    for (int i = 0; i < RHI_UNIFORM_BUCKETS; i++)
        while (p->bucket[i]) { rhi_uniform *u = p->bucket[i]; p->bucket[i] = u->next; free(u); }
    free(p);
}
static void gl_program_use(rhi_program *p) { glUseProgram(p->id); }

static unsigned int uniform_hash(const char *s) {
    unsigned int h = 2166136261u;          /* FNV-1a */
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}
static int gl_attrib_location(rhi_program *p, const char *name) { return glGetAttribLocation(p->id, name); }
static int gl_uniform_location(rhi_program *p, const char *name) {
    unsigned int h = uniform_hash(name);
    rhi_uniform **link = &p->bucket[h & (RHI_UNIFORM_BUCKETS - 1)];
    for (; *link; link = &(*link)->next)
        if ((*link)->hash == h && strcmp((*link)->name, name) == 0) return (*link)->location;
    int loc = glGetUniformLocation(p->id, name);
    rhi_uloc_gl_calls++;
    size_t len = strlen(name) + 1;
    rhi_uniform *u = (rhi_uniform *)malloc(sizeof(*u) + len);
    if (!u) { rhi_uloc_full++; return loc; }
    u->next = NULL; u->hash = h; u->location = loc; memcpy(u->name, name, len);
    *link = u;
    return loc;
}
static void gl_uniform_mat4(rhi_program *p, const char *n, const float *m, int c) { int l = gl_uniform_location(p, n); if (l >= 0) glUniformMatrix4fv(l, c, GL_FALSE, m); }
static void gl_uniform_mat3(rhi_program *p, const char *n, const float *m) { int l = gl_uniform_location(p, n); if (l >= 0) glUniformMatrix3fv(l, 1, GL_FALSE, m); }
static void gl_uniform_f(rhi_program *p, const char *n, int c, const float *v) {
    int l = gl_uniform_location(p, n);
    if (l < 0) return;
    switch (c) { case 1: glUniform1f(l, v[0]); break; case 2: glUniform2f(l, v[0], v[1]); break;
                 case 3: glUniform3f(l, v[0], v[1], v[2]); break; default: glUniform4f(l, v[0], v[1], v[2], v[3]); }
}
static void gl_uniform_i(rhi_program *p, const char *n, int v) { int l = gl_uniform_location(p, n); if (l >= 0) glUniform1i(l, v); }
static void gl_uniform_v4(rhi_program *p, const char *n, int c, const float *v) { int l = gl_uniform_location(p, n); if (l >= 0 && c > 0) glUniform4fv(l, c, v); }
static void gl_uniform_u4(rhi_program *p, const char *n, const uint32_t *v) { int l = gl_uniform_location(p, n); if (l >= 0) glUniform4uiv(l, 1, v); }
static void gl_dispatch(rhi_program *p, int gx, int gy, int gz) { (void)p; glDispatchCompute((GLuint)gx, (GLuint)gy, (GLuint)gz); }
static void gl_image_barrier(void) {
    /* TEXTURE_UPDATE matters as much as the other two: without it, what was written with imageStore is not guaranteed to
       be visible to glGetTexImage, glTexSubImage nor glGenerateMipmap (it returns garbage on the first read after the
       dispatch and looks like a broken compute instead of the missing barrier). */
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
}
/* GPU-driven drawing: SSBOs (4.3), indirect draws (4.0) and compute. Not in WebGL/GLES 3.0 nor in old contexts. */
#if defined(GL_SHADER_STORAGE_BUFFER) && defined(GL_DRAW_INDIRECT_BUFFER) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#define G3D_GL_GPU_DRIVEN 1
static int gl_gpu_driven(void) {
    static int ok = -1;
    if (ok < 0) {
        GLint ma = 0, mi = 0; glGetIntegerv(GL_MAJOR_VERSION, &ma); glGetIntegerv(GL_MINOR_VERSION, &mi);
        const char *ver = (const char *)glGetString(GL_VERSION);
        ok = (ma > 4 || (ma == 4 && mi >= 3)) && !(ver && strstr(ver, "OpenGL ES")) && !getenv("G3D_NO_GPU_DRIVEN");
    }
    return ok;
}
static void gl_buffer_bind_storage(rhi_buffer *b, int unit) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, (GLuint)unit, b ? b->id : 0); }
static void gl_draw_indexed_indirect(rhi_geometry *g, rhi_topology t, rhi_buffer *args, size_t off) { glpq_draws++;
    glBindVertexArray(g->vao);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, args->id);
    glDrawElementsIndirect(gl_topo(t), g->index_type == RHI_INDEX_U16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, (const void *)(uintptr_t)off);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
}
static void gl_buffer_barrier(void) {
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
}
static void gl_compute_batch(int on) { if (!on) gl_buffer_barrier(); }
#endif
static rhi_texture *gl_capture(rhi_texture *t, rhi_format fmt, int x, int y, int w, int h) {
    int depth = fmt == RHI_FMT_D32F;
    if (!t) {
        t = (rhi_texture *)calloc(1, sizeof(*t));
        if (!t) return NULL;
        glGenTextures(1, &t->id);
        glBindTexture(GL_TEXTURE_2D, t->id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, depth ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, depth ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        t->levels = 1;
    }
#ifdef __EMSCRIPTEN__
    if (depth) {
        /* WebGL2 does not copy depth with glCopyTexImage2D (the texture stayed empty and the waterfalls, which blend with
           what is behind them, were not visible): it is copied with glBlitFramebuffer to a texture of the SAME format
           as the targets' depth (DEPTH_COMPONENT24). */
        static GLuint cap_fbo = 0;
        if (!cap_fbo) glGenFramebuffers(1, &cap_fbo);
        GLint src = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &src);
        glBindFramebuffer(GL_FRAMEBUFFER, cap_fbo);
        if (w != t->w || h != t->h || fmt != t->format) {
            glBindTexture(GL_TEXTURE_2D, t->id);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
            glBindTexture(GL_TEXTURE_2D, 0);
            t->w = w; t->h = h; t->format = fmt;
        }
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t->id, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)src);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, cap_fbo);
        glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)src);
        return t;
    }
#endif
    glBindTexture(GL_TEXTURE_2D, t->id);
    if (w != t->w || h != t->h || fmt != t->format) {
        /* GL_RGB if the target is 8-bit: that is how the original code did it; RGBA16F avoids the PS5 CPU conversion */
        GLenum in = depth ? GL_DEPTH_COMPONENT24 : fmt == RHI_FMT_RGBA16F ? GL_RGBA16F : GL_RGB;
        glCopyTexImage2D(GL_TEXTURE_2D, 0, in, x, y, w, h, 0);
        t->w = w; t->h = h; t->format = fmt;
    } else {
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, y, w, h);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return t;
}
#else
static rhi_texture *gl_capture(rhi_texture *t, rhi_format fmt, int x, int y, int w, int h) { (void)fmt; (void)x; (void)y; (void)w; (void)h; return t; }
/* PS Vita: vitaGL handles the shaders separately; here only dummy objects so the rest works as before. */
static rhi_program *gl_program_create(const rhi_program_desc *d, char *err, size_t errn) { (void)d; (void)err; (void)errn; rhi_program *p = (rhi_program *)calloc(1, sizeof(*p)); if (p) p->id = 1; return p; }
static void gl_program_destroy(rhi_program *p) { free(p); }
static void gl_program_use(rhi_program *p) { (void)p; }
static int gl_uniform_location(rhi_program *p, const char *name) { (void)p; (void)name; return -1; }
static int gl_attrib_location(rhi_program *p, const char *name) { (void)p; (void)name; return -1; }
static void gl_uniform_mat4(rhi_program *p, const char *n, const float *m, int c) { (void)p; (void)n; (void)m; (void)c; }
static void gl_uniform_mat3(rhi_program *p, const char *n, const float *m) { (void)p; (void)n; (void)m; }
static void gl_uniform_f(rhi_program *p, const char *n, int c, const float *v) { (void)p; (void)n; (void)c; (void)v; }
static void gl_uniform_i(rhi_program *p, const char *n, int v) { (void)p; (void)n; (void)v; }
static void gl_uniform_v4(rhi_program *p, const char *n, int c, const float *v) { (void)p; (void)n; (void)c; (void)v; }
static void gl_uniform_u4(rhi_program *p, const char *n, const uint32_t *v) { (void)p; (void)n; (void)v; }
static void gl_dispatch(rhi_program *p, int gx, int gy, int gz) { (void)p; (void)gx; (void)gy; (void)gz; }
static void gl_image_barrier(void) {}
#endif


/* ============================ Pipeline state ============================ */
static GLenum gl_bf(uint8_t f) {
    static const GLenum m[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE };
    return m[f <= RHI_BF_SRC_ALPHA_SATURATE ? f : 1];
}
static GLenum gl_bop(uint8_t o) {
    static const GLenum m[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX };
    return m[o <= RHI_BOP_MAX ? o : 0];
}
static GLenum gl_depth_func(uint8_t f) { return f == RHI_DEPTH_LEQUAL ? GL_LEQUAL : f == RHI_DEPTH_ALWAYS ? GL_ALWAYS : GL_LESS; }
static void gl_set_state(const rhi_state *s, const rhi_state *p) {
#define CHG(f) (!p || p->f != s->f)
    if (CHG(depth_test)) { if (s->depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
    if (CHG(depth_write_off)) glDepthMask(s->depth_write_off ? GL_FALSE : GL_TRUE);
    if (CHG(depth_func)) glDepthFunc(gl_depth_func(s->depth_func));
    if (CHG(cull)) { if (s->cull == RHI_CULL_NONE) glDisable(GL_CULL_FACE); else { glEnable(GL_CULL_FACE); glCullFace(s->cull == RHI_CULL_FRONT ? GL_FRONT : GL_BACK); } }
    if (CHG(front_cw)) glFrontFace(s->front_cw ? GL_CW : GL_CCW);
    if (CHG(blend)) {
#ifndef VITA
        glBlendEquation(GL_FUNC_ADD);
#endif
        switch (s->blend) {
            case RHI_BLEND_NONE: glDisable(GL_BLEND); break;
            case RHI_BLEND_ALPHA:  glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;
            case RHI_BLEND_ADD:    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE); break;
            case RHI_BLEND_PREMUL: glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
            case RHI_BLEND_ONE_ONE: glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); break;
            case RHI_BLEND_ONE_SRCALPHA: glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_SRC_ALPHA); break;
            case RHI_BLEND_CUSTOM:
                glEnable(GL_BLEND);
#ifndef VITA
                glBlendEquationSeparate(gl_bop(s->bop[0]), gl_bop(s->bop[1]));
#endif
                glBlendFuncSeparate(gl_bf(s->bf[0]), gl_bf(s->bf[1]), gl_bf(s->bf[2]), gl_bf(s->bf[3])); break;
        }
    }
    if (CHG(color_write_off)) { GLboolean w = s->color_write_off ? GL_FALSE : GL_TRUE; glColorMask(w, w, w, w); }
#if !defined(VITA) && !defined(__ANDROID__)     /* GLES has no glPolygonMode (no wireframe) */
    if (CHG(wireframe)) glPolygonMode(GL_FRONT_AND_BACK, s->wireframe ? GL_LINE : GL_FILL);
#endif
    if (CHG(bias_factor) || CHG(bias_units)) {
        if (s->bias_factor != 0.0f || s->bias_units != 0.0f) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(s->bias_factor, s->bias_units); }
        else glDisable(GL_POLYGON_OFFSET_FILL);
    }
    if (CHG(scissor) || (s->scissor && (!p || memcmp(p->scissor_rect, s->scissor_rect, sizeof s->scissor_rect)))) {
        if (s->scissor) { glEnable(GL_SCISSOR_TEST); glScissor(s->scissor_rect[0], s->scissor_rect[1], s->scissor_rect[2], s->scissor_rect[3]); }
        else glDisable(GL_SCISSOR_TEST);
    }
#undef CHG
}


static void gl_read_viewport(int v[4]) { GLint x[4]; glGetIntegerv(GL_VIEWPORT, x); for (int i = 0; i < 4; i++) v[i] = x[i]; }
static void gl_read_state(rhi_state *o) {
    GLint v[4]; GLboolean b[4];
    o->depth_test = glIsEnabled(GL_DEPTH_TEST) ? 1 : 0;
    glGetBooleanv(GL_DEPTH_WRITEMASK, b); o->depth_write_off = b[0] ? 0 : 1;
    glGetIntegerv(GL_DEPTH_FUNC, v); o->depth_func = v[0] == GL_LEQUAL ? RHI_DEPTH_LEQUAL : v[0] == GL_ALWAYS ? RHI_DEPTH_ALWAYS : RHI_DEPTH_LESS;
    if (!glIsEnabled(GL_CULL_FACE)) o->cull = RHI_CULL_NONE;
    else { glGetIntegerv(GL_CULL_FACE_MODE, v); o->cull = v[0] == GL_FRONT ? RHI_CULL_FRONT : RHI_CULL_BACK; }
    glGetIntegerv(GL_FRONT_FACE, v); o->front_cw = v[0] == GL_CW ? 1 : 0;
    if (!glIsEnabled(GL_BLEND)) o->blend = RHI_BLEND_NONE;
    else {
        GLint s, d; glGetIntegerv(GL_BLEND_SRC_RGB, &s); glGetIntegerv(GL_BLEND_DST_RGB, &d);
        o->blend = (s == GL_SRC_ALPHA && d == GL_ONE) ? RHI_BLEND_ADD : (s == GL_ONE && d == GL_ONE_MINUS_SRC_ALPHA) ? RHI_BLEND_PREMUL
                 : (s == GL_ONE && d == GL_ONE) ? RHI_BLEND_ONE_ONE : (s == GL_ONE && d == GL_SRC_ALPHA) ? RHI_BLEND_ONE_SRCALPHA : RHI_BLEND_ALPHA;
    }
    glGetBooleanv(GL_COLOR_WRITEMASK, b); o->color_write_off = b[0] ? 0 : 1;
#if !defined(VITA) && defined(GL_POLYGON_MODE)          /* GLES (web) has no wireframe mode */
    glGetIntegerv(GL_POLYGON_MODE, v); o->wireframe = v[0] == GL_LINE ? 1 : 0;
#endif
    if (glIsEnabled(GL_POLYGON_OFFSET_FILL)) { GLfloat f; glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &f); o->bias_factor = f; glGetFloatv(GL_POLYGON_OFFSET_UNITS, &f); o->bias_units = f; }
    else { o->bias_factor = 0.0f; o->bias_units = 0.0f; }
    o->scissor = glIsEnabled(GL_SCISSOR_TEST) ? 1 : 0;
    glGetIntegerv(GL_SCISSOR_BOX, o->scissor_rect);
}

static uint32_t gl_texture_id(const rhi_texture *t);
static void gl_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd);
static void gl_bind_tex_id(uint32_t id, int unit);
static uint32_t gl_buffer_id(const rhi_buffer *b);
static uint32_t gl_geometry_vao(const rhi_geometry *g);
const rhi_backend_ops rhi_gl_ops = {
    "OpenGL", gl_buffer_create, gl_buffer_update, gl_buffer_destroy,
    gl_geometry_create, gl_geometry_create_multi, gl_buffer_respecify, gl_draw_indexed_instanced, gl_geometry_destroy, gl_draw_indexed, gl_draw, gl_geometry_unbind,
    gl_texture_create, gl_texture_upload_level, gl_texture_generate_mips, gl_texture_bind, gl_texture_update, gl_texture_bind_image, gl_texture_destroy,
    gl_target_create, gl_target_destroy, gl_target_bind, gl_target_create_view, gl_target_attach, gl_viewport, gl_clear,
    gl_program_create, gl_program_destroy, gl_program_use, gl_uniform_location,
    gl_uniform_mat4, gl_uniform_mat3, gl_uniform_f, gl_uniform_i, gl_dispatch, gl_image_barrier, gl_uniform_v4, gl_uniform_u4, gl_capture, gl_set_state, gl_read_viewport, gl_texture_id, gl_target_fbo, gl_bind_fbo, gl_current_fbo, gl_bind_tex_id, gl_buffer_id, gl_geometry_vao, gl_target_color, gl_target_depth, gl_read_state, gl_texture_set_sampler, gl_attrib_location,
#ifdef G3D_GL_GPU_DRIVEN
    gl_buffer_bind_storage, gl_draw_indexed_indirect, gl_buffer_barrier, gl_gpu_driven, gl_compute_batch,
#endif
};

static uint32_t gl_buffer_id(const rhi_buffer *b) { return b ? b->id : 0; }
static uint32_t gl_geometry_vao(const rhi_geometry *g) { return g ? g->vao : 0; }
static uint32_t gl_texture_id(const rhi_texture *t) { if (t) reg_set(t->id, (rhi_texture *)t); return t ? t->id : 0; }
/* binds through the RHI if the id comes from an RHI texture; otherwise (foreign id, e.g. SDL_gpu), direct GL */
static void gl_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd) {
    GLenum T = t->target ? t->target : GL_TEXTURE_2D;
    glActiveTexture(GL_TEXTURE0); glBindTexture(T, t->id);
    glTexParameteri(T, GL_TEXTURE_WRAP_S, gl_wrap(sd->wrap_u)); glTexParameteri(T, GL_TEXTURE_WRAP_T, gl_wrap(sd->wrap_v));
    glTexParameteri(T, GL_TEXTURE_MIN_FILTER, gl_filter(sd->min_filter, sd->mip_mode, t->levels > 1));
    glTexParameteri(T, GL_TEXTURE_MAG_FILTER, gl_filter(sd->mag_filter, RHI_MIP_NONE, 0));
    if (t->levels > 1) gl_aniso(T, sd->min_filter, sd->mip_mode);
}
static void gl_bind_tex_id(uint32_t id, int unit) {
    if (id && id < g_reg_n && g_reg[id]) { gl_texture_bind(g_reg[id], unit); return; }
    glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, id);
}
uint32_t rhi_gl_program_id(const rhi_program *p) { return p ? p->id : 0; }
