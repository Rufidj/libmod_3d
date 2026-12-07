/*
 * libmod_3d_rhi_vk.c - backend Vulkan del RHI (fase 2)
 *
 * Modelo: el codigo del motor sigue siendo "modo inmediato" (enlazar programa, texturas, fijar uniformes, dibujar); el backend
 * lo traduce a un unico command buffer por fotograma:
 *   - pasadas con dynamic rendering, abiertas de forma perezosa en el primer draw/clear tras rhi_target_bind;
 *   - pipelines cacheados por (programa, estado fijo, layout de vertices, formatos del target);
 *   - uniformes sueltos -> bloque std140 en un anillo (el .meta que escribe tools/rhi_vk/glsl2spv.py da los offsets);
 *   - texturas enlazadas por unidad -> descriptor set por draw (set 1), bloque de uniformes con offset dinamico (set 0);
 *   - transiciones de layout automaticas (al muestrear o al renderizar), cerrando la pasada si hace falta.
 * El SPIR-V se carga precompilado de $G3D_SPV_DIR/<hashes>.{vert,tesc,tese,frag,comp}.spv (ver RHI_PLAN.md).
 * Convenciones GL conservadas: viewport con altura negativa (la imagen sale como en GL), z remapeado en el shader.
 * Limitaciones actuales: sin compute/imagenes de almacenamiento, sin redimensionado de ventana, memoria host-visible
 * para todo, subidas de texturas inmediatas (cola ociosa) -> no actualizar la misma textura varias veces por fotograma.
 */
#include "libmod_3d_rhi.h"
#ifdef G3D_VK_PS5
/* PS5: RADV va enlazado en el propio titulo y no hay libvulkan: las funciones se resuelven con volk a partir de vk_icdGetInstanceProcAddr
   (como en la plantilla PS5_VulkanTemplate); la superficie es VK_KHR_display (no hay SDL_Vulkan). */
#include "volk.h"
extern PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance, const char *);
#else
#include <vulkan/vulkan.h>
#include <SDL_vulkan.h>
#endif
#include <SDL.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "libmod_3d_glcaps.h"

#define FRAMES 2
#define UBO_RING (8u << 20)
#define MAX_PIPES 4096
#define MAX_BIND_UNITS 32

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "RHI-VK: %s -> %d (%s:%d)\n", #x, (int)r_, __FILE__, __LINE__); } } while (0)

/* ============================ Tipos ============================ */
struct rhi_buffer { uint32_t id; VkBuffer buf; VkDeviceMemory mem; void *map; size_t size; rhi_buffer_kind kind;
    VkBuffer abuf; VkDeviceMemory amem; void *amap; uint64_t stamp; int stream; };

struct rhi_geometry {
    uint32_t id;
    rhi_vertex_layout layouts[RHI_MAX_VERTEX_BUFFERS]; int nvb;
    rhi_buffer *vbs[RHI_MAX_VERTEX_BUFFERS]; rhi_buffer *ib; rhi_index_type itype;
};

struct rhi_texture {
    uint32_t id;
    VkImage img; VkDeviceMemory mem; VkImageView view;        /* vista completa (2D, cubo o array) */
    VkSampler smp;
    VkFormat vkfmt; rhi_format fmt; uint32_t w, h, levels, layers; int cube, depth, owned;
    VkImageAspectFlags aspect; VkImageLayout layout; VkImageView att_view; uint32_t att_level, att_layer;
    rhi_sampler_desc sd;
};

struct rhi_target {
    int pend_clear; float clear_col[4];   /* limpieza pendiente: se aplica (loadOp) al abrir la pasada de ESTE destino */
    uint32_t id;
    uint32_t w, h; rhi_texture *color, *depth; int own_color, own_depth, depth_only, is_view, is_screen;
    rhi_texture *vtex; uint32_t vlevel, vlayer;               /* destino-vista: nivel/capa de una textura ajena */
};

typedef struct { char name[48]; int type; int count, offset, stride; } uentry;   /* type: 0 float,1 int,2 uint */
typedef struct { char name[48]; char type[24]; int count, binding; } sentry;
struct rhi_program {
    VkShaderModule mod[5]; int has[5]; uint64_t key_hash;
    uentry *u; int nu; sentry *s; int ns; int block; uint8_t *blk; int dirty;
    int16_t *nh; uint32_t nhmask;   /* tabla hash de nombres: >= 0 uniforme, <= -2 sampler -(i+2), -1 vacio */
    int sunit[16][8];                                         /* unidad de textura por sampler [binding][indice] */
    VkDescriptorSetLayout dsl0, dsl1; VkPipelineLayout pl; VkDescriptorSet set0[FRAMES];
    uint32_t in_mask;   /* ubicaciones de entrada del shader de vertices (se leen del SPIR-V) */
    int tess; int compute; int none;   /* none: sin SPIR-V (solo en modo volcado G3D_DUMP_SHADERS: deja iniciar el motor para volcar todos los shaders) */
};

typedef struct { uint8_t key[512]; int klen; VkPipeline pipe; } pipe_entry;

/* ============================ Estado global ============================ */
static struct {
    int ready; SDL_Window *win; uint32_t ps5_w, ps5_h;
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qfam; VkSurfaceKHR surf;
    VkPhysicalDeviceMemoryProperties mp; VkPhysicalDeviceProperties props;
    int has_wire, has_tess;
    VkSwapchainKHR sc; VkFormat scfmt; uint32_t scn, scw, sch; VkImage scimg[8]; VkImageView scview[8]; VkSemaphore scdone[8];
    VkImageLayout sclayout[8]; uint32_t scidx;
    VkCommandPool pool; VkCommandPool pool1;
    struct { VkCommandBuffer cb; VkFence fence; VkSemaphore avail; VkDescriptorPool dpool; VkBuffer ubo; VkDeviceMemory umem; uint8_t *umap; uint32_t uhead; int open; } fr[FRAMES];
    int cur; uint64_t frame_no;
    VkDescriptorPool lpool;
    rhi_texture screen_tex[8]; rhi_texture screen_depth; rhi_target screen;
    rhi_texture *dummy2d, *dummycube, *dummyarr;
    /* estado de grabacion */
    rhi_target *tgt; int pass_open; int pend_clear; float clear_col[4]; int vp[4]; int vp_set;
    rhi_state st; rhi_program *prog; rhi_texture *bound[MAX_BIND_UNITS];
    pipe_entry *pipes; int npipes;
    struct { int kind; uint64_t h1, h2; uint64_t stamp; } *defer; int ndefer, capdefer;
    int dyn_rendering_ok; const char *shot_path;
    PFN_vkCmdBeginRenderingKHR cmdBeginRendering; PFN_vkCmdEndRenderingKHR cmdEndRendering;
} V;

/* Los ids "GL" que el codigo del motor aun guarda y compara (espejos transitorios: ver RHI_PLAN.md) son aqui indices de
   registro; id 0 = nada / la pantalla. */
typedef struct { void **p; uint32_t n, next; } idreg;
static idreg g_ids_tex, g_ids_tgt; static uint32_t g_ids_misc = 1;
static uint32_t idreg_add(idreg *r, void *ptr) {
    if (!r->next) r->next = 1;
    if (r->next >= r->n) { uint32_t nn = r->n ? r->n * 2 : 256; r->p = realloc(r->p, nn * sizeof(void *)); memset(r->p + r->n, 0, (nn - r->n) * sizeof(void *)); r->n = nn; }
    r->p[r->next] = ptr; return r->next++;
}
static void *idreg_get(idreg *r, uint32_t id) { return id && id < r->n ? r->p[id] : NULL; }
static void idreg_del(idreg *r, uint32_t id) { if (id && id < r->n) r->p[id] = NULL; }

