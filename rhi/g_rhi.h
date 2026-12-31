/*
 * g_rhi.h - BennuGD2 rendering hardware interface (RHI): used by 2D (libbggfx, with Vulkan) and libmod_3d
 *
 * Designed at the Vulkan/Metal level, NOT a mirror of the GL state machine: immutable resources and
 * explicit commands. The GL backend (libmod_3d_rhi_gl.c) implements it underneath; a Vulkan backend
 * (PS5) implements it with the same types. See RHI_PLAN.md.
 *
 * Status: phase 1 (GL backend with no visible change). Covered so far: buffers and geometries (mesh.c), 2D textures (texture.c, DDS from gltf.c).
 * Pending: 3D/array/cube textures, targets, shaders/pipelines, targets, passes, compute.
 */
#ifndef __G_RHI_H
#define __G_RHI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { RHI_BACKEND_GL = 0, RHI_BACKEND_VULKAN = 1 } rhi_backend_id;

/* ---- Buffers ---- */
typedef struct rhi_buffer rhi_buffer;
typedef enum { RHI_BUFFER_VERTEX = 0, RHI_BUFFER_INDEX, RHI_BUFFER_UNIFORM, RHI_BUFFER_STORAGE } rhi_buffer_kind;
typedef enum { RHI_USAGE_STATIC = 0, RHI_USAGE_DYNAMIC, RHI_USAGE_STREAM } rhi_usage;

/* ---- Geometry: a vertex buffer with its layout (+ optional indices) ---- */
typedef struct rhi_geometry rhi_geometry;
typedef enum { RHI_ATTR_FLOAT = 0, RHI_ATTR_UBYTE, RHI_ATTR_USHORT, RHI_ATTR_UINT } rhi_attr_type;
typedef struct {
    uint8_t location;      /* the shader's layout(location = N) */
    uint8_t components;    /* 1..4 */
    uint8_t type;          /* rhi_attr_type */
    uint8_t normalized;
    uint32_t offset;       /* bytes from the start of the vertex */
} rhi_vertex_attr;
#define RHI_MAX_VERTEX_ATTRS 8
#define RHI_MAX_VERTEX_BUFFERS 4
typedef struct {
    uint32_t stride;
    int attr_count;
    rhi_vertex_attr attrs[RHI_MAX_VERTEX_ATTRS];
    uint8_t per_instance;  /* 1 = attributes advance once per instance (divisor 1), not per vertex */
} rhi_vertex_layout;
typedef enum { RHI_INDEX_NONE = 0, RHI_INDEX_U16, RHI_INDEX_U32 } rhi_index_type;
typedef enum { RHI_TOPO_TRIANGLES = 0, RHI_TOPO_LINES, RHI_TOPO_POINTS, RHI_TOPO_TRIANGLE_STRIP,
               RHI_TOPO_PATCH3, RHI_TOPO_PATCH4 /* tessellation: patches of 3 or 4 control points */ } rhi_topology;

/* ---- 2D textures ----
   Sampling state travels in the descriptor (in Vulkan a VkSampler cached per descriptor; in GL the texture
   parameters). Levels are uploaded one by one (own chain) or generated from level 0. */
typedef struct rhi_texture rhi_texture;
typedef enum { RHI_FMT_RGBA8 = 0, RHI_FMT_BC1, RHI_FMT_BC2, RHI_FMT_BC3, RHI_FMT_BC5, RHI_FMT_BC7,
               RHI_FMT_RG8, RHI_FMT_R8, RHI_FMT_RGBA16F, RHI_FMT_D32F,
               RHI_FMT_R16F, RHI_FMT_R32F, RHI_FMT_RG16F, RHI_FMT_RGB16F, RHI_FMT_RGBA32F,
               RHI_FMT_R32UI /* unsigned integer: compute images with atomic operations; sampled with usampler2D and NEAREST filter */ } rhi_format;   /* the last ones, only as render targets */
