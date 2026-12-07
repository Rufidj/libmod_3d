/*
 * libmod_3d_gpu2d.c - renderer de SDL_gpu sobre el RHI de libmod_3d (backend Vulkan)
 *
 * El 2D de BennuGD (libbggfx) habla con SDL_gpu, que en este motor es OpenGL. En Vulkan (PS5) no puede haber GL a la vez
 * sobre la misma pantalla, asi que SDL_gpu recibe un renderer propio que dibuja por el RHI: lotes de quads (imagenes y
 * formas) con un unico programa (textura * color por vertice), destinos fuera de pantalla para las imagenes-destino, blend y
 * recorte por estado del RHI. Se registra como renderer personalizado; activarlo: g_gpu_rhi_register() + GPU_SetRendererOrder.
 *
 * Implementado: imagenes (crear/actualizar/liberar/filtro/wrap), destinos, Blit* con transformacion, rectangulos, lineas,
 * pixeles, triangulos, circulos/elipses/poligonos (por triangulos), recorte, limpiar, Flip. NO implementado: shaders de
 * usuario (GPU_CompileShader... devuelven error), lectura de pixeles (GetPixel, CopySurfaceFrom*), guardar imagen.
 */
#ifdef G3D_HAVE_VULKAN   /* solo en las compilaciones con backend Vulkan; si no, el archivo queda vacio */
#include "SDL_gpu.h"
#include "SDL_gpu_RendererImpl.h"
#include <SDL.h>
#ifndef G3D_VK_PS5
#include <SDL_vulkan.h>
#endif
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "libmod_3d_rhi.h"

#define RING_VERTS (1 << 18)           /* vertices por mitad del anillo (2 fotogramas en vuelo) */
#define VSZ 8                           /* floats por vertice: pos2 uv2 color4 */
#define BATCH_MAX 4096

typedef struct { rhi_texture *tex; rhi_target *rt; int own_rt; } IData;
typedef struct { rhi_target *rt; int is_window; } TData;

static struct {
    int ready; GPU_Renderer *rend; SDL_Window *win;
    rhi_program *prog; rhi_geometry *geo; rhi_buffer *vb; rhi_texture *white;
    uint32_t ring_half, ring_pos;
    /* lote actual */
    GPU_Target *b_tgt; GPU_Image *b_img; GPU_BlendMode b_blend; int b_useblend, b_clip; GPU_Rect b_cliprect;
    float *verts; int nverts;
} G;

static const char *VS = "#version 330 core\nlayout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aCol;\n"
    "uniform vec4 uXf; out vec2 vUV; out vec4 vCol;\nvoid main(){ vUV = aUV; vCol = aCol; gl_Position = vec4(aPos * uXf.xy + uXf.zw, 0.0, 1.0); }\n";
static const char *FS = "#version 330 core\nin vec2 vUV; in vec4 vCol; out vec4 F; uniform sampler2D uTex; uniform float uTextured;\n"
    "void main(){ vec4 c = vCol; if (uTextured > 0.5) c *= texture(uTex, vUV); F = c; }\n";

/* ============================ Utilidades ============================ */
static rhi_blend_factor bf(GPU_BlendFuncEnum f) {
    switch (f) { case GPU_FUNC_ZERO: return RHI_BF_ZERO; case GPU_FUNC_ONE: return RHI_BF_ONE; case GPU_FUNC_SRC_COLOR: return RHI_BF_SRC_COLOR;
        case GPU_FUNC_DST_COLOR: return RHI_BF_DST_COLOR; case GPU_FUNC_ONE_MINUS_SRC: return RHI_BF_ONE_MINUS_SRC_COLOR; case GPU_FUNC_ONE_MINUS_DST: return RHI_BF_ONE_MINUS_DST_COLOR;
        case GPU_FUNC_SRC_ALPHA: return RHI_BF_SRC_ALPHA; case GPU_FUNC_DST_ALPHA: return RHI_BF_DST_ALPHA; case GPU_FUNC_ONE_MINUS_SRC_ALPHA: return RHI_BF_ONE_MINUS_SRC_ALPHA;
        default: return RHI_BF_ONE_MINUS_DST_ALPHA; }
}
static rhi_blend_op bo(GPU_BlendEqEnum e) { return e == GPU_EQ_SUBTRACT ? RHI_BOP_SUBTRACT : e == GPU_EQ_REVERSE_SUBTRACT ? RHI_BOP_REVERSE_SUBTRACT : RHI_BOP_ADD; }
static int blend_eq(const GPU_BlendMode *a, const GPU_BlendMode *b) { return !memcmp(a, b, sizeof(*a)); }
static IData *idata(GPU_Image *im) { return (IData *)im->data; }
static TData *tdata(GPU_Target *t) { return (TData *)t->data; }
static int target_is_window(GPU_Target *t) { return tdata(t)->is_window; }