/* ============================ Utilidades ============================ */
static uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < V.mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (V.mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}
static void mk_buffer(VkDeviceSize size, VkBufferUsageFlags use, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size ? size : 16, use, VK_SHARING_MODE_EXCLUSIVE };
    VKC(vkCreateBuffer(V.dev, &bi, NULL, b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(V.dev, *b, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VKC(vkAllocateMemory(V.dev, &ai, NULL, m));
    VKC(vkBindBufferMemory(V.dev, *b, *m, 0));
    if (map) VKC(vkMapMemory(V.dev, *m, 0, VK_WHOLE_SIZE, 0, map));
}
enum { D_BUFFER = 1, D_IMAGE, D_VIEW, D_PIPE, D_SAMPLER_NONE };
static void defer_destroy(int kind, uint64_t h1, uint64_t h2) {
    if (V.ndefer == V.capdefer) { V.capdefer = V.capdefer ? V.capdefer * 2 : 256; V.defer = realloc(V.defer, V.capdefer * sizeof(*V.defer)); }
    V.defer[V.ndefer].kind = kind; V.defer[V.ndefer].h1 = h1; V.defer[V.ndefer].h2 = h2; V.defer[V.ndefer].stamp = V.frame_no; V.ndefer++;
}
static void run_deferred(int all) {
    int j = 0;
    for (int i = 0; i < V.ndefer; i++) {
        if (!all && V.defer[i].stamp + FRAMES > V.frame_no) { V.defer[j++] = V.defer[i]; continue; }
        switch (V.defer[i].kind) {
            case D_BUFFER: vkDestroyBuffer(V.dev, (VkBuffer)V.defer[i].h1, NULL); vkFreeMemory(V.dev, (VkDeviceMemory)V.defer[i].h2, NULL); break;
            case D_IMAGE: vkDestroyImage(V.dev, (VkImage)V.defer[i].h1, NULL); vkFreeMemory(V.dev, (VkDeviceMemory)V.defer[i].h2, NULL); break;
            case D_VIEW: vkDestroyImageView(V.dev, (VkImageView)V.defer[i].h1, NULL); break;
        }
    }
    V.ndefer = j;
}
static VkCommandBuffer one_begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, V.pool1, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cb; VKC(vkAllocateCommandBuffers(V.dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    VKC(vkBeginCommandBuffer(cb, &bi)); return cb;
}
static void one_end(VkCommandBuffer cb) {
    VKC(vkEndCommandBuffer(cb));
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb };
    VKC(vkQueueSubmit(V.q, 1, &si, VK_NULL_HANDLE)); VKC(vkQueueWaitIdle(V.q));
    vkFreeCommandBuffers(V.dev, V.pool1, 1, &cb);
}

/* ============================ Formatos ============================ */
static VkFormat vk_format(rhi_format f) {
    switch (f) {
        case RHI_FMT_RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
        case RHI_FMT_BC1: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case RHI_FMT_BC2: return VK_FORMAT_BC2_UNORM_BLOCK;
        case RHI_FMT_BC3: return VK_FORMAT_BC3_UNORM_BLOCK;
        case RHI_FMT_BC5: return VK_FORMAT_BC5_UNORM_BLOCK;
        case RHI_FMT_BC7: return VK_FORMAT_BC7_UNORM_BLOCK;
        case RHI_FMT_RG8: return VK_FORMAT_R8G8_UNORM;
        case RHI_FMT_R8: return VK_FORMAT_R8_UNORM;
        case RHI_FMT_RGBA16F: case RHI_FMT_RGB16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case RHI_FMT_D32F: return VK_FORMAT_D32_SFLOAT;
        case RHI_FMT_R16F: return VK_FORMAT_R16_SFLOAT;
        case RHI_FMT_R32F: return VK_FORMAT_R32_SFLOAT;
        case RHI_FMT_RG16F: return VK_FORMAT_R16G16_SFLOAT;
        case RHI_FMT_RGBA32F: return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}
static int is_compressed(rhi_format f) { return f >= RHI_FMT_BC1 && f <= RHI_FMT_BC7 && f != RHI_FMT_RG8 && f != RHI_FMT_R8; }
static uint32_t bpp(rhi_format f) {
    switch (f) { case RHI_FMT_RGBA8: case RHI_FMT_R32F: case RHI_FMT_RG16F: case RHI_FMT_D32F: return 4;
        case RHI_FMT_RG8: case RHI_FMT_R16F: return 2; case RHI_FMT_R8: return 1;
        case RHI_FMT_RGBA16F: case RHI_FMT_RGB16F: return 8; case RHI_FMT_RGBA32F: return 16; default: return 4; }
}
static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f }; uint32_t s = (v.u >> 16) & 0x8000, e = ((v.u >> 23) & 0xff), m = v.u & 0x7fffff;
    if (e == 0xff) return (uint16_t)(s | 0x7c00 | (m ? 0x200 : 0));
    int ne = (int)e - 127 + 15;
    if (ne >= 31) return (uint16_t)(s | 0x7c00);
    if (ne <= 0) { if (ne < -10) return (uint16_t)s; m |= 0x800000; return (uint16_t)(s | (m >> (14 - ne))); }
    return (uint16_t)(s | (ne << 10) | (m >> 13));
}

/* El command buffer del fotograma se abre bajo demanda: el motor dibuja a destinos fuera de pantalla antes del primer
   rhi_vk_begin_frame (IBL, mapas...), y esas ordenes se graban en el mismo buffer. */
/* contadores de depuracion (G3D_VK_FPS=1) */
static int vk_trace(void) { static int t = -1; if (t < 0) t = getenv("G3D_VK_TRACE") != NULL; return t; }
static double dbg_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
static double dbg_ms_wait, dbg_ms_pipe, dbg_ms_draw; static int dbg_draws, dbg_pipes_new;
static VkCommandBuffer cmd(void) { return V.fr[V.cur].cb; }
static void open_cb(void) {
    if (V.fr[V.cur].open) return;
    { double t0 = dbg_now(); VKC(vkWaitForFences(V.dev, 1, &V.fr[V.cur].fence, VK_TRUE, UINT64_MAX)); dbg_ms_wait += dbg_now() - t0; } VKC(vkResetFences(V.dev, 1, &V.fr[V.cur].fence));
    run_deferred(0);
    VKC(vkResetDescriptorPool(V.dev, V.fr[V.cur].dpool, 0)); V.fr[V.cur].uhead = 0;
    VKC(vkResetCommandBuffer(V.fr[V.cur].cb, 0));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VKC(vkBeginCommandBuffer(V.fr[V.cur].cb, &bi));
    V.fr[V.cur].open = 1; V.pass_open = 0; V.pend_clear = 0;
}

/* Las subidas y copias de texturas se graban en el MISMO command buffer que el dibujo: asi se ordenan con las pasadas que escriben
   o leen esas texturas (una cola ociosa por subida las adelantaria a lo grabado antes). Fuera de pasada. */
static void end_pass(void);
static VkCommandBuffer rec_begin(void) { open_cb(); end_pass(); return cmd(); }

/* ============================ Transiciones ============================ */
static void tex_transition_cb(VkCommandBuffer cb, rhi_texture *t, VkImageLayout nl) {
    if (t->layout == nl) return;
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0,
        VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, t->layout, nl,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    t->layout = nl;
}

/* ============================ Buffers ============================ */
static VkBufferUsageFlags buf_use(rhi_buffer_kind k) {
    switch (k) { case RHI_BUFFER_VERTEX: return VK_BUFFER_USAGE_VERTEX_BUFFER_BIT; case RHI_BUFFER_INDEX: return VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        case RHI_BUFFER_UNIFORM: return VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; default: return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; }
}
static rhi_buffer *vk_buffer_create(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data) {
    rhi_buffer *b = calloc(1, sizeof(*b)); b->kind = kind; b->size = size; b->id = g_ids_misc++; b->stream = (usage == RHI_USAGE_STREAM); b->stamp = V.frame_no;
    mk_buffer(size, buf_use(kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem, &b->map);
    if (data && size) memcpy(b->map, data, size);
    return b;
}
/* Doble copia: la GPU del fotograma anterior puede seguir leyendo la copia actual; la primera escritura de cada fotograma pasa a la otra. */
static void buf_flip(rhi_buffer *b, int keep) {
    if (b->stream || b->stamp == V.frame_no) return;
    if (!b->abuf) mk_buffer(b->size, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->abuf, &b->amem, &b->amap);
    { VkBuffer t = b->buf; b->buf = b->abuf; b->abuf = t; VkDeviceMemory m = b->mem; b->mem = b->amem; b->amem = m; void *p = b->map; b->map = b->amap; b->amap = p; }
    if (keep) memcpy(b->map, b->amap, b->size);
    b->stamp = V.frame_no;
}
static void vk_buffer_update(rhi_buffer *b, size_t off, size_t size, const void *data) {
    if (off + size > b->size) return;
    buf_flip(b, !(off == 0 && size == b->size)); memcpy((char *)b->map + off, data, size);
}
static void buf_free_alt(rhi_buffer *b) { if (b->abuf) { vkUnmapMemory(V.dev, b->amem); defer_destroy(D_BUFFER, (uint64_t)b->abuf, (uint64_t)b->amem); b->abuf = 0; } }
static void vk_buffer_destroy(rhi_buffer *b) { vkUnmapMemory(V.dev, b->mem); defer_destroy(D_BUFFER, (uint64_t)b->buf, (uint64_t)b->mem); buf_free_alt(b); free(b); }
static void vk_buffer_respecify(rhi_buffer *b, size_t size, const void *data) {
    vkUnmapMemory(V.dev, b->mem); defer_destroy(D_BUFFER, (uint64_t)b->buf, (uint64_t)b->mem); buf_free_alt(b);
    b->size = size; b->stamp = V.frame_no; mk_buffer(size, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem, &b->map);
    if (data && size) memcpy(b->map, data, size);
}

/* ============================ Geometrias ============================ */
static rhi_geometry *vk_geometry_create_multi(const rhi_vertex_layout *l, rhi_buffer *const *vbs, int n, rhi_buffer *ib, rhi_index_type it) {
    rhi_geometry *g = calloc(1, sizeof(*g)); g->id = g_ids_misc++; g->nvb = n; g->ib = ib; g->itype = it;
    for (int i = 0; i < n; i++) { g->layouts[i] = l[i]; g->vbs[i] = vbs[i]; }
    return g;
}
static rhi_geometry *vk_geometry_create(const rhi_vertex_layout *l, rhi_buffer *v, rhi_buffer *i, rhi_index_type t) { rhi_buffer *vs[1] = { v }; return vk_geometry_create_multi(l, vs, 1, i, t); }
static void vk_geometry_destroy(rhi_geometry *g) { free(g); }
static void vk_geometry_unbind(void) {}

/* ============================ Texturas ============================ */
static VkSampler make_sampler(const rhi_sampler_desc *s, uint32_t levels) {
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = s->mag_filter == RHI_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.minFilter = s->min_filter == RHI_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.mipmapMode = s->mip_mode == RHI_MIP_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkSamplerAddressMode am[2]; rhi_wrap w[2] = { s->wrap_u, s->wrap_v };
    for (int i = 0; i < 2; i++) am[i] = w[i] == RHI_WRAP_REPEAT ? VK_SAMPLER_ADDRESS_MODE_REPEAT : w[i] == RHI_WRAP_CLAMP ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.addressModeU = am[0]; si.addressModeV = am[1]; si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    si.maxLod = s->mip_mode == RHI_MIP_LINEAR ? (float)levels : 0.25f;
    VkSampler out; VKC(vkCreateSampler(V.dev, &si, NULL, &out)); return out;
}
static rhi_texture *tex_alloc(rhi_format fmt, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, int cube, VkImageUsageFlags usage, const rhi_sampler_desc *sd) {
    rhi_texture *t = calloc(1, sizeof(*t));
    t->fmt = fmt; t->vkfmt = vk_format(fmt); t->w = w; t->h = h; t->levels = levels ? levels : 1; t->layers = cube ? 6 : (layers ? layers : 1); t->cube = cube; t->owned = 1;
    t->depth = fmt == RHI_FMT_D32F; t->aspect = t->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (sd) t->sd = *sd;
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = t->vkfmt;
    ci.extent = (VkExtent3D){ w, h, 1 }; ci.mipLevels = t->levels; ci.arrayLayers = t->layers; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = usage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKC(vkCreateImage(V.dev, &ci, NULL, &t->img));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(V.dev, t->img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VKC(vkAllocateMemory(V.dev, &ai, NULL, &t->mem)); VKC(vkBindImageMemory(V.dev, t->img, t->mem, 0));
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, t->img,
        cube ? VK_IMAGE_VIEW_TYPE_CUBE : (layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D), t->vkfmt, { 0, 0, 0, 0 }, { t->aspect, 0, t->levels, 0, t->layers } };
    VKC(vkCreateImageView(V.dev, &vi, NULL, &t->view));
    if (sd) t->smp = make_sampler(sd, t->levels);
    if (!t->depth && !is_compressed(fmt) && fmt != RHI_FMT_RGBA8 && V.ready) {   /* determinismo: la memoria de video nueva no esta a cero en todas las GPUs (la PS5 la entrega con basura) */
        VkCommandBuffer cb = rec_begin(); tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue z = { { 0, 0, 0, 0 } }; VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, t->levels, 0, t->layers };
        vkCmdClearColorImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &rg);
    }
    return t;
}
static rhi_texture *vk_texture_create(const rhi_texture_desc *d) {
    uint32_t lv = d->mip_levels;
    if (!lv) { uint32_t m = d->width > d->height ? d->width : d->height; lv = 1; while (m > 1) { m >>= 1; lv++; } }
    /* Cualquier textura puede acabar de destino de render via rhi_target_attach (caras del IBL, capas de sombras de focos): sin el
       uso de adjunto, RADV (PS5) le da una organizacion de memoria que no es de render y lo dibujado no llega (NVIDIA lo toleraba). */
    VkImageUsageFlags use = d->storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0;
    if (!is_compressed(d->format)) {
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, vk_format(d->format), &fp);
        if (d->format == RHI_FMT_D32F) { if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT; }
        else if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    rhi_texture *t = tex_alloc(d->format, d->width, d->height, lv, d->layers, d->cube, use, &d->sampler);
    if (d->format != RHI_FMT_RGBA8 && !is_compressed(d->format)) {   /* texturas de datos: se dejan listas para muestrear */
        VkCommandBuffer cb = rec_begin(); tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return t;
}
static void tex_copy_in(rhi_texture *t, uint32_t level, uint32_t layer, int32_t x, int32_t y, uint32_t w, uint32_t h, const void *data, size_t size) {
    VkBuffer sb; VkDeviceMemory sm; void *map; mk_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sm, &map);
    memcpy(map, data, size);
    VkCommandBuffer cb = rec_begin();
    tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy bc = { 0, 0, 0, { t->aspect, level, layer, 1 }, { x, y, 0 }, { w, h, 1 } };
    vkCmdCopyBufferToImage(cb, sb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    defer_destroy(D_BUFFER, (uint64_t)sb, (uint64_t)sm);
}
static void vk_texture_upload_level(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size) {
    if (!data) return;
    if (!is_compressed(t->fmt)) size = (size_t)w * h * bpp(t->fmt);
    tex_copy_in(t, level, 0, 0, 0, w, h, data, size);
}
static void vk_texture_generate_mips(rhi_texture *t) {
    VkCommandBuffer cb = rec_begin();
    tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int32_t mw = (int32_t)t->w, mh = (int32_t)t->h;
    for (uint32_t l = 1; l < t->levels; l++) {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, l - 1, 1, 0, t->layers } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        int32_t nw = mw > 1 ? mw / 2 : 1, nh = mh > 1 ? mh / 2 : 1;
        for (uint32_t ly = 0; ly < t->layers; ly++) {   /* cara a cara: el blit de varias capas a la vez falla en RADV-PS5 */
            VkImageBlit bl = { { t->aspect, l - 1, ly, 1 }, { { 0, 0, 0 }, { mw, mh, 1 } }, { t->aspect, l, ly, 1 }, { { 0, 0, 0 }, { nw, nh, 1 } } };
            vkCmdBlitImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        }
        mw = nw; mh = nh;
    }
    /* el ultimo nivel sigue en DST y los demas en SRC: los pasamos todos a lectura de shader */
    for (uint32_t l = 0; l < t->levels; l++) {
        VkImageLayout old = (l + 1 < t->levels) ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            t->levels == 1 ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : old, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, l, 1, 0, t->layers } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}