/* ---- Pipeline state and passes ----
   All the fixed state of a draw travels in a struct (in Vulkan part of the pipeline, cached by value). Zero
   initialized it equals GL's default state: no depth test, depth and color writes on, no blending,
   no culling, solid fill, no scissor. */
typedef enum { RHI_DEPTH_LESS = 0, RHI_DEPTH_LEQUAL, RHI_DEPTH_ALWAYS } rhi_depth_func;
typedef enum { RHI_CULL_NONE = 0, RHI_CULL_BACK, RHI_CULL_FRONT } rhi_cull;
typedef enum { RHI_BLEND_NONE = 0,
               RHI_BLEND_ALPHA,        /* SRC_ALPHA, 1-SRC_ALPHA */
               RHI_BLEND_ADD,          /* SRC_ALPHA, 1 */
               RHI_BLEND_PREMUL,       /* 1, 1-SRC_ALPHA */
               RHI_BLEND_ONE_ONE,      /* 1, 1 */
               RHI_BLEND_ONE_SRCALPHA, /* 1, SRC_ALPHA */
               RHI_BLEND_CUSTOM        /* separate color and alpha factors and operations: fields bf[] and bop[] */ } rhi_blend;
typedef enum { RHI_BF_ZERO = 0, RHI_BF_ONE, RHI_BF_SRC_COLOR, RHI_BF_ONE_MINUS_SRC_COLOR, RHI_BF_SRC_ALPHA, RHI_BF_ONE_MINUS_SRC_ALPHA,
               RHI_BF_DST_ALPHA, RHI_BF_ONE_MINUS_DST_ALPHA, RHI_BF_DST_COLOR, RHI_BF_ONE_MINUS_DST_COLOR, RHI_BF_SRC_ALPHA_SATURATE } rhi_blend_factor;
typedef enum { RHI_BOP_ADD = 0, RHI_BOP_SUBTRACT, RHI_BOP_REVERSE_SUBTRACT, RHI_BOP_MIN, RHI_BOP_MAX } rhi_blend_op;
typedef struct {
    uint8_t depth_test;
    uint8_t depth_write_off;     /* 1 = does not write depth */
    uint8_t depth_func;          /* rhi_depth_func */
    uint8_t cull;                /* rhi_cull */
    uint8_t front_cw;            /* 1 = front faces are the clockwise ones (camera with flipped y) */
    uint8_t blend;               /* rhi_blend */
    uint8_t bf[4];               /* RHI_BLEND_CUSTOM: factores src_rgb, dst_rgb, src_alpha, dst_alpha (rhi_blend_factor) */
    uint8_t bop[2];              /* RHI_BLEND_CUSTOM: rgb and alpha operation (rhi_blend_op) */
    uint8_t color_write_off;     /* 1 = does not write color (depth pass) */
    uint8_t wireframe;
    uint8_t scissor;             /* 1 = uses scissor_rect {x, y, w, h} */
    float bias_factor, bias_units;   /* depth offset (polygon offset); 0,0 = none */
    int scissor_rect[4];
} rhi_state;
typedef enum { RHI_ACCESS_READ = 0, RHI_ACCESS_WRITE, RHI_ACCESS_READ_WRITE } rhi_access;
typedef enum { RHI_FILTER_NEAREST = 0, RHI_FILTER_LINEAR } rhi_filter;
typedef enum { RHI_MIP_NONE = 0, RHI_MIP_LINEAR } rhi_mip_mode;      /* RHI_MIP_LINEAR = trilineal */
typedef enum { RHI_WRAP_REPEAT = 0, RHI_WRAP_CLAMP, RHI_WRAP_BORDER_WHITE } rhi_wrap;   /* BORDER_WHITE: outside the texture reads 1.0 (shadows) */
typedef struct {
    rhi_filter min_filter, mag_filter;
    rhi_mip_mode mip_mode;
    rhi_wrap wrap_u, wrap_v;
} rhi_sampler_desc;
typedef struct {
    rhi_format format;
    uint32_t width, height;
    uint32_t mip_levels;      /* levels the texture will have; 0 = full chain (generated) */
    rhi_sampler_desc sampler;
    /* Data textures (float formats): allocated whole (all levels) on creation. */
    uint32_t layers;          /* > 1: 2D array of `layers` layers */
    uint8_t cube;             /* 1: cubemap (6 caras cuadradas width x width) */
    uint8_t storage;          /* 1: written from compute as an image (rhi_texture_bind_image) */
} rhi_texture_desc;