static void ensure_ready(void) {
    if (G.prog) return;
    char err[512];
    G.prog = rhi_program_create(&(rhi_program_desc){ VS, NULL, NULL, FS, NULL }, err, sizeof(err));
    if (!G.prog) fprintf(stderr, "GPU-RHI: programa 2D: %s\n", err);
    rhi_vertex_layout l = { 32, 3, { { 0, 2, RHI_ATTR_FLOAT, 0, 0 }, { 1, 2, RHI_ATTR_FLOAT, 0, 8 }, { 2, 4, RHI_ATTR_FLOAT, 0, 16 } }, 0 };
    G.vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STREAM, (size_t)RING_VERTS * 2 * 32, NULL);
    G.geo = rhi_geometry_create(&l, G.vb, NULL, RHI_INDEX_NONE);
    rhi_texture_desc td = { RHI_FMT_RGBA8, 1, 1, 1, { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
    G.white = rhi_texture_create(&td); uint32_t px = 0xffffffffu; rhi_texture_upload_level(G.white, 0, 1, 1, &px, 4);
    G.verts = (float *)malloc((size_t)BATCH_MAX * 6 * VSZ * sizeof(float));
}

/* Envia el lote actual: estado -> draw. Los vertices van a la mitad del anillo que toca este fotograma. */
static void flush_batch(void) {
    if (!G.nverts || !G.b_tgt) { G.nverts = 0; return; }
    GPU_Target *t = G.b_tgt; rhi_target *rt = tdata(t)->rt;
    int win = target_is_window(t);
    uint32_t base = G.ring_half + G.ring_pos;
    if (G.ring_pos + (uint32_t)G.nverts > RING_VERTS) { fprintf(stderr, "GPU-RHI: anillo de vertices agotado\n"); G.nverts = 0; return; }
    rhi_buffer_update(G.vb, (size_t)base * 32, (size_t)G.nverts * 32, G.verts);
    rhi_target_bind(win ? NULL : rt);
    int th = (int)t->base_h;
    GPU_Rect vp = t->viewport;
    rhi_viewport((int)vp.x, win ? th - (int)(vp.y + vp.h) : (int)vp.y, (int)vp.w, (int)vp.h);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE);
    if (G.b_clip) {   /* el recorte va en coordenadas virtuales (SetVirtualResolution): a pixeles reales del destino */
        float kx = t->w ? (float)t->base_w / t->w : 1.0f, ky = t->h ? (float)t->base_h / t->h : 1.0f;
        int cx = (int)(G.b_cliprect.x * kx), cy = (int)(G.b_cliprect.y * ky), cw = (int)(G.b_cliprect.w * kx + 0.5f), ch = (int)(G.b_cliprect.h * ky + 0.5f);
        rhi_set_scissor(1, cx, win ? th - (cy + ch) : cy, cw, ch);
    }
    else rhi_set_scissor(0, 0, 0, 0, 0);
    if (!G.b_useblend) rhi_set_blend(RHI_BLEND_NONE);
    else rhi_set_blend_custom(bf(G.b_blend.source_color), bf(G.b_blend.dest_color), bf(G.b_blend.source_alpha), bf(G.b_blend.dest_alpha), bo(G.b_blend.color_equation), bo(G.b_blend.alpha_equation));
    rhi_program_use(G.prog);
    float w = (float)(t->w ? t->w : 1), h = (float)(t->h ? t->h : 1);
    /* pixeles del destino -> NDC: la pantalla va de arriba a abajo (y invertida); los destinos fuera de pantalla guardan la fila 0 abajo */
    rhi_uniform_vec4(G.prog, "uXf", 2.0f / w, win ? -2.0f / h : 2.0f / h, -1.0f, win ? 1.0f : -1.0f);
    if (G.b_img) { rhi_texture_bind(idata(G.b_img)->tex, 0); rhi_uniform_int(G.prog, "uTex", 0); rhi_uniform_float(G.prog, "uTextured", 1.0f); }
    else { rhi_texture_bind(G.white, 0); rhi_uniform_int(G.prog, "uTex", 0); rhi_uniform_float(G.prog, "uTextured", 0.0f); }
    rhi_draw(G.geo, RHI_TOPO_TRIANGLES, base, (uint32_t)G.nverts);
    G.ring_pos += (uint32_t)G.nverts; G.nverts = 0;
}

static void begin_batch(GPU_Target *t, GPU_Image *img, const GPU_BlendMode *bm, int useblend, int extra_verts) {
    GPU_Target *ct = t;
    int clip = t->use_clip_rect;
    if (G.nverts && (G.b_tgt != t || G.b_img != img || G.b_useblend != useblend || !blend_eq(&G.b_blend, bm) || G.b_clip != clip ||
                     (clip && memcmp(&G.b_cliprect, &t->clip_rect, sizeof(GPU_Rect))) || G.nverts + extra_verts > BATCH_MAX * 6)) flush_batch();
    G.b_tgt = ct; G.b_img = img; G.b_blend = *bm; G.b_useblend = useblend; G.b_clip = clip; if (clip) G.b_cliprect = t->clip_rect;
}
static void vtx(float x, float y, float u, float v, float r, float g, float b, float a) {
    float *p = G.verts + (size_t)G.nverts * VSZ; p[0] = x; p[1] = y; p[2] = u; p[3] = v; p[4] = r; p[5] = g; p[6] = b; p[7] = a; G.nverts++;
}
static void shape_color(GPU_Target *t, SDL_Color c, float *r, float *g, float *b, float *a) {
    *r = c.r / 255.0f; *g = c.g / 255.0f; *b = c.b / 255.0f; *a = c.a / 255.0f;
    if (t->use_color) { *r *= t->color.r / 255.0f; *g *= t->color.g / 255.0f; *b *= t->color.b / 255.0f; *a *= t->color.a / 255.0f; }
}
static GPU_BlendMode shape_blend(GPU_Target *t) { return t->context_target && t->context_target->context ? t->context_target->context->shapes_blend_mode : GPU_GetBlendModeFromPreset(GPU_BLEND_NORMAL); }