static void vk_texture_update(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data) {
    if (!data) return;
    size_t n = (size_t)w * h;
    if (t->fmt == RHI_FMT_RGBA8 || t->fmt == RHI_FMT_R32F || t->fmt == RHI_FMT_RGBA32F) { tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, data, n * bpp(t->fmt)); return; }
    uint32_t comps = t->fmt == RHI_FMT_R16F ? 1 : t->fmt == RHI_FMT_RG16F ? 2 : 4;
    if (t->fmt == RHI_FMT_RGBA16F || t->fmt == RHI_FMT_RG16F || t->fmt == RHI_FMT_R16F) {
        uint16_t *tmp = malloc(n * comps * 2); const float *f = data;
        for (size_t i = 0; i < n * comps; i++) tmp[i] = f2h(f[i]);
        tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, tmp, n * comps * 2); free(tmp); return;
    }
    tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, data, n * bpp(t->fmt));
}
static void vk_texture_bind(rhi_texture *t, int unit) { if (unit >= 0 && unit < MAX_BIND_UNITS) V.bound[unit] = t; }
static void vk_texture_bind_image(rhi_texture *t, int unit, rhi_access a, uint32_t level, int layered) { (void)t; (void)unit; (void)a; (void)level; (void)layered; }
static void tex_free(rhi_texture *t) {
    idreg_del(&g_ids_tex, t->id);
    if (!t->owned) return;
    defer_destroy(D_VIEW, (uint64_t)t->view, 0); if (t->att_view) defer_destroy(D_VIEW, (uint64_t)t->att_view, 0);
    defer_destroy(D_IMAGE, (uint64_t)t->img, (uint64_t)t->mem);
    for (int i = 0; i < MAX_BIND_UNITS; i++) if (V.bound[i] == t) V.bound[i] = NULL;
    /* el VkSampler de la textura se deja vivir (pocos): se destruye al cerrar */
}
static void vk_texture_destroy(rhi_texture *t) { tex_free(t); free(t); }

/* ============================ Destinos ============================ */
static rhi_target *vk_target_create(const rhi_target_desc *d) {
    rhi_target *t = calloc(1, sizeof(*t)); t->w = d->width; t->h = d->height;
    if (d->color_format == RHI_FMT_D32F) {                  /* solo profundidad muestreable */
        t->depth_only = 1; t->depth = tex_alloc(RHI_FMT_D32F, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &d->sampler); t->own_depth = 1;
        t->color = t->depth;
        return t;
    }
    t->color = tex_alloc(d->color_format, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &d->sampler); t->own_color = 1;
    if (d->has_depth || d->depth_sampled) {
        rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
        t->depth = tex_alloc(RHI_FMT_D32F, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &sd); t->own_depth = 1;
    }
    return t;
}
static void vk_target_destroy(rhi_target *t) {
    idreg_del(&g_ids_tgt, t->id);
    if (V.tgt == t) { V.tgt = NULL; V.pass_open = 0; }
    if (t->own_color) { tex_free(t->color); free(t->color); }
    if (t->own_depth && t->depth != t->color) { tex_free(t->depth); free(t->depth); }
    free(t);
}
static void vk_target_bind(rhi_target *t);
static void end_pass(void);
static rhi_target *vk_target_create_view(void) { rhi_target *t = calloc(1, sizeof(*t)); t->is_view = 1; return t; }
static void vk_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer) {
    end_pass();   /* cambia el adjunto aunque el destino-vista sea el mismo objeto */
    t->vtex = tex; t->vlevel = level; t->vlayer = layer; t->w = tex->w >> level ? tex->w >> level : 1; t->h = tex->h >> level ? tex->h >> level : 1;
    t->depth_only = tex->depth; t->color = tex->depth ? NULL : tex; t->depth = tex->depth ? tex : NULL;
    vk_target_bind(t);
}
static VkImageView att_view_of(rhi_texture *tx, uint32_t level, uint32_t layer) {
    if (tx->att_view && tx->att_level == level && tx->att_layer == layer) return tx->att_view;
    if (tx->att_view) defer_destroy(D_VIEW, (uint64_t)tx->att_view, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, tx->img, VK_IMAGE_VIEW_TYPE_2D, tx->vkfmt, { 0, 0, 0, 0 }, { tx->aspect, level, 1, layer, 1 } };
    VKC(vkCreateImageView(V.dev, &vi, NULL, &tx->att_view)); tx->att_level = level; tx->att_layer = layer; return tx->att_view;
}