/* ---- Render targets ----
   A target is a color texture (sampled afterwards) plus, optionally, its own depth buffer that is not
   sampled. The target owns both. In Vulkan it is a dynamic rendering pass. */
typedef struct rhi_target rhi_target;
typedef struct {
    uint32_t width, height;
    rhi_format color_format;     /* RGBA8, RG8, R8, RG16F, RGBA16F, or D32F = sampleable depth only (shadows) */
    uint8_t has_depth;           /* 1 = profundidad D24 propia */
    rhi_sampler_desc sampler;    /* how the color is sampled afterwards */
    uint8_t depth_sampled;       /* 1 = that depth is a sampleable texture (SSAO, clouds); implies has_depth */
    /* second color attachment (MRT, Vulkan only; GL ignores it and rhi_target_color2 gives NULL). Only programs whose
       fragment shader declares `layout(location = 1) out` write it, and never while blending (transparent things);
       a color clear also clears it, to 0 */
    uint8_t has_color2;
    rhi_format color2_format;
} rhi_target_desc;
#define RHI_CLEAR_COLOR 1
#define RHI_CLEAR_DEPTH 2

/* ---- Shader programs ----
   GLSL source (GL backend). The Vulkan backend compiles the same GLSL to SPIR-V at build time and resolves by
   reflection the loose uniforms `rhi_uniform_*(name)` into a uniform block uploaded before each draw: this way the
   ~1,900 current uses keep their shape. A compute program carries only `compute`. */
typedef struct rhi_program rhi_program;
uint64_t rhi_shader_hash(const char *src);   /* FNV-1a 64: key of the precompiled SPIR-V */
typedef struct {
    const char *vertex, *tess_control, *tess_eval, *fragment, *compute;
} rhi_program_desc;

