/* libmod_3d_rhi.c - RHI dispatch to the chosen backend (see libmod_3d_rhi.h) */
#include "g_rhi.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

/* ---- messages: "RHI: " + text on stderr (errors, warnings) or stdout (info, debug) */
static int g_rhi_log = -1;
int rhi_log_level(void) {
    if (g_rhi_log < 0) {
        static const char *names[] = { "off", "error", "warn", "info", "debug" };
        const char *e = getenv("G3D_LOG");
        g_rhi_log = 2;
        if (e && *e >= '0' && *e <= '9') g_rhi_log = atoi(e) > 4 ? 4 : atoi(e);
        else if (e) for (int i = 0; i < 5; i++) if (!strncmp(e, names[i], strlen(names[i]))) g_rhi_log = i;
    }
    return g_rhi_log;
}
int rhi_set_log_level(int level) { int old = rhi_log_level(); g_rhi_log = level < 0 ? 0 : level > 4 ? 4 : level; return old; }
void rhi_log(int level, const char *fmt, ...) {
    if (level < 1 || rhi_log_level() < level) return;
    static const char *prefix[] = { "", "RHI error: ", "RHI warning: ", "RHI: ", "RHI: " };
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    while (n && line[n - 1] == '\n') line[--n] = 0;
#ifdef __ANDROID__      /* to logcat (adb logcat -s g3d) */
    { extern int __android_log_print(int, const char *, const char *, ...);
      __android_log_print(level <= 1 ? 6 : level == 2 ? 5 : 4, "g3d", "%s%s", prefix[level], line); }
#else
    fprintf(level <= 2 ? stderr : stdout, "%s%s\n", prefix[level], line);
#endif
}

/* The GL backend is provided by libmod_3d (rhi_register_backend when the module loads); Vulkan lives in libbggfx (vulkan/). */
static const rhi_backend_ops *ops_tab[2];
static const rhi_backend_ops *B = NULL;
static rhi_backend_id B_id = RHI_BACKEND_GL;
void rhi_register_backend(rhi_backend_id id, const rhi_backend_ops *ops) {
    if ((int)id < 0 || (int)id > 1) return;
    ops_tab[id] = ops;
    if (!B && id == RHI_BACKEND_GL) { B = ops; B_id = id; }   /* GL by default until someone picks another */
}

uint32_t rhi_gl_texture_id(const rhi_texture *t) { return t ? B->texture_id(t) : 0; }
uint32_t rhi_gl_target_fbo(const rhi_target *t) { return t ? B->target_fbo(t) : 0; }
void rhi_gl_target_bind_raw(uint32_t id) { B->bind_fbo(id); }
uint32_t rhi_gl_target_current(void) { return B->current_fbo(); }
void rhi_texture_bind_gl(uint32_t id, int unit) { B->bind_tex_id(id, unit); }
uint32_t rhi_gl_buffer_id(const rhi_buffer *b) { return b ? B->buffer_id(b) : 0; }
uint32_t rhi_gl_geometry_vao(const rhi_geometry *g) { return g ? B->geometry_vao(g) : 0; }
void rhi_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd) { if (t && sd) B->texture_set_sampler(t, sd); }
rhi_texture *rhi_target_color(rhi_target *t) { return t ? B->target_color(t) : NULL; }
rhi_texture *rhi_target_color2(rhi_target *t) { return (t && B->target_color2) ? B->target_color2(t) : NULL; }
rhi_texture *rhi_target_depth(rhi_target *t) { return t ? B->target_depth(t) : NULL; }
int rhi_select_backend(rhi_backend_id id) {
#ifdef G3D_HAVE_VULKAN
    if (id == RHI_BACKEND_VULKAN && !ops_tab[id]) ops_tab[id] = &rhi_vk_ops;
#endif
    if ((int)id < 0 || (int)id > 1 || !ops_tab[id]) return -1;   /* that backend is not compiled in (or GL without libmod_3d) */
    B = ops_tab[id]; B_id = id;
    return 0;
}
rhi_backend_id rhi_backend_current(void) { return B_id; }
int rhi_backend_ready(void) { return B != NULL; }
const char *rhi_backend_name(void) { return B ? B->name : "none"; }