/* ============================ Pasadas ============================ */
static void end_pass(void) { if (V.pass_open) { V.cmdEndRendering(cmd()); V.pass_open = 0; } }
static rhi_target *cur_target(void) { return V.tgt ? V.tgt : &V.screen; }
static void begin_pass(void) {
    if (V.pass_open) return;
    rhi_target *t = cur_target();
    int w = (int)t->w, h = (int)t->h;
    VkRenderingAttachmentInfo ca = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO }, da = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    int hasc = t->color != NULL && !t->depth_only, hasd = t->depth != NULL;
    if (hasc) {
        rhi_texture *c = t->color; if (t->is_view) {}
        tex_transition_cb(cmd(), c, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        ca.imageView = t->is_view ? att_view_of(t->vtex, t->vlevel, t->vlayer) : (t->is_screen ? V.scview[V.scidx] : c->view);
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = (t->pend_clear & RHI_CLEAR_COLOR) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        memcpy(ca.clearValue.color.float32, t->clear_col, sizeof(t->clear_col));
    }
    if (hasd) {
        rhi_texture *d = t->depth;
        tex_transition_cb(cmd(), d, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        da.imageView = t->is_view ? att_view_of(t->vtex, t->vlevel, t->vlayer) : d->view; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        da.loadOp = (t->pend_clear & RHI_CLEAR_DEPTH) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da.clearValue.depthStencil.depth = 1.0f;
    }
    t->pend_clear = 0;
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, { { 0, 0 }, { (uint32_t)w, (uint32_t)h } }, 1, 0, hasc ? 1u : 0u, hasc ? &ca : NULL, hasd ? &da : NULL, NULL };
    if (vk_trace()) fprintf(stderr, "VK pass %s %dx%d view=%d lvl=%u layer=%u color=%d depth=%d clear=%d fmt=%d\n", t->is_screen ? "screen" : "rt", w, h, t->is_view, t->vlevel, t->vlayer, hasc, hasd, ca.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR, hasc ? (int)t->color->vkfmt : 0);
    V.cmdBeginRendering(cmd(), &ri); V.pass_open = 1;
}
static void vk_target_bind(rhi_target *t) {
    if (t == &V.screen) t = NULL;
    if (V.tgt != t) { end_pass(); V.tgt = t; }   /* como en GL, enlazar un destino no toca el viewport */
}
static void vk_viewport(int x, int y, int w, int h) { V.vp[0] = x; V.vp[1] = y; V.vp[2] = w; V.vp[3] = h; }
static void vk_clear(int flags, float r, float g, float b, float a) {
    if (vk_trace()) fprintf(stderr, "VK clear flags=%d pass_open=%d\n", flags, V.pass_open);
    open_cb();
    int part = 0;   /* limpieza con scissor que no cubre el destino: hay que abrir la pasada y limpiar solo ese rectangulo (loadOp borraria todo) */
    if (V.st.scissor) { rhi_target *t0 = cur_target(); const int *r = V.st.scissor_rect; part = !(r[0] <= 0 && r[1] <= 0 && r[2] >= (int)t0->w && r[3] >= (int)t0->h); }
    if (part && !V.pass_open) begin_pass();
    if (!V.pass_open) {
        rhi_target *pt = cur_target(); pt->pend_clear |= flags; pt->clear_col[0] = r; pt->clear_col[1] = g; pt->clear_col[2] = b; pt->clear_col[3] = a; return;
    }
    rhi_target *t = cur_target(); VkClearAttachment ca[2]; int n = 0;
    if ((flags & RHI_CLEAR_COLOR) && t->color && !t->depth_only) { ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 0; ca[n].clearValue.color.float32[0] = r; ca[n].clearValue.color.float32[1] = g; ca[n].clearValue.color.float32[2] = b; ca[n].clearValue.color.float32[3] = a; n++; }
    if ((flags & RHI_CLEAR_DEPTH) && t->depth) { ca[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; ca[n].colorAttachment = 0; ca[n].clearValue.depthStencil.depth = 1.0f; n++; }
    if (!n) return;
    VkClearRect cr = { { { 0, 0 }, { t->w, t->h } }, 0, 1 };
    if (part) { const int *r = V.st.scissor_rect; int y = t->is_screen ? (int)t->h - r[1] - r[3] : r[1]; if (y < 0) y = 0; cr.rect.offset.x = r[0] < 0 ? 0 : r[0]; cr.rect.offset.y = y; cr.rect.extent.width = (uint32_t)r[2]; cr.rect.extent.height = (uint32_t)r[3]; }
    vkCmdClearAttachments(cmd(), (uint32_t)n, ca, 1, &cr);
}

/* ============================ Programas ============================ */
static char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)sz + 1); if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
    b[sz] = 0; fclose(f); if (n) *n = (size_t)sz; return b;
}
static uint32_t name_hash(const char *s, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; } return h; }
/* nombre (puede llevar [i]) -> entrada de la tabla hash; *idx = indice del array */
static int name_lookup(const rhi_program *p, const char *name, int *idx) {
    size_t n = 0; while (name[n] && name[n] != '[') n++;
    *idx = name[n] == '[' ? atoi(name + n + 1) : 0;
    if (!p->nh) return -1;
    for (uint32_t h = name_hash(name, n) & p->nhmask; ; h = (h + 1) & p->nhmask) {
        int e = p->nh[h]; if (e == -1) return -1;
        const char *nm = e >= 0 ? p->u[e].name : p->s[-e - 2].name;
        if (!strncmp(nm, name, n) && nm[n] == 0) return e;
    }
}
static rhi_program *vk_program_create(const rhi_program_desc *d, char *err, size_t errn) {
    const char *dir = getenv("G3D_SPV_DIR");
#ifdef G3D_VK_PS5
    if (!dir) dir = "/app0/spv";
#else
    if (!dir) dir = ".";
#endif
    const char *src[5] = { d->vertex, d->tess_control, d->tess_eval, d->fragment, d->compute };
    static const char *ext[5] = { "vert", "tesc", "tese", "frag", "comp" };
    char key[128]; int o = 0;
    for (int i = 0; i < 5; i++) o += snprintf(key + o, sizeof(key) - (size_t)o, "%s%016llx", i ? "_" : "", (unsigned long long)(src[i] ? rhi_shader_hash(src[i]) : 0));
    rhi_program *p = calloc(1, sizeof(*p));
    char path[600];
    for (int i = 0; i < 5; i++) {
        if (!src[i]) continue;
        snprintf(path, sizeof(path), "%s/%s.%s.spv", dir, key, ext[i]);
        size_t n; char *code = read_file(path, &n);
        if (!code) {
            if (getenv("G3D_DUMP_SHADERS")) { fprintf(stderr, "RHI-VK: falta %s (volcado: programa vacio)\n", path); p->none = 1; p->blk = calloc(1, 16); return p; }
            snprintf(err, errn, "RHI-VK: falta %s (compilar con tools/rhi_vk/glsl2spv.py)", path); free(p); return NULL; }
        VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, n, (const uint32_t *)code };
        if (i == 0) {   /* entradas de vertice: OpDecorate Location + OpVariable con clase Input */
            const uint32_t *w = (const uint32_t *)code; size_t nw = n / 4; uint32_t loc_of[4096]; memset(loc_of, 0xff, sizeof(loc_of));
            for (size_t k = 5; k < nw; ) { uint32_t op = w[k] & 0xffff, len = w[k] >> 16; if (!len) break;
                if (op == 71 && len >= 4 && w[k + 2] == 30 && w[k + 1] < 4096) loc_of[w[k + 1]] = w[k + 3];
                else if (op == 59 && len >= 4 && w[k + 3] == 1 && w[k + 2] < 4096 && loc_of[w[k + 2]] != 0xffffffffu && loc_of[w[k + 2]] < 32) p->in_mask |= 1u << loc_of[w[k + 2]];
                k += len; }
        }
        VKC(vkCreateShaderModule(V.dev, &mi, NULL, &p->mod[i])); p->has[i] = 1; free(code);
    }
    p->tess = p->has[1] && p->has[2]; p->compute = p->has[4];
    snprintf(path, sizeof(path), "%s/%s.meta", dir, key);
    char *meta = read_file(path, NULL);
    if (meta) {
        for (char *line = strtok(meta, "\n"); line; line = strtok(NULL, "\n")) {
            char nm[64], ty[32]; int c, a, b;
            if (!strncmp(line, "block ", 6)) p->block = atoi(line + 6);
            else if (sscanf(line, "u %63s %31s %d %d %d", nm, ty, &c, &a, &b) == 5) {
                p->u = realloc(p->u, (size_t)(p->nu + 1) * sizeof(uentry)); uentry *u = &p->u[p->nu++];
                snprintf(u->name, sizeof(u->name), "%s", nm); u->type = ty[0] == 'i' ? 1 : ty[0] == 'u' ? 2 : 0; u->count = c; u->offset = a; u->stride = b;
            } else if (sscanf(line, "s %63s %31s %d %d", nm, ty, &c, &a) == 4) {
                p->s = realloc(p->s, (size_t)(p->ns + 1) * sizeof(sentry)); sentry *s = &p->s[p->ns++];
                snprintf(s->name, sizeof(s->name), "%s", nm); snprintf(s->type, sizeof(s->type), "%s", ty); s->count = c; s->binding = a;
            }
        }
        free(meta);
    }
    p->blk = calloc(1, (size_t)(p->block > 0 ? p->block : 16));
    {   uint32_t sz = 16; while (sz < (uint32_t)(p->nu + p->ns) * 2u) sz <<= 1;
        p->nh = malloc(sz * sizeof(int16_t)); memset(p->nh, 0xff, sz * sizeof(int16_t)); p->nhmask = sz - 1;
        for (int i = 0; i < p->nu + p->ns; i++) {
            const char *nm = i < p->nu ? p->u[i].name : p->s[i - p->nu].name;
            uint32_t h = name_hash(nm, strlen(nm)) & p->nhmask; while (p->nh[h] != -1) h = (h + 1) & p->nhmask;
            p->nh[h] = (int16_t)(i < p->nu ? i : -((i - p->nu) + 2));
        } }
    /* layouts: set 0 = UBO dinamico, set 1 = samplers combinados */
    VkDescriptorSetLayoutBinding b0 = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL, NULL };
    VkDescriptorSetLayoutCreateInfo l0 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &b0 };
    VKC(vkCreateDescriptorSetLayout(V.dev, &l0, NULL, &p->dsl0));
    VkDescriptorSetLayoutBinding sb[16]; int ns = 0;
    for (int i = 0; i < p->ns && ns < 16; i++) {
        sb[ns].binding = (uint32_t)p->s[i].binding; sb[ns].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sb[ns].descriptorCount = p->s[i].count ? (uint32_t)p->s[i].count : 1; sb[ns].stageFlags = VK_SHADER_STAGE_ALL; sb[ns].pImmutableSamplers = NULL; ns++;
    }
    VkDescriptorSetLayoutCreateInfo l1 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, (uint32_t)ns, sb };
    VKC(vkCreateDescriptorSetLayout(V.dev, &l1, NULL, &p->dsl1));
    VkDescriptorSetLayout ls[2] = { p->dsl0, p->dsl1 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 2, ls };
    VKC(vkCreatePipelineLayout(V.dev, &pli, NULL, &p->pl));
    VkDescriptorSetLayout sl[FRAMES] = { p->dsl0, p->dsl0 };
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, V.lpool, FRAMES, sl };
    VKC(vkAllocateDescriptorSets(V.dev, &ai, p->set0));
    for (int f = 0; f < FRAMES; f++) {
        VkDescriptorBufferInfo bi = { V.fr[f].ubo, 0, p->block > 0 ? (VkDeviceSize)p->block : 16 };
        VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, p->set0[f], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, NULL, &bi, NULL };
        vkUpdateDescriptorSets(V.dev, 1, &w, 0, NULL);
    }
    p->dirty = 1; return p;
}
static void vk_program_destroy(rhi_program *p) {
    if (V.prog == p) V.prog = NULL;
    if (p->none) { free(p->blk); free(p); return; }
    vkDeviceWaitIdle(V.dev);
    /* sus pipelines fuera de la cache: la clave guarda el puntero del programa, y un programa nuevo creado en la misma direccion
       recibiria un pipeline con los shaders del viejo (la lluvia no se veia por esto) */
    { int j = 0; for (int i = 0; i < V.npipes; i++) {
        rhi_program *kp_; memcpy(&kp_, V.pipes[i].key, sizeof(kp_));   /* primer campo de pkey */
        if (kp_ == p) { vkDestroyPipeline(V.dev, V.pipes[i].pipe, NULL); continue; }
        V.pipes[j++] = V.pipes[i]; }
      V.npipes = j; }
    for (int i = 0; i < 5; i++) if (p->has[i]) vkDestroyShaderModule(V.dev, p->mod[i], NULL);
    free(p->u); free(p->s); free(p->blk); free(p->nh); free(p);   /* layouts: fugas pequenas, se reclaman al cerrar el dispositivo */
}
static void vk_program_use(rhi_program *p) { V.prog = p; }
static int vk_program_uniform_location(rhi_program *p, const char *name) { (void)p; (void)name; return -1; }
static uentry *find_u(rhi_program *p, const char *name, int *idx) {
    int e = name_lookup(p, name, idx); if (e >= 0) return &p->u[e];
    static int dbg = -1; if (dbg < 0) dbg = getenv("G3D_VK_DEBUG") != NULL;
    if (dbg) { static char seen[256][48]; static int ns; char base[48]; size_t n = strcspn(name, "["); if (n > 47) n = 47; memcpy(base, name, n); base[n] = 0;
        for (int i = 0; i < ns; i++) if (!strcmp(seen[i], base)) return NULL;
        if (ns < 256) { snprintf(seen[ns++], 48, "%s", base); fprintf(stderr, "RHI-VK: uniforme '%s' no existe en el programa\n", base); } }
    return NULL;
}
static void put(rhi_program *p, uentry *u, int idx, int comps, const float *v) {
    size_t off = (size_t)u->offset + (size_t)idx * (size_t)u->stride;
    if (off + (size_t)comps * 4 > (size_t)p->block) return;
    memcpy(p->blk + off, v, (size_t)comps * 4); p->dirty = 1;
}
static void vk_uniform_f(rhi_program *p, const char *name, int n, const float *v) {
    int i; uentry *u = find_u(p, name, &i); if (!u) return;
    if (u->type == 1) { int iv[4]; for (int k = 0; k < n; k++) iv[k] = (int)v[k]; put(p, u, i, n, (const float *)iv); } else put(p, u, i, n, v);
}
static void vk_uniform_v4(rhi_program *p, const char *name, int count, const float *v) {
    int i; uentry *u = find_u(p, name, &i); if (!u) return;
    for (int k = 0; k < count; k++) put(p, u, i + k, 4, v + 4 * k);
}
static void vk_uniform_u4(rhi_program *p, const char *name, const uint32_t *v) { int i; uentry *u = find_u(p, name, &i); if (u) put(p, u, i, 4, (const float *)v); }
static void vk_uniform_mat4(rhi_program *p, const char *name, const float *m, int count) {
    int i; uentry *u = find_u(p, name, &i); if (!u) return;
    for (int k = 0; k < count; k++) put(p, u, i + k, 16, m + 16 * k);
}
static void vk_uniform_mat3(rhi_program *p, const char *name, const float *m) {
    int i; uentry *u = find_u(p, name, &i); if (!u) return;
    for (int c = 0; c < 3; c++) { size_t off = (size_t)u->offset + (size_t)c * 16; if (off + 12 <= (size_t)p->block) { memcpy(p->blk + off, m + 3 * c, 12); p->dirty = 1; } }
}
static void vk_uniform_i(rhi_program *p, const char *name, int v) {
    int idx, e = name_lookup(p, name, &idx);
    if (e <= -2) { const sentry *sn = &p->s[-e - 2]; if (sn->binding < 16 && idx < 8) p->sunit[sn->binding][idx] = v; return; }
    if (e >= 0) put(p, &p->u[e], idx, 1, (const float *)&v);
}
static void vk_dispatch(rhi_program *p, int x, int y, int z) { (void)p; (void)x; (void)y; (void)z; }
static void vk_image_barrier(void) {}