/* ---- A backend's operations table ---- */
typedef struct {
    const char *name;
    rhi_buffer *(*buffer_create)(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data);
    void (*buffer_update)(rhi_buffer *b, size_t offset, size_t size, const void *data);
    void (*buffer_destroy)(rhi_buffer *b);
    rhi_geometry *(*geometry_create)(const rhi_vertex_layout *layout, rhi_buffer *vertices, rhi_buffer *indices, rhi_index_type index_type);
    rhi_geometry *(*geometry_create_multi)(const rhi_vertex_layout *layouts, rhi_buffer *const *vbs, int n, rhi_buffer *indices, rhi_index_type index_type);
    void (*buffer_respecify)(rhi_buffer *b, size_t size, const void *data);
    void (*draw_indexed_instanced)(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index, uint32_t instance_count);
    void (*geometry_destroy)(rhi_geometry *g);
    void (*draw_indexed)(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index);
    void (*draw)(rhi_geometry *g, rhi_topology topo, uint32_t first_vertex, uint32_t vertex_count);
    void (*geometry_unbind)(void);
    rhi_texture *(*texture_create)(const rhi_texture_desc *d);
    void (*texture_upload_level)(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size);
    void (*texture_generate_mips)(rhi_texture *t);
    void (*texture_bind)(rhi_texture *t, int unit);
    void (*texture_update)(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data);
    void (*texture_bind_image)(rhi_texture *t, int unit, rhi_access access, uint32_t level, int layered);
    void (*texture_destroy)(rhi_texture *t);
    rhi_target *(*target_create)(const rhi_target_desc *d);
    void (*target_destroy)(rhi_target *t);
    void (*target_bind)(rhi_target *t);
    rhi_target *(*target_create_view)(void);
    void (*target_attach)(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer);
    void (*viewport)(int x, int y, int w, int h);
    void (*clear)(int flags, float r, float g, float b, float a);
    rhi_program *(*program_create)(const rhi_program_desc *d, char *error, size_t error_size);
    void (*program_destroy)(rhi_program *p);
    void (*program_use)(rhi_program *p);
    int (*program_uniform_location)(rhi_program *p, const char *name);
    void (*uniform_mat4)(rhi_program *p, const char *name, const float *m, int count);
    void (*uniform_mat3)(rhi_program *p, const char *name, const float *m);
    void (*uniform_f)(rhi_program *p, const char *name, int n, const float *v);
    void (*uniform_i)(rhi_program *p, const char *name, int v);
    void (*dispatch)(rhi_program *p, int gx, int gy, int gz);
    void (*image_barrier)(void);
    void (*uniform_v4)(rhi_program *p, const char *name, int count, const float *v);
    void (*uniform_u4)(rhi_program *p, const char *name, const uint32_t *v);
    rhi_texture *(*capture)(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h);
    void (*set_state)(const rhi_state *s, const rhi_state *prev);
    void (*read_viewport)(int v[4]);
    uint32_t (*texture_id)(const rhi_texture *t);
    uint32_t (*target_fbo)(const rhi_target *t);
    void (*bind_fbo)(uint32_t id);
    uint32_t (*current_fbo)(void);
    void (*bind_tex_id)(uint32_t id, int unit);
    uint32_t (*buffer_id)(const rhi_buffer *b);
    uint32_t (*geometry_vao)(const rhi_geometry *g);
    rhi_texture *(*target_color)(rhi_target *t);
    rhi_texture *(*target_depth)(rhi_target *t);
    void (*read_state)(rhi_state *out);      /* reads the real API state (GL only; does nothing in Vulkan) */
    void (*texture_set_sampler)(rhi_texture *t, const rhi_sampler_desc *sd);
    int (*program_attrib_location)(rhi_program *p, const char *name);   /* vertex shader input by name; -1 = not present */
    /* GPU-driven drawing (NULL in backends without it: rhi_gpu_driven() says 0) */
    void (*buffer_bind_storage)(rhi_buffer *b, int unit);
    void (*draw_indexed_indirect)(rhi_geometry *g, rhi_topology topo, rhi_buffer *args, size_t offset);
    void (*buffer_barrier)(void);
    int (*gpu_driven)(void);
    void (*compute_batch)(int on);
    rhi_texture *(*target_color2)(rhi_target *t);   /* NULL = backend without a second attachment */
} rhi_backend_ops;

/* Picks the backend (GL by default). Must be called before creating resources. 0 = ok, -1 = not available. */
int rhi_select_backend(rhi_backend_id id);
const char *rhi_backend_name(void);
rhi_backend_id rhi_backend_current(void);
int rhi_backend_ready(void);                                   /* 0 = no backend yet (GL without libmod_3d loaded) */
/* Backends that do not live in libbggfx register when their module loads (libmod_3d registers the GL one). */
void rhi_register_backend(rhi_backend_id id, const rhi_backend_ops *ops);

rhi_buffer *rhi_buffer_create(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data);
void rhi_buffer_update(rhi_buffer *b, size_t offset, size_t size, const void *data);
void rhi_buffer_destroy(rhi_buffer *b);