/* ============================ Destinos ============================ */
static GPU_Target *CreateTargetFromWindow(GPU_Renderer *r, Uint32 windowID, GPU_Target *target) {
    SDL_Window *win = SDL_GetWindowFromID(windowID); if (!win) return NULL;
    int w, h;
#ifdef G3D_VK_PS5
    rhi_vk_screen_size(&w, &h);
#else
    SDL_Vulkan_GetDrawableSize(win, &w, &h);
#endif
    if (!target) { target = (GPU_Target *)SDL_calloc(1, sizeof(GPU_Target)); target->data = SDL_calloc(1, sizeof(TData)); target->context = (GPU_Context *)SDL_calloc(1, sizeof(GPU_Context)); }
    ((TData *)target->data)->is_window = 1;
    target->renderer = r; target->context_target = target; target->w = target->base_w = (Uint16)w; target->h = target->base_h = (Uint16)h;
    target->viewport = GPU_MakeRect(0, 0, (float)w, (float)h); target->color = (SDL_Color){ 255, 255, 255, 255 }; target->camera = GPU_GetDefaultCamera();
    target->refcount = 1;
    GPU_Context *c = target->context; c->windowID = windowID; c->window_w = c->drawable_w = c->stored_window_w = w; c->window_h = c->drawable_h = c->stored_window_h = h;
    c->line_thickness = 1.0f; c->shapes_blend_mode = GPU_GetBlendModeFromPreset(GPU_BLEND_NORMAL); c->active_target = target; c->refcount = 1;
    r->current_context_target = target;
    return target;
}
static GPU_Target *Init(GPU_Renderer *r, GPU_RendererID req, Uint16 w, Uint16 h, GPU_WindowFlagEnum flags) {
    (void)req;
    SDL_Window *win = NULL; Uint32 id = GPU_GetInitWindow();
#ifdef G3D_VK_PS5
    const Uint32 vkflag = 0;   /* PS5: sin SDL_Vulkan; la ventana de SDL solo sirve de asa (entrada, titulo) */
#else
    const Uint32 vkflag = SDL_WINDOW_VULKAN;
#endif
    if (id) win = SDL_GetWindowFromID(id);
    if (!win) { win = SDL_CreateWindow("", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, (Uint32)flags | vkflag); if (!win) return NULL; }
    G.win = win; G.rend = r;
    if (rhi_vk_init(win)) { fprintf(stderr, "GPU-RHI: no se pudo iniciar Vulkan\n"); return NULL; }
    rhi_select_backend(RHI_BACKEND_VULKAN);
    r->enabled_features = GPU_FEATURE_NON_POWER_OF_TWO | GPU_FEATURE_RENDER_TARGETS | GPU_FEATURE_BLEND_EQUATIONS | GPU_FEATURE_BLEND_FUNC_SEPARATE | GPU_FEATURE_BLEND_EQUATIONS_SEPARATE;
    r->shader_language = GPU_LANGUAGE_GLSL; r->min_shader_version = 330; r->max_shader_version = 330;
    G.ring_half = 0; G.ring_pos = 0; ensure_ready();
    GPU_Target *t = CreateTargetFromWindow(r, SDL_GetWindowID(win), NULL);
    rhi_vk_begin_frame();
    return t;
}
static GPU_bool SetActiveTarget(GPU_Renderer *r, GPU_Target *t) { (void)r; (void)t; return GPU_TRUE; }
static GPU_Target *CreateAliasTarget(GPU_Renderer *r, GPU_Target *t) { (void)r; if (t) t->refcount++; return t; }
static void MakeCurrent(GPU_Renderer *r, GPU_Target *t, Uint32 id) { (void)r; (void)t; (void)id; }
static void SetAsCurrent(GPU_Renderer *r) { (void)r; }
static void ResetRendererState(GPU_Renderer *r) { (void)r; }
static GPU_bool AddDepthBuffer(GPU_Renderer *r, GPU_Target *t) { (void)r; (void)t; return GPU_TRUE; }
static GPU_bool SetWindowResolution(GPU_Renderer *r, Uint16 w, Uint16 h) { (void)r; (void)w; (void)h; return GPU_FALSE; /* sin redimensionado de swapchain todavia */ }
static void SetVirtualResolution(GPU_Renderer *r, GPU_Target *t, Uint16 w, Uint16 h) { (void)r; flush_batch(); t->using_virtual_resolution = GPU_TRUE; t->w = w; t->h = h; }
static void UnsetVirtualResolution(GPU_Renderer *r, GPU_Target *t) { (void)r; flush_batch(); t->using_virtual_resolution = GPU_FALSE; t->w = t->base_w; t->h = t->base_h; }
static void Quit(GPU_Renderer *r) { (void)r; flush_batch(); rhi_vk_shutdown(); }
static GPU_bool SetFullscreen(GPU_Renderer *r, GPU_bool en, GPU_bool desk) { (void)r; (void)desk; return SDL_SetWindowFullscreen(G.win, en ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0; }
static GPU_Camera SetCamera(GPU_Renderer *r, GPU_Target *t, GPU_Camera *c) { (void)r; if (c && t) t->camera = *c; return t ? t->camera : GPU_GetDefaultCamera(); }

/* ============================ Imagenes ============================ */
static int fmt_bpp(GPU_FormatEnum f) { switch (f) { case GPU_FORMAT_LUMINANCE: case GPU_FORMAT_ALPHA: return 1; case GPU_FORMAT_LUMINANCE_ALPHA: case GPU_FORMAT_RG: return 2; case GPU_FORMAT_RGB: case GPU_FORMAT_BGR: return 3; default: return 4; } }
static void set_sampler(GPU_Image *im) {
    rhi_filter f = im->filter_mode == GPU_FILTER_NEAREST ? RHI_FILTER_NEAREST : RHI_FILTER_LINEAR;
    rhi_wrap wx = im->wrap_mode_x == GPU_WRAP_REPEAT ? RHI_WRAP_REPEAT : RHI_WRAP_CLAMP, wy = im->wrap_mode_y == GPU_WRAP_REPEAT ? RHI_WRAP_REPEAT : RHI_WRAP_CLAMP;
    rhi_sampler_desc sd = { f, f, RHI_MIP_NONE, wx, wy }; rhi_texture_set_sampler(idata(im)->tex, &sd);
}
static GPU_Image *CreateImage(GPU_Renderer *r, Uint16 w, Uint16 h, GPU_FormatEnum format) {
    if (format < 1) return NULL;
    GPU_Image *im = (GPU_Image *)SDL_calloc(1, sizeof(GPU_Image)); IData *d = (IData *)SDL_calloc(1, sizeof(IData)); im->data = d;
    rhi_texture_desc td = { RHI_FMT_RGBA8, w, h, 1, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
    d->tex = rhi_texture_create(&td);
    unsigned char *z = (unsigned char *)SDL_calloc((size_t)w * h, 4); rhi_texture_update(d->tex, 0, 0, 0, 0, w, h, z); SDL_free(z);
    im->renderer = r; im->context_target = r->current_context_target; im->w = im->base_w = im->texture_w = w; im->h = im->base_h = im->texture_h = h;
    im->format = format; im->num_layers = 1; im->bytes_per_pixel = (int)fmt_bpp(format); im->anchor_x = r->default_image_anchor_x; im->anchor_y = r->default_image_anchor_y;
    im->color = (SDL_Color){ 255, 255, 255, 255 }; im->blend_mode = GPU_GetBlendModeFromPreset(GPU_BLEND_NORMAL); im->filter_mode = GPU_FILTER_LINEAR;
    im->use_blending = GPU_TRUE; im->refcount = 1;
    return im;
}
static GPU_Image *CreateImageUsingTexture(GPU_Renderer *r, GPU_TextureHandle h, GPU_bool own) { (void)r; (void)h; (void)own; return NULL; }
static GPU_Image *CreateAliasImage(GPU_Renderer *r, GPU_Image *im) { (void)r; if (!im) return NULL; GPU_Image *a = (GPU_Image *)SDL_malloc(sizeof(GPU_Image)); *a = *im; a->is_alias = GPU_TRUE; a->refcount = 1; a->target = NULL; return a; }
static GPU_bool SaveImage(GPU_Renderer *r, GPU_Image *im, const char *f, GPU_FileFormatEnum fmt) { (void)r; (void)im; (void)f; (void)fmt; return GPU_FALSE; }
static GPU_Image *CopyImage(GPU_Renderer *r, GPU_Image *im) { (void)r; (void)im; return NULL; }

/* convierte una region de un SDL_Surface a RGBA8 contiguo */
static unsigned char *surf_rgba(SDL_Surface *s, const GPU_Rect *rc, int *w, int *h) {
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0); if (!c) return NULL;
    int x = rc ? (int)rc->x : 0, y = rc ? (int)rc->y : 0; *w = rc ? (int)rc->w : c->w; *h = rc ? (int)rc->h : c->h;
    unsigned char *out = (unsigned char *)SDL_malloc((size_t)*w * *h * 4);
    for (int j = 0; j < *h; j++) memcpy(out + (size_t)j * *w * 4, (unsigned char *)c->pixels + (size_t)(y + j) * c->pitch + (size_t)x * 4, (size_t)*w * 4);
    SDL_FreeSurface(c); return out;
}
static void UpdateImage(GPU_Renderer *r, GPU_Image *im, const GPU_Rect *ir, SDL_Surface *s, const GPU_Rect *sr) {
    (void)r; if (!im || !s) return; int w, h; unsigned char *px = surf_rgba(s, sr, &w, &h); if (!px) return;
    int x = ir ? (int)ir->x : 0, y = ir ? (int)ir->y : 0; if (x + w > im->w) w = im->w - x; if (y + h > im->h) h = im->h - y;
    if (w > 0 && h > 0) {
        if (w == (int)(sr ? sr->w : s->w)) rhi_texture_update(idata(im)->tex, 0, 0, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, px);
        else { unsigned char *t = (unsigned char *)SDL_malloc((size_t)w * h * 4); int sw = sr ? (int)sr->w : s->w; for (int j = 0; j < h; j++) memcpy(t + (size_t)j * w * 4, px + (size_t)j * sw * 4, (size_t)w * 4); rhi_texture_update(idata(im)->tex, 0, 0, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, t); SDL_free(t); }
    }
    SDL_free(px);
}
static void UpdateImageBytes(GPU_Renderer *r, GPU_Image *im, const GPU_Rect *ir, const unsigned char *bytes, int bpr) {
    (void)r; if (!im || !bytes) return; int x = ir ? (int)ir->x : 0, y = ir ? (int)ir->y : 0, w = ir ? (int)ir->w : im->w, h = ir ? (int)ir->h : im->h;
    int bpp = fmt_bpp(im->format); unsigned char *t = (unsigned char *)SDL_malloc((size_t)w * h * 4);
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        const unsigned char *s = bytes + (size_t)j * bpr + (size_t)i * bpp; unsigned char *d = t + ((size_t)j * w + i) * 4;
        switch (im->format) {
            case GPU_FORMAT_ALPHA: d[0] = d[1] = d[2] = 255; d[3] = s[0]; break;
            case GPU_FORMAT_LUMINANCE: d[0] = d[1] = d[2] = s[0]; d[3] = 255; break;
            case GPU_FORMAT_LUMINANCE_ALPHA: d[0] = d[1] = d[2] = s[0]; d[3] = s[1]; break;
            case GPU_FORMAT_RG: d[0] = s[0]; d[1] = s[1]; d[2] = 0; d[3] = 255; break;
            case GPU_FORMAT_RGB: d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; break;
            case GPU_FORMAT_BGR: d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255; break;
            case GPU_FORMAT_BGRA: d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3]; break;
            case GPU_FORMAT_ABGR: d[0] = s[3]; d[1] = s[2]; d[2] = s[1]; d[3] = s[0]; break;
            default: memcpy(d, s, 4); break;
        }
    }
    rhi_texture_update(idata(im)->tex, 0, 0, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, t); SDL_free(t);
}
static GPU_bool ReplaceImage(GPU_Renderer *r, GPU_Image *im, SDL_Surface *s, const GPU_Rect *sr) { UpdateImage(r, im, NULL, s, sr); return GPU_TRUE; }
static GPU_Image *CopyImageFromSurface(GPU_Renderer *r, SDL_Surface *s, GPU_Rect *sr) {
    if (!s) return NULL; int w = sr ? (int)sr->w : s->w, h = sr ? (int)sr->h : s->h;
    GPU_Image *im = CreateImage(r, (Uint16)w, (Uint16)h, GPU_FORMAT_RGBA); if (!im) return NULL;
    UpdateImage(r, im, NULL, s, sr); return im;
}
static GPU_Image *CopyImageFromTarget(GPU_Renderer *r, GPU_Target *t) { (void)r; (void)t; return NULL; }
static SDL_Surface *CopySurfaceFromTarget(GPU_Renderer *r, GPU_Target *t) { (void)r; (void)t; return NULL; }
static SDL_Surface *CopySurfaceFromImage(GPU_Renderer *r, GPU_Image *im) { (void)r; (void)im; return NULL; }
static void FreeTarget(GPU_Renderer *r, GPU_Target *t);
static void FreeImage(GPU_Renderer *r, GPU_Image *im) {
    if (!im) return; if (--im->refcount > 0) return;
    flush_batch();
    if (im->target) { FreeTarget(r, im->target); im->target = NULL; }
    if (!im->is_alias && im->data) { rhi_texture_destroy(idata(im)->tex); SDL_free(im->data); }
    SDL_free(im);
}
static GPU_Target *GetTarget(GPU_Renderer *r, GPU_Image *im) {
    if (!im) return NULL; if (im->target) return im->target;
    GPU_Target *t = (GPU_Target *)SDL_calloc(1, sizeof(GPU_Target)); TData *d = (TData *)SDL_calloc(1, sizeof(TData));
    d->rt = rhi_target_create_view(); rhi_target_attach(d->rt, idata(im)->tex, 0, 0); t->data = d;
    t->renderer = r; t->context_target = im->context_target; t->image = im; t->w = t->base_w = im->w; t->h = t->base_h = im->h;
    t->viewport = GPU_MakeRect(0, 0, im->w, im->h); t->color = (SDL_Color){ 255, 255, 255, 255 }; t->camera = GPU_GetDefaultCamera(); t->refcount = 1;
    im->target = t; return t;
}
static void FreeTarget(GPU_Renderer *r, GPU_Target *t) {
    (void)r; if (!t) return; if (--t->refcount > 0) return; flush_batch();
    TData *d = tdata(t);
    if (d && !d->is_window) { rhi_target_destroy(d->rt); SDL_free(d); if (t->image) t->image->target = NULL; SDL_free(t); }
}