/* ============================ Pipelines y draw ============================ */
static VkFormat attr_format(const rhi_vertex_attr *a) {
    static const VkFormat f32[5] = { 0, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
    static const VkFormat u8n[5] = { 0, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM };
    static const VkFormat u8s[5] = { 0, VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8A8_USCALED };
    static const VkFormat u16n[5] = { 0, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM };
    static const VkFormat u16s[5] = { 0, VK_FORMAT_R16_USCALED, VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16A16_USCALED };
    static const VkFormat u32[5] = { 0, VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT };
    int c = a->components < 1 ? 1 : a->components > 4 ? 4 : a->components;
    switch (a->type) { case RHI_ATTR_UBYTE: return a->normalized ? u8n[c] : u8s[c]; case RHI_ATTR_USHORT: return a->normalized ? u16n[c] : u16s[c]; case RHI_ATTR_UINT: return u32[c]; default: return f32[c]; }
}
static VkBlendFactor bfac(int f) {
    static const VkBlendFactor m[] = { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE };
    return m[f];
}
static VkBlendOp bop(int o) { static const VkBlendOp m[] = { VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX }; return m[o]; }
typedef struct {   /* clave de pipeline: todo en valores simples, comparable con memcmp */
    rhi_program *prog; uint8_t topo, depth_test, depth_write_off, depth_func, cull, front_cw, blend, bf[4], bop[2], color_write_off, wireframe, bias, has_c, has_d; uint8_t flip; uint8_t pad[2];
    int cfmt, dfmt; int nvb; rhi_vertex_layout vl[RHI_MAX_VERTEX_BUFFERS];
} pkey;
_Static_assert(sizeof(pkey) <= 512, "pipe_entry.key demasiado pequeno para pkey");
static VkPipeline get_pipeline(rhi_geometry *g, rhi_topology topo, rhi_target *t) {
    pkey k; memset(&k, 0, sizeof(k));
    k.prog = V.prog; k.topo = (uint8_t)topo; k.depth_test = V.st.depth_test; k.depth_write_off = V.st.depth_write_off; k.depth_func = V.st.depth_func; k.cull = V.st.cull; k.front_cw = V.st.front_cw;
    k.blend = V.st.blend; memcpy(k.bf, V.st.bf, 4); memcpy(k.bop, V.st.bop, 2); k.color_write_off = V.st.color_write_off; k.wireframe = V.has_wire ? V.st.wireframe : 0;
    k.bias = (V.st.bias_factor != 0 || V.st.bias_units != 0);
    k.has_c = t->color != NULL && !t->depth_only; k.has_d = t->depth != NULL; k.flip = t->is_screen;
    rhi_texture *ct = t->color, *dt = t->depth;
    k.cfmt = k.has_c ? (t->is_screen ? (int)V.scfmt : (int)ct->vkfmt) : 0; k.dfmt = k.has_d ? (int)dt->vkfmt : 0;
    if (g) { k.nvb = g->nvb; for (int i = 0; i < g->nvb; i++) {   /* campo a campo: el relleno y los atributos sin usar del origen son basura y romperian el memcmp */
        const rhi_vertex_layout *s = &g->layouts[i]; k.vl[i].stride = s->stride; k.vl[i].attr_count = s->attr_count; k.vl[i].per_instance = s->per_instance;
        for (int a = 0; a < s->attr_count; a++) k.vl[i].attrs[a] = s->attrs[a]; } }
    for (int i = 0; i < V.npipes; i++) if (V.pipes[i].klen == (int)sizeof(k) && !memcmp(V.pipes[i].key, &k, sizeof(k))) return V.pipes[i].pipe;
    /* crear */
    VkPipelineShaderStageCreateInfo ss[4]; int ns = 0; static const VkShaderStageFlagBits fl[5] = { VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_COMPUTE_BIT };
    for (int i = 0; i < 4; i++) if (V.prog->has[i]) { ss[ns] = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, fl[i], V.prog->mod[i], "main", NULL }; ns++; }
    VkVertexInputBindingDescription vb[RHI_MAX_VERTEX_BUFFERS]; VkVertexInputAttributeDescription va[RHI_MAX_VERTEX_BUFFERS * RHI_MAX_VERTEX_ATTRS + 32]; int nva = 0;
    for (int i = 0; g && i < g->nvb; i++) {
        vb[i] = (VkVertexInputBindingDescription){ (uint32_t)i, g->layouts[i].stride, g->layouts[i].per_instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX };
        for (int a = 0; a < g->layouts[i].attr_count; a++) { const rhi_vertex_attr *at = &g->layouts[i].attrs[a]; va[nva++] = (VkVertexInputAttributeDescription){ at->location, (uint32_t)i, attr_format(at), at->offset }; }
    }
    uint32_t nvbind = g ? (uint32_t)g->nvb : 0;
    if (g && V.prog->in_mask) {   /* entradas que la geometria no aporta: valor definido (0,0,0,1) como en GL, no basura */
        uint32_t have = 0; for (int a = 0; a < nva; a++) have |= 1u << va[a].location;
        uint32_t miss = V.prog->in_mask & ~have;
        if (miss && nvbind < RHI_MAX_VERTEX_BUFFERS) {
            vb[nvbind] = (VkVertexInputBindingDescription){ nvbind, 0, VK_VERTEX_INPUT_RATE_VERTEX };
            for (uint32_t l = 0; l < 32; l++) if (miss & (1u << l)) va[nva++] = (VkVertexInputAttributeDescription){ l, nvbind, VK_FORMAT_R32G32B32A32_SFLOAT, 0 };
            nvbind++;
        }
    }
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, nvbind, vb, (uint32_t)nva, va };
    static const VkPrimitiveTopology tp[] = { VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, tp[topo], VK_FALSE };
    VkPipelineTessellationStateCreateInfo ts = { VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, 0, 0, topo == RHI_TOPO_PATCH4 ? 4u : 3u };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = k.wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = V.st.cull == RHI_CULL_BACK ? VK_CULL_MODE_BACK_BIT : V.st.cull == RHI_CULL_FRONT ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    /* pantalla: viewport de altura negativa (misma orientacion que GL, mismo sentido de caras); destinos fuera de pantalla: viewport normal
       (fila 0 = abajo, como GL para muestrearlos con las mismas uv) y el sentido de las caras queda espejado */
    rs.frontFace = (V.st.front_cw != 0) == (k.flip != 0) ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.depthBiasEnable = k.bias; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT };
    static const VkCompareOp cop[] = { VK_COMPARE_OP_LESS, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
    VkPipelineDepthStencilStateCreateInfo dss = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    dss.depthTestEnable = V.st.depth_test; dss.depthWriteEnable = V.st.depth_test && !V.st.depth_write_off; dss.depthCompareOp = V.st.depth_test ? cop[V.st.depth_func] : VK_COMPARE_OP_ALWAYS;
    /* como GL: con la prueba de profundidad desactivada tampoco se escribe profundidad (antes se forzaba la escritura y cada pasada
       de pantalla completa dejaba el buffer a 0.5: la lluvia, las particulas y demas transparentes quedaban ocultos) */
    VkPipelineColorBlendAttachmentState cba = { 0 };
    cba.colorWriteMask = V.st.color_write_off ? 0 : 0xF;
    if (V.st.blend != RHI_BLEND_NONE) {
        cba.blendEnable = VK_TRUE; cba.colorBlendOp = cba.alphaBlendOp = VK_BLEND_OP_ADD;
        switch (V.st.blend) {
            case RHI_BLEND_ALPHA: cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; break;
            case RHI_BLEND_ADD: cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE; break;
            case RHI_BLEND_PREMUL: cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; break;
            case RHI_BLEND_ONE_ONE: cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE; break;
            case RHI_BLEND_ONE_SRCALPHA: cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; cba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; break;
            default: cba.srcColorBlendFactor = bfac(V.st.bf[0]); cba.dstColorBlendFactor = bfac(V.st.bf[1]); cba.srcAlphaBlendFactor = bfac(V.st.bf[2]); cba.dstAlphaBlendFactor = bfac(V.st.bf[3]); cba.colorBlendOp = bop(V.st.bop[0]); cba.alphaBlendOp = bop(V.st.bop[1]); break;
        }
        if (V.st.blend != RHI_BLEND_CUSTOM) { cba.srcAlphaBlendFactor = cba.srcColorBlendFactor; cba.dstAlphaBlendFactor = cba.dstColorBlendFactor; }
    }
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, VK_FALSE, VK_LOGIC_OP_COPY, k.has_c ? 1u : 0u, &cba };
    VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS };
    VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 3, dyn };
    VkFormat cf = (VkFormat)k.cfmt;
    VkPipelineRenderingCreateInfo pr = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, 0, 0, k.has_c ? 1u : 0u, &cf, (VkFormat)k.dfmt, VK_FORMAT_UNDEFINED };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &pr, 0, (uint32_t)ns, ss, &vi, &ia, V.prog->tess ? &ts : NULL, &vp, &rs, &ms, k.has_d ? &dss : NULL, &cb, &ds, V.prog->pl, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, 0 };
    dbg_pipes_new++; VkPipeline pipe = VK_NULL_HANDLE; VKC(vkCreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &gi, NULL, &pipe));
    if (V.npipes < MAX_PIPES) { memcpy(V.pipes[V.npipes].key, &k, sizeof(k)); V.pipes[V.npipes].klen = (int)sizeof(k); V.pipes[V.npipes].pipe = pipe; V.npipes++; }
    return pipe;
}
static rhi_texture *dummy_for(const char *type) { return strstr(type, "Cube") ? V.dummycube : strstr(type, "Array") ? V.dummyarr : V.dummy2d; }
static VkBuffer vk_default_attr_buffer(void) {
    static VkBuffer b; static VkDeviceMemory m; static void *map;
    if (!b) { mk_buffer(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &b, &m, &map); float d[4] = { 0, 0, 0, 1 }; memcpy(map, d, 16); }
    return b;
}
static void do_draw_(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst);
static void do_draw(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst) { double t0 = dbg_now(); do_draw_(g, topo, indexed, first, count, inst); dbg_ms_draw += dbg_now() - t0; }
static void do_draw_(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst) {
    if (!V.prog || V.prog->compute || V.prog->none) return;
    open_cb();
    rhi_program *p = V.prog; rhi_target *t = cur_target();
    /* 1. texturas en el layout correcto (puede cerrar la pasada) */
    rhi_texture *tx[16][8]; memset(tx, 0, sizeof(tx));
    for (int i = 0; i < p->ns; i++) {
        int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= 16) continue;
        for (int k = 0; k < n && k < 8; k++) {
            int unit = p->sunit[b][k]; rhi_texture *x = (unit >= 0 && unit < MAX_BIND_UNITS) ? V.bound[unit] : NULL;
            if (!x || x == t->color || x == t->depth) x = dummy_for(p->s[i].type);
            tx[b][k] = x;
            VkImageLayout want = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            if (x->layout != want) { end_pass(); tex_transition_cb(cmd(), x, want); }
        }
    }
    begin_pass();
    VkCommandBuffer cb = cmd();
    double tp0 = dbg_now(); VkPipeline pipe = get_pipeline(g, topo, t); dbg_ms_pipe += dbg_now() - tp0; dbg_draws++;
    if (vk_trace()) fprintf(stderr, "VK draw prog=%p n=%u vp=%d,%d,%d,%d\n", (void *)p, count, V.vp[0], V.vp[1], V.vp[2], V.vp[3]);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    /* 2. estado dinamico (viewport estilo GL: origen abajo-izquierda, y invertida) */
    VkViewport vp = t->is_screen ? (VkViewport){ (float)V.vp[0], (float)(t->h - (uint32_t)V.vp[1]), (float)V.vp[2], -(float)V.vp[3], 0.0f, 1.0f }
                                 : (VkViewport){ (float)V.vp[0], (float)V.vp[1], (float)V.vp[2], (float)V.vp[3], 0.0f, 1.0f };
    vkCmdSetViewport(cb, 0, 1, &vp);
    VkRect2D sc = { { 0, 0 }, { t->w, t->h } };
    if (V.st.scissor) { sc.offset.x = V.st.scissor_rect[0]; sc.offset.y = t->is_screen ? (int32_t)t->h - V.st.scissor_rect[1] - V.st.scissor_rect[3] : V.st.scissor_rect[1]; sc.extent.width = (uint32_t)V.st.scissor_rect[2]; sc.extent.height = (uint32_t)V.st.scissor_rect[3]; if (sc.offset.y < 0) sc.offset.y = 0; }
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdSetDepthBias(cb, V.st.bias_units, 0.0f, V.st.bias_factor);
    /* 3. descriptores */
    uint32_t doff = 0; { /* bloque de uniformes al anillo (siempre: es barato y evita rastrear cambios entre programas) */
        uint32_t sz = (uint32_t)(p->block > 0 ? p->block : 16), al = (uint32_t)V.props.limits.minUniformBufferOffsetAlignment; if (al < 16) al = 16;
        uint32_t head = (V.fr[V.cur].uhead + al - 1) / al * al;
        if (head + sz > UBO_RING) { fprintf(stderr, "RHI-VK: anillo de uniformes agotado\n"); head = 0; }
        memcpy(V.fr[V.cur].umap + head, p->blk, sz); V.fr[V.cur].uhead = head + sz; doff = head;
    }
    VkDescriptorSet s1 = VK_NULL_HANDLE;
    if (p->ns) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, V.fr[V.cur].dpool, 1, &p->dsl1 };
        if (vkAllocateDescriptorSets(V.dev, &ai, &s1) != VK_SUCCESS) { fprintf(stderr, "RHI-VK: pool de descriptores agotado\n"); return; }
        VkDescriptorImageInfo ii[64]; VkWriteDescriptorSet wr[16]; int ni = 0, nw = 0;
        for (int i = 0; i < p->ns && nw < 16; i++) {
            int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= 16 || ni + n > 64) continue;
            int first_i = ni;
            for (int k = 0; k < n; k++) {
                rhi_texture *x = k < 8 ? tx[b][k] : tx[b][7]; if (!x) x = dummy_for(p->s[i].type);
                ii[ni++] = (VkDescriptorImageInfo){ x->smp, x->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            }
            wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, s1, (uint32_t)b, 0, (uint32_t)n, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[first_i], NULL, NULL };
        }
        vkUpdateDescriptorSets(V.dev, (uint32_t)nw, wr, 0, NULL);
    }
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 0, 1, &p->set0[V.cur], 1, &doff);
    if (s1) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 1, 1, &s1, 0, NULL);
    /* 4. vertices e indices */
    if (g) {
        VkBuffer vbs[RHI_MAX_VERTEX_BUFFERS + 1]; VkDeviceSize offs[RHI_MAX_VERTEX_BUFFERS + 1] = { 0 };
        for (int i = 0; i < g->nvb; i++) vbs[i] = g->vbs[i]->buf;
        int nb = g->nvb;
        if (p->in_mask && nb < RHI_MAX_VERTEX_BUFFERS) {
            uint32_t have = 0; for (int i = 0; i < g->nvb; i++) for (int a = 0; a < g->layouts[i].attr_count; a++) have |= 1u << g->layouts[i].attrs[a].location;
            if (p->in_mask & ~have) { vbs[nb++] = vk_default_attr_buffer(); }
        }
        if (nb) vkCmdBindVertexBuffers(cb, 0, (uint32_t)nb, vbs, offs);
        if (indexed && g->ib) vkCmdBindIndexBuffer(cb, g->ib->buf, 0, g->itype == RHI_INDEX_U16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    }
    if (indexed) vkCmdDrawIndexed(cb, count, inst, first, 0, 0); else vkCmdDraw(cb, count, inst, first, 0);
}
static void vk_draw_indexed(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first) { do_draw(g, t, 1, first, n, 1); }
static void vk_draw_indexed_instanced(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first, uint32_t inst) { do_draw(g, t, 1, first, n, inst); }
static void vk_draw(rhi_geometry *g, rhi_topology t, uint32_t first, uint32_t n) { do_draw(g, t, 0, first, n, 1); }