rhi_geometry *rhi_geometry_create(const rhi_vertex_layout *layout, rhi_buffer *vertices, rhi_buffer *indices, rhi_index_type index_type);
/* Several vertex buffers (n <= RHI_MAX_VERTEX_BUFFERS): e.g. the mesh (per vertex) + matrices (per instance). */
rhi_geometry *rhi_geometry_create_multi(const rhi_vertex_layout *layouts, rhi_buffer *const *vbs, int n, rhi_buffer *indices, rhi_index_type index_type);
/* Changes the size and contents of the buffer (in Vulkan a new buffer; geometries using it update by themselves). */
void rhi_buffer_respecify(rhi_buffer *b, size_t size, const void *data);
void rhi_draw_indexed_instanced(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index, uint32_t instance_count);
/* Shortcut: geometry of interleaved floats only (attr 0..n-1 with comps[i] components), no indices. Also returns the buffer. */
rhi_geometry *rhi_geometry_create_floats(rhi_usage usage, const void *data, size_t bytes, int n_attrs, const int *comps, rhi_buffer **vb_out);
/* Geometry without attributes: vertices are generated by the shader with gl_VertexID (screen triangle, drops...). */
rhi_geometry *rhi_geometry_create_empty(void);
void rhi_geometry_destroy(rhi_geometry *g);
void rhi_draw_indexed(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index);
void rhi_draw(rhi_geometry *g, rhi_topology topo, uint32_t first_vertex, uint32_t vertex_count);
/* Draws leave the geometry bound (several draws in a row do not pay an unbind each); call this when a batch of draws
   ends. Equivalent to the glBindVertexArray(0) that closed each drawing loop. */
void rhi_geometry_unbind(void);

rhi_texture *rhi_texture_create(const rhi_texture_desc *d);
/* data: RGBA8 pixels or compressed blocks; size = bytes of the level (only used by compressed formats) */
void rhi_texture_upload_level(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size);
void rhi_texture_generate_mips(rhi_texture *t);
/* Uploads a region of one level and one layer (or cube face 0..5). data: floats (float formats) or RGBA8; NULL = uploads nothing. */
void rhi_texture_update(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data);
/* Binds a level as a compute image on unit `unit`; layered = all layers of the array. */
void rhi_texture_bind_image(rhi_texture *t, int unit, rhi_access access, uint32_t level, int layered);
/* Changes the sampling of an existing texture (libbggfx 2D changes image filter/wrap on the fly). */
void rhi_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd);
void rhi_texture_bind(rhi_texture *t, int unit);   /* provisional: in Vulkan it will be bound through a descriptor set */
void rhi_texture_destroy(rhi_texture *t);
/* Size in bytes of a compressed level (4x4 blocks) */
size_t rhi_format_level_size(rhi_format f, uint32_t w, uint32_t h);

rhi_target *rhi_target_create(const rhi_target_desc *d);      /* NULL if the framebuffer is incomplete */
void rhi_target_destroy(rhi_target *t);
rhi_texture *rhi_target_depth(rhi_target *t);                 /* the sampleable depth (NULL if not requested) */
rhi_texture *rhi_target_color(rhi_target *t);                 /* the color texture, to sample it */
rhi_texture *rhi_target_color2(rhi_target *t);                /* the second color attachment (NULL if none or not supported) */
void rhi_target_bind(rhi_target *t);
/* Target without its own texture: a level/face of an existing texture is attached (IBL cubemap, shadow layers...).
   rhi_target_attach leaves the target active. Destroying the target does not destroy the texture. */
rhi_target *rhi_target_create_view(void);
void rhi_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer);                          /* NULL = the screen (default framebuffer) */
void rhi_viewport(int x, int y, int w, int h);
void rhi_clear(int flags, float r, float g, float b, float a);


void rhi_set_state(const rhi_state *s);
/* Single-field changes, one by one like the GL calls they replace (always applied, without comparing): they allow
   migrating old code mechanically. In Vulkan they only mark pending state, baked into the next draw's pipeline. */