rhi_buffer *rhi_buffer_create(rhi_buffer_kind k, rhi_usage u, size_t size, const void *data) { return B->buffer_create(k, u, size, data); }
void rhi_buffer_update(rhi_buffer *b, size_t off, size_t size, const void *data) { if (b) B->buffer_update(b, off, size, data); }
void rhi_buffer_destroy(rhi_buffer *b) { if (b) B->buffer_destroy(b); }
rhi_geometry *rhi_geometry_create(const rhi_vertex_layout *l, rhi_buffer *v, rhi_buffer *i, rhi_index_type t) { return B->geometry_create(l, v, i, t); }
void rhi_geometry_destroy(rhi_geometry *g) { if (g) B->geometry_destroy(g); }
void rhi_draw_indexed(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first) { B->draw_indexed(g, t, n, first); }
void rhi_draw(rhi_geometry *g, rhi_topology t, uint32_t first, uint32_t n) { B->draw(g, t, first, n); }
rhi_texture *rhi_texture_create(const rhi_texture_desc *d) { return B->texture_create(d); }
void rhi_texture_upload_level(rhi_texture *t, uint32_t l, uint32_t w, uint32_t h, const void *data, size_t size) { B->texture_upload_level(t, l, w, h, data, size); }
void rhi_texture_generate_mips(rhi_texture *t) { B->texture_generate_mips(t); }
void rhi_texture_update(rhi_texture *t, uint32_t lv, uint32_t ly, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *d) { B->texture_update(t, lv, ly, x, y, w, h, d); }
void rhi_texture_bind_image(rhi_texture *t, int u, rhi_access a, uint32_t lv, int lay) { B->texture_bind_image(t, u, a, lv, lay); }
void rhi_texture_bind(rhi_texture *t, int unit) { if (t) B->texture_bind(t, unit); }
void rhi_texture_destroy(rhi_texture *t) { if (t) B->texture_destroy(t); }
size_t rhi_format_level_size(rhi_format f, uint32_t w, uint32_t h) {
    size_t block = (f == RHI_FMT_BC1) ? 8 : 16;
    if (f == RHI_FMT_RGBA8) return (size_t)w * h * 4;
    return (size_t)((w + 3) / 4) * ((h + 3) / 4) * block;
}
/* G3D_DUMP_SHADERS=<dir>: dumps every program created (a folder of <hash>.{vert,tesc,tese,frag,comp} files) to
   prepare the SPIR-V of the Vulkan backend at build time. The hash (FNV-1a 64) is the lookup key. */