static void vk_set_state(const rhi_state *s, const rhi_state *prev) { (void)prev; V.st = *s; }
static void vk_read_viewport(int v[4]) { memcpy(v, V.vp, sizeof(V.vp)); }
static void vk_read_state(rhi_state *out) { *out = V.st; }

/* captura: copia del target activo a una textura propia (entre pasadas) */
static rhi_texture *vk_capture(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h) {
    rhi_target *t = cur_target(); rhi_texture *src = fmt == RHI_FMT_D32F ? t->depth : t->color; if (!src || w <= 0 || h <= 0) return prev;
    open_cb(); end_pass();
    if (!prev || prev->w != (uint32_t)w || prev->h != (uint32_t)h || prev->fmt != fmt) {
        if (prev) vk_texture_destroy(prev);
        rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
        prev = tex_alloc(fmt, (uint32_t)w, (uint32_t)h, 1, 1, 0, 0, &sd);
    }
    VkImage simg = src->img; VkImageLayout old = src->layout;
    VkCommandBuffer cb = cmd();
    VkImageLayout sl = src->layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : src->layout;
    (void)sl; (void)old; (void)simg;
    tex_transition_cb(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); tex_transition_cb(cb, prev, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int32_t sy = t->is_screen ? (int32_t)t->h - y - h : y; if (sy < 0) sy = 0;
    /* la pantalla guarda las filas de arriba a abajo: se vuelcan para que la copia quede con la orientacion de GL */
    VkImageBlit bl = { { src->aspect, 0, 0, 1 }, { { x, sy, 0 }, { x + w, sy + h, 1 } }, { prev->aspect, 0, 0, 1 }, { { 0, t->is_screen ? h : 0, 0 }, { w, t->is_screen ? 0 : h, 1 } } };
    if (fmt == RHI_FMT_D32F) { VkImageCopy ic = { { src->aspect, 0, 0, 1 }, { x, sy, 0 }, { prev->aspect, 0, 0, 1 }, { 0, 0, 0 }, { (uint32_t)w, (uint32_t)h, 1 } }; vkCmdCopyImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, prev->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic); }
    else vkCmdBlitImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, prev->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    /* la captura se muestrea despues: se deja lista; el destino de render vuelve a attachment en la siguiente pasada */
    tex_transition_cb(cb, prev, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return prev;
}

/* ============================ Inicializacion y fotogramas ============================ */
static int create_swapchain(void) {
    VkSurfaceCapabilitiesKHR caps; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(V.pd, V.surf, &caps);
#ifdef G3D_VK_PS5
    int w = (int)V.ps5_w, h = (int)V.ps5_h;
#else
    int w, h; SDL_Vulkan_GetDrawableSize(V.win, &w, &h);
#endif
    VkExtent2D ext = caps.currentExtent.width != 0xffffffffu ? caps.currentExtent : (VkExtent2D){ (uint32_t)w, (uint32_t)h };
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(V.pd, V.surf, &nf, NULL); VkSurfaceFormatKHR fm[32]; if (nf > 32) nf = 32; vkGetPhysicalDeviceSurfaceFormatsKHR(V.pd, V.surf, &nf, fm);
    VkSurfaceFormatKHR pick = fm[0];
    for (uint32_t i = 0; i < nf; i++) if (fm[i].format == VK_FORMAT_B8G8R8A8_UNORM) pick = fm[i];
    for (uint32_t i = 0; i < nf; i++) fprintf(stderr, "RHI-VK: formato %u: fmt=%d colorspace=%d%s\n", i, (int)fm[i].format, (int)fm[i].colorSpace, fm[i].format == pick.format && fm[i].colorSpace == pick.colorSpace ? " <- elegido" : "");
    V.scfmt = pick.format;
    VkSwapchainCreateInfoKHR si = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, 0, 0, V.surf, caps.minImageCount + 1 > caps.maxImageCount && caps.maxImageCount ? caps.maxImageCount : caps.minImageCount + 1,
        pick.format, pick.colorSpace, ext, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, caps.currentTransform, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_PRESENT_MODE_FIFO_KHR, VK_TRUE, VK_NULL_HANDLE };
    VKC(vkCreateSwapchainKHR(V.dev, &si, NULL, &V.sc));
    V.scw = ext.width; V.sch = ext.height; V.scn = 8; VKC(vkGetSwapchainImagesKHR(V.dev, V.sc, &V.scn, V.scimg));
    for (uint32_t i = 0; i < V.scn; i++) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, V.scimg[i], VK_IMAGE_VIEW_TYPE_2D, pick.format, { 0, 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VKC(vkCreateImageView(V.dev, &vi, NULL, &V.scview[i]));
        VkSemaphoreCreateInfo sm = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VKC(vkCreateSemaphore(V.dev, &sm, NULL, &V.scdone[i]));
        V.screen_tex[i] = (rhi_texture){ .img = V.scimg[i], .vkfmt = pick.format, .w = ext.width, .h = ext.height, .levels = 1, .layers = 1, .aspect = VK_IMAGE_ASPECT_COLOR_BIT, .layout = VK_IMAGE_LAYOUT_UNDEFINED, .view = V.scview[i] };
    }
    rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
    V.screen_depth = *tex_alloc(RHI_FMT_D32F, ext.width, ext.height, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &sd);
    V.screen.w = ext.width; V.screen.h = ext.height; V.screen.is_screen = 1; V.screen.depth = &V.screen_depth;
    return 1;
}
#ifdef G3D_VK_PS5
/* VK_KHR_display: busca una pantalla con un modo de w x h y un plano que la admita, y crea la superficie (como createDirect2DisplaySurface de la plantilla) */
static int create_display_surface(uint32_t width, uint32_t height) {
    uint32_t nd = 0; vkGetPhysicalDeviceDisplayPropertiesKHR(V.pd, &nd, NULL); if (!nd) { fprintf(stderr, "RHI-VK: sin pantallas KHR_display\n"); return -1; }
    VkDisplayPropertiesKHR *dp = calloc(nd, sizeof(*dp)); vkGetPhysicalDeviceDisplayPropertiesKHR(V.pd, &nd, dp);
    uint32_t npl = 0; vkGetPhysicalDeviceDisplayPlanePropertiesKHR(V.pd, &npl, NULL); VkDisplayPlanePropertiesKHR *pp = calloc(npl ? npl : 1, sizeof(*pp)); vkGetPhysicalDeviceDisplayPlanePropertiesKHR(V.pd, &npl, pp);
    VkDisplayKHR disp = VK_NULL_HANDLE; VkDisplayModeKHR mode = VK_NULL_HANDLE; int found = 0;
    /* G3D_PS5_HZ=120: prefiere el modo de esa frecuencia (refreshRate va en mHz); sin ella, 60 Hz. El driver pone primero el de
       119,88 Hz cuando lo ofrece (solo si param.json declara attribute3 0x80040), asi que sin pedirlo no se coge solo */
    uint32_t want_hz = 60; { const char *h = getenv("G3D_PS5_HZ"); if (h && atoi(h) > 0) want_hz = (uint32_t)atoi(h); }
    for (uint32_t i = 0; i < nd && !found; i++) {
        uint32_t nm = 0; vkGetDisplayModePropertiesKHR(V.pd, dp[i].display, &nm, NULL); VkDisplayModePropertiesKHR *mp = calloc(nm ? nm : 1, sizeof(*mp)); vkGetDisplayModePropertiesKHR(V.pd, dp[i].display, &nm, mp);
        fprintf(stderr, "RHI-VK: pantalla %u, %u modos:", i, nm);
        for (uint32_t j = 0; j < nm; j++) fprintf(stderr, " %ux%u@%u", mp[j].parameters.visibleRegion.width, mp[j].parameters.visibleRegion.height, mp[j].parameters.refreshRate);
        fprintf(stderr, "\n");
        int any = -1, exact = -1;
        for (uint32_t j = 0; j < nm; j++) if (mp[j].parameters.visibleRegion.width == width && mp[j].parameters.visibleRegion.height == height) {
            if (any < 0) any = (int)j;
            if (want_hz && exact < 0) { uint32_t hz = (mp[j].parameters.refreshRate + 500) / 1000; if (hz == want_hz) exact = (int)j; }
        }
        int pickj = exact >= 0 ? exact : any;
        if (pickj >= 0) { disp = dp[i].display; mode = mp[pickj].displayMode; found = 1;
            fprintf(stderr, "RHI-VK: modo elegido %ux%u@%u mHz%s\n", width, height, mp[pickj].parameters.refreshRate, (want_hz && exact < 0) ? " (no hay la frecuencia pedida)" : ""); }
        if (!found && nm) { fprintf(stderr, "RHI-VK: %ux%u no esta; modos de la pantalla %u:", width, height, i); for (uint32_t j = 0; j < nm && j < 8; j++) fprintf(stderr, " %ux%u", mp[j].parameters.visibleRegion.width, mp[j].parameters.visibleRegion.height); fprintf(stderr, "\n"); }
        free(mp);
    }
    if (!found) return -1;
    uint32_t best = UINT32_MAX;
    for (uint32_t i = 0; i < npl && best == UINT32_MAX; i++) {
        uint32_t ndp = 0; vkGetDisplayPlaneSupportedDisplaysKHR(V.pd, i, &ndp, NULL); VkDisplayKHR *ds = calloc(ndp ? ndp : 1, sizeof(*ds)); vkGetDisplayPlaneSupportedDisplaysKHR(V.pd, i, &ndp, ds);
        for (uint32_t j = 0; j < ndp; j++) if (ds[j] == disp) { best = i; break; }
        free(ds);
    }
    if (best == UINT32_MAX) { fprintf(stderr, "RHI-VK: sin plano para la pantalla\n"); return -1; }
    VkDisplayPlaneCapabilitiesKHR pc; vkGetDisplayPlaneCapabilitiesKHR(V.pd, mode, best, &pc);
    VkDisplayPlaneAlphaFlagBitsKHR am = (VkDisplayPlaneAlphaFlagBitsKHR)0;
    if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_PREMULTIPLIED_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_PREMULTIPLIED_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_GLOBAL_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_GLOBAL_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    VkDisplaySurfaceCreateInfoKHR si = { VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR, 0, 0, mode, best, pp[best].currentStackIndex, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, 1.0f, am, { width, height } };
    VkResult r = vkCreateDisplayPlaneSurfaceKHR(V.inst, &si, NULL, &V.surf);
    free(dp); free(pp);
    if (r != VK_SUCCESS) { fprintf(stderr, "RHI-VK: vkCreateDisplayPlaneSurfaceKHR = %d\n", (int)r); return -1; }
    V.ps5_w = width; V.ps5_h = height; return 0;
}
#endif
int rhi_vk_init(void *sdl_window) {
    memset(&V, 0, sizeof(V)); V.win = (SDL_Window *)sdl_window;
#ifdef G3D_VK_PS5
    if (volkInitializeCustom) volkInitializeCustom(vk_icdGetInstanceProcAddr);
    const char *ext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME }; unsigned ne = 2;