/* ============================ Blit ============================ */
static void BlitTransformX(GPU_Renderer *r, GPU_Image *im, GPU_Rect *src, GPU_Target *t, float x, float y, float px, float py, float deg, float sx, float sy) {
    (void)r; if (!im || !t) return; ensure_ready();
    float tw = (float)im->texture_w, th = (float)im->texture_h, u1, v1, u2, v2, w, h;
    if (!src) { u1 = v1 = 0; u2 = im->w / tw; v2 = im->h / th; w = im->w; h = im->h; }
    else { u1 = src->x / tw; v1 = src->y / th; u2 = (src->x + src->w) / tw; v2 = (src->y + src->h) / th; w = src->w; h = src->h; }
    if (im->snap_mode == GPU_SNAP_POSITION || im->snap_mode == GPU_SNAP_POSITION_AND_DIMENSIONS) { x = floorf(x); y = floorf(y); }
    float dx1 = -px, dy1 = -py, dx2 = w - px, dy2 = h - py;
    if (im->snap_mode == GPU_SNAP_DIMENSIONS || im->snap_mode == GPU_SNAP_POSITION_AND_DIMENSIONS) { float f = w / 2 - floorf(w / 2); dx1 += f; dx2 += f; f = h / 2 - floorf(h / 2); dy1 += f; dy2 += f; }
    dx1 *= sx; dy1 *= sy; dx2 *= sx; dy2 *= sy;
    float dx3 = dx2, dy3 = dy1, dx4 = dx1, dy4 = dy2;
    if (deg != 0.0f) {
        float c = cosf(deg * 0.017453292519943295f), s = sinf(deg * 0.017453292519943295f), tx;
        tx = dx1; dx1 = dx1 * c - dy1 * s; dy1 = tx * s + dy1 * c; tx = dx2; dx2 = dx2 * c - dy2 * s; dy2 = tx * s + dy2 * c;
        tx = dx3; dx3 = dx3 * c - dy3 * s; dy3 = tx * s + dy3 * c; tx = dx4; dx4 = dx4 * c - dy4 * s; dy4 = tx * s + dy4 * c;
    }
    dx1 += x; dx2 += x; dx3 += x; dx4 += x; dy1 += y; dy2 += y; dy3 += y; dy4 += y;
    float cr, cg, cb, ca;
    if (t->use_color) { cr = t->color.r * im->color.r / 65025.0f; cg = t->color.g * im->color.g / 65025.0f; cb = t->color.b * im->color.b / 65025.0f; ca = t->color.a * im->color.a / 65025.0f; }
    else { cr = im->color.r / 255.0f; cg = im->color.g / 255.0f; cb = im->color.b / 255.0f; ca = im->color.a / 255.0f; }
    begin_batch(t, im, &im->blend_mode, im->use_blending, 6);
    /* orden como el GL: 1=(dx1,dy1,u1,v1) 3=(dx3,dy3,u2,v1) 2=(dx2,dy2,u2,v2) 4=(dx4,dy4,u1,v2) */
    vtx(dx1, dy1, u1, v1, cr, cg, cb, ca); vtx(dx3, dy3, u2, v1, cr, cg, cb, ca); vtx(dx2, dy2, u2, v2, cr, cg, cb, ca);
    vtx(dx1, dy1, u1, v1, cr, cg, cb, ca); vtx(dx2, dy2, u2, v2, cr, cg, cb, ca); vtx(dx4, dy4, u1, v2, cr, cg, cb, ca);
}
static void Blit(GPU_Renderer *r, GPU_Image *im, GPU_Rect *s, GPU_Target *t, float x, float y) {
    if (!im) return; float w = s ? s->w : im->w, h = s ? s->h : im->h; BlitTransformX(r, im, s, t, x, y, w * im->anchor_x, h * im->anchor_y, 0, 1, 1);
}
static void BlitRotate(GPU_Renderer *r, GPU_Image *im, GPU_Rect *s, GPU_Target *t, float x, float y, float d) {
    if (!im) return; float w = s ? s->w : im->w, h = s ? s->h : im->h; BlitTransformX(r, im, s, t, x, y, w * im->anchor_x, h * im->anchor_y, d, 1, 1);
}
static void BlitScale(GPU_Renderer *r, GPU_Image *im, GPU_Rect *s, GPU_Target *t, float x, float y, float sx, float sy) {
    if (!im) return; float w = s ? s->w : im->w, h = s ? s->h : im->h; BlitTransformX(r, im, s, t, x, y, w * im->anchor_x, h * im->anchor_y, 0, sx, sy);
}
static void BlitTransform(GPU_Renderer *r, GPU_Image *im, GPU_Rect *s, GPU_Target *t, float x, float y, float d, float sx, float sy) {
    if (!im) return; float w = s ? s->w : im->w, h = s ? s->h : im->h; BlitTransformX(r, im, s, t, x, y, w * im->anchor_x, h * im->anchor_y, d, sx, sy);
}
static void PrimitiveBatchV(GPU_Renderer *r, GPU_Image *im, GPU_Target *t, GPU_PrimitiveEnum pt, unsigned short n, void *v, unsigned int ni, unsigned short *ix, GPU_BatchFlagEnum f) { (void)r; (void)im; (void)t; (void)pt; (void)n; (void)v; (void)ni; (void)ix; (void)f; }
static void GenerateMipmaps(GPU_Renderer *r, GPU_Image *im) { (void)r; (void)im; }