void rhi_set_depth_test(int on);
void rhi_set_depth_write(int on);
void rhi_set_depth_func(rhi_depth_func f);
void rhi_set_cull(rhi_cull c);
void rhi_set_front_cw(int cw);
void rhi_set_blend(rhi_blend b);
void rhi_set_blend_custom(rhi_blend_factor src_rgb, rhi_blend_factor dst_rgb, rhi_blend_factor src_a, rhi_blend_factor dst_a, rhi_blend_op op_rgb, rhi_blend_op op_a);
void rhi_set_color_write(int on);
void rhi_set_wireframe(int on);
void rhi_set_depth_bias(float factor, float units);
void rhi_set_scissor(int on, int x, int y, int w, int h);
void rhi_get_state(rhi_state *out);        /* the last state set (to save and restore) */
void rhi_get_viewport(int v[4]);           /* the last viewport set (after rhi_state_sync, the real one) */
void rhi_state_sync(void);                 /* re-reads the real state (GL) after foreign code: call at the start of a 3D frame */
void rhi_state_invalidate(void);           /* foreign code (2D, SDL_gpu) touched the state: the next rhi_set_state applies it whole */
/* A pass: activates the target (NULL = screen), sets the viewport and clears what is requested. */
void rhi_begin_pass(rhi_target *t, int vx, int vy, int vw, int vh, int clear_flags, float r, float g, float b, float a);

/* Returns NULL and fills `error` (compiler/linker text) on failure. */
rhi_program *rhi_program_create(const rhi_program_desc *d, char *error, size_t error_size);
void rhi_program_destroy(rhi_program *p);
void rhi_program_use(rhi_program *p);                 /* provisional: in Vulkan it will be bound with the pipeline */
int rhi_program_uniform_location(rhi_program *p, const char *name);   /* GL: location; Vulkan: >= 0 if the uniform or sampler exists */
int rhi_program_attrib_location(rhi_program *p, const char *name);    /* location of a vertex shader input, -1 = not present */
void rhi_uniform_mat4(rhi_program *p, const char *name, const float *m, int count);   /* count matrices 4x4 columna-mayor */
void rhi_uniform_mat3(rhi_program *p, const char *name, const float *m);              /* 9 floats */
void rhi_uniform_float(rhi_program *p, const char *name, float x);
void rhi_uniform_vec2(rhi_program *p, const char *name, float x, float y);
void rhi_uniform_vec3(rhi_program *p, const char *name, float x, float y, float z);
void rhi_uniform_vec4(rhi_program *p, const char *name, float x, float y, float z, float w);
void rhi_uniform_vec4_array(rhi_program *p, const char *name, int count, const float *v);   /* count vec4 seguidos */
void rhi_uniform_uvec4(rhi_program *p, const char *name, const uint32_t *v);                /* uvec4 */
void rhi_uniform_int(rhi_program *p, const char *name, int v);                        /* samplers too (texture unit) */
void rhi_dispatch(rhi_program *p, int gx, int gy, int gz);   /* compute: the program is already in use */
/* Copies the rectangle (x,y,w,h) of the active target into an own texture (the opaque scene for refraction, or its depth with
   RHI_FMT_D32F). Pass NULL the first time; returns the texture, which is reused (and reallocated if size/format changes).
   Formats: RGBA8, RGBA16F or D32F. In Vulkan a vkCmdCopyImage between passes. */
rhi_texture *rhi_capture(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h);
void rhi_image_barrier(void);                                /* compute image writes visible to later reads */
/* ---- GPU-driven drawing ----
   A RHI_BUFFER_STORAGE buffer is read/written from shaders as an SSBO (GLSL: layout(std430, binding = UNIT) buffer Name { ... };,
   bound with rhi_buffer_bind_storage(b, UNIT)) and can also be the per-instance vertex buffer of a geometry and the argument
   buffer of an indirect draw: a compute pass culls instances and writes both, the CPU never touches them.
   Storage buffers live in GPU memory; rhi_buffer_update on them is recorded in order with the rest of the frame (resetting
   counters before each culling pass is fine). */