#else
    unsigned ne = 0; SDL_Vulkan_GetInstanceExtensions(V.win, &ne, NULL); const char **ext = malloc(sizeof(char *) * (ne + 1)); SDL_Vulkan_GetInstanceExtensions(V.win, &ne, ext);
#endif
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "libmod_3d", 1, "libmod_3d", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ii = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &ai, 0, NULL, ne, ext };
    if (vkCreateInstance(&ii, NULL, &V.inst) != VK_SUCCESS) { fprintf(stderr, "RHI-VK: vkCreateInstance fallo\n"); return -1; }
#ifdef G3D_VK_PS5
    volkLoadInstance(V.inst);
#else
    free(ext);
    if (!SDL_Vulkan_CreateSurface(V.win, V.inst, &V.surf)) { fprintf(stderr, "RHI-VK: superficie: %s\n", SDL_GetError()); return -1; }
#endif
    uint32_t np = 0; vkEnumeratePhysicalDevices(V.inst, &np, NULL); VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(V.inst, &np, pds);
    if (!np) return -1;
    V.pd = pds[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pds[i], &pr); if (pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { V.pd = pds[i]; break; } }
#ifdef G3D_VK_PS5
    { uint32_t w = 1920, h = 1080; const char *r = getenv("G3D_PS5_RES"); if (r) sscanf(r, "%ux%u", &w, &h); if (create_display_surface(w, h)) return -1; }
#endif
    vkGetPhysicalDeviceProperties(V.pd, &V.props); vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, NULL); VkQueueFamilyProperties qf[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, qf);
    for (uint32_t i = 0; i < nq; i++) { VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(V.pd, i, V.surf, &ok); if (ok && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { V.qfam = i; break; } }
    VkPhysicalDeviceFeatures pf; vkGetPhysicalDeviceFeatures(V.pd, &pf); V.has_wire = pf.fillModeNonSolid; V.has_tess = pf.tessellationShader;
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, V.qfam, 1, &prio };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES }; f13.dynamicRendering = VK_TRUE; f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13 };
    f2.features.fillModeNonSolid = pf.fillModeNonSolid; f2.features.tessellationShader = pf.tessellationShader; f2.features.samplerAnisotropy = VK_FALSE; f2.features.textureCompressionBC = pf.textureCompressionBC;
    const char *dext[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, 0, NULL, 1, dext, NULL };
    if (vkCreateDevice(V.pd, &di, NULL, &V.dev) != VK_SUCCESS) { fprintf(stderr, "RHI-VK: vkCreateDevice fallo\n"); return -1; }
#ifdef G3D_VK_PS5
    volkLoadDevice(V.dev);
#endif
    vkGetDeviceQueue(V.dev, V.qfam, 0, &V.q);
    V.cmdBeginRendering = (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(V.dev, "vkCmdBeginRendering");
    V.cmdEndRendering = (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(V.dev, "vkCmdEndRendering");
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, V.qfam };
    VKC(vkCreateCommandPool(V.dev, &pci, NULL, &V.pool)); VKC(vkCreateCommandPool(V.dev, &pci, NULL, &V.pool1));
    VkDescriptorPoolSize lps[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 4096 } };
    VkDescriptorPoolCreateInfo lpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 2048, 1, lps }; VKC(vkCreateDescriptorPool(V.dev, &lpi, NULL, &V.lpool));
    for (int f = 0; f < FRAMES; f++) {
        VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, V.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VKC(vkAllocateCommandBuffers(V.dev, &ca, &V.fr[f].cb));
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, VK_FENCE_CREATE_SIGNALED_BIT }; VKC(vkCreateFence(V.dev, &fi, NULL, &V.fr[f].fence));
        VkSemaphoreCreateInfo sm = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VKC(vkCreateSemaphore(V.dev, &sm, NULL, &V.fr[f].avail));
        VkDescriptorPoolSize ps[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16384 } };
        VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 4096, 1, ps }; VKC(vkCreateDescriptorPool(V.dev, &pi, NULL, &V.fr[f].dpool));
        mk_buffer(UBO_RING, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &V.fr[f].ubo, &V.fr[f].umem, (void **)&V.fr[f].umap);
    }
    V.pipes = calloc(MAX_PIPES, sizeof(*V.pipes));
    create_swapchain();
    { /* texturas de relleno para samplers sin enlazar */
        rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
        uint32_t px[6] = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu };
        V.dummy2d = tex_alloc(RHI_FMT_RGBA8, 1, 1, 1, 1, 0, 0, &sd); V.dummycube = tex_alloc(RHI_FMT_RGBA8, 1, 1, 1, 1, 1, 0, &sd); V.dummyarr = tex_alloc(RHI_FMT_RGBA8, 1, 1, 1, 2, 0, 0, &sd);
        tex_copy_in(V.dummy2d, 0, 0, 0, 0, 1, 1, px, 4);
        for (uint32_t l = 0; l < 6; l++) tex_copy_in(V.dummycube, 0, l, 0, 0, 1, 1, px, 4);
        for (uint32_t l = 0; l < 2; l++) tex_copy_in(V.dummyarr, 0, l, 0, 0, 1, 1, px, 4);
        VkCommandBuffer cb = rec_begin();
        tex_transition_cb(cb, V.dummy2d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); tex_transition_cb(cb, V.dummycube, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); tex_transition_cb(cb, V.dummyarr, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    V.st = (rhi_state){ 0 }; V.ready = 1;
    g3d_glcaps_set_vulkan(V.props.deviceName, 0, 0);
    fprintf(stderr, "RHI-VK: %s, %ux%u\n", V.props.deviceName, V.scw, V.sch);
    return 0;
}
void rhi_vk_screen_size(int *w, int *h) { *w = (int)V.scw; *h = (int)V.sch; }
void rhi_vk_begin_frame(void) {
    open_cb();
    VkResult r = vkAcquireNextImageKHR(V.dev, V.sc, UINT64_MAX, V.fr[V.cur].avail, VK_NULL_HANDLE, &V.scidx); (void)r;
    V.screen.color = &V.screen_tex[V.scidx];
    end_pass(); V.tgt = NULL; V.screen_tex[V.scidx].layout = VK_IMAGE_LAYOUT_UNDEFINED;
    V.vp[0] = 0; V.vp[1] = 0; V.vp[2] = (int)V.scw; V.vp[3] = (int)V.sch;
}