/* ============================ Recorte, filtro, limpieza, Flip ============================ */
static GPU_Rect SetClip(GPU_Renderer *r, GPU_Target *t, Sint16 x, Sint16 y, Uint16 w, Uint16 h) {
    (void)r; flush_batch(); GPU_Rect old = t->clip_rect; t->use_clip_rect = GPU_TRUE; t->clip_rect = GPU_MakeRect(x, y, w, h); return old;
}
static void UnsetClip(GPU_Renderer *r, GPU_Target *t) { (void)r; flush_batch(); t->use_clip_rect = GPU_FALSE; t->clip_rect = GPU_MakeRect(0, 0, t->w, t->h); }
static SDL_Color GetPixel(GPU_Renderer *r, GPU_Target *t, Sint16 x, Sint16 y) { (void)r; (void)t; (void)x; (void)y; return (SDL_Color){ 0, 0, 0, 0 }; }
static void SetImageFilter(GPU_Renderer *r, GPU_Image *im, GPU_FilterEnum f) { (void)r; if (!im) return; im->filter_mode = f; set_sampler(im); }
static void SetWrapMode(GPU_Renderer *r, GPU_Image *im, GPU_WrapEnum x, GPU_WrapEnum y) { (void)r; if (!im) return; im->wrap_mode_x = x; im->wrap_mode_y = y; set_sampler(im); }
static GPU_TextureHandle GetTextureHandle(GPU_Renderer *r, GPU_Image *im) { (void)r; (void)im; return 0; }
static void ClearRGBA(GPU_Renderer *r, GPU_Target *t, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) {
    (void)r; if (!t) return; flush_batch(); int win = target_is_window(t);
    rhi_target_bind(win ? NULL : tdata(t)->rt); rhi_viewport(0, 0, t->base_w, t->base_h); rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_clear(RHI_CLEAR_COLOR, cr / 255.0f, cg / 255.0f, cb / 255.0f, ca / 255.0f);
}
static void FlushBlitBuffer(GPU_Renderer *r) { (void)r; flush_batch(); }
static void Flip(GPU_Renderer *r, GPU_Target *t) {
    (void)r; (void)t; flush_batch(); rhi_vk_present(); rhi_vk_begin_frame();
    static uint32_t frame; frame++; G.ring_half = (frame & 1) ? RING_VERTS : 0; G.ring_pos = 0;
}