typedef struct { uint32_t index_count, instance_count, first_index; int32_t vertex_offset; uint32_t first_instance; } rhi_indexed_indirect;   /* 20 bytes, as GL and Vulkan read it */
int  rhi_gpu_driven(void);                                    /* 1 = storage buffers + compute + indirect draws available */
void rhi_buffer_bind_storage(rhi_buffer *b, int unit);       /* NULL = unbinds */
/* One indexed draw whose rhi_indexed_indirect lives in `args` at `offset` (multiple of 4) */
void rhi_draw_indexed_indirect(rhi_geometry *g, rhi_topology topo, rhi_buffer *args, size_t offset);
/* storage buffer writes (compute) visible to what comes after: vertex fetch, indirect arguments, other dispatches */
void rhi_buffer_barrier(void);
/* Dispatches between rhi_compute_batch(1) and rhi_compute_batch(0) write disjoint data: no barrier between them, one at the
   end (writes visible to draws, indirect arguments and later dispatches). Each dispatch otherwise waits for all earlier work. */
void rhi_compute_batch(int on);
/* counters of the uniform location cache (for the renderer PERF) */
extern unsigned int rhi_uloc_gl_calls, rhi_uloc_full;

/* ---- TRANSITIONAL bridge to code that still uses GL directly ----
   They only exist with the GL backend; they will disappear when callers migrate (see RHI_PLAN.md). */
uint32_t rhi_gl_buffer_id(const rhi_buffer *b);
uint32_t rhi_gl_geometry_vao(const rhi_geometry *g);
uint32_t rhi_gl_texture_id(const rhi_texture *t);
void rhi_texture_bind_gl(uint32_t id, int unit);   /* transitional: binds a GL id, through the RHI if it knows it */
uint32_t rhi_gl_program_id(const rhi_program *p);
uint32_t rhi_gl_target_fbo(const rhi_target *t);   /* the renderer still passes raw GL FBOs (fsr/smaa/mirror) */
void rhi_gl_target_bind_raw(uint32_t fbo);          /* equivale a glBindFramebuffer(GL_FRAMEBUFFER, fbo) */
uint32_t rhi_gl_target_current(void);               /* the FBO bound now */

extern const rhi_backend_ops rhi_gl_ops;
extern const rhi_backend_ops rhi_vk_ops;   /* only if compiled with G3D_HAVE_VULKAN */
int rhi_vk_available(void);                 /* 0 = no Vulkan loader (libvulkan / vulkan-1.dll) on this machine */
int rhi_vk_init(void *sdl_window);          /* SDL_Window created with SDL_WINDOW_VULKAN; 0 = ok */
const char *rhi_vk_device_name(void);       /* the chosen GPU (after rhi_vk_init) */
int rhi_vk_device_type(void);                /* VkPhysicalDeviceType of the chosen device; -1 without Vulkan */
int rhi_vk_has_compute(void);                /* compute with storage images */
int rhi_vk_has_tessellation(void);
int rhi_vk_max_texture_size(void);
void rhi_vk_set_vsync(int mode);       /* 1 = FIFO, 0 = no wait, -1 = adaptive (like SDL_GL_SetSwapInterval) */
/* Ray tracing (Vulkan with VK_KHR_ray_query; see vulkan/g_rhi_vk_rt.c). Shaders use it with
   `uniform accelerationStructureEXT name;` + rayQueryEXT: the backend binds the frame's TLAS there. */