static uint64_t fnv64(uint64_t h, const char *s) { if (!s) return h; for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ull; } return h ^ 0xff; }
uint64_t rhi_shader_hash(const char *src) { return fnv64(1469598103934665603ull, src); }
static void dump_shaders(const rhi_program_desc *d) {
    const char *dir = getenv("G3D_DUMP_SHADERS"); if (!dir || !*dir) return;
    const char *src[5] = { d->vertex, d->tess_control, d->tess_eval, d->fragment, d->compute };
    static const char *ext[5] = { "vert", "tesc", "tese", "frag", "comp" };
    for (int i = 0; i < 5; i++) {
        if (!src[i]) continue;
        char path[512]; snprintf(path, sizeof(path), "%s/%016llx.%s", dir, (unsigned long long)rhi_shader_hash(src[i]), ext[i]);
        FILE *f = fopen(path, "wb"); if (f) { fputs(src[i], f); fclose(f); }
    }
    char man[512]; snprintf(man, sizeof(man), "%s/programs.txt", dir);   /* one line per program: hash of each stage (0 = none) */
    FILE *m = fopen(man, "ab");
    if (m) { for (int i = 0; i < 5; i++) fprintf(m, "%016llx ", (unsigned long long)(src[i] ? rhi_shader_hash(src[i]) : 0)); fputc('\n', m); fclose(m); }
}
rhi_program *rhi_program_create(const rhi_program_desc *d, char *e, size_t n) { dump_shaders(d); return B->program_create(d, e, n); }
void rhi_program_destroy(rhi_program *p) { if (p) B->program_destroy(p); }
void rhi_program_use(rhi_program *p) { if (p) B->program_use(p); }
int rhi_program_uniform_location(rhi_program *p, const char *name) { return p ? B->program_uniform_location(p, name) : -1; }
int rhi_program_attrib_location(rhi_program *p, const char *name) { return p && B->program_attrib_location ? B->program_attrib_location(p, name) : -1; }
void rhi_uniform_mat4(rhi_program *p, const char *n, const float *m, int c) { B->uniform_mat4(p, n, m, c); }
void rhi_uniform_mat3(rhi_program *p, const char *n, const float *m) { B->uniform_mat3(p, n, m); }
void rhi_uniform_float(rhi_program *p, const char *n, float x) { B->uniform_f(p, n, 1, &x); }
void rhi_uniform_vec2(rhi_program *p, const char *n, float x, float y) { float v[2] = { x, y }; B->uniform_f(p, n, 2, v); }
void rhi_uniform_vec3(rhi_program *p, const char *n, float x, float y, float z) { float v[3] = { x, y, z }; B->uniform_f(p, n, 3, v); }
void rhi_uniform_vec4(rhi_program *p, const char *n, float x, float y, float z, float w) { float v[4] = { x, y, z, w }; B->uniform_f(p, n, 4, v); }
void rhi_uniform_int(rhi_program *p, const char *n, int v) { B->uniform_i(p, n, v); }
void rhi_dispatch(rhi_program *p, int gx, int gy, int gz) { if (p) B->dispatch(p, gx, gy, gz); }
void rhi_uniform_vec4_array(rhi_program *p, const char *n, int c, const float *v) { B->uniform_v4(p, n, c, v); }
void rhi_uniform_uvec4(rhi_program *p, const char *n, const uint32_t *v) { B->uniform_u4(p, n, v); }
void rhi_image_barrier(void) { B->image_barrier(); }
int rhi_gpu_driven(void) { return B && B->gpu_driven && B->draw_indexed_indirect && B->gpu_driven(); }
void rhi_buffer_bind_storage(rhi_buffer *b, int unit) { if (B->buffer_bind_storage) B->buffer_bind_storage(b, unit); }
void rhi_draw_indexed_indirect(rhi_geometry *g, rhi_topology t, rhi_buffer *args, size_t off) { if (g && args && B->draw_indexed_indirect) B->draw_indexed_indirect(g, t, args, off); }
void rhi_buffer_barrier(void) { if (B->buffer_barrier) B->buffer_barrier(); }
void rhi_compute_batch(int on) { if (B->compute_batch) B->compute_batch(on); else if (!on) rhi_buffer_barrier(); }
rhi_texture *rhi_capture(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h) { return B->capture(prev, fmt, x, y, w, h); }
void rhi_geometry_unbind(void) { B->geometry_unbind(); }
rhi_geometry *rhi_geometry_create_multi(const rhi_vertex_layout *l, rhi_buffer *const *v, int n, rhi_buffer *i, rhi_index_type t) { return B->geometry_create_multi(l, v, n, i, t); }
void rhi_buffer_respecify(rhi_buffer *b, size_t size, const void *data) { if (b) B->buffer_respecify(b, size, data); }
void rhi_draw_indexed_instanced(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first, uint32_t inst) { B->draw_indexed_instanced(g, t, n, first, inst); }
rhi_target *rhi_target_create(const rhi_target_desc *d) { return B->target_create(d); }
rhi_target *rhi_target_create_view(void) { return B->target_create_view(); }
void rhi_target_attach(rhi_target *t, rhi_texture *tex, uint32_t lv, uint32_t ly) { B->target_attach(t, tex, lv, ly); }
void rhi_target_destroy(rhi_target *t) { if (t) B->target_destroy(t); }
void rhi_target_bind(rhi_target *t) { B->target_bind(t); }
static int g_vp[4];
void rhi_viewport(int x, int y, int w, int h) { g_vp[0] = x; g_vp[1] = y; g_vp[2] = w; g_vp[3] = h; B->viewport(x, y, w, h); }
void rhi_clear(int flags, float r, float g, float b, float a) { B->clear(flags, r, g, b, a); }

rhi_geometry *rhi_geometry_create_floats(rhi_usage usage, const void *data, size_t bytes, int n_attrs, const int *comps, rhi_buffer **vb_out) {
    rhi_vertex_layout lay = {0};
    uint32_t off = 0;
    for (int i = 0; i < n_attrs && i < RHI_MAX_VERTEX_ATTRS; i++) {
        lay.attrs[i].location = (uint8_t)i; lay.attrs[i].components = (uint8_t)comps[i]; lay.attrs[i].type = RHI_ATTR_FLOAT;
        lay.attrs[i].offset = off; off += (uint32_t)comps[i] * 4;
    }
    lay.stride = off; lay.attr_count = n_attrs;
    rhi_buffer *vb = rhi_buffer_create(RHI_BUFFER_VERTEX, usage, bytes, data);
    if (vb_out) *vb_out = vb;
    return rhi_geometry_create(&lay, vb, NULL, RHI_INDEX_NONE);
}

rhi_geometry *rhi_geometry_create_empty(void) { return B->geometry_create_multi(NULL, NULL, 0, NULL, RHI_INDEX_NONE); }