/* ============================ Shaders de usuario: no soportados ============================ */
static Uint32 CreateShaderProgram(GPU_Renderer *r) { (void)r; return 0; }
static void FreeShaderProgram(GPU_Renderer *r, Uint32 p) { (void)r; (void)p; }
static Uint32 CompileShader_RW(GPU_Renderer *r, GPU_ShaderEnum st, SDL_RWops *rw, GPU_bool own) { (void)r; (void)st; if (own && rw) SDL_RWclose(rw); return 0; }
static Uint32 CompileShader(GPU_Renderer *r, GPU_ShaderEnum st, const char *s) { (void)r; (void)st; (void)s; return 0; }
static void FreeShader(GPU_Renderer *r, Uint32 s) { (void)r; (void)s; }
static void AttachShader(GPU_Renderer *r, Uint32 p, Uint32 s) { (void)r; (void)p; (void)s; }
static void DetachShader(GPU_Renderer *r, Uint32 p, Uint32 s) { (void)r; (void)p; (void)s; }
static GPU_bool LinkShaderProgram(GPU_Renderer *r, Uint32 p) { (void)r; (void)p; return GPU_FALSE; }
static void ActivateShaderProgram(GPU_Renderer *r, Uint32 p, GPU_ShaderBlock *b) { (void)r; (void)p; (void)b; }
static void DeactivateShaderProgram(GPU_Renderer *r) { (void)r; }
static const char *GetShaderMessage(GPU_Renderer *r) { (void)r; return "shaders de usuario no soportados en el backend Vulkan"; }
static int GetAttributeLocation(GPU_Renderer *r, Uint32 p, const char *n) { (void)r; (void)p; (void)n; return -1; }
static int GetUniformLocation(GPU_Renderer *r, Uint32 p, const char *n) { (void)r; (void)p; (void)n; return -1; }
static GPU_ShaderBlock LoadShaderBlock(GPU_Renderer *r, Uint32 p, const char *a, const char *b, const char *c, const char *d) { (void)r; (void)p; (void)a; (void)b; (void)c; (void)d; GPU_ShaderBlock sb = { -1, -1, -1, -1 }; return sb; }
static void SetShaderBlock(GPU_Renderer *r, GPU_ShaderBlock b) { (void)r; (void)b; }
static void SetShaderImage(GPU_Renderer *r, GPU_Image *i, int l, int u) { (void)r; (void)i; (void)l; (void)u; }
static void GetUniformiv(GPU_Renderer *r, Uint32 p, int l, int *v) { (void)r; (void)p; (void)l; (void)v; }
static void SetUniformi(GPU_Renderer *r, int l, int v) { (void)r; (void)l; (void)v; }
static void SetUniformiv(GPU_Renderer *r, int l, int n, int c, int *v) { (void)r; (void)l; (void)n; (void)c; (void)v; }
static void GetUniformuiv(GPU_Renderer *r, Uint32 p, int l, unsigned int *v) { (void)r; (void)p; (void)l; (void)v; }
static void SetUniformui(GPU_Renderer *r, int l, unsigned int v) { (void)r; (void)l; (void)v; }
static void SetUniformuiv(GPU_Renderer *r, int l, int n, int c, unsigned int *v) { (void)r; (void)l; (void)n; (void)c; (void)v; }
static void GetUniformfv(GPU_Renderer *r, Uint32 p, int l, float *v) { (void)r; (void)p; (void)l; (void)v; }
static void SetUniformf(GPU_Renderer *r, int l, float v) { (void)r; (void)l; (void)v; }
static void SetUniformfv(GPU_Renderer *r, int l, int n, int c, float *v) { (void)r; (void)l; (void)n; (void)c; (void)v; }
static void SetUniformMatrixfv(GPU_Renderer *r, int l, int n, int rr, int c, GPU_bool t, float *v) { (void)r; (void)l; (void)n; (void)rr; (void)c; (void)t; (void)v; }
static void SetAttributef(GPU_Renderer *r, int l, float v) { (void)r; (void)l; (void)v; }
static void SetAttributei(GPU_Renderer *r, int l, int v) { (void)r; (void)l; (void)v; }
static void SetAttributeui(GPU_Renderer *r, int l, unsigned int v) { (void)r; (void)l; (void)v; }
static void SetAttributefv(GPU_Renderer *r, int l, int n, float *v) { (void)r; (void)l; (void)n; (void)v; }
static void SetAttributeiv(GPU_Renderer *r, int l, int n, int *v) { (void)r; (void)l; (void)n; (void)v; }
static void SetAttributeuiv(GPU_Renderer *r, int l, int n, unsigned int *v) { (void)r; (void)l; (void)n; (void)v; }
static void SetAttributeSource(GPU_Renderer *r, int n, GPU_Attribute a) { (void)r; (void)n; (void)a; }