typedef struct rhi_blas rhi_blas;
int  rhi_vk_rt_supported(void);
rhi_blas *rhi_vk_blas_create(const float *pos, const float *uv, size_t stride, uint32_t nverts, const uint32_t *idx, uint32_t nidx, int dynamic);
void rhi_vk_blas_update(rhi_blas *b, const float *pos, size_t stride);   /* dinamica: posiciones nuevas, misma topologia */
void rhi_vk_blas_destroy(rhi_blas *b);
void rhi_vk_tlas_begin(void);
void rhi_vk_tlas_add(rhi_blas *b, const float *m16, uint32_t mask, int tex, uint32_t rgba, uint32_t flags, const float *emis3);   /* m16: 4x4 column-major (Mat4); tex: rhi_vk_rt_texture_slot */
int  rhi_vk_rt_reflections(void);                                      /* there is an instance/texture table for reflections (set 2) */
int  rhi_vk_rt_texture_slot(rhi_texture *t);                           /* slot of the texture in that table (-1 if it does not fit or is not 2D) */
void rhi_vk_tlas_build(void);                                          /* records the TLAS (outside passes) */
int  rhi_vk_rt_stats(int *blas_built, int *refits);                    /* instances of the last TLAS; resets the counters */
void rhi_vk_resize(void);                     /* the window changed size: the swapchain is rebuilt at the start of the next frame */
int rhi_vk_screen_flip_h(void);             /* screen height if the current target is the screen (its gl_FragCoord origin is at the top), otherwise 0 */
void rhi_vk_begin_frame(void);
/* Benchmark: called once per frame (a few frames late, when the GPU finished it) with what each marked stage took on the
   GPU and the whole frame. Turns the pass timestamps on; NULL turns the callback off. */
typedef void (*rhi_vk_pass_cb)(int n, const char *const *labels, const double *ms, double total_ms);
void rhi_vk_set_pass_callback(rhi_vk_pass_cb cb);
/* programs and pipelines created since the last call and the ms they took (then back to 0) */
void rhi_vk_creation_stats(int *n, double *ms);
void rhi_vk_gpu_mark(const char *label);   /* G3D_VK_GPUPASS=1: GPU timestamp named after the stage that just ended (outside or inside a pass) */
void rhi_vk_screen_size(int *w, int *h);
int rhi_vk_read_pixels(rhi_texture *t, int x, int y, int w, int h, void *dst);   /* RGBA8, rows top to bottom; t NULL = the screen */
void rhi_vk_present(void);
void rhi_vk_shutdown(void);
/* Host with its own Vulkan (BennuGD3 and its sdl-gpu): 3D uses its device and draws into its own RGBA8 image that the
   host draws; rhi_vk_present submits it to its queue and leaves it in VK_IMAGE_LAYOUT_GENERAL (does not present). The pointers are
   the Vulkan objects (VkInstance, VkPhysicalDevice, VkDevice, VkQueue, PFN_vkGetInstanceProcAddr, VkDeviceCreateInfo *). */
int  rhi_vk_host_device_request(void *instance, void *physical, void *get_instance_proc_addr, uint32_t api_version, void *device_create_info);
int  rhi_vk_init_host(void *instance, void *physical, void *device, void *queue, uint32_t queue_family, void *get_instance_proc_addr, int w, int h);
void rhi_vk_host_resize(int w, int h);
int  rhi_vk_host_screen(uint64_t *image, uint64_t *view, int *w, int *h);   /* the 3D screen image; 0 = ok */
int  rhi_vk_is_host(void);
/* Native access, for libraries that record their own Vulkan commands (third party upscalers). Pointers = Vulkan objects. */
typedef struct { void *instance, *physical, *device, *queue; uint32_t queue_family; void *get_instance_proc_addr, *get_device_proc_addr;
                 int upscaler_exts; /* 1 = the device was created with the extensions upscalers ask for (DLSS) */ } rhi_vk_native_info;
int   rhi_vk_native(rhi_vk_native_info *out);                     /* 0 = ok */
int   rhi_vk_texture_native(rhi_texture *t, uint64_t *image, uint64_t *view, uint32_t *vk_format, uint32_t *w, uint32_t *h);
void *rhi_vk_external_begin(rhi_texture **read, int nread, rhi_texture **write, int nwrite);   /* VkCommandBuffer outside passes */
void  rhi_vk_external_end(void);

/* Console messages of the RHI, by level: 1 errors, 2 warnings (default), 3 info, 4 debug; 0 silent.
   The first call reads the G3D_LOG environment variable (0-4 or off, error, warn, info, debug). */
int   rhi_log_level(void);
int   rhi_set_log_level(int level);         /* returns the previous one */
void  rhi_log(int level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

#ifdef __cplusplus
}
#endif
#endif