/* depuracion: imprime el texel central (RGBA16F) de una capa/nivel de una textura */
static float half2f(uint16_t h) { uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? 65504.0f : ldexpf((float)(m | 1024), (int)e - 25); return s ? -v : v; }
/* alto de la pantalla si se dibuja en ella con Vulkan (gl_FragCoord.y empieza arriba), 0 si no (GL o destino propio) */
int rhi_vk_screen_flip_h(void) { return (V.dev && (!V.tgt || V.tgt->is_screen)) ? (int)V.screen.h : 0; }
void rhi_vk_debug_texel(const char *name, rhi_texture *t, uint32_t level, uint32_t layer) {
    VkBuffer b; VkDeviceMemory m; void *map; mk_buffer(256, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b, &m, &map); memset(map, 0, 256);
    VkCommandBuffer cb = one_begin(); VkImageLayout old = t->layout;
    VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, old, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    uint32_t w = t->w >> level; if (!w) w = 1; uint32_t h = t->h >> level; if (!h) h = 1;
    VkBufferImageCopy rg = { 0, 0, 0, { t->aspect, level, layer, 1 }, { (int32_t)(w / 2), (int32_t)(h / 2), 0 }, { 1, 1, 1 } };
    vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &rg);
    br.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; br.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; br.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; br.newLayout = old;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    one_end(cb); const uint16_t *hv = (const uint16_t *)map;
    if (t->depth) { fprintf(stderr, "IBL-TEXEL %s (profundidad) %g\n", name, ((const float *)map)[0]); vkDestroyBuffer(V.dev, b, NULL); vkFreeMemory(V.dev, m, NULL); return; }
    fprintf(stderr, "IBL-TEXEL %s nivel=%u capa=%u layout=%d: %g %g %g %g\n", name, level, layer, (int)old, half2f(hv[0]), half2f(hv[1]), half2f(hv[2]), half2f(hv[3]));
    vkDestroyBuffer(V.dev, b, NULL); vkFreeMemory(V.dev, m, NULL);
}
void rhi_vk_debug_clear_test(rhi_texture *t, uint32_t layer) {   /* escribe (1,2,3,4) por transferencia en el nivel 0 de una capa (se rehace en el siguiente bake) */
    VkCommandBuffer cb = one_begin(); VkImageLayout old = t->layout;
    VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, old, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    VkClearColorValue c = { { 1.0f, 2.0f, 3.0f, 4.0f } }; VkImageSubresourceRange r = { t->aspect, 0, 1, layer, 1 };
    vkCmdClearColorImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &r);
    br.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; br.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; br.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; br.newLayout = old;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    one_end(cb);
}
void rhi_vk_present(void) {
    open_cb(); end_pass();
    {   /* prueba de color (G3D_COLOR_TEST=1, o en PS5 /data/g3d_color_test): franjas rojo/verde/azul/blanco/gris 50% cada 90 fotogramas, sustituyen a la imagen */
        static int ct = -1; if (ct < 0) { ct = getenv("G3D_COLOR_TEST") != NULL;
#ifdef G3D_VK_PS5
            { FILE *tf = fopen("/data/g3d_color_test", "rb"); if (tf) { ct = 1; fclose(tf); } }
#endif
        }
        if (ct) {
            static const float cols[5][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 1, 1 }, { 0.5f, 0.5f, 0.5f, 1 } };
            int k = (int)((V.frame_no / 90) % 5); rhi_target *sc = &V.screen; V.tgt = NULL;
            sc->pend_clear = RHI_CLEAR_COLOR; memcpy(sc->clear_col, cols[k], sizeof(cols[k])); begin_pass(); end_pass();
        }
    }
    rhi_texture *st = &V.screen_tex[V.scidx];
    static int shot_every = -1; if (shot_every < 0) { const char *e = getenv("G3D_VK_SHOT_EVERY"); shot_every = e ? atoi(e) : 1; if (shot_every < 1) shot_every = 1; }
    if ((V.shot_path || getenv("G3D_VK_SHOT")) && V.frame_no % (uint64_t)shot_every == 0) {   /* volcado del fotograma a PPM (verificacion) */
        const char *path = V.shot_path ? V.shot_path : getenv("G3D_VK_SHOT");
        VkBuffer sb; VkDeviceMemory sm; void *map; mk_buffer((VkDeviceSize)V.scw * V.sch * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sb, &sm, &map);
        tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { V.scw, V.sch, 1 } };
        vkCmdCopyImageToBuffer(cmd(), st->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &bc);
        tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        VKC(vkEndCommandBuffer(cmd()));
        VkSubmitInfo si0 = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 1, &V.fr[V.cur].avail, (VkPipelineStageFlags[]){ VK_PIPELINE_STAGE_ALL_COMMANDS_BIT }, 1, &V.fr[V.cur].cb, 1, &V.scdone[V.scidx] };
        VKC(vkQueueSubmit(V.q, 1, &si0, V.fr[V.cur].fence)); VKC(vkWaitForFences(V.dev, 1, &V.fr[V.cur].fence, VK_TRUE, UINT64_MAX));
        char tmp[512]; snprintf(tmp, sizeof tmp, "%s.tmp", path); FILE *f = fopen(tmp, "wb"); if (f) { fprintf(f, "P6\n%u %u\n255\n", V.scw, V.sch); const uint8_t *px = map; for (uint32_t i = 0; i < V.scw * V.sch; i++) { fputc(px[i * 4 + 2], f); fputc(px[i * 4 + 1], f); fputc(px[i * 4], f); } fclose(f); rename(tmp, path); }
        vkDestroyBuffer(V.dev, sb, NULL); vkFreeMemory(V.dev, sm, NULL);
        VkPresentInfoKHR pi0 = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &V.scdone[V.scidx], 1, &V.sc, &V.scidx };
        vkQueuePresentKHR(V.q, &pi0); V.fr[V.cur].open = 0; V.frame_no++; V.cur = (int)(V.frame_no % FRAMES); return;
    }
    tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    VKC(vkEndCommandBuffer(cmd()));
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 1, &V.fr[V.cur].avail, &wait, 1, &V.fr[V.cur].cb, 1, &V.scdone[V.scidx] };
    VKC(vkQueueSubmit(V.q, 1, &si, V.fr[V.cur].fence));
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &V.scdone[V.scidx], 1, &V.sc, &V.scidx };
    vkQueuePresentKHR(V.q, &pi);
    V.fr[V.cur].open = 0; V.frame_no++; V.cur = (int)(V.frame_no % FRAMES);
    static int fps_on = -1; if (fps_on < 0) fps_on = getenv("G3D_VK_FPS") != NULL;
    if (fps_on) { static Uint32 t0; static int n; Uint32 t = SDL_GetTicks(); n++; if (t - t0 >= 2000) { fprintf(stderr, "VK-FPS %.1f | por fotograma: draws=%d espera_fence=%.1fms pipelines=%.1fms nuevas=%d do_draw=%.1fms\n", n * 1000.0 / (t - t0), dbg_draws / n, dbg_ms_wait / n, dbg_ms_pipe / n, dbg_pipes_new, dbg_ms_draw / n); dbg_draws = 0; dbg_ms_wait = dbg_ms_pipe = dbg_ms_draw = 0; t0 = t; n = 0; } }
}
void rhi_vk_shutdown(void) { if (!V.ready) return; vkDeviceWaitIdle(V.dev); run_deferred(1); V.ready = 0; }

static uint32_t vk_texture_id(const rhi_texture *t) { rhi_texture *m = (rhi_texture *)t; if (!m->id) m->id = idreg_add(&g_ids_tex, m); return m->id; }
static uint32_t vk_target_fbo(const rhi_target *t) { rhi_target *m = (rhi_target *)t; if (m == &V.screen) return 0; if (!m->id) m->id = idreg_add(&g_ids_tgt, m); return m->id; }
static void vk_bind_fbo(uint32_t id) { vk_target_bind(id ? (rhi_target *)idreg_get(&g_ids_tgt, id) : NULL); }
static uint32_t vk_current_fbo(void) { return V.tgt ? vk_target_fbo(V.tgt) : 0; }
static void vk_bind_tex_id(uint32_t id, int unit) { vk_texture_bind((rhi_texture *)idreg_get(&g_ids_tex, id), unit); }
static uint32_t vk_buffer_id(const rhi_buffer *b) { return b->id; }
static uint32_t vk_geometry_vao(const rhi_geometry *g) { return g->id; }
static void vk_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd) {
    t->sd = *sd; t->smp = make_sampler(sd, t->levels);   /* el VkSampler anterior se deja vivir (pocos y baratos) */
}
static rhi_texture *vk_target_color(rhi_target *t) { return t->color; }
static rhi_texture *vk_target_depth(rhi_target *t) { return t->depth; }

const rhi_backend_ops rhi_vk_ops = {
    "vulkan",
    vk_buffer_create, vk_buffer_update, vk_buffer_destroy, vk_geometry_create, vk_geometry_create_multi, vk_buffer_respecify,
    vk_draw_indexed_instanced, vk_geometry_destroy, vk_draw_indexed, vk_draw, vk_geometry_unbind,
    vk_texture_create, vk_texture_upload_level, vk_texture_generate_mips, vk_texture_bind, vk_texture_update, vk_texture_bind_image, vk_texture_destroy,
    vk_target_create, vk_target_destroy, vk_target_bind, vk_target_create_view, vk_target_attach, vk_viewport, vk_clear,
    vk_program_create, vk_program_destroy, vk_program_use, vk_program_uniform_location,
    vk_uniform_mat4, vk_uniform_mat3, vk_uniform_f, vk_uniform_i, vk_dispatch, vk_image_barrier, vk_uniform_v4, vk_uniform_u4,
    vk_capture, vk_set_state, vk_read_viewport, vk_texture_id, vk_target_fbo, vk_bind_fbo, vk_current_fbo, vk_bind_tex_id, vk_buffer_id, vk_geometry_vao, vk_target_color, vk_target_depth, vk_read_state, vk_texture_set_sampler,
};