/* ============================ Formas (por triangulos) ============================ */
static float SetLineThickness(GPU_Renderer *r, float th) { (void)r; float old = 1.0f; if (G.rend && G.rend->current_context_target && G.rend->current_context_target->context) { old = G.rend->current_context_target->context->line_thickness; G.rend->current_context_target->context->line_thickness = th; } return old; }
static float GetLineThickness(GPU_Renderer *r) { (void)r; return G.rend && G.rend->current_context_target && G.rend->current_context_target->context ? G.rend->current_context_target->context->line_thickness : 1.0f; }
static void tri(GPU_Target *t, float x1, float y1, float x2, float y2, float x3, float y3, SDL_Color c) {
    float r, g, b, a; shape_color(t, c, &r, &g, &b, &a); GPU_BlendMode bm = shape_blend(t); begin_batch(t, NULL, &bm, 1, 3);
    vtx(x1, y1, 0, 0, r, g, b, a); vtx(x2, y2, 0, 0, r, g, b, a); vtx(x3, y3, 0, 0, r, g, b, a);
}
static void quad(GPU_Target *t, float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, SDL_Color c) { tri(t, x1, y1, x2, y2, x3, y3, c); tri(t, x1, y1, x3, y3, x4, y4, c); }
static void line_q(GPU_Target *t, float x1, float y1, float x2, float y2, float th, SDL_Color c) {
    float dx = x2 - x1, dy = y2 - y1, l = sqrtf(dx * dx + dy * dy); if (l < 1e-6f) { dx = 1; dy = 0; l = 1; }
    float nx = -dy / l * th * 0.5f, ny = dx / l * th * 0.5f; quad(t, x1 + nx, y1 + ny, x2 + nx, y2 + ny, x2 - nx, y2 - ny, x1 - nx, y1 - ny, c);
}
static void Pixel(GPU_Renderer *r, GPU_Target *t, float x, float y, SDL_Color c) { (void)r; tri(t, x, y, x + 1, y, x, y + 1, c); tri(t, x + 1, y, x + 1, y + 1, x, y + 1, c); }
static void Line(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, SDL_Color c) { line_q(t, x1, y1, x2, y2, GetLineThickness(r), c); }
static void Tri(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, float x3, float y3, SDL_Color c) {
    float th = GetLineThickness(r); line_q(t, x1, y1, x2, y2, th, c); line_q(t, x2, y2, x3, y3, th, c); line_q(t, x3, y3, x1, y1, th, c);
}
static void TriFilled(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, float x3, float y3, SDL_Color c) { (void)r; tri(t, x1, y1, x2, y2, x3, y3, c); }
static void Rectangle(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, SDL_Color c) {
    float th = GetLineThickness(r); line_q(t, x1, y1, x2, y1, th, c); line_q(t, x2, y1, x2, y2, th, c); line_q(t, x2, y2, x1, y2, th, c); line_q(t, x1, y2, x1, y1, th, c);
}
static void RectangleFilled(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, SDL_Color c) { (void)r; quad(t, x1, y1, x2, y1, x2, y2, x1, y2, c); }
static void ellipse_pts(float cx, float cy, float rx, float ry, float a0, float a1, int n, float *xs, float *ys) {
    for (int i = 0; i <= n; i++) { float a = a0 + (a1 - a0) * i / n; xs[i] = cx + cosf(a) * rx; ys[i] = cy + sinf(a) * ry; }
}
#define SEGS 64
static void arc_fill(GPU_Target *t, float cx, float cy, float rx, float ry, float a0, float a1, SDL_Color c) {
    float xs[SEGS + 1], ys[SEGS + 1]; ellipse_pts(cx, cy, rx, ry, a0, a1, SEGS, xs, ys); for (int i = 0; i < SEGS; i++) tri(t, cx, cy, xs[i], ys[i], xs[i + 1], ys[i + 1], c);
}
static void arc_line(GPU_Target *t, float cx, float cy, float rx, float ry, float a0, float a1, float th, SDL_Color c) {
    float xs[SEGS + 1], ys[SEGS + 1]; ellipse_pts(cx, cy, rx, ry, a0, a1, SEGS, xs, ys); for (int i = 0; i < SEGS; i++) line_q(t, xs[i], ys[i], xs[i + 1], ys[i + 1], th, c);
}
#define D2R 0.017453292519943295f
static void Arc(GPU_Renderer *r, GPU_Target *t, float x, float y, float rad, float s, float e, SDL_Color c) { arc_line(t, x, y, rad, rad, s * D2R, e * D2R, GetLineThickness(r), c); }
static void ArcFilled(GPU_Renderer *r, GPU_Target *t, float x, float y, float rad, float s, float e, SDL_Color c) { (void)r; arc_fill(t, x, y, rad, rad, s * D2R, e * D2R, c); }
static void Circle(GPU_Renderer *r, GPU_Target *t, float x, float y, float rad, SDL_Color c) { arc_line(t, x, y, rad, rad, 0, 6.2831853f, GetLineThickness(r), c); }
static void CircleFilled(GPU_Renderer *r, GPU_Target *t, float x, float y, float rad, SDL_Color c) { (void)r; arc_fill(t, x, y, rad, rad, 0, 6.2831853f, c); }
static void Ellipse(GPU_Renderer *r, GPU_Target *t, float x, float y, float rx, float ry, float deg, SDL_Color c) { (void)deg; arc_line(t, x, y, rx, ry, 0, 6.2831853f, GetLineThickness(r), c); }
static void EllipseFilled(GPU_Renderer *r, GPU_Target *t, float x, float y, float rx, float ry, float deg, SDL_Color c) { (void)r; (void)deg; arc_fill(t, x, y, rx, ry, 0, 6.2831853f, c); }
static void Sector(GPU_Renderer *r, GPU_Target *t, float x, float y, float ri, float ro, float s, float e, SDL_Color c) { arc_line(t, x, y, ro, ro, s * D2R, e * D2R, GetLineThickness(r), c); if (ri > 0) arc_line(t, x, y, ri, ri, s * D2R, e * D2R, GetLineThickness(r), c); }
static void SectorFilled(GPU_Renderer *r, GPU_Target *t, float x, float y, float ri, float ro, float s, float e, SDL_Color c) { (void)r; (void)ri; arc_fill(t, x, y, ro, ro, s * D2R, e * D2R, c); }
static void RectangleRound(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, float rad, SDL_Color c) { (void)rad; Rectangle(r, t, x1, y1, x2, y2, c); }
static void RectangleRoundFilled(GPU_Renderer *r, GPU_Target *t, float x1, float y1, float x2, float y2, float rad, SDL_Color c) { (void)rad; RectangleFilled(r, t, x1, y1, x2, y2, c); }
static void Polygon(GPU_Renderer *r, GPU_Target *t, unsigned int n, float *v, SDL_Color c) { float th = GetLineThickness(r); for (unsigned i = 0; i < n; i++) { unsigned j = (i + 1) % n; line_q(t, v[2 * i], v[2 * i + 1], v[2 * j], v[2 * j + 1], th, c); } }
static void Polyline(GPU_Renderer *r, GPU_Target *t, unsigned int n, float *v, SDL_Color c, GPU_bool close) { float th = GetLineThickness(r); for (unsigned i = 0; i + 1 < n; i++) line_q(t, v[2 * i], v[2 * i + 1], v[2 * i + 2], v[2 * i + 3], th, c); if (close && n > 2) line_q(t, v[2 * n - 2], v[2 * n - 1], v[0], v[1], th, c); }
static void PolygonFilled(GPU_Renderer *r, GPU_Target *t, unsigned int n, float *v, SDL_Color c) { (void)r; for (unsigned i = 1; i + 1 < n; i++) tri(t, v[0], v[1], v[2 * i], v[2 * i + 1], v[2 * i + 2], v[2 * i + 3], c); }