/* Current known state; backends receive the new one and the previous one to apply only the differences. */
static rhi_state g_state;
static int g_state_valid = 0;
void rhi_set_state(const rhi_state *s) {
    /* While there are GL state calls left outside the RHI the cache is not reliable: the whole state is applied every time.
       Set RHI_STATE_CACHE to 1 when the migration is finished. */
#ifndef RHI_STATE_CACHE
#define RHI_STATE_CACHE 0
#endif
    B->set_state(s, (RHI_STATE_CACHE && g_state_valid) ? &g_state : NULL);
    g_state = *s; g_state_valid = 1;
}
void rhi_get_state(rhi_state *out) { *out = g_state; }
void rhi_state_invalidate(void) { g_state_valid = 0; }
void rhi_begin_pass(rhi_target *t, int vx, int vy, int vw, int vh, int clear_flags, float r, float g, float b, float a) {
    B->target_bind(t);
    rhi_viewport(vx, vy, vw, vh);
    if (clear_flags) B->clear(clear_flags, r, g, b, a);
}

/* A field: always applied (the previous state passed to the backend differs only in that field, marked invalid). */
#define RHI_SETTER(NAME, ARGS, MARK, SET) \
    void NAME ARGS { rhi_state p = g_state; MARK; SET; B->set_state(&g_state, &p); }
RHI_SETTER(rhi_set_depth_test,  (int on),            p.depth_test = 0xFF,       g_state.depth_test = on ? 1 : 0)
RHI_SETTER(rhi_set_depth_write, (int on),            p.depth_write_off = 0xFF,  g_state.depth_write_off = on ? 0 : 1)
RHI_SETTER(rhi_set_depth_func,  (rhi_depth_func f),  p.depth_func = 0xFF,       g_state.depth_func = (uint8_t)f)
RHI_SETTER(rhi_set_cull,        (rhi_cull c),        p.cull = 0xFF,             g_state.cull = (uint8_t)c)
RHI_SETTER(rhi_set_front_cw,    (int cw),            p.front_cw = 0xFF,         g_state.front_cw = cw ? 1 : 0)
RHI_SETTER(rhi_set_blend,       (rhi_blend b),       p.blend = 0xFF,            g_state.blend = (uint8_t)b)
RHI_SETTER(rhi_set_color_write, (int on),            p.color_write_off = 0xFF,  g_state.color_write_off = on ? 0 : 1)
RHI_SETTER(rhi_set_wireframe,   (int on),            p.wireframe = 0xFF,        g_state.wireframe = on ? 1 : 0)
void rhi_set_depth_bias(float f, float u) {
    rhi_state p = g_state; p.bias_factor = __builtin_nanf(""); p.bias_units = __builtin_nanf("");
    g_state.bias_factor = f; g_state.bias_units = u; B->set_state(&g_state, &p);
}
void rhi_set_scissor(int on, int x, int y, int w, int h) {
    rhi_state p = g_state; p.scissor = 0xFF; p.scissor_rect[0] = ~x;
    g_state.scissor = on ? 1 : 0; g_state.scissor_rect[0] = x; g_state.scissor_rect[1] = y; g_state.scissor_rect[2] = w; g_state.scissor_rect[3] = h;
    B->set_state(&g_state, &p);
}

void rhi_get_viewport(int v[4]) { memcpy(v, g_vp, sizeof g_vp); }
#ifdef __EMSCRIPTEN__
/* WebGL: reading state (getParameter) is very slow; the state the RHI believes it has is rewritten, which keeps GL just as in sync */
void rhi_state_sync(void) { B->set_state(&g_state, NULL); g_state_valid = 1; B->read_viewport(g_vp); }
#else
void rhi_state_sync(void) { rhi_state s = g_state; B->read_state(&s); g_state = s; g_state_valid = 1; B->read_viewport(g_vp); }
#endif

void rhi_set_blend_custom(rhi_blend_factor sr, rhi_blend_factor dr, rhi_blend_factor sa, rhi_blend_factor da, rhi_blend_op orgb, rhi_blend_op oa) {
    rhi_state p = g_state; p.blend = 0xFF;
    g_state.blend = RHI_BLEND_CUSTOM;
    g_state.bf[0] = (uint8_t)sr; g_state.bf[1] = (uint8_t)dr; g_state.bf[2] = (uint8_t)sa; g_state.bf[3] = (uint8_t)da;
    g_state.bop[0] = (uint8_t)orgb; g_state.bop[1] = (uint8_t)oa;
    B->set_state(&g_state, &p);
}