/* ============================ Registro ============================ */
static GPU_Renderer *create_renderer(GPU_RendererID request) {
    GPU_Renderer *r = (GPU_Renderer *)SDL_calloc(1, sizeof(GPU_Renderer));
    r->id = request; r->shader_language = GPU_LANGUAGE_GLSL; r->min_shader_version = 330; r->max_shader_version = 330;
    r->default_image_anchor_x = 0.5f; r->default_image_anchor_y = 0.5f;
    GPU_RendererImpl *i = (GPU_RendererImpl *)SDL_calloc(1, sizeof(GPU_RendererImpl)); r->impl = i;
    i->Init = Init; i->CreateTargetFromWindow = CreateTargetFromWindow; i->SetActiveTarget = SetActiveTarget; i->CreateAliasTarget = CreateAliasTarget; i->MakeCurrent = MakeCurrent;
    i->SetAsCurrent = SetAsCurrent; i->ResetRendererState = ResetRendererState; i->AddDepthBuffer = AddDepthBuffer; i->SetWindowResolution = SetWindowResolution;
    i->SetVirtualResolution = SetVirtualResolution; i->UnsetVirtualResolution = UnsetVirtualResolution; i->Quit = Quit; i->SetFullscreen = SetFullscreen; i->SetCamera = SetCamera;
    i->CreateImage = CreateImage; i->CreateImageUsingTexture = CreateImageUsingTexture; i->CreateAliasImage = CreateAliasImage; i->SaveImage = SaveImage; i->CopyImage = CopyImage;
    i->UpdateImage = UpdateImage; i->UpdateImageBytes = UpdateImageBytes; i->ReplaceImage = ReplaceImage; i->CopyImageFromSurface = CopyImageFromSurface; i->CopyImageFromTarget = CopyImageFromTarget;
    i->CopySurfaceFromTarget = CopySurfaceFromTarget; i->CopySurfaceFromImage = CopySurfaceFromImage; i->FreeImage = FreeImage; i->GetTarget = GetTarget; i->FreeTarget = FreeTarget;
    i->Blit = Blit; i->BlitRotate = BlitRotate; i->BlitScale = BlitScale; i->BlitTransform = BlitTransform; i->BlitTransformX = BlitTransformX; i->PrimitiveBatchV = PrimitiveBatchV;
    i->GenerateMipmaps = GenerateMipmaps; i->SetClip = SetClip; i->UnsetClip = UnsetClip; i->GetPixel = GetPixel; i->SetImageFilter = SetImageFilter; i->SetWrapMode = SetWrapMode;
    i->GetTextureHandle = GetTextureHandle; i->ClearRGBA = ClearRGBA; i->FlushBlitBuffer = FlushBlitBuffer; i->Flip = Flip;
    i->CreateShaderProgram = CreateShaderProgram; i->FreeShaderProgram = FreeShaderProgram; i->CompileShader_RW = CompileShader_RW; i->CompileShader = CompileShader; i->FreeShader = FreeShader;
    i->AttachShader = AttachShader; i->DetachShader = DetachShader; i->LinkShaderProgram = LinkShaderProgram; i->ActivateShaderProgram = ActivateShaderProgram; i->DeactivateShaderProgram = DeactivateShaderProgram;
    i->GetShaderMessage = GetShaderMessage; i->GetAttributeLocation = GetAttributeLocation; i->GetUniformLocation = GetUniformLocation; i->LoadShaderBlock = LoadShaderBlock; i->SetShaderBlock = SetShaderBlock;
    i->SetShaderImage = SetShaderImage; i->GetUniformiv = GetUniformiv; i->SetUniformi = SetUniformi; i->SetUniformiv = SetUniformiv; i->GetUniformuiv = GetUniformuiv; i->SetUniformui = SetUniformui;
    i->SetUniformuiv = SetUniformuiv; i->GetUniformfv = GetUniformfv; i->SetUniformf = SetUniformf; i->SetUniformfv = SetUniformfv; i->SetUniformMatrixfv = SetUniformMatrixfv;
    i->SetAttributef = SetAttributef; i->SetAttributei = SetAttributei; i->SetAttributeui = SetAttributeui; i->SetAttributefv = SetAttributefv; i->SetAttributeiv = SetAttributeiv;
    i->SetAttributeuiv = SetAttributeuiv; i->SetAttributeSource = SetAttributeSource; i->SetLineThickness = SetLineThickness; i->GetLineThickness = GetLineThickness;
    i->Pixel = Pixel; i->Line = Line; i->Arc = Arc; i->ArcFilled = ArcFilled; i->Circle = Circle; i->CircleFilled = CircleFilled; i->Ellipse = Ellipse; i->EllipseFilled = EllipseFilled;
    i->Sector = Sector; i->SectorFilled = SectorFilled; i->Tri = Tri; i->TriFilled = TriFilled; i->Rectangle = Rectangle; i->RectangleFilled = RectangleFilled;
    i->RectangleRound = RectangleRound; i->RectangleRoundFilled = RectangleRoundFilled; i->Polygon = Polygon; i->Polyline = Polyline; i->PolygonFilled = PolygonFilled;
    return r;
}
static void free_renderer(GPU_Renderer *r) { if (!r) return; SDL_free(r->impl); SDL_free(r); }

/* Registra el renderer y lo pone el primero: GPU_Init lo usara en lugar de OpenGL. */
void g_gpu_rhi_register(void) {
    GPU_RendererEnum e = GPU_ReserveNextRendererEnum();
    GPU_RendererID id = GPU_MakeRendererID("RHI Vulkan", e, 1, 0);
    GPU_RegisterRenderer(id, create_renderer, free_renderer);
    GPU_SetRendererOrder(1, &id);
}

#endif /* G3D_HAVE_VULKAN */
