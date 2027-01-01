/*
 * libmod_3d_rhi_vk.c - Vulkan backend of the RHI (phase 2)
 *
 * Model: the engine code is still "immediate mode" (bind program, textures, set uniforms, draw); the backend
 * translates it into a single command buffer per frame:
 *   - passes with dynamic rendering, opened lazily on the first draw/clear after rhi_target_bind;
 *   - pipelines cached by (program, fixed state, vertex layout, target formats);
 *   - loose uniforms -> std140 block in a ring (the .meta written by tools/rhi_vk/glsl2spv.py gives the offsets);
 *   - textures bound per unit -> descriptor set per draw (set 1), uniform block with dynamic offset (set 0);
 *   - automatic layout transitions (when sampling or rendering), closing the pass if needed.
 * SPIR-V is loaded precompiled from $G3D_SPV_DIR/<hashes>.{vert,tesc,tese,frag,comp}.spv (see RHI_PLAN.md).
 * GL conventions kept: viewport with negative height (the image comes out as in GL), z remapped in the shader.
 * Current limitations: no compute/storage images, no window resizing, host-visible memory
 * for everything, immediate texture uploads (idle queue) -> do not update the same texture several times per frame.
 */
#include "g_rhi.h"
#ifdef G3D_VK_PS5
/* PS5: RADV is linked into the title itself and there is no libvulkan: functions are resolved with volk from vk_icdGetInstanceProcAddr
   (as in the PS5_VulkanTemplate); the surface is VK_KHR_display (there is no SDL_Vulkan). */
#include "volk.h"
extern PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance, const char *);
/* Crash diagnostics on the console (no debugger): rip, fault address and possible return addresses on the stack
   (the title is loaded at 0x400000; addr2line on the linked ELF tells where it was). */
#include <signal.h>
#include <ucontext.h>
#include <string.h>
#include <stdio.h>
int sceKernelGetModuleList(int *handles, size_t max, size_t *num);
int sceKernelGetModuleInfo(int handle, void *info);
static void vk_ps5_crash(int sig, siginfo_t *si, void *uc_) {
    ucontext_t *uc = (ucontext_t *)uc_;
    unsigned long rip = (unsigned long)uc->uc_mcontext.mc_rip, rsp = (unsigned long)uc->uc_mcontext.mc_rsp;
    fprintf(stderr, "CRASH signal %d fault at %p rip %#lx rsp %#lx rbp %#lx rdi %#lx rsi %#lx (ref rhi_vk_init=%p)\n", sig, si ? si->si_addr : NULL, rip, rsp,
            (unsigned long)uc->uc_mcontext.mc_rbp, (unsigned long)uc->uc_mcontext.mc_rdi, (unsigned long)uc->uc_mcontext.mc_rsi, (void *)rhi_vk_init);
    if (rsp >= 0x100000 && (rsp & 7) == 0) {
        const unsigned long *sp = (const unsigned long *)rsp;
        for (int i = 0, n = 0; i < 2048 && n < 40; i++)
            if (sp[i] >= 0x400000 && sp[i] < 0x8000000) { fprintf(stderr, "CRASH   stack[%d] %#lx\n", i, sp[i]); n++; }
    }
    fflush(stderr);
    {   /* modulos cargados: a cual pertenece rip */
        int h[256]; size_t n = 0;
        if (sceKernelGetModuleList(h, 256, &n) == 0)
            for (size_t i = 0; i < n; i++) {
                static uint8_t inf[0x160]; memset(inf, 0, sizeof(inf)); *(uint64_t *)inf = sizeof(inf);
                if (sceKernelGetModuleInfo(h[i], inf) != 0) continue;
                fprintf(stderr, "CRASH module %.40s:", (const char *)inf + 8);
                for (int k = 0; k < 4; k++) { const uint8_t *sg = inf + 264 + k * 16; fprintf(stderr, " %p+%#x", *(void * const *)sg, *(const uint32_t *)(sg + 8)); }
                fputc('\n', stderr);
            }
    }
    {   /* frame chain from rbp, and whatever around rbp looks like code */
        unsigned long bp = (unsigned long)uc->uc_mcontext.mc_rbp;
        for (int i = 0; i < 24 && bp >= 0x100000 && (bp & 7) == 0; i++) {
            const unsigned long *f = (const unsigned long *)bp;
            fprintf(stderr, "CRASH   frame[%d] rbp %#lx ret %#lx\n", i, bp, f[1]);
            if (f[0] <= bp || f[0] - bp > 0x100000) break;
            bp = f[0];
        }
        bp = (unsigned long)uc->uc_mcontext.mc_rbp;
        if (bp >= 0x100000 && (bp & 7) == 0) {
            const unsigned long *sp = (const unsigned long *)(bp - 512);
            for (int i = 0, n = 0; i < 1024 && n < 40; i++)
                if ((sp[i] >= 0x400000 && sp[i] < 0x8000000) || (sp[i] >> 32) == 0x20) { fprintf(stderr, "CRASH   rbp%+d %#lx\n", (i - 64) * 8, sp[i]); n++; }
        }
    }
    fflush(stderr); signal(sig, SIG_DFL); raise(sig);
}
/* Only in the PS5 build (G3D_VK_PS5), and only for signals nobody handles yet: a handler the program installed wins. */
static void vk_ps5_crash_install(void) {
    struct sigaction sa; memset(&sa, 0, sizeof(sa)); sa.sa_sigaction = vk_ps5_crash; sa.sa_flags = SA_SIGINFO;
    const int sigs[] = { SIGSEGV, SIGBUS, SIGILL };
    for (int i = 0; i < 3; i++) {
        struct sigaction old;
        if (sigaction(sigs[i], NULL, &old) == 0 && !(old.sa_flags & SA_SIGINFO) && old.sa_handler == SIG_DFL)
            sigaction(sigs[i], &sa, NULL);
    }
}
#else
/* PC: Vulkan is loaded at run time (volk, with the vkGetInstanceProcAddr of the loader SDL opens): if the machine has no
   Vulkan, BennuGD2 still starts and 2D falls back to OpenGL. Linking libvulkan would keep libbggfx from even loading. */
#include "volk.h"
#include <SDL_vulkan.h>
#endif
#include <SDL.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define FRAMES 2
#define MAX_SAMP 32   /* samplers (set 1 bindings) per program: the PBR with rays, clusters and relief goes over 16 */
#define UBO_RING (8u << 20)
#define UBO_CH 8u     /* UBO_RING blocks per frame: chained when full (wrapping around overwrote in-flight uniforms -> VK_ERROR_DEVICE_LOST) */
/* Set 1 descriptors (textures) per frame: a CHAIN of pools. Each pool keeps its own count and, when full, moves
   on to the next one (or creates it). Without this a frame with many draws exhausted the single pool: on AMD (RADV, which enforces
   per-type limits) vkAllocateDescriptorSets failed, the draws were dropped and the screen went BLACK; NVIDIA lets the pool
   overflow and never failed. Keeping our own count makes both drivers behave the same. */
#define DP_SETS  4096u
#define DP_SAMP  16384u
#define DP_IMG   512u
#define DP_BUF   2048u   /* storage buffers (GPU-driven culling) */
#define DP_AS    4096u
#define DP_MAX   32
#define STAGE_RING (16u << 20)   /* staging buffer per frame to upload vertices and textures (before, a new one per upload) */
#define MAX_PIPES 4096
#define MAX_BIND_UNITS 32

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { rhi_log(1, "VK: %s -> %d (%s:%d)\n", #x, (int)r_, __FILE__, __LINE__); } } while (0)

/* ============================ Tipos ============================ */
struct rhi_buffer { uint32_t id; VkBuffer buf; VkDeviceMemory mem; void *map; size_t size; rhi_buffer_kind kind;
    VkBuffer abuf; VkDeviceMemory amem; void *amap; uint64_t stamp; int stream;
    int dev; uint32_t nupd; size_t cap; };   /* dev: in GPU memory (static vertices/indices); written with copies from a staging buffer */

struct rhi_geometry {
    uint32_t id;
    rhi_vertex_layout layouts[RHI_MAX_VERTEX_BUFFERS]; int nvb;
    rhi_buffer *vbs[RHI_MAX_VERTEX_BUFFERS]; rhi_buffer *ib; rhi_index_type itype;
};

struct rhi_texture {
    uint32_t id;
    VkImage img; VkDeviceMemory mem; VkImageView view;        /* full view (2D, cube or array) */
    VkSampler smp;
    VkFormat vkfmt; rhi_format fmt; uint32_t w, h, levels, layers; int cube, depth, owned;
    VkImageAspectFlags aspect; VkImageLayout layout; VkImageView att_view; uint32_t att_level, att_layer;
    rhi_sampler_desc sd;
    VkImageView sview; uint32_t sview_level; int sview_layered;   /* storage view (compute): a single level */
    VkImageView slevel[16];   /* storage views per level (not layered): a pass may bind several levels (FSR SPD) */
    int rt_slot;                  /* ray tracing: slot+1 in the reflections texture table (0 = none) */
};

struct rhi_target {
    int pend_clear; float clear_col[4];   /* pending clear: applied (loadOp) when opening the pass of THIS target */
    uint32_t id;
    uint32_t w, h; rhi_texture *color, *depth; int own_color, own_depth, depth_only, is_view, is_screen;
    rhi_texture *color2;                                      /* second color attachment (MRT), owned; NULL = none */
    rhi_texture *vtex; uint32_t vlevel, vlayer;               /* view target: level/layer of someone else's texture */
};

typedef struct { char name[48]; int type; int count, offset, stride; } uentry;   /* type: 0 float,1 int,2 uint */
typedef struct { char name[48]; char type[24]; int count, binding; } sentry;
struct rhi_program {
    VkShaderModule mod[5]; int has[5]; uint64_t key_hash;
    uentry *u; int nu; sentry *s; int ns; int block; uint8_t *blk; int dirty;
    /* name table with a list per bucket: nh = first name of each bucket, nnext = the one after each name (-1 = none).
       Names are numbered uniforms first, then samplers. */
    int16_t *nh, *nnext; uint32_t nhmask;
    /* names already asked for, by the address of the string (most are literals): the hash and the list are skipped. The
       text is compared too, because a name built in a buffer reuses the address with other text. */
    struct { const char *ptr; int e, idx; char nm[32]; } nc[256];
    int sunit[MAX_SAMP][8];                                         /* texture unit per sampler [binding][index] */
    VkDescriptorSetLayout dsl0, dsl1; VkPipelineLayout pl; VkDescriptorSet set0[FRAMES][UBO_CH];
    uint32_t in_mask;   /* vertex shader input locations (read from the SPIR-V) */
    struct { char name[32]; int loc; } attr[16]; int nattr;   /* name -> location of those inputs (SPIR-V OpName) */
    struct { int binding, unit; char type[24]; } img[8]; int nimg;   /* storage images: set 1 binding <- GL image unit */
    struct { int binding, unit; } sb[8]; int nsb;                      /* storage buffers: set 1 binding <- SSBO unit (rhi_buffer_bind_storage) */
    VkPipeline cpipe;                                                 /* compute pipeline (created on the first dispatch) */
    int as_b1;                                                        /* binding+1 of the TLAS in set 1 (accelerationStructureEXT); 0 = not used */
    int writes1;   /* the fragment shader declares layout(location = 1) out: it writes the second color attachment */
    int tess; int compute; int none;   /* none: no SPIR-V (only in G3D_DUMP_SHADERS dump mode: lets the engine start to dump all shaders) */
};

typedef struct { uint8_t key[512]; int klen; uint64_t h; VkPipeline pipe; } pipe_entry;   /* h: hash of the key, compared first */

/* ============================ Estado global ============================ */
static struct {
    int ready; SDL_Window *win; uint32_t ps5_w, ps5_h;
    int host;   /* the device belongs to the host (rhi_vk_init_host): no swapchain, the screen is an image of our own */
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qfam; VkSurfaceKHR surf;
    VkPhysicalDeviceMemoryProperties mp; VkPhysicalDeviceProperties props;
    int has_wire, has_tess, has_ifi; int has_ib;   /* independentBlend: per attachment blend (second color target) */   /* has_ifi: drawIndirectFirstInstance (GPU-culled instance lists packed in one buffer) */
    struct { rhi_texture *t; uint32_t level; int layered; } bimg[8];   /* rhi_texture_bind_image */
    rhi_buffer *bsb[16];                                              /* rhi_buffer_bind_storage */
    int cbatch;                                                       /* rhi_compute_batch: dispatches without their own barriers */
    /* last state recorded in the open pass: what does not change between draws is not recorded again */
    struct { int ok; VkPipeline pipe; VkViewport vp; VkRect2D sc; float bu, bf; VkPipelineLayout pl; VkDescriptorSet s1; const rhi_program *s1p; rhi_texture *s1t[48]; int s1n; } lst;
    VkSwapchainKHR sc; int sc_dirty; int vsync; VkFormat scfmt; uint32_t scn, scw, sch; VkImage scimg[8]; VkImageView scview[8]; VkSemaphore scdone[8];
    VkImageLayout sclayout[8]; uint32_t scidx;
    VkCommandPool pool; VkCommandPool pool1;
    struct vk_frame { VkCommandBuffer cb; VkFence fence; VkSemaphore avail; VkDescriptorPool dpool[DP_MAX]; int ndp, cdp; uint32_t dp_sets, dp_samp, dp_img, dp_as, dp_buf; VkBuffer ubo[UBO_CH]; VkDeviceMemory umem[UBO_CH]; uint8_t *umap[UBO_CH]; int nuc, cuc; uint32_t uhead; int open; int avail_used;
             VkBuffer sbuf; VkDeviceMemory smem; uint8_t *smap; VkDeviceSize shead; } fr[FRAMES];
    int cur; uint64_t frame_no;
    VkDescriptorPool lpool;
    rhi_texture screen_tex[8]; rhi_texture screen_depth; rhi_target screen; rhi_texture *last;
    rhi_texture *dummy2d, *dummycube, *dummyarr;
    /* recording state */
    rhi_target *tgt; int pass_open; int pend_clear; float clear_col[4]; int vp[4]; int vp_set;
    rhi_state st; rhi_program *prog; rhi_texture *bound[MAX_BIND_UNITS];
    pipe_entry *pipes; int npipes;
    struct { int kind; uint64_t h1, h2; uint64_t stamp; } *defer; int ndefer, capdefer;
    int dyn_rendering_ok; const char *shot_path;
    PFN_vkCmdBeginRenderingKHR cmdBeginRendering; PFN_vkCmdEndRenderingKHR cmdEndRendering;
} V;

/* The "GL" ids the engine code still stores and compares (transitional mirrors: see RHI_PLAN.md) are registry
   indices here; id 0 = nothing / the screen. */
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
static int dbg_alloc_n;
static void mk_buffer(VkDeviceSize size, VkBufferUsageFlags use, VkBuffer *b, VkDeviceMemory *m, void **map) {
    dbg_alloc_n++;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size ? size : 16, use, VK_SHARING_MODE_EXCLUSIVE };
    VKC(vkCreateBuffer(V.dev, &bi, NULL, b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(V.dev, *b, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VKC(vkAllocateMemory(V.dev, &ai, NULL, m));
    VKC(vkBindBufferMemory(V.dev, *b, *m, 0));
    if (map) VKC(vkMapMemory(V.dev, *m, 0, VK_WHOLE_SIZE, 0, map));
}
enum { D_BUFFER = 1, D_IMAGE, D_VIEW, D_PIPE, D_SAMPLER_NONE, D_AS, D_RTSUB };
static void rt_sub_free(uint32_t t);   /* g_rhi_vk_rt.c: returns a piece of RT memory */
static void rt_tex_forget(rhi_texture *t);   /* g_rhi_vk_rt.c: the texture leaves the reflections table */
static void defer_destroy(int kind, uint64_t h1, uint64_t h2) {
    if (V.ndefer == V.capdefer) { V.capdefer = V.capdefer ? V.capdefer * 2 : 256; V.defer = realloc(V.defer, V.capdefer * sizeof(*V.defer)); }
    V.defer[V.ndefer].kind = kind; V.defer[V.ndefer].h1 = h1; V.defer[V.ndefer].h2 = h2; V.defer[V.ndefer].stamp = V.frame_no; V.ndefer++;
}
static void run_deferred(int all) {
    int j = 0;
    for (int i = 0; i < V.ndefer; i++) {
        /* all = 1 (after vkDeviceWaitIdle: the swapchain is rebuilt mid-frame) frees what the GPU finished with, but NOT
           what was retired in the frame being recorded: its open command buffer still uses it (a buffer resized in
           that frame -- hundreds of instance groups growing on the first frame -- was destroyed under it: invalid
           command buffer, device lost). all = 2: everything (shutdown). */
        if ((all == 0 && V.defer[i].stamp + FRAMES > V.frame_no) ||
            (all == 1 && V.fr[V.cur].open && V.defer[i].stamp >= V.frame_no)) { V.defer[j++] = V.defer[i]; continue; }
        switch (V.defer[i].kind) {
            case D_BUFFER: vkDestroyBuffer(V.dev, (VkBuffer)V.defer[i].h1, NULL); vkFreeMemory(V.dev, (VkDeviceMemory)V.defer[i].h2, NULL); break;
            case D_IMAGE: vkDestroyImage(V.dev, (VkImage)V.defer[i].h1, NULL); vkFreeMemory(V.dev, (VkDeviceMemory)V.defer[i].h2, NULL); break;
            case D_VIEW: vkDestroyImageView(V.dev, (VkImageView)V.defer[i].h1, NULL); break;
            case D_AS: vkDestroyAccelerationStructureKHR(V.dev, (VkAccelerationStructureKHR)V.defer[i].h1, NULL); break;
            case D_RTSUB: vkDestroyBuffer(V.dev, (VkBuffer)V.defer[i].h1, NULL); rt_sub_free((uint32_t)V.defer[i].h2); break;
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
        case RHI_FMT_R32UI: return VK_FORMAT_R32_UINT;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}
static int is_compressed(rhi_format f) { return f >= RHI_FMT_BC1 && f <= RHI_FMT_BC7 && f != RHI_FMT_RG8 && f != RHI_FMT_R8; }
static uint32_t bpp(rhi_format f) {
    switch (f) { case RHI_FMT_RGBA8: case RHI_FMT_R32F: case RHI_FMT_RG16F: case RHI_FMT_D32F: case RHI_FMT_R32UI: return 4;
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

/* The frame's command buffer is opened on demand: the engine draws to offscreen targets before the first
   rhi_vk_begin_frame (IBL, maps...), and those commands are recorded in the same buffer. */
/* debug counters (G3D_VK_FPS=1) */
static int vk_trace(void) { static int t = -1; if (t < 0) t = getenv("G3D_VK_TRACE") != NULL; return t; }
/* what was created during the frame (programs and pipelines) and how long it took: a hitch the first time something
   is drawn (G3D_HITCH and G3D_BENCH show it in the slow frames) */
static int cr_n; static double cr_ms;
static double cr_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
void rhi_vk_creation_stats(int *n, double *ms) { if (n) *n = cr_n; if (ms) *ms = cr_ms; cr_n = 0; cr_ms = 0.0; }
static int dbg_t_on = -1;   /* the clocks only with G3D_VK_FPS: four clock reads per draw were a visible part of the CPU of a frame with thousands */
static double dbg_now(void) {
    if (dbg_t_on < 0) dbg_t_on = getenv("G3D_VK_FPS") != NULL;
    if (!dbg_t_on) return 0.0;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
static double dbg_ms_wait, dbg_ms_pipe, dbg_ms_draw, dbg_ms_acq, dbg_ms_sub, dbg_ms_gpu; static int dbg_passes, dbg_barriers, dbg_gpu_n; static int dbg_draws, dbg_pipes_new, dbg_alloc, dbg_alloc_stage, dbg_upd_dev, dbg_respec;
static VkCommandBuffer cmd(void) { return V.fr[V.cur].cb; }
/* GPU time per frame (only with G3D_VK_FPS): timestamp when opening the command buffer and when presenting */
static VkQueryPool dbg_qp; static int dbg_qp_on = -1, dbg_qp_w[FRAMES];
static void gpu_ts_open(void) {
    if (dbg_qp_on < 0) { dbg_qp_on = getenv("G3D_VK_FPS") != NULL && V.props.limits.timestampPeriod > 0;
        if (dbg_qp_on) { VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, 0, 0, VK_QUERY_TYPE_TIMESTAMP, 2 * FRAMES }; if (vkCreateQueryPool(V.dev, &qi, NULL, &dbg_qp) != VK_SUCCESS) dbg_qp_on = 0; } }
    if (!dbg_qp_on) return;
    int f = V.cur;
    if (dbg_qp_w[f] == 2) { uint64_t ts[2];
        if (vkGetQueryPoolResults(V.dev, dbg_qp, (uint32_t)(2 * f), 2, sizeof(ts), ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) { dbg_ms_gpu += (double)(ts[1] - ts[0]) * V.props.limits.timestampPeriod / 1e6; dbg_gpu_n++; } }
    vkCmdResetQueryPool(cmd(), dbg_qp, (uint32_t)(2 * f), 2);
    vkCmdWriteTimestamp(cmd(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, dbg_qp, (uint32_t)(2 * f)); dbg_qp_w[f] = 1;
}
/* G3D_VK_GPUPASS=1: a timestamp when closing each pass; every 2 s it lists what each one cost (including the preceding barriers) */
#define PQ 320
static VkQueryPool pq_pool; static int pq_on = -1, pq_n[FRAMES], pq_print, pq_env = -1; static char pq_lab[FRAMES][PQ][64]; static char pq_stage[32] = "start";
static rhi_vk_pass_cb pq_cb;   /* receives every frame's pass times (benchmark) */
void rhi_vk_set_pass_callback(rhi_vk_pass_cb cb) { pq_cb = cb; if (cb && pq_on == 0) pq_on = -1; }
static void pq_init(void) {
    if (pq_on >= 0) return;
    if (pq_env < 0) pq_env = getenv("G3D_VK_GPUPASS") != NULL;
    pq_on = pq_env || pq_cb;
    if (pq_on) { VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, 0, 0, VK_QUERY_TYPE_TIMESTAMP, PQ * FRAMES }; if (vkCreateQueryPool(V.dev, &qi, NULL, &pq_pool) != VK_SUCCESS) pq_on = 0; }
}
static void pq_mark(const char *lab) {
    if (pq_on <= 0 || pq_n[V.cur] >= PQ || !V.fr[V.cur].open) return;
    int k = pq_n[V.cur]++; snprintf(pq_lab[V.cur][k], 64, "%s", lab);
    vkCmdWriteTimestamp(cmd(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pq_pool, (uint32_t)(PQ * V.cur + k));
}
static void pq_open(void) {
    pq_init(); if (pq_on <= 0) return;
    int f = V.cur, n = pq_n[f];
    if (n > 1 && ((pq_print && pq_env) || pq_cb)) { uint64_t ts[PQ];
        if (vkGetQueryPoolResults(V.dev, pq_pool, (uint32_t)(PQ * f), (uint32_t)n, sizeof(ts), ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            double per = V.props.limits.timestampPeriod / 1e6;
            if (pq_print && pq_env) {
                fprintf(stderr, "VK-GPUPASS total=%.2fms marks=%d%s\n", (double)(ts[n - 1] - ts[0]) * per, n, n >= PQ ? " (FULL: the rest is not listed)" : "");
                for (int i = 1; i < n; i++) { double ms = (double)(ts[i] - ts[i - 1]) * per; if (ms >= 0.05) fprintf(stderr, "  %6.2fms %s\n", ms, pq_lab[f][i]); }
            }
            if (pq_cb) {
                static const char *lab[PQ]; static double ms[PQ];
                for (int i = 1; i < n; i++) { lab[i - 1] = pq_lab[f][i]; ms[i - 1] = (double)(ts[i] - ts[i - 1]) * per; }
                pq_cb(n - 1, lab, ms, (double)(ts[n - 1] - ts[0]) * per);
            }
        } pq_print = 0; }
    vkCmdResetQueryPool(cmd(), pq_pool, (uint32_t)(PQ * f), PQ); pq_n[f] = 0; pq_mark("start"); snprintf(pq_stage, sizeof(pq_stage), "start");
}
static void gpu_ts_close(void) { pq_mark("end of the frame (after the last pass)"); if (dbg_qp_on > 0 && dbg_qp_w[V.cur] == 1) { vkCmdWriteTimestamp(cmd(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, dbg_qp, (uint32_t)(2 * V.cur + 1)); dbg_qp_w[V.cur] = 2; } }
static int dp_ntypes = 3;   /* 4 with ray tracing (set by init_rest: RT is declared further below) */
static VkDescriptorPool dp_create(void) {
    VkDescriptorPoolSize ps[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, DP_SAMP }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, DP_IMG }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, DP_BUF }, { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, DP_AS } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, DP_SETS, (uint32_t)dp_ntypes, ps };
    VkDescriptorPool dp = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(V.dev, &pi, NULL, &dp) != VK_SUCCESS) return VK_NULL_HANDLE;
    return dp;
}
/* A set from the current frame's pool with room for nsamp textures, nimg images and nas RT structures */
static int dp_alloc(VkDescriptorSetLayout l, uint32_t nsamp, uint32_t nimg, uint32_t nas, uint32_t nbuf, VkDescriptorSet *out) {
    struct vk_frame *F = &V.fr[V.cur];
    for (int tries = 0; tries < DP_MAX + 1; tries++) {
        int fits = F->dp_sets + 1 <= DP_SETS && F->dp_samp + nsamp <= DP_SAMP && F->dp_img + nimg <= DP_IMG && F->dp_as + nas <= DP_AS && F->dp_buf + nbuf <= DP_BUF;
        if (fits && F->cdp < F->ndp) {
            VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, F->dpool[F->cdp], 1, &l };
            VkResult r = vkAllocateDescriptorSets(V.dev, &ai, out);
            if (r == VK_SUCCESS) { F->dp_sets++; F->dp_samp += nsamp; F->dp_img += nimg; F->dp_as += nas; F->dp_buf += nbuf; return 1; }
            if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) { rhi_log(1, "VK: vkAllocateDescriptorSets -> %d\n", (int)r); return 0; }
        }
        /* full: on to the next pool in the chain, creating it if needed */
        F->cdp++; F->dp_sets = F->dp_samp = F->dp_img = F->dp_as = F->dp_buf = 0;
        if (F->cdp >= F->ndp) {
            if (F->ndp >= DP_MAX) { F->cdp = F->ndp; break; }
            VkDescriptorPool dp = dp_create();
            if (!dp) break;
            F->dpool[F->ndp++] = dp;
            if (getenv("G3D_VK_POOLLOG")) fprintf(stderr, "RHI-VK: frame %d uses %d descriptor pools\n", V.cur, F->ndp);
        }
    }
    static int warned = 0;
    if (!warned++) rhi_log(2, "VK: descriptor pool exhausted (%d pools)\n", F->ndp);
    return 0;
}
/* set 0 (the uniform block) of program p for block c of frame f's ring: created on first use */
static VkDescriptorSet prog_set0(rhi_program *p, int f, int c) {
    if (p->set0[f][c]) return p->set0[f][c];
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, V.lpool, 1, &p->dsl0 };
    if (vkAllocateDescriptorSets(V.dev, &ai, &p->set0[f][c]) != VK_SUCCESS) { rhi_log(1, "VK: no uniform descriptor sets\n"); p->set0[f][c] = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    VkDescriptorBufferInfo bi = { V.fr[f].ubo[c], 0, p->block > 0 ? (VkDeviceSize)p->block : 16 };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, p->set0[f][c], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, NULL, &bi, NULL };
    vkUpdateDescriptorSets(V.dev, 1, &w, 0, NULL);
    return p->set0[f][c];
}
/* copies a uniform block into the frame's ring; if it does not fit, moves to the next block (creating it if needed).
   Returns the offset within the current block (V.fr[V.cur].cuc). */
static uint32_t ubo_push(const void *src, uint32_t sz, uint32_t al) {
    struct vk_frame *F = &V.fr[V.cur];
    uint32_t head = (F->uhead + al - 1) / al * al;
    if (head + sz > UBO_RING) {
        if ((unsigned)F->cuc + 1 < UBO_CH) {
            if (F->cuc + 1 >= F->nuc) {
                mk_buffer(UBO_RING, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &F->ubo[F->nuc], &F->umem[F->nuc], (void **)&F->umap[F->nuc]);
                F->nuc++;
                if (getenv("G3D_VK_POOLLOG")) fprintf(stderr, "RHI-VK: uniform block %d created\n", F->nuc);
            }
            F->cuc++;
        } else {
            static int warned = 0; if (!warned++) rhi_log(2, "VK: uniform ring exhausted (%u MB)\n", (UBO_RING >> 20) * UBO_CH);
            F->cuc = 0;
        }
        head = 0;
    }
    memcpy(F->umap[F->cuc] + head, src, sz); F->uhead = head + sz;
    return head;
}
static void open_cb(void) {
    if (V.fr[V.cur].open) return;
    { double t0 = dbg_now(); VKC(vkWaitForFences(V.dev, 1, &V.fr[V.cur].fence, VK_TRUE, UINT64_MAX)); dbg_ms_wait += dbg_now() - t0; } VKC(vkResetFences(V.dev, 1, &V.fr[V.cur].fence));
    run_deferred(0);
    for (int i = 0; i < V.fr[V.cur].ndp; i++) VKC(vkResetDescriptorPool(V.dev, V.fr[V.cur].dpool[i], 0));
    V.fr[V.cur].cdp = 0; V.fr[V.cur].dp_sets = V.fr[V.cur].dp_samp = V.fr[V.cur].dp_img = V.fr[V.cur].dp_as = V.fr[V.cur].dp_buf = 0;
    if (V.fr[V.cur].cuc > 0 && getenv("G3D_VK_POOLLOG")) fprintf(stderr, "RHI-VK: the frame used %d uniform blocks\n", V.fr[V.cur].cuc + 1);
    V.fr[V.cur].uhead = 0; V.fr[V.cur].cuc = 0; V.fr[V.cur].shead = 0;
    VKC(vkResetCommandBuffer(V.fr[V.cur].cb, 0));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VKC(vkBeginCommandBuffer(V.fr[V.cur].cb, &bi));
    V.fr[V.cur].open = 1; V.pass_open = 0; V.pend_clear = 0;
    if (V.host) V.fr[V.cur].avail_used = 1;   /* no swapchain: no submit waits for an acquired image */
    gpu_ts_open(); pq_open();
}

/* Texture uploads and copies are recorded in the SAME command buffer as drawing: this way they are ordered with the passes
   that write or read those textures (an idle queue per upload would move them ahead of what was recorded before). Outside a pass. */
static void end_pass(void);
static VkCommandBuffer rec_begin(void) { open_cb(); end_pass(); return cmd(); }

/* ============================ Transiciones ============================ */
/* Generations for the per-draw memos of do_draw_ / get_pipeline: g_txgen moves when anything a draw's textures depend on
   changes (a binding, a sampler unit, a layout, an image or sampler of a texture, a texture freed); g_objgen when a
   geometry, target or program is destroyed (a new one may get its address) or the swapchain changes. */
static uint32_t g_txgen = 1, g_objgen = 1;
static void tex_transition_cb(VkCommandBuffer cb, rhi_texture *t, VkImageLayout nl) {
    if (t->layout == nl) return;
    g_txgen++;
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0,
        VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, t->layout, nl,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    t->layout = nl; dbg_barriers++;
}

/* ============================ Buffers ============================ */
static VkBufferUsageFlags buf_use(rhi_buffer_kind k) {
    switch (k) { case RHI_BUFFER_VERTEX: return VK_BUFFER_USAGE_VERTEX_BUFFER_BIT; case RHI_BUFFER_INDEX: return VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        case RHI_BUFFER_UNIFORM: return VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        default: return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT; }
}
/* STATIC vertices and indices go to GPU memory: on a dedicated card, reading them from system memory over PCIe
   every frame cost more than everything else (Karts: ~55 fps on Vulkan against ~95 on GL). They are uploaded with a copy recorded in
   the frame's command buffer (like textures), with barriers before (whatever already submitted reads it) and after (vertices/indices). */
static void mk_buffer_dev(VkDeviceSize size, VkBufferUsageFlags use, VkBuffer *b, VkDeviceMemory *m) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size ? size : 16, use, VK_SHARING_MODE_EXCLUSIVE };
    VKC(vkCreateBuffer(V.dev, &bi, NULL, b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(V.dev, *b, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VKC(vkAllocateMemory(V.dev, &ai, NULL, m));
    VKC(vkBindBufferMemory(V.dev, *b, *m, 0));
}
/* Room in the frame's staging buffer (aligned to 256); if it does not fit, a dedicated one (*sm != 0: the caller frees it deferred).
   Call with the command buffer already open (open_cb sets shead to 0 after waiting for that frame's fence). */
static void stage_take(size_t size, VkBuffer *sb, VkDeviceMemory *sm, VkDeviceSize *so, void **map) {
    VkDeviceSize h = (V.fr[V.cur].shead + 255) & ~(VkDeviceSize)255;
    if (h + size <= STAGE_RING) { *sb = V.fr[V.cur].sbuf; *sm = 0; *so = h; *map = V.fr[V.cur].smap + h; V.fr[V.cur].shead = h + size; return; }
    mk_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, sb, sm, map); *so = 0;
}
static void buf_stage(rhi_buffer *b, size_t off, size_t size, const void *data) {
    if (!data || !size) return;
    VkCommandBuffer cb = rec_begin();
    VkBuffer sb; VkDeviceMemory sm; VkDeviceSize so; void *map; stage_take(size, &sb, &sm, &so, &map);
    memcpy(map, data, size);
    VkMemoryBarrier m0 = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m0, 0, NULL, 0, NULL);
    VkBufferCopy r = { so, off, size }; vkCmdCopyBuffer(cb, sb, b->buf, 1, &r);
    VkMemoryBarrier m1 = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m1, 0, NULL, 0, NULL);
    if (sm) defer_destroy(D_BUFFER, (uint64_t)sb, (uint64_t)sm);
}
static rhi_buffer *vk_buffer_create(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data) {
    rhi_buffer *b = calloc(1, sizeof(*b)); b->kind = kind; b->size = size; b->cap = size; b->id = g_ids_misc++; b->stream = (usage == RHI_USAGE_STREAM); b->stamp = V.frame_no;
    b->dev = (usage == RHI_USAGE_STATIC && (kind == RHI_BUFFER_VERTEX || kind == RHI_BUFFER_INDEX) && !getenv("G3D_VK_HOSTBUF")) || kind == RHI_BUFFER_STORAGE;   /* storage: written by the GPU, updates recorded in order */
    if (b->dev) { mk_buffer_dev(size, buf_use(kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem); buf_stage(b, 0, size, data); return b; }
    mk_buffer(size, buf_use(kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem, &b->map);
    if (data && size) memcpy(b->map, data, size);
    return b;
}
/* Double copy: the previous frame's GPU may still be reading the current copy; the first write of each frame goes to the other one. */
static void buf_flip(rhi_buffer *b, int keep) {
    if (b->stream || b->stamp == V.frame_no) return;
    if (!b->abuf) mk_buffer(b->cap, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->abuf, &b->amem, &b->amap);
    { VkBuffer t = b->buf; b->buf = b->abuf; b->abuf = t; VkDeviceMemory m = b->mem; b->mem = b->amem; b->amem = m; void *p = b->map; b->map = b->amap; b->amap = p; }
    if (keep) memcpy(b->map, b->amap, b->size);
    b->stamp = V.frame_no;
}
static void vk_buffer_update(rhi_buffer *b, size_t off, size_t size, const void *data) {
    if (off + size > b->size) return;
    if (b->dev) {
        b->nupd++; dbg_upd_dev++;
        static int demote = -1; if (demote < 0) demote = getenv("G3D_VK_DEMOTE") != NULL;
        if (demote && b->nupd >= 3 && off == 0 && size == b->size) {   /* "static" that is fully rewritten every so often (CPU skinning): to system memory, like dynamic ones */
            defer_destroy(D_BUFFER, (uint64_t)b->buf, (uint64_t)b->mem); b->dev = 0;
            mk_buffer(b->cap, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem, &b->map);
            memcpy(b->map, data, size); b->stamp = V.frame_no; return;
        }
        buf_stage(b, off, size, data); return; }
    buf_flip(b, !(off == 0 && size == b->size)); memcpy((char *)b->map + off, data, size);
}
static void buf_free_alt(rhi_buffer *b) { if (b->abuf) { vkUnmapMemory(V.dev, b->amem); defer_destroy(D_BUFFER, (uint64_t)b->abuf, (uint64_t)b->amem); b->abuf = 0; } }
static void vk_buffer_destroy(rhi_buffer *b) { if (b->map) vkUnmapMemory(V.dev, b->mem); defer_destroy(D_BUFFER, (uint64_t)b->buf, (uint64_t)b->mem); buf_free_alt(b); free(b); }
/* Recycling of CPU buffers retired on rebuild: they are reused once the GPU no longer reads them (FRAMES frames later).
   A buffer rebuilt twice in the same frame (particles drawn with two contents) asked for new memory
   each time: vkAllocateMemory/vkFreeMemory = kernel calls every frame. */
#define RECICLA 32
static struct { VkBuffer b; VkDeviceMemory m; void *map; size_t cap; VkBufferUsageFlags use; uint64_t fr; } rec[RECICLA]; static int nrec;
static void recicla_put(VkBuffer b, VkDeviceMemory m, void *map, size_t cap, VkBufferUsageFlags use) {
    if (!b) return;
    if (nrec == RECICLA) { vkUnmapMemory(V.dev, rec[0].m); defer_destroy(D_BUFFER, (uint64_t)rec[0].b, (uint64_t)rec[0].m); memmove(rec, rec + 1, sizeof(rec[0]) * (RECICLA - 1)); nrec--; }
    rec[nrec].b = b; rec[nrec].m = m; rec[nrec].map = map; rec[nrec].cap = cap; rec[nrec].use = use; rec[nrec].fr = V.frame_no; nrec++;
}
static int recicla_get(size_t size, VkBufferUsageFlags use, VkBuffer *b, VkDeviceMemory *m, void **map, size_t *cap) {
    int best = -1;
    for (int i = 0; i < nrec; i++) if (rec[i].use == use && rec[i].cap >= size && rec[i].fr + FRAMES <= V.frame_no && (best < 0 || rec[i].cap < rec[best].cap)) best = i;
    if (best < 0 || rec[best].cap > size * 4 + 65536) return 0;     /* not a much bigger one: it would keep memory taken */
    *b = rec[best].b; *m = rec[best].m; *map = rec[best].map; *cap = rec[best].cap;
    memmove(rec + best, rec + best + 1, sizeof(rec[0]) * (size_t)(nrec - best - 1)); nrec--; return 1;
}
static void vk_buffer_respecify(rhi_buffer *b, size_t size, const void *data) {
    dbg_respec++;
    /* same size or smaller, first time this frame: the other copy is reused (no memory allocation) */
    if (!b->dev && !b->stream && size <= b->cap && b->stamp != V.frame_no) { buf_flip(b, 0); b->size = size; if (data && size) memcpy(b->map, data, size); return; }
    if (!b->dev && !b->stream) {   /* to the CPU: what is retired is recycled, the new one comes from recycling if possible */
        VkBufferUsageFlags use = buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        recicla_put(b->buf, b->mem, b->map, b->cap, use); if (b->abuf) { recicla_put(b->abuf, b->amem, b->amap, b->cap, use); b->abuf = 0; }
        size_t want = size + size / 4 + 256, got;
        if (!recicla_get(size, use, &b->buf, &b->mem, &b->map, &got)) { mk_buffer(want, use, &b->buf, &b->mem, &b->map); got = want; }
        b->size = size; b->cap = got; b->stamp = V.frame_no;
        if (data && size) memcpy(b->map, data, size);
        return;
    }
    if (b->map) vkUnmapMemory(V.dev, b->mem);
    defer_destroy(D_BUFFER, (uint64_t)b->buf, (uint64_t)b->mem); buf_free_alt(b);
    if (b->dev) { b->size = size; b->cap = size; b->map = NULL; mk_buffer_dev(size, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem); buf_stage(b, 0, size, data); return; }
    b->size = size; b->cap = b->stream ? size : size + size / 4 + 256; b->stamp = V.frame_no; mk_buffer(b->cap, buf_use(b->kind) | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b->buf, &b->mem, &b->map);
    if (data && size) memcpy(b->map, data, size);
}

/* ============================ Geometrias ============================ */
static rhi_geometry *vk_geometry_create_multi(const rhi_vertex_layout *l, rhi_buffer *const *vbs, int n, rhi_buffer *ib, rhi_index_type it) {
    rhi_geometry *g = calloc(1, sizeof(*g)); g->id = g_ids_misc++; g->nvb = n; g->ib = ib; g->itype = it;
    for (int i = 0; i < n; i++) { g->layouts[i] = l[i]; g->vbs[i] = vbs[i]; }
    return g;
}
static rhi_geometry *vk_geometry_create(const rhi_vertex_layout *l, rhi_buffer *v, rhi_buffer *i, rhi_index_type t) { rhi_buffer *vs[1] = { v }; return vk_geometry_create_multi(l, vs, 1, i, t); }
static void vk_geometry_destroy(rhi_geometry *g) { g_objgen++; free(g); }
static void vk_geometry_unbind(void) {}

/* ============================ Texturas ============================ */
#define SMP_CACHE 256
static struct { VkSamplerCreateInfo ci; VkSampler s; } smp_cache[SMP_CACHE]; static int n_smp_cache;
/* Anisotropic filtering (x16 if the GPU supports it; G3D_ANISO=n changes it, 0 removes it): without it, a texture seen
   edge-on (asphalt, the ground) blurs a few meters away and the sharp band "moves" with the camera. */
static float g_aniso = 0.0f;
static VkSampler make_sampler(const rhi_sampler_desc *s, uint32_t levels) {
    VkSamplerCreateInfo si; memset(&si, 0, sizeof(si)); si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = s->mag_filter == RHI_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.minFilter = s->min_filter == RHI_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.mipmapMode = s->mip_mode == RHI_MIP_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkSamplerAddressMode am[2]; rhi_wrap w[2] = { s->wrap_u, s->wrap_v };
    for (int i = 0; i < 2; i++) am[i] = w[i] == RHI_WRAP_REPEAT ? VK_SAMPLER_ADDRESS_MODE_REPEAT : w[i] == RHI_WRAP_CLAMP ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.addressModeU = am[0]; si.addressModeV = am[1]; si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    si.maxLod = s->mip_mode == RHI_MIP_LINEAR ? (float)levels : 0.25f;
    if (g_aniso > 1.0f && s->mip_mode == RHI_MIP_LINEAR && s->min_filter == RHI_FILTER_LINEAR && levels > 1) { si.anisotropyEnable = VK_TRUE; si.maxAnisotropy = g_aniso; }
    /* shared: there are few different combinations, and creating one per texture exceeded maxSamplerAllocationCount (4000) in a
       big game; on PS5 that broke the driver (hang when changing scene) */
    for (int i = 0; i < n_smp_cache; i++) if (!memcmp(&smp_cache[i].ci, &si, sizeof(si))) return smp_cache[i].s;
    VkSampler out; VKC(vkCreateSampler(V.dev, &si, NULL, &out));
    if (n_smp_cache < SMP_CACHE) { smp_cache[n_smp_cache].ci = si; smp_cache[n_smp_cache].s = out; n_smp_cache++; }
    else { static int avisado; if (!avisado++) rhi_log(2, "VK: more than %d different samplers\n", SMP_CACHE); }
    return out;
}
static void smp_cache_free(void) { for (int i = 0; i < n_smp_cache; i++) vkDestroySampler(V.dev, smp_cache[i].s, NULL); n_smp_cache = 0; }
static rhi_texture *tex_alloc(rhi_format fmt, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, int cube, VkImageUsageFlags usage, const rhi_sampler_desc *sd) {
    rhi_texture *t = calloc(1, sizeof(*t));
    t->fmt = fmt; t->vkfmt = vk_format(fmt); t->w = w; t->h = h; t->levels = levels ? levels : 1; t->layers = cube ? 6 : (layers ? layers : 1); t->cube = cube; t->owned = 1;
    t->depth = fmt == RHI_FMT_D32F; t->aspect = t->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; t->layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++;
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
    if (!t->depth && !is_compressed(fmt) && fmt != RHI_FMT_RGBA8 && V.ready) {   /* determinism: new video memory is not zeroed on every GPU (the PS5 hands it out with garbage) */
        VkCommandBuffer cb = rec_begin(); tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue z = { { 0, 0, 0, 0 } }; VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, t->levels, 0, t->layers };
        vkCmdClearColorImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &rg);
    }
    return t;
}
static rhi_texture *vk_texture_create(const rhi_texture_desc *d) {
    uint32_t lv = d->mip_levels;
    if (!lv) { uint32_t m = d->width > d->height ? d->width : d->height; lv = 1; while (m > 1) { m >>= 1; lv++; } }
    /* Any texture can end up as a render target via rhi_target_attach (IBL faces, spotlight shadow layers): without the
       attachment usage, RADV (PS5) gives it a memory layout that is not for rendering and what is drawn does not arrive (NVIDIA tolerated it). */
    VkImageUsageFlags use = d->storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0;
    if (!is_compressed(d->format)) {
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, vk_format(d->format), &fp);
        if (d->format == RHI_FMT_D32F) { if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT; }
        else if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    rhi_texture *t = tex_alloc(d->format, d->width, d->height, lv, d->layers, d->cube, use, &d->sampler);
    if (d->format != RHI_FMT_RGBA8 && !is_compressed(d->format)) {   /* data textures: left ready for sampling */
        VkCommandBuffer cb = rec_begin(); tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return t;
}
static void tex_copy_in(rhi_texture *t, uint32_t level, uint32_t layer, int32_t x, int32_t y, uint32_t w, uint32_t h, const void *data, size_t size) {
    VkCommandBuffer cb = rec_begin();
    VkBuffer sb; VkDeviceMemory sm; VkDeviceSize so; void *map; stage_take(size, &sb, &sm, &so, &map);
    memcpy(map, data, size);
    tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy bc = { so, 0, 0, { t->aspect, level, layer, 1 }, { x, y, 0 }, { w, h, 1 } };
    vkCmdCopyBufferToImage(cb, sb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    if (sm) defer_destroy(D_BUFFER, (uint64_t)sb, (uint64_t)sm);
}
static void vk_texture_upload_level(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size) {
    if (!data) return;
    if (!is_compressed(t->fmt)) size = (size_t)w * h * bpp(t->fmt);
    tex_copy_in(t, level, 0, 0, 0, w, h, data, size);
}
static void vk_texture_generate_mips(rhi_texture *t) {
    VkCommandBuffer cb = rec_begin();
    tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    {   /* the zero clear at creation or previous copies must finish before the blit writes the levels */
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    int32_t mw = (int32_t)t->w, mh = (int32_t)t->h;
    for (uint32_t l = 1; l < t->levels; l++) {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, l - 1, 1, 0, t->layers } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        int32_t nw = mw > 1 ? mw / 2 : 1, nh = mh > 1 ? mh / 2 : 1;
        for (uint32_t ly = 0; ly < t->layers; ly++) {   /* face by face: blitting several layers at once fails on RADV-PS5 */
            VkImageBlit bl = { { t->aspect, l - 1, ly, 1 }, { { 0, 0, 0 }, { mw, mh, 1 } }, { t->aspect, l, ly, 1 }, { { 0, 0, 0 }, { nw, nh, 1 } } };
            vkCmdBlitImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        }
        mw = nw; mh = nh;
    }
    /* the last level is still in DST and the others in SRC: all of them are moved to shader read */
    for (uint32_t l = 0; l < t->levels; l++) {
        VkImageLayout old = (l + 1 < t->levels) ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            t->levels == 1 ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : old, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, l, 1, 0, t->layers } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; g_txgen++;
}
static void vk_texture_update(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data) {
    if (!data) return;
    size_t n = (size_t)w * h;
    if (t->fmt == RHI_FMT_RGBA8 || t->fmt == RHI_FMT_R32F || t->fmt == RHI_FMT_RGBA32F || t->fmt == RHI_FMT_R32UI) { tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, data, n * bpp(t->fmt)); return; }
    uint32_t comps = t->fmt == RHI_FMT_R16F ? 1 : t->fmt == RHI_FMT_RG16F ? 2 : 4;
    if (t->fmt == RHI_FMT_RGBA16F || t->fmt == RHI_FMT_RG16F || t->fmt == RHI_FMT_R16F) {
        uint16_t *tmp = malloc(n * comps * 2); const float *f = data;
        for (size_t i = 0; i < n * comps; i++) tmp[i] = f2h(f[i]);
        tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, tmp, n * comps * 2); free(tmp); return;
    }
    tex_copy_in(t, level, layer, (int32_t)x, (int32_t)y, w, h, data, n * bpp(t->fmt));
}
static void vk_texture_bind(rhi_texture *t, int unit) { if (unit >= 0 && unit < MAX_BIND_UNITS && V.bound[unit] != t) { V.bound[unit] = t; g_txgen++; } }
static void vk_texture_bind_image(rhi_texture *t, int unit, rhi_access a, uint32_t level, int layered) {
    (void)a; if (unit < 0 || unit >= 8) return; V.bimg[unit].t = t; V.bimg[unit].level = level; V.bimg[unit].layered = layered;
}
/* view of one level to use it as a storage image (the normal view covers all levels) */
static VkImageView storage_view(rhi_texture *t, uint32_t level, int layered) {
    if (!layered && !t->cube && t->layers <= 1 && level < 16) {   /* plain 2D: one view per level, never rebuilt */
        if (!t->slevel[level]) {
            VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, t->img, VK_IMAGE_VIEW_TYPE_2D,
                t->vkfmt, { 0, 0, 0, 0 }, { t->aspect, level, 1, 0, 1 } };
            VKC(vkCreateImageView(V.dev, &vi, NULL, &t->slevel[level]));
        }
        return t->slevel[level];
    }
    if (t->sview && t->sview_level == level && t->sview_layered == layered) return t->sview;
    if (t->sview) defer_destroy(D_VIEW, (uint64_t)t->sview, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, t->img,
        (layered && t->layers > 1) || t->cube ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, t->vkfmt, { 0, 0, 0, 0 },
        { t->aspect, level, 1, 0, layered ? t->layers : 1 } };
    VKC(vkCreateImageView(V.dev, &vi, NULL, &t->sview)); t->sview_level = level; t->sview_layered = layered;
    return t->sview;
}
static void tex_free(rhi_texture *t) {
    g_txgen++; g_objgen++;
    idreg_del(&g_ids_tex, t->id);
    rt_tex_forget(t);
    if (!t->owned) return;
    defer_destroy(D_VIEW, (uint64_t)t->view, 0); if (t->sview) defer_destroy(D_VIEW, (uint64_t)t->sview, 0);
    for (int i = 0; i < 16; i++) if (t->slevel[i]) defer_destroy(D_VIEW, (uint64_t)t->slevel[i], 0);
    if (t->att_view) defer_destroy(D_VIEW, (uint64_t)t->att_view, 0);
    defer_destroy(D_IMAGE, (uint64_t)t->img, (uint64_t)t->mem);
    for (int i = 0; i < MAX_BIND_UNITS; i++) if (V.bound[i] == t) V.bound[i] = NULL;
    for (int i = 0; i < 8; i++) if (V.bimg[i].t == t) V.bimg[i].t = NULL;
    /* the texture's VkSampler is left alive (there are few): destroyed at shutdown */
}
static void vk_texture_destroy(rhi_texture *t) { tex_free(t); free(t); }

/* ============================ Destinos ============================ */
static rhi_target *vk_target_create(const rhi_target_desc *d) {
    rhi_target *t = calloc(1, sizeof(*t)); t->w = d->width; t->h = d->height;
    if (d->color_format == RHI_FMT_D32F) {                  /* sampleable depth only */
        t->depth_only = 1; t->depth = tex_alloc(RHI_FMT_D32F, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &d->sampler); t->own_depth = 1;
        t->color = t->depth;
        return t;
    }
    t->color = tex_alloc(d->color_format, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &d->sampler); t->own_color = 1;
    if (d->has_color2 && V.has_ib) {   /* without independentBlend its own write mask is not possible: no second target */
        rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
        t->color2 = tex_alloc(d->color2_format, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &sd);
    }
    if (d->has_depth || d->depth_sampled) {
        rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
        t->depth = tex_alloc(RHI_FMT_D32F, d->width, d->height, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &sd); t->own_depth = 1;
    }
    return t;
}
static void vk_target_destroy(rhi_target *t) {
    g_objgen++; g_txgen++;
    idreg_del(&g_ids_tgt, t->id);
    if (V.tgt == t) { V.tgt = NULL; V.pass_open = 0; }
    if (t->own_color) { tex_free(t->color); free(t->color); }
    if (t->color2) { tex_free(t->color2); free(t->color2); }
    if (t->own_depth && t->depth != t->color) { tex_free(t->depth); free(t->depth); }
    free(t);
}
static void vk_target_bind(rhi_target *t);
static void end_pass(void);
static rhi_target *vk_target_create_view(void) { rhi_target *t = calloc(1, sizeof(*t)); t->is_view = 1; return t; }
static void vk_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer) {
    end_pass();   /* changes the attachment even if the view target is the same object */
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
static void pq_mark(const char *lab);
static char pq_cur[40]; static int pq_d0;
static void end_pass(void) { if (V.pass_open) { V.cmdEndRendering(cmd()); V.pass_open = 0; if (pq_on > 0) { char l[64]; snprintf(l, sizeof(l), "%.24s+ %.28s n=%d", pq_stage, pq_cur, dbg_draws - pq_d0); pq_mark(l); } } }
static rhi_target *cur_target(void) { return V.tgt ? V.tgt : &V.screen; }
/* the pass covers the whole image (one level, one layer, same size): the loadOp clear overwrites all of it */
static int whole_image(const rhi_target *t, const rhi_texture *x) {
    return x && !t->is_view && !t->is_screen && x->levels == 1 && x->layers == 1 && x->w == t->w && x->h == t->h;
}
static void begin_pass(void) {
    if (V.pass_open) return;
    rhi_target *t = cur_target();
    int w = (int)t->w, h = (int)t->h;
    VkRenderingAttachmentInfo cas[2] = { { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO }, { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO } }, da = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
#define ca cas[0]
    int hasc = t->color != NULL && !t->depth_only, hasd = t->depth != NULL;
    if (hasc) {
        rhi_texture *c = t->color; if (t->is_view) {}
        /* fully cleared: the old content is not needed (from UNDEFINED the GPU neither keeps nor decompresses it) */
        if ((t->pend_clear & RHI_CLEAR_COLOR) && whole_image(t, c)) { c->layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++; }
        tex_transition_cb(cmd(), c, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        ca.imageView = t->is_view ? att_view_of(t->vtex, t->vlevel, t->vlayer) : (t->is_screen ? V.scview[V.scidx] : c->view);
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = (t->pend_clear & RHI_CLEAR_COLOR) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        memcpy(ca.clearValue.color.float32, t->clear_col, sizeof(t->clear_col));
    }
    int hasc2 = hasc && t->color2 && !t->is_view && !t->is_screen;
    if (hasc2) {   /* second attachment: cleared to 0 along with the color */
        rhi_texture *c2 = t->color2;
        if ((t->pend_clear & RHI_CLEAR_COLOR) && whole_image(t, c2)) { c2->layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++; }
        tex_transition_cb(cmd(), c2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        cas[1].imageView = c2->view; cas[1].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        cas[1].loadOp = (t->pend_clear & RHI_CLEAR_COLOR) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; cas[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    if (hasd) {
        rhi_texture *d = t->depth;
        if ((t->pend_clear & RHI_CLEAR_DEPTH) && whole_image(t, d)) { d->layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++; }
        tex_transition_cb(cmd(), d, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        da.imageView = t->is_view ? att_view_of(t->vtex, t->vlevel, t->vlayer) : d->view; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        da.loadOp = (t->pend_clear & RHI_CLEAR_DEPTH) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da.clearValue.depthStencil.depth = 1.0f;
    }
    t->pend_clear = 0;
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, { { 0, 0 }, { (uint32_t)w, (uint32_t)h } }, 1, 0, hasc ? (hasc2 ? 2u : 1u) : 0u, hasc ? cas : NULL, hasd ? &da : NULL, NULL };
    if (vk_trace()) fprintf(stderr, "VK pass %s %dx%d view=%d lvl=%u layer=%u color=%d depth=%d clear=%d fmt=%d\n", t->is_screen ? "screen" : "rt", w, h, t->is_view, t->vlevel, t->vlayer, hasc, hasd, ca.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR, hasc ? (int)t->color->vkfmt : 0);
    V.cmdBeginRendering(cmd(), &ri); V.pass_open = 1; dbg_passes++; V.lst.ok = 0; pq_d0 = dbg_draws;
    if (pq_on > 0) snprintf(pq_cur, sizeof(pq_cur), "%s %dx%d c%d d%d f%d%s", t->is_screen ? "screen" : "rt", w, h, hasc, hasd, hasc ? (int)t->color->vkfmt : 0, ca.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR || da.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ? " clear" : "");
}
#undef ca
/* closes the pass; if the current target has a deferred clear and nobody drew afterwards (map_clear of a map that is then only
   sampled or read), it is done now: otherwise the image stayed uncleared */
static void end_pass_apply_clear(void) {
    rhi_target *t = cur_target();
    if (!V.pass_open && t->pend_clear && !t->is_screen) { open_cb(); begin_pass(); }
    end_pass();
}
static void vk_target_bind(rhi_target *t) {
    if (t == &V.screen) t = NULL;
    if (V.tgt != t) { end_pass_apply_clear(); V.tgt = t; }   /* as in GL, binding a target does not touch the viewport */
}
static void vk_viewport(int x, int y, int w, int h) { V.vp[0] = x; V.vp[1] = y; V.vp[2] = w; V.vp[3] = h; }
static void vk_clear(int flags, float r, float g, float b, float a) {
    if (vk_trace()) fprintf(stderr, "VK clear flags=%d pass_open=%d\n", flags, V.pass_open);
    open_cb();
    int part = 0;   /* clear with a scissor that does not cover the target: the pass must be opened and only that rectangle cleared (loadOp would clear everything) */
    if (V.st.scissor) { rhi_target *t0 = cur_target(); const int *r = V.st.scissor_rect; part = !(r[0] <= 0 && r[1] <= 0 && r[2] >= (int)t0->w && r[3] >= (int)t0->h); }
    if (part && !V.pass_open) begin_pass();
    if (!V.pass_open) {
        rhi_target *pt = cur_target(); pt->pend_clear |= flags; pt->clear_col[0] = r; pt->clear_col[1] = g; pt->clear_col[2] = b; pt->clear_col[3] = a; return;
    }
    rhi_target *t = cur_target(); VkClearAttachment ca[3]; int n = 0;
    if ((flags & RHI_CLEAR_COLOR) && t->color && !t->depth_only) { ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 0; ca[n].clearValue.color.float32[0] = r; ca[n].clearValue.color.float32[1] = g; ca[n].clearValue.color.float32[2] = b; ca[n].clearValue.color.float32[3] = a; n++; }
    if ((flags & RHI_CLEAR_COLOR) && t->color2 && !t->is_view && !t->is_screen) { memset(&ca[n], 0, sizeof ca[n]); ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 1; n++; }
    if ((flags & RHI_CLEAR_DEPTH) && t->depth) { ca[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; ca[n].colorAttachment = 0; ca[n].clearValue.depthStencil.depth = 1.0f; n++; }
    if (!n) return;
    VkClearRect cr = { { { 0, 0 }, { t->w, t->h } }, 0, 1 };
    if (part) { const int *r = V.st.scissor_rect; int y = t->is_screen ? (int)t->h - r[1] - r[3] : r[1]; if (y < 0) y = 0; cr.rect.offset.x = r[0] < 0 ? 0 : r[0]; cr.rect.offset.y = y; cr.rect.extent.width = (uint32_t)r[2]; cr.rect.extent.height = (uint32_t)r[3]; }
    vkCmdClearAttachments(cmd(), (uint32_t)n, ca, 1, &cr);
}

#include "g_rhi_vk_rt.c"   /* ray tracing: BLAS/TLAS and ray queries from shaders */

/* ============================ Programas ============================ */
static char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)sz + 1); if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
    b[sz] = 0; fclose(f); if (n) *n = (size_t)sz; return b;
}
static uint32_t name_hash(const char *s, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; } return h; }
/* name (may carry [i]) -> hash table entry; *idx = array index */
static int name_lookup_(const rhi_program *p, const char *name, int *idx);
static int name_lookup(const rhi_program *p, const char *name, int *idx) {
    rhi_program *w = (rhi_program *)p;
    unsigned slot = (unsigned)(((uintptr_t)name * 0x9E3779B1u) >> 24) & 255u;
    if (w->nc[slot].ptr == name && !strcmp(w->nc[slot].nm, name)) { *idx = w->nc[slot].idx; return w->nc[slot].e; }
    int e = name_lookup_(p, name, idx);
    size_t l = strlen(name);
    if (l < sizeof w->nc[0].nm) { w->nc[slot].ptr = name; w->nc[slot].e = e; w->nc[slot].idx = *idx; memcpy(w->nc[slot].nm, name, l + 1); }
    return e;
}
static int name_lookup_(const rhi_program *p, const char *name, int *idx) {
    size_t n = 0; while (name[n] && name[n] != '[') n++;
    *idx = name[n] == '[' ? atoi(name + n + 1) : 0;
    if (!p->nh) return -1;
    for (int i = p->nh[name_hash(name, n) & p->nhmask]; i >= 0; i = p->nnext[i]) {
        const char *nm = i < p->nu ? p->u[i].name : p->s[i - p->nu].name;
        if (!strncmp(nm, name, n) && nm[n] == 0) return i < p->nu ? i : -((i - p->nu) + 2);   /* <= -2: sampler -(i+2) */
    }
    return -1;
}
/* SPIR-V embedded in libbggfx (2D): a 2D-only game does not need the shaders folder. See spv_embed.py. */
#include "g_spv_builtin.h"
static char *builtin_dup(const char *key, const char *ext, size_t *n) {
    for (size_t i = 0; i < sizeof(g_spv_builtins) / sizeof(g_spv_builtins[0]); i++) {
        const g_spv_builtin *b = &g_spv_builtins[i]; if (strcmp(b->key, key)) continue;
        const void *src = NULL; size_t sz = 0;
        if (!strcmp(ext, "vert")) { src = b->vert; sz = b->vert_n; }
        else if (!strcmp(ext, "frag")) { src = b->frag; sz = b->frag_n; }
        else if (!strcmp(ext, "meta")) { src = b->meta; sz = strlen(b->meta); }
        if (!src) return NULL;
        char *c = malloc(sz + 1); memcpy(c, src, sz); c[sz] = 0; if (n) *n = sz; return c;
    }
    return NULL;
}
#ifndef G3D_VK_PS5
/* PC: the SPIR-V of a program not found in the folder is generated on the spot, just as GL compiles its shaders.
   Its sources are written to a temporary folder (same format as G3D_DUMP_SHADERS) and the converter is called
   (tools/rhi_vk/glsl2spv.py: python3 + glslangValidator). The result stays in 'dir' (the game's spv/ folder):
   next time it is already there, and it is what gets packaged with the game. Without a converter (an already shipped game) it does nothing.
   G3D_GLSL2SPV=<path> changes the converter; G3D_SPV_AUTO=0 disables it. Returns 1 if it generated it. */
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif
static int vk_spv_autogen(const rhi_program_desc *d, const char *dir) {
    static char fallidos[64][96]; static int nfall = 0;
    const char *on = getenv("G3D_SPV_AUTO"); if (on && *on == '0') return 0;
    const char *conv = getenv("G3D_GLSL2SPV");
#ifdef BGD_GLSL2SPV
    if (!conv) conv = BGD_GLSL2SPV;
#endif
    if (!conv) return 0;
    FILE *t = fopen(conv, "rb"); if (!t) return 0; fclose(t);
    const char *src[5] = { d->vertex, d->tess_control, d->tess_eval, d->fragment, d->compute };
    static const char *ext[5] = { "vert", "tesc", "tese", "frag", "comp" };
    char key[96]; int o = 0;
    for (int i = 0; i < 5; i++) o += snprintf(key + o, sizeof(key) - (size_t)o, "%s%016llx", i ? "_" : "", (unsigned long long)(src[i] ? rhi_shader_hash(src[i]) : 0));
    for (int i = 0; i < nfall; i++) if (!strcmp(fallidos[i], key)) return 0;   /* already failed: do not retry every frame */
    char tmp[256];
#ifdef _WIN32
    const char *td = getenv("TEMP"); snprintf(tmp, sizeof(tmp), "%s\\bgd_spv_%s", td ? td : ".", key + 80);
    { char c[512]; snprintf(c, sizeof(c), "mkdir \"%s\" 2>nul", tmp); system(c); }
#else
    const char *td = getenv("TMPDIR"); snprintf(tmp, sizeof(tmp), "%s/bgd_spv_%d_%s", td && *td ? td : "/tmp", (int)getpid(), key + 80); mkdir(tmp, 0700);
#endif
    char path[600];
    for (int i = 0; i < 5; i++) {
        if (!src[i]) continue;
        snprintf(path, sizeof(path), "%s/%016llx.%s", tmp, (unsigned long long)rhi_shader_hash(src[i]), ext[i]);
        FILE *f = fopen(path, "wb"); if (!f) return 0; fputs(src[i], f); fclose(f);
    }
    snprintf(path, sizeof(path), "%s/programs.txt", tmp);
    FILE *m = fopen(path, "wb"); if (!m) return 0;
    for (int i = 0; i < 5; i++) fprintf(m, "%016llx ", (unsigned long long)(src[i] ? rhi_shader_hash(src[i]) : 0));
    fputc('\n', m); fclose(m);
    char cmd[1600];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "python \"%s\" \"%s\" \"%s\" >nul 2>&1", conv, tmp, dir);
#else
    if (getenv("G3D_SPV_KEEP")) snprintf(cmd, sizeof(cmd), "python3 '%s' '%s' '%s' >>'%s/convert.log' 2>&1", conv, tmp, dir, tmp);
    else snprintf(cmd, sizeof(cmd), "python3 '%s' '%s' '%s' >/dev/null 2>&1; rm -rf '%s'", conv, tmp, dir, tmp);
#endif
    rhi_log(3, "VK: compiling program %s to SPIR-V in %s\n", key, dir);
    system(cmd);
    snprintf(path, sizeof(path), "%s/%s.meta", dir, key);
    FILE *r = fopen(path, "rb");
    if (!r) { if (nfall < 64) snprintf(fallidos[nfall++], sizeof(fallidos[0]), "%s", key); rhi_log(1, "VK: cannot compile %s to SPIR-V\n", key); return 0; }
    fclose(r); return 1;
}
#endif
static rhi_program *vk_program_create_(const rhi_program_desc *d, char *err, size_t errn);
static rhi_program *vk_program_create(const rhi_program_desc *d, char *err, size_t errn) {   /* (timed: it may compile SPIR-V) */
    double cr0 = cr_now(); rhi_program *p = vk_program_create_(d, err, errn);
    cr_n++; cr_ms += cr_now() - cr0;
    return p;
}
static rhi_program *vk_program_create_(const rhi_program_desc *d, char *err, size_t errn) {
    const char *dir = getenv("G3D_SPV_DIR");
#ifdef G3D_VK_PS5
    if (!dir) dir = "/app0/spv";
#else
    const char *dir2 = NULL;
    if (!dir) { dir = "spv"; dir2 = "."; }   /* without G3D_SPV_DIR: the game's spv/ folder (its shaders, prepared with glsl2spv.py), then the current one */
#endif
    const char *src[5] = { d->vertex, d->tess_control, d->tess_eval, d->fragment, d->compute };
    static const char *ext[5] = { "vert", "tesc", "tese", "frag", "comp" };
    char key[128]; int o = 0;
    for (int i = 0; i < 5; i++) o += snprintf(key + o, sizeof(key) - (size_t)o, "%s%016llx", i ? "_" : "", (unsigned long long)(src[i] ? rhi_shader_hash(src[i]) : 0));
    /* a program whose SPIR-V is missing is not looked for again: a pass that retries its shader every frame
       (underwater, post) re-read the folder each time; it is said once */
    static char missing[64][128]; static int nmissing;
    for (int i = 0; i < nmissing; i++)
        if (!strcmp(missing[i], key)) { snprintf(err, errn, "RHI-VK: program %s has no SPIR-V", key); return NULL; }
    rhi_program *p = calloc(1, sizeof(*p));
    /* does the fragment shader write the second color attachment? (layout(location = 1) out ...) */
    for (const char *o = d->fragment; o && (o = strstr(o, "location")) != NULL; ) {
        const char *q = o + 8; while (*q == ' ' || *q == '=') q++;
        if (q[0] == '1' && q[1] == ')') { const char *r = q + 2; while (*r == ' ') r++; if (!strncmp(r, "out ", 4)) { p->writes1 = 1; break; } }
        o = q;
    }
    char path[600];
    for (int i = 0; i < 5; i++) {
        if (!src[i]) continue;
        snprintf(path, sizeof(path), "%s/%s.%s.spv", dir, key, ext[i]);
        size_t n; char *code = builtin_dup(key, ext[i], &n); if (!code) code = read_file(path, &n);
#ifndef G3D_VK_PS5
        if (!code && dir2) { char p2[600]; snprintf(p2, sizeof(p2), "%s/%s.%s.spv", dir2, key, ext[i]); code = read_file(p2, &n); if (code) dir = dir2; }
#endif
#ifndef G3D_VK_PS5
        if (!code && !getenv("G3D_DUMP_SHADERS") && vk_spv_autogen(d, dir)) code = read_file(path, &n);
#endif
        if (!code) {
            if (getenv("G3D_DUMP_SHADERS")) { fprintf(stderr, "RHI-VK: %s is missing (dump mode: empty program)\n", path); p->none = 1; p->blk = calloc(1, 16); return p; }
            snprintf(err, errn, "RHI-VK: missing %s (build it with tools/rhi_vk/glsl2spv.py)", path);
            rhi_log(1, "%s\n", err);
            for (int j = 0; j < i; j++) if (p->has[j]) vkDestroyShaderModule(V.dev, p->mod[j], NULL);   /* the stages already made */
            if (nmissing < 64) snprintf(missing[nmissing++], sizeof(missing[0]), "%s", key);
            free(p); return NULL; }
        VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, n, (const uint32_t *)code };
        if (i == 0) {   /* vertex inputs: OpDecorate Location + OpVariable with Input class */
            const uint32_t *w = (const uint32_t *)code; size_t nw = n / 4; uint32_t loc_of[4096]; memset(loc_of, 0xff, sizeof(loc_of));
            static uint32_t name_at[4096]; memset(name_at, 0, sizeof(name_at));   /* OpName: word index of the string */
            for (size_t k = 5; k < nw; ) { uint32_t op = w[k] & 0xffff, len = w[k] >> 16; if (!len || k + len > nw) break;
                if (op == 5 && len >= 3 && w[k + 1] < 4096) name_at[w[k + 1]] = (uint32_t)(k + 2);
                else if (op == 71 && len >= 4 && w[k + 2] == 30 && w[k + 1] < 4096) loc_of[w[k + 1]] = w[k + 3];
                else if (op == 59 && len >= 4 && w[k + 3] == 1 && w[k + 2] < 4096 && loc_of[w[k + 2]] != 0xffffffffu && loc_of[w[k + 2]] < 32) {
                    p->in_mask |= 1u << loc_of[w[k + 2]];
                    if (name_at[w[k + 2]] && p->nattr < 16) { snprintf(p->attr[p->nattr].name, sizeof(p->attr[0].name), "%s", (const char *)(w + name_at[w[k + 2]])); p->attr[p->nattr++].loc = (int)loc_of[w[k + 2]]; }
                }
                k += len; }
        }
        VKC(vkCreateShaderModule(V.dev, &mi, NULL, &p->mod[i])); p->has[i] = 1; free(code);
    }
    p->tess = p->has[1] && p->has[2]; p->compute = p->has[4];
    snprintf(path, sizeof(path), "%s/%s.meta", dir, key);
    char *meta = builtin_dup(key, "meta", NULL); if (!meta) meta = read_file(path, NULL);
    if (meta) {
        for (char *line = strtok(meta, "\n"); line; line = strtok(NULL, "\n")) {
            char nm[64], ty[32]; int c, a, b;
            if (!strncmp(line, "block ", 6)) p->block = atoi(line + 6);
            else if (sscanf(line, "u %63s %31s %d %d %d", nm, ty, &c, &a, &b) == 5) {
                p->u = realloc(p->u, (size_t)(p->nu + 1) * sizeof(uentry)); uentry *u = &p->u[p->nu++];
                snprintf(u->name, sizeof(u->name), "%s", nm); u->type = ty[0] == 'i' ? 1 : ty[0] == 'u' ? 2 : 0; u->count = c; u->offset = a; u->stride = b;
            } else if (line[0] == 'i' && sscanf(line, "i %63s %31s %d %d", nm, ty, &a, &b) == 4) {
                if (p->nimg < 8) { p->img[p->nimg].binding = a; p->img[p->nimg].unit = b; snprintf(p->img[p->nimg].type, sizeof(p->img[0].type), "%s", ty); p->nimg++; }
            } else if (line[0] == 'b' && sscanf(line, "b %63s %d %d", nm, &a, &b) == 3) {
                if (p->nsb < 8) { p->sb[p->nsb].binding = a; p->sb[p->nsb].unit = b; p->nsb++; }
            } else if (line[0] == 'a' && sscanf(line, "a %63s %d", nm, &a) == 2) {
                p->as_b1 = a + 1;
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
        p->nnext = malloc(((size_t)(p->nu + p->ns) + 1) * sizeof(int16_t));
        for (int i = 0; i < p->nu + p->ns; i++) {
            const char *nm = i < p->nu ? p->u[i].name : p->s[i - p->nu].name;
            uint32_t h = name_hash(nm, strlen(nm)) & p->nhmask;
            p->nnext[i] = p->nh[h]; p->nh[h] = (int16_t)i;
        } }
    /* layouts: set 0 = UBO dinamico, set 1 = samplers combinados */
    VkDescriptorSetLayoutBinding b0 = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL, NULL };
    VkDescriptorSetLayoutCreateInfo l0 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &b0 };
    VKC(vkCreateDescriptorSetLayout(V.dev, &l0, NULL, &p->dsl0));
    VkDescriptorSetLayoutBinding sb[MAX_SAMP + 24]; int ns = 0;
    for (int i = 0; i < p->ns && ns < MAX_SAMP; i++) {
        sb[ns].binding = (uint32_t)p->s[i].binding; sb[ns].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sb[ns].descriptorCount = p->s[i].count ? (uint32_t)p->s[i].count : 1; sb[ns].stageFlags = VK_SHADER_STAGE_ALL; sb[ns].pImmutableSamplers = NULL; ns++;
    }
    for (int i = 0; i < p->nimg; i++) {
        sb[ns].binding = (uint32_t)p->img[i].binding; sb[ns].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        sb[ns].descriptorCount = 1; sb[ns].stageFlags = VK_SHADER_STAGE_ALL; sb[ns].pImmutableSamplers = NULL; ns++;
    }
    for (int i = 0; i < p->nsb; i++) {
        sb[ns].binding = (uint32_t)p->sb[i].binding; sb[ns].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        sb[ns].descriptorCount = 1; sb[ns].stageFlags = VK_SHADER_STAGE_ALL; sb[ns].pImmutableSamplers = NULL; ns++;
    }
    if (p->as_b1 && !rhi_vk_rt_supported()) { snprintf(err, errn, "RHI-VK: the program uses ray tracing, which is not available"); return NULL; }
    if (p->as_b1) { sb[ns].binding = (uint32_t)(p->as_b1 - 1); sb[ns].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR; sb[ns].descriptorCount = 1; sb[ns].stageFlags = VK_SHADER_STAGE_ALL; sb[ns].pImmutableSamplers = NULL; ns++; }
    VkDescriptorSetLayoutCreateInfo l1 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, (uint32_t)ns, sb };
    VKC(vkCreateDescriptorSetLayout(V.dev, &l1, NULL, &p->dsl1));
    VkDescriptorSetLayout ls[3] = { p->dsl0, p->dsl1, RT.dsl2 };   /* set 2: instance and texture table for reflections (only with a TLAS) */
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, p->as_b1 && RT.dsl2 ? 3 : 2, ls };
    VKC(vkCreatePipelineLayout(V.dev, &pli, NULL, &p->pl));
    for (int f = 0; f < FRAMES; f++) prog_set0(p, f, 0);
    p->dirty = 1; return p;
}
static void vk_program_destroy(rhi_program *p) {
    g_objgen++; g_txgen++;
    if (V.prog == p) V.prog = NULL;
    if (p->none) { free(p->blk); free(p); return; }
    vkDeviceWaitIdle(V.dev);
    /* its pipelines out of the cache: the key stores the program pointer, and a new program created at the same address
       would get a pipeline with the old one's shaders (this is why the rain was not visible) */
    { int j = 0; for (int i = 0; i < V.npipes; i++) {
        rhi_program *kp_; memcpy(&kp_, V.pipes[i].key, sizeof(kp_));   /* first field of pkey */
        if (kp_ == p) { vkDestroyPipeline(V.dev, V.pipes[i].pipe, NULL); continue; }
        V.pipes[j++] = V.pipes[i]; }
      V.npipes = j; }
    if (p->cpipe) vkDestroyPipeline(V.dev, p->cpipe, NULL);
    for (int i = 0; i < 5; i++) if (p->has[i]) vkDestroyShaderModule(V.dev, p->mod[i], NULL);
    /* its sets and layouts go back to the device: a program rebuilt every frame exhausted the pool (OUT_OF_POOL_MEMORY) */
    for (int f = 0; f < FRAMES; f++) for (unsigned c = 0; c < UBO_CH; c++) if (p->set0[f][c]) vkFreeDescriptorSets(V.dev, V.lpool, 1, &p->set0[f][c]);
    if (p->pl) vkDestroyPipelineLayout(V.dev, p->pl, NULL);
    if (p->dsl0) vkDestroyDescriptorSetLayout(V.dev, p->dsl0, NULL);
    if (p->dsl1) vkDestroyDescriptorSetLayout(V.dev, p->dsl1, NULL);
    free(p->u); free(p->s); free(p->blk); free(p->nh); free(p->nnext); free(p);
}
static void vk_program_use(rhi_program *p) { V.prog = p; }
/* Vulkan has no locations: >= 0 only says the uniform (or sampler) exists in the program */
static int vk_program_uniform_location(rhi_program *p, const char *name) { int idx, e = name_lookup(p, name, &idx); return e >= 0 ? e : e <= -2 ? 4096 + (-e - 2) : -1; }
static int vk_program_attrib_location(rhi_program *p, const char *name) { for (int i = 0; i < p->nattr; i++) if (!strcmp(p->attr[i].name, name)) return p->attr[i].loc; return -1; }
static uentry *find_u(rhi_program *p, const char *name, int *idx) {
    int e = name_lookup(p, name, idx); if (e >= 0) return &p->u[e];
    static int dbg = -1; if (dbg < 0) dbg = getenv("G3D_VK_DEBUG") != NULL;
    if (dbg) { static char seen[256][48]; static int ns; char base[48]; size_t n = strcspn(name, "["); if (n > 47) n = 47; memcpy(base, name, n); base[n] = 0;
        for (int i = 0; i < ns; i++) if (!strcmp(seen[i], base)) return NULL;
        if (ns < 256) { snprintf(seen[ns++], 48, "%s", base); rhi_log(2, "VK: uniform '%s' does not exist in the program\n", base); } }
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
    if (e <= -2) { const sentry *sn = &p->s[-e - 2]; if (sn->binding < MAX_SAMP && idx < 8 && p->sunit[sn->binding][idx] != v) { p->sunit[sn->binding][idx] = v; g_txgen++; } return; }
    if (e >= 0) put(p, &p->u[e], idx, 1, (const float *)&v);
}
static void vk_dispatch(rhi_program *p, int x, int y, int z);
static void vk_image_barrier(void) {
    open_cb(); end_pass();
    /* also what compute wrote into buffers: indirect arguments and per-instance vertices of GPU-culled draws */
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(cmd(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

/* ============================ Pipelines and draw ============================ */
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
typedef struct {   /* pipeline key: all plain values, comparable with memcmp */
    rhi_program *prog; uint8_t topo, depth_test, depth_write_off, depth_func, cull, front_cw, blend, bf[4], bop[2], color_write_off, wireframe, bias, has_c, has_d; uint8_t flip; uint8_t has_c2, w1;
    int cfmt, dfmt, cfmt2, pad2; int nvb; rhi_vertex_layout vl[RHI_MAX_VERTEX_BUFFERS];
} pkey;
_Static_assert(sizeof(pkey) <= 512, "pipe_entry.key demasiado pequeno para pkey");
_Static_assert(sizeof(pkey) % 8 == 0, "pkey is hashed 8 bytes at a time");
static VkPipeline get_pipeline_(rhi_geometry *g, rhi_topology topo, rhi_target *t);
/* the previous draw's answer, while nothing that goes into the key can have changed: building and hashing the key
   (~0.4k cycles) was paid at every draw though consecutive draws almost always use the same pipeline */
static struct { int ok; rhi_program *p; rhi_geometry *g; rhi_topology topo; rhi_target *t; rhi_texture *c, *d; int dep, wire; VkFormat sf;
                uint32_t gen; rhi_state st; VkPipeline pipe; } g_pm;
static VkPipeline get_pipeline(rhi_geometry *g, rhi_topology topo, rhi_target *t) {
    if (g_pm.ok && g_pm.p == V.prog && g_pm.g == g && g_pm.topo == topo && g_pm.t == t && g_pm.c == t->color && g_pm.d == t->depth
        && g_pm.dep == t->depth_only && g_pm.wire == V.has_wire && g_pm.sf == V.scfmt && g_pm.gen == g_objgen && !memcmp(&g_pm.st, &V.st, sizeof V.st))
        return g_pm.pipe;
    VkPipeline pp = get_pipeline_(g, topo, t);
    g_pm.ok = pp != VK_NULL_HANDLE; g_pm.p = V.prog; g_pm.g = g; g_pm.topo = topo; g_pm.t = t; g_pm.c = t->color; g_pm.d = t->depth;
    g_pm.dep = t->depth_only; g_pm.wire = V.has_wire; g_pm.sf = V.scfmt; g_pm.gen = g_objgen; g_pm.st = V.st; g_pm.pipe = pp;
    return pp;
}
static VkPipeline get_pipeline_(rhi_geometry *g, rhi_topology topo, rhi_target *t) {
    pkey k; memset(&k, 0, sizeof(k));
    k.prog = V.prog; k.topo = (uint8_t)topo; k.depth_test = V.st.depth_test; k.depth_write_off = V.st.depth_write_off; k.depth_func = V.st.depth_func; k.cull = V.st.cull; k.front_cw = V.st.front_cw;
    k.blend = V.st.blend; memcpy(k.bf, V.st.bf, 4); memcpy(k.bop, V.st.bop, 2); k.color_write_off = V.st.color_write_off; k.wireframe = V.has_wire ? V.st.wireframe : 0;
    k.bias = (V.st.bias_factor != 0 || V.st.bias_units != 0);
    k.has_c = t->color != NULL && !t->depth_only; k.has_d = t->depth != NULL; k.flip = t->is_screen;
    rhi_texture *ct = t->color, *dt = t->depth;
    k.cfmt = k.has_c ? (t->is_screen ? (int)V.scfmt : (int)ct->vkfmt) : 0; k.dfmt = k.has_d ? (int)dt->vkfmt : 0;
    k.has_c2 = k.has_c && t->color2 && !t->is_view && !t->is_screen; k.cfmt2 = k.has_c2 ? (int)t->color2->vkfmt : 0;
    k.w1 = k.has_c2 && V.prog->writes1 && V.st.blend == RHI_BLEND_NONE && !V.st.color_write_off;   /* blending (transparent) never writes it */
    if (g) { k.nvb = g->nvb; for (int i = 0; i < g->nvb; i++) {   /* field by field: padding and unused source attributes are garbage and would break the memcmp */
        const rhi_vertex_layout *s = &g->layouts[i]; k.vl[i].stride = s->stride; k.vl[i].attr_count = s->attr_count; k.vl[i].per_instance = s->per_instance;
        for (int a = 0; a < s->attr_count; a++) k.vl[i].attrs[a] = s->attrs[a]; } }
    /* found by the hash of its key (the whole key is compared only when it matches): every draw asks for one, and comparing
       whole keys against the whole list cost more than the draw. The last one found is tried first. */
    uint64_t h = 1469598103934665603ull; { const uint64_t *w = (const uint64_t *)&k; for (size_t i = 0; i < sizeof(k) / 8; i++) { h ^= w[i]; h *= 1099511628211ull; h ^= h >> 29; } }
    static int last = -1;
    if (last >= 0 && last < V.npipes && V.pipes[last].h == h && !memcmp(V.pipes[last].key, &k, sizeof(k))) return V.pipes[last].pipe;
    for (int i = 0; i < V.npipes; i++) if (V.pipes[i].h == h && V.pipes[i].klen == (int)sizeof(k) && !memcmp(V.pipes[i].key, &k, sizeof(k))) { last = i; return V.pipes[i].pipe; }
    /* crear */
    VkPipelineShaderStageCreateInfo ss[4]; int ns = 0; static const VkShaderStageFlagBits fl[5] = { VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_COMPUTE_BIT };
    for (int i = 0; i < 4; i++) if (V.prog->has[i]) { ss[ns] = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, fl[i], V.prog->mod[i], "main", NULL }; ns++; }
    VkVertexInputBindingDescription vb[RHI_MAX_VERTEX_BUFFERS]; VkVertexInputAttributeDescription va[RHI_MAX_VERTEX_BUFFERS * RHI_MAX_VERTEX_ATTRS + 32]; int nva = 0;
    for (int i = 0; g && i < g->nvb; i++) {
        vb[i] = (VkVertexInputBindingDescription){ (uint32_t)i, g->layouts[i].stride, g->layouts[i].per_instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX };
        for (int a = 0; a < g->layouts[i].attr_count; a++) { const rhi_vertex_attr *at = &g->layouts[i].attrs[a]; va[nva++] = (VkVertexInputAttributeDescription){ at->location, (uint32_t)i, attr_format(at), at->offset }; }
    }
    uint32_t nvbind = g ? (uint32_t)g->nvb : 0;
    if (g && V.prog->in_mask) {   /* inputs the geometry does not provide: defined value (0,0,0,1) as in GL, not garbage */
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
    /* screen: negative height viewport (same orientation as GL, same face winding); offscreen targets: normal viewport
       (row 0 = bottom, as GL, to sample them with the same uv) and face winding is mirrored */
    rs.frontFace = (V.st.front_cw != 0) == (k.flip != 0) ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.depthBiasEnable = k.bias; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT };
    static const VkCompareOp cop[] = { VK_COMPARE_OP_LESS, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
    VkPipelineDepthStencilStateCreateInfo dss = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    dss.depthTestEnable = V.st.depth_test; dss.depthWriteEnable = V.st.depth_test && !V.st.depth_write_off; dss.depthCompareOp = V.st.depth_test ? cop[V.st.depth_func] : VK_COMPARE_OP_ALWAYS;
    /* as in GL: with depth test off depth is not written either (before, writing was forced and every full screen
       pass left the buffer at 0.5: rain, particles and other transparent things were hidden) */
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
    VkPipelineColorBlendAttachmentState cbas[2] = { cba, { 0 } };
    cbas[1].colorWriteMask = k.w1 ? 0xF : 0;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, VK_FALSE, VK_LOGIC_OP_COPY, k.has_c ? (k.has_c2 ? 2u : 1u) : 0u, cbas };
    VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS };
    VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 3, dyn };
    VkFormat cf[2] = { (VkFormat)k.cfmt, (VkFormat)k.cfmt2 };
    VkPipelineRenderingCreateInfo pr = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, 0, 0, k.has_c ? (k.has_c2 ? 2u : 1u) : 0u, cf, (VkFormat)k.dfmt, VK_FORMAT_UNDEFINED };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &pr, 0, (uint32_t)ns, ss, &vi, &ia, V.prog->tess ? &ts : NULL, &vp, &rs, &ms, k.has_d ? &dss : NULL, &cb, &ds, V.prog->pl, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, 0 };
    dbg_pipes_new++; VkPipeline pipe = VK_NULL_HANDLE; double cr0 = cr_now(); VKC(vkCreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &gi, NULL, &pipe));
    cr_n++; cr_ms += cr_now() - cr0;
    if (V.npipes < MAX_PIPES) { memcpy(V.pipes[V.npipes].key, &k, sizeof(k)); V.pipes[V.npipes].klen = (int)sizeof(k); V.pipes[V.npipes].h = h; V.pipes[V.npipes].pipe = pipe; V.npipes++; }
    return pipe;
}
static rhi_texture *dummy_for(const char *type) { return strstr(type, "Cube") ? V.dummycube : strstr(type, "Array") ? V.dummyarr : V.dummy2d; }
/* a texture whose kind (2D, array, cube) is not the sampler's: NVIDIA reads something sensible, AMD (PS5) reads garbage
   (stripes). It is replaced by the dummy of the right kind and said once per sampler name. */
static rhi_texture *fit_kind(rhi_texture *t, const sentry *s) {
    int want_cube = strstr(s->type, "Cube") != NULL, want_arr = !want_cube && strstr(s->type, "Array") != NULL;
    int is_cube = t->cube, is_arr = !t->cube && t->layers > 1;
    if (want_cube == is_cube && (want_arr == is_arr || want_cube)) return t;
    static char said[32][32]; static int nsaid; int k;
    for (k = 0; k < nsaid && strcmp(said[k], s->name); k++) ;
    if (k == nsaid && nsaid < 32) { snprintf(said[nsaid++], sizeof(said[0]), "%s", s->name);
        rhi_log(2, "VK: sampler %s (%s) got a %s texture %ux%u: using a blank one\n", s->name, s->type, is_cube ? "cube" : is_arr ? "array" : "2D", t->w, t->h); }
    return dummy_for(s->type);
}
static VkBuffer vk_default_attr_buffer(void) {
    static VkBuffer b; static VkDeviceMemory m; static void *map;
    if (!b) { mk_buffer(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &b, &m, &map); float d[4] = { 0, 0, 0, 1 }; memcpy(map, d, 16); }
    return b;
}
static void do_draw_(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst);
/* storage buffers of the program (rhi_buffer_bind_storage), written into set 1 */
static int ssbo_writes(rhi_program *p, VkDescriptorSet s1, VkDescriptorBufferInfo *bi, VkWriteDescriptorSet *wr) {
    int nw = 0;
    for (int i = 0; i < p->nsb; i++) {
        int u = p->sb[i].unit; rhi_buffer *b = (u >= 0 && u < 16) ? V.bsb[u] : NULL;
        if (!b) { rhi_log(1, "VK: no storage buffer on unit %d\n", u); return -1; }
        bi[i] = (VkDescriptorBufferInfo){ b->buf, 0, VK_WHOLE_SIZE };
        wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, s1, (uint32_t)p->sb[i].binding, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi[i], NULL };
    }
    return nw;
}
static rhi_buffer *g_ind; static size_t g_ind_off;   /* vk_draw_indexed_indirect: the arguments of the next do_draw_ */
static void do_draw(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst) { double t0 = dbg_now(); do_draw_(g, topo, indexed, first, count, inst); dbg_ms_draw += dbg_now() - t0; }
static void do_draw_(rhi_geometry *g, rhi_topology topo, int indexed, uint32_t first, uint32_t count, uint32_t inst) {
    if (!V.prog || V.prog->compute || V.prog->none) return;
    open_cb();
    rhi_program *p = V.prog; rhi_target *t = cur_target();
    /* same program, same target and nothing about textures changed since the previous draw (g_txgen): its textures are
       already in the right layout and its set 1 is still bound; the loops over the ~20 samplers are skipped */
    static rhi_program *mp; static rhi_target *mt; static uint32_t mgen;
    int tx_memo = p == mp && t == mt && g_txgen == mgen && V.pass_open && V.lst.ok && V.lst.s1 && V.lst.s1p == p && !p->nsb && !p->nimg && (p->ns || p->as_b1);
    /* 1. textures in the right layout (may close the pass) */
    rhi_texture *tx[MAX_SAMP][8];   /* only the [binding][index] of the program's samplers are written and read (no 2 KB memset per draw) */
    for (int i = 0; !tx_memo && i < p->ns; i++) {
        int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= MAX_SAMP) continue;
        for (int k = 0; k < n && k < 8; k++) {
            int unit = p->sunit[b][k]; rhi_texture *x = (unit >= 0 && unit < MAX_BIND_UNITS) ? V.bound[unit] : NULL;
            if (!x || x == t->color || x == t->depth || (x == t->color2 && x)) x = dummy_for(p->s[i].type);
            else x = fit_kind(x, &p->s[i]);
            tx[b][k] = x;
            VkImageLayout want = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            if (x->layout != want) { end_pass(); tex_transition_cb(cmd(), x, want); }
        }
    }
    begin_pass();
    mp = p; mt = t; mgen = g_txgen;   /* after the transitions and the pass (they move g_txgen) */
    VkCommandBuffer cb = cmd();
    double tp0 = dbg_now(); VkPipeline pipe = get_pipeline(g, topo, t); dbg_ms_pipe += dbg_now() - tp0; dbg_draws++;
    if (vk_trace()) fprintf(stderr, "VK draw prog=%p n=%u vp=%d,%d,%d,%d\n", (void *)p, count, V.vp[0], V.vp[1], V.vp[2], V.vp[3]);
    if (!V.lst.ok) { memset(&V.lst, 0, sizeof(V.lst)); V.lst.ok = 1; }
    if (V.lst.pipe != pipe) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); V.lst.pipe = pipe; }
    /* 2. dynamic state (GL-style viewport: bottom-left origin, flipped y) */
    VkViewport vp = t->is_screen ? (VkViewport){ (float)V.vp[0], (float)(t->h - (uint32_t)V.vp[1]), (float)V.vp[2], -(float)V.vp[3], 0.0f, 1.0f }
                                 : (VkViewport){ (float)V.vp[0], (float)V.vp[1], (float)V.vp[2], (float)V.vp[3], 0.0f, 1.0f };
    if (memcmp(&V.lst.vp, &vp, sizeof(vp))) { vkCmdSetViewport(cb, 0, 1, &vp); V.lst.vp = vp; }
    VkRect2D sc = { { 0, 0 }, { t->w, t->h } };
    if (V.st.scissor) { sc.offset.x = V.st.scissor_rect[0]; sc.offset.y = t->is_screen ? (int32_t)t->h - V.st.scissor_rect[1] - V.st.scissor_rect[3] : V.st.scissor_rect[1]; sc.extent.width = (uint32_t)V.st.scissor_rect[2]; sc.extent.height = (uint32_t)V.st.scissor_rect[3]; if (sc.offset.y < 0) sc.offset.y = 0; }
    if (memcmp(&V.lst.sc, &sc, sizeof(sc))) { vkCmdSetScissor(cb, 0, 1, &sc); V.lst.sc = sc; }
    if (V.lst.pipe == pipe && (V.lst.bu != V.st.bias_units || V.lst.bf != V.st.bias_factor || !V.lst.pl)) { vkCmdSetDepthBias(cb, V.st.bias_units, 0.0f, V.st.bias_factor); V.lst.bu = V.st.bias_units; V.lst.bf = V.st.bias_factor; }
    /* 3. descriptores */
    uint32_t doff = 0; { /* uniform block to the ring (always: it is cheap and avoids tracking changes between programs) */
        uint32_t sz = (uint32_t)(p->block > 0 ? p->block : 16), al = (uint32_t)V.props.limits.minUniformBufferOffsetAlignment; if (al < 16) al = 16;
        doff = ubo_push(p->blk, sz, al);
    }
    VkDescriptorSet s1 = VK_NULL_HANDLE;
    /* same textures and same program as the previous draw: the same set (already bound) */
    rhi_texture *sig[48]; int nsig = 0;
    int same_s1 = tx_memo;
    if (!tx_memo) {
        for (int i = 0; i < p->ns; i++) { int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= MAX_SAMP) continue; for (int k = 0; k < n && k < 8 && nsig < 48; k++) sig[nsig++] = tx[b][k]; }
        same_s1 = (p->ns || p->as_b1) && !p->nsb && V.lst.s1 && V.lst.s1p == p && V.lst.s1n == nsig && !memcmp(V.lst.s1t, sig, (size_t)nsig * sizeof(sig[0]));
    }
    if (same_s1) s1 = V.lst.s1;
    else if (p->ns || p->as_b1 || p->nsb) {
        uint32_t nsamp = 0; for (int i = 0; i < p->ns; i++) nsamp += p->s[i].count ? (uint32_t)p->s[i].count : 1u;
        if (!dp_alloc(p->dsl1, nsamp, 0, p->as_b1 ? 1u : 0u, (uint32_t)p->nsb, &s1)) return;
        VkDescriptorImageInfo ii[128]; VkWriteDescriptorSet wr[MAX_SAMP + 10]; int ni = 0, nw = 0;
        for (int i = 0; i < p->ns && nw < MAX_SAMP; i++) {
            int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= MAX_SAMP || ni + n > 128) continue;
            int first_i = ni;
            for (int k = 0; k < n; k++) {
                rhi_texture *x = k < 8 ? tx[b][k] : tx[b][7]; if (!x) x = dummy_for(p->s[i].type);
                ii[ni++] = (VkDescriptorImageInfo){ x->smp, x->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            }
            wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, s1, (uint32_t)b, 0, (uint32_t)n, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[first_i], NULL, NULL };
        }
        VkAccelerationStructureKHR tl = rt_current_tlas();
        VkWriteDescriptorSetAccelerationStructureKHR wa = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, 0, 1, &tl };
        if (p->as_b1 && tl && nw < MAX_SAMP + 2) wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &wa, s1, (uint32_t)(p->as_b1 - 1), 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL };
        VkDescriptorBufferInfo bi[8]; { int k = ssbo_writes(p, s1, bi, wr + nw); if (k < 0) return; nw += k; }
        vkUpdateDescriptorSets(V.dev, (uint32_t)nw, wr, 0, NULL);
    }
    { VkDescriptorSet s0 = prog_set0(p, V.cur, V.fr[V.cur].cuc); if (!s0) return;
      vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 0, 1, &s0, 1, &doff); }
    if (s1 && !(same_s1 && V.lst.pl == p->pl)) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 1, 1, &s1, 0, NULL);
    if (p->as_b1 && RT.dsl2) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 2, 1, &RT.set2[V.cur], 0, NULL);
    V.lst.pl = p->pl;
    if (s1 && !same_s1) { V.lst.s1 = s1; V.lst.s1p = p; V.lst.s1n = nsig; memcpy(V.lst.s1t, sig, (size_t)nsig * sizeof(sig[0])); }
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
    if (g_ind) vkCmdDrawIndexedIndirect(cb, g_ind->buf, (VkDeviceSize)g_ind_off, 1, (uint32_t)sizeof(rhi_indexed_indirect));
    else if (indexed) vkCmdDrawIndexed(cb, count, inst, first, 0, 0); else vkCmdDraw(cb, count, inst, first, 0);
}
static void vk_draw_indexed_indirect(rhi_geometry *g, rhi_topology t, rhi_buffer *args, size_t off) {
    g_ind = args; g_ind_off = off; do_draw(g, t, 1, 0, 0, 0); g_ind = NULL;
}
static void vk_buffer_bind_storage(rhi_buffer *b, int unit) { if (unit >= 0 && unit < 16) V.bsb[unit] = b; }
static void vk_compute_batch(int on) {
    open_cb(); end_pass();
    if (on) {   /* what earlier work reads or writes may be overwritten by the batch */
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
        vkCmdPipelineBarrier(cmd(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        V.cbatch = 1;
    } else { V.cbatch = 0; vk_image_barrier(); }
}
static int vk_gpu_driven(void) { return rhi_vk_has_compute() && V.has_ifi && !getenv("G3D_NO_GPU_DRIVEN"); }
static void vk_draw_indexed(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first) { do_draw(g, t, 1, first, n, 1); }
/* Compute: outside a pass; images in GENERAL, samplers as in draws, the uniform block to the ring; after each dispatch
   a barrier (the next dispatch or draw reads what was written: the water FFT chains passes over the same images) */
static void vk_dispatch(rhi_program *p, int x, int y, int z) {
    if (!p || !p->compute || p->none || x <= 0 || y <= 0 || z <= 0) return;
    open_cb(); end_pass();
    VkCommandBuffer cb = cmd();
    if (!p->cpipe) {
        VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, 0, 0,
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_COMPUTE_BIT, p->mod[4], "main", NULL }, p->pl, VK_NULL_HANDLE, -1 };
        double cr0 = cr_now(); VKC(vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &ci, NULL, &p->cpipe));
        cr_n++; cr_ms += cr_now() - cr0;
        if (!p->cpipe) return;
    }
    rhi_texture *tx[MAX_SAMP][8]; memset(tx, 0, sizeof(tx));
    for (int i = 0; i < p->ns; i++) {
        int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= MAX_SAMP) continue;
        for (int k = 0; k < n && k < 8; k++) {
            int unit = p->sunit[b][k]; rhi_texture *t = (unit >= 0 && unit < MAX_BIND_UNITS) ? V.bound[unit] : NULL;
            t = t ? fit_kind(t, &p->s[i]) : dummy_for(p->s[i].type);
            tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); tx[b][k] = t;
        }
    }
    VkImageView iv[8];
    for (int i = 0; i < p->nimg; i++) {
        int u = p->img[i].unit; rhi_texture *t = (u >= 0 && u < 8) ? V.bimg[u].t : NULL;
        if (!t) { rhi_log(1, "VK: dispatch without an image on unit %d\n", u); return; }
        tex_transition_cb(cb, t, VK_IMAGE_LAYOUT_GENERAL);
        iv[i] = storage_view(t, V.bimg[u].level, V.bimg[u].layered || strstr(p->img[i].type, "Array") != NULL);
    }
    uint32_t doff; {
        uint32_t sz = (uint32_t)(p->block > 0 ? p->block : 16), al = (uint32_t)V.props.limits.minUniformBufferOffsetAlignment; if (al < 16) al = 16;
        doff = ubo_push(p->blk, sz, al);
    }
    if (p->nsb && !V.cbatch) {   /* earlier draws and dispatches (this frame or the previous one, still running) may read what this one writes */
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    VkDescriptorSet s1 = VK_NULL_HANDLE;
    if (p->ns || p->nimg || p->as_b1 || p->nsb) {
        uint32_t nsamp = 0; for (int i = 0; i < p->ns; i++) nsamp += p->s[i].count ? (uint32_t)p->s[i].count : 1u;
        if (!dp_alloc(p->dsl1, nsamp, (uint32_t)p->nimg, p->as_b1 ? 1u : 0u, (uint32_t)p->nsb, &s1)) return;
        VkDescriptorImageInfo ii[144]; VkWriteDescriptorSet wr[MAX_SAMP + 10]; int ni = 0, nw = 0;
        for (int i = 0; i < p->ns && nw < MAX_SAMP; i++) {
            int b = p->s[i].binding, n = p->s[i].count ? p->s[i].count : 1; if (b >= MAX_SAMP || ni + n > 128) continue;
            int f0 = ni;
            for (int k = 0; k < n; k++) { rhi_texture *t = k < 8 ? tx[b][k] : tx[b][7]; if (!t) t = dummy_for(p->s[i].type); ii[ni++] = (VkDescriptorImageInfo){ t->smp, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }; }
            wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, s1, (uint32_t)b, 0, (uint32_t)n, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[f0], NULL, NULL };
        }
        for (int i = 0; i < p->nimg; i++) {
            ii[ni] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, iv[i], VK_IMAGE_LAYOUT_GENERAL };
            wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, s1, (uint32_t)p->img[i].binding, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[ni], NULL, NULL }; ni++;
        }
        VkAccelerationStructureKHR tl = rt_current_tlas();
        VkWriteDescriptorSetAccelerationStructureKHR wa = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, 0, 1, &tl };
        if (p->as_b1 && tl) wr[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &wa, s1, (uint32_t)(p->as_b1 - 1), 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL };
        VkDescriptorBufferInfo bi[8]; { int k = ssbo_writes(p, s1, bi, wr + nw); if (k < 0) return; nw += k; }
        vkUpdateDescriptorSets(V.dev, (uint32_t)nw, wr, 0, NULL);
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->cpipe);
    { VkDescriptorSet s0 = prog_set0(p, V.cur, V.fr[V.cur].cuc); if (!s0) return;
      vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pl, 0, 1, &s0, 1, &doff); }
    if (s1) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pl, 1, 1, &s1, 0, NULL);
    if (p->as_b1 && RT.dsl2) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pl, 2, 1, &RT.set2[V.cur], 0, NULL);
    vkCmdDispatch(cb, (uint32_t)x, (uint32_t)y, (uint32_t)z); if (pq_on > 0) { char l[64]; snprintf(l, sizeof(l), "%.24s+ compute", pq_stage); pq_mark(l); }
    if (!V.cbatch) vk_image_barrier();
}
static void vk_draw_indexed_instanced(rhi_geometry *g, rhi_topology t, uint32_t n, uint32_t first, uint32_t inst) { do_draw(g, t, 1, first, n, inst); }
static void vk_draw(rhi_geometry *g, rhi_topology t, uint32_t first, uint32_t n) { do_draw(g, t, 0, first, n, 1); }

static void vk_set_state(const rhi_state *s, const rhi_state *prev) { (void)prev; V.st = *s; }
static void vk_read_viewport(int v[4]) { memcpy(v, V.vp, sizeof(V.vp)); }
static void vk_read_state(rhi_state *out) { *out = V.st; }

/* capture: copy of the active target into an own texture (between passes) */
static rhi_texture *vk_capture(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h) {
    rhi_target *t = cur_target(); rhi_texture *src = fmt == RHI_FMT_D32F ? t->depth : t->color; if (!src || w <= 0 || h <= 0) return prev;
    open_cb(); end_pass_apply_clear();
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
    {   /* the zero clear of a freshly created capture must finish before the blit (it is already in DST: there was no barrier) */
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    int32_t sy = t->is_screen ? (int32_t)t->h - y - h : y; if (sy < 0) sy = 0;
    /* the screen stores rows top to bottom: they are flipped so the copy has GL's orientation */
    VkImageBlit bl = { { src->aspect, 0, 0, 1 }, { { x, sy, 0 }, { x + w, sy + h, 1 } }, { prev->aspect, 0, 0, 1 }, { { 0, t->is_screen ? h : 0, 0 }, { w, t->is_screen ? 0 : h, 1 } } };
    if (fmt == RHI_FMT_D32F) { VkImageCopy ic = { { src->aspect, 0, 0, 1 }, { x, sy, 0 }, { prev->aspect, 0, 0, 1 }, { 0, 0, 0 }, { (uint32_t)w, (uint32_t)h, 1 } }; vkCmdCopyImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, prev->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic); }
    else vkCmdBlitImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, prev->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    /* the capture is sampled afterwards: it is left ready; the render target goes back to attachment in the next pass */
    tex_transition_cb(cb, prev, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return prev;
}

/* ============================ Initialization and frames ============================ */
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
    for (uint32_t i = 0; i < nf; i++) rhi_log(4, "VK: format %u: fmt=%d colorspace=%d%s\n", i, (int)fm[i].format, (int)fm[i].colorSpace, fm[i].format == pick.format && fm[i].colorSpace == pick.colorSpace ? " <- chosen" : "");
    V.scfmt = pick.format; g_objgen++; g_txgen++;
    /* vertical sync as in GL (bggpu_set_vsync): 1 = FIFO (at the display rate), 0 = no wait (MAILBOX or, if
       unavailable, IMMEDIATE), -1 = adaptive (FIFO_RELAXED: does not wait if already late). FIFO always exists. */
    VkPresentModeKHR pm = VK_PRESENT_MODE_FIFO_KHR;
#ifndef G3D_VK_PS5
    { uint32_t np = 0; VkPresentModeKHR pms[16]; vkGetPhysicalDeviceSurfacePresentModesKHR(V.pd, V.surf, &np, NULL); if (np > 16) np = 16;
      vkGetPhysicalDeviceSurfacePresentModesKHR(V.pd, V.surf, &np, pms);
      int has_mb = 0, has_im = 0, has_rx = 0;
      for (uint32_t i = 0; i < np; i++) { if (pms[i] == VK_PRESENT_MODE_MAILBOX_KHR) has_mb = 1; if (pms[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) has_im = 1; if (pms[i] == VK_PRESENT_MODE_FIFO_RELAXED_KHR) has_rx = 1; }
      if (V.vsync == 0) pm = has_mb ? VK_PRESENT_MODE_MAILBOX_KHR : has_im ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
      else if (V.vsync < 0 && has_rx) pm = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
      rhi_log(3, "VK: vsync=%d -> present mode %d\n", V.vsync, (int)pm); }
#endif
    VkSwapchainCreateInfoKHR si = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, 0, 0, V.surf, caps.minImageCount + 1 > caps.maxImageCount && caps.maxImageCount ? caps.maxImageCount : caps.minImageCount + 1,
        pick.format, pick.colorSpace, ext, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, caps.currentTransform, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, pm, VK_TRUE, V.sc };
    VkSwapchainKHR old = V.sc;
    VKC(vkCreateSwapchainKHR(V.dev, &si, NULL, &V.sc));
    if (old) vkDestroySwapchainKHR(V.dev, old, NULL);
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
    V.sc_dirty = 0;
    return 1;
}
/* The window changed size (or the driver reported the swapchain out of date): rebuilt with the new size. */
static void recreate_swapchain(void) {
    vkDeviceWaitIdle(V.dev);
    for (uint32_t i = 0; i < V.scn; i++) { vkDestroyImageView(V.dev, V.scview[i], NULL); vkDestroySemaphore(V.dev, V.scdone[i], NULL); V.scview[i] = VK_NULL_HANDLE; V.scdone[i] = VK_NULL_HANDLE; }
    tex_free(&V.screen_depth); run_deferred(1);
    create_swapchain();
    rhi_log(3, "VK: screen %ux%u\n", V.scw, V.sch);
}
void rhi_vk_resize(void) { if (V.ready) V.sc_dirty = 1; }
/* bggpu_set_vsync on Vulkan: stores the mode and rebuilds the swapchain on the next frame if it changed */
void rhi_vk_set_vsync(int mode) { if (mode > 1) mode = 1; if (mode == V.vsync && V.sc) return; V.vsync = mode; if (V.ready) V.sc_dirty = 1; }
#ifdef G3D_VK_PS5
/* VK_KHR_display: finds a display with a w x h mode and a plane that supports it, and creates the surface (like the template's createDirect2DisplaySurface) */
static int create_display_surface(uint32_t width, uint32_t height) {
    uint32_t nd = 0; vkGetPhysicalDeviceDisplayPropertiesKHR(V.pd, &nd, NULL); if (!nd) { rhi_log(1, "VK: no KHR_display screens\n"); return -1; }
    VkDisplayPropertiesKHR *dp = calloc(nd, sizeof(*dp)); vkGetPhysicalDeviceDisplayPropertiesKHR(V.pd, &nd, dp);
    uint32_t npl = 0; vkGetPhysicalDeviceDisplayPlanePropertiesKHR(V.pd, &npl, NULL); VkDisplayPlanePropertiesKHR *pp = calloc(npl ? npl : 1, sizeof(*pp)); vkGetPhysicalDeviceDisplayPlanePropertiesKHR(V.pd, &npl, pp);
    VkDisplayKHR disp = VK_NULL_HANDLE; VkDisplayModeKHR mode = VK_NULL_HANDLE; int found = 0;
    /* G3D_PS5_HZ=120: prefers the mode with that rate (refreshRate is in mHz); without it, 60 Hz. The driver lists the
       119.88 Hz one first when it offers it (only if param.json declares attribute3 0x80040), so it is not picked unless asked */
    uint32_t want_hz = 60; { const char *h = getenv("G3D_PS5_HZ"); if (h && atoi(h) > 0) want_hz = (uint32_t)atoi(h); }
    for (uint32_t i = 0; i < nd && !found; i++) {
        uint32_t nm = 0; vkGetDisplayModePropertiesKHR(V.pd, dp[i].display, &nm, NULL); VkDisplayModePropertiesKHR *mp = calloc(nm ? nm : 1, sizeof(*mp)); vkGetDisplayModePropertiesKHR(V.pd, dp[i].display, &nm, mp);
        fprintf(stderr, "RHI-VK: screen %u, %u modes:", i, nm);
        for (uint32_t j = 0; j < nm; j++) fprintf(stderr, " %ux%u@%u", mp[j].parameters.visibleRegion.width, mp[j].parameters.visibleRegion.height, mp[j].parameters.refreshRate);
        fprintf(stderr, "\n");
        int any = -1, exact = -1;
        for (uint32_t j = 0; j < nm; j++) if (mp[j].parameters.visibleRegion.width == width && mp[j].parameters.visibleRegion.height == height) {
            if (any < 0) any = (int)j;
            if (want_hz && exact < 0) { uint32_t hz = (mp[j].parameters.refreshRate + 500) / 1000; if (hz == want_hz) exact = (int)j; }
        }
        int pickj = exact >= 0 ? exact : any;
        if (pickj >= 0) { disp = dp[i].display; mode = mp[pickj].displayMode; found = 1;
            rhi_log(3, "VK: chosen mode %ux%u@%u mHz%s\n", width, height, mp[pickj].parameters.refreshRate, (want_hz && exact < 0) ? " (the requested rate is not available)" : ""); }
        if (!found && nm) { fprintf(stderr, "RHI-VK: %ux%u not available; modes of screen %u:", width, height, i); for (uint32_t j = 0; j < nm && j < 8; j++) fprintf(stderr, " %ux%u", mp[j].parameters.visibleRegion.width, mp[j].parameters.visibleRegion.height); fprintf(stderr, "\n"); }
        free(mp);
    }
    if (!found) return -1;
    uint32_t best = UINT32_MAX;
    for (uint32_t i = 0; i < npl && best == UINT32_MAX; i++) {
        uint32_t ndp = 0; vkGetDisplayPlaneSupportedDisplaysKHR(V.pd, i, &ndp, NULL); VkDisplayKHR *ds = calloc(ndp ? ndp : 1, sizeof(*ds)); vkGetDisplayPlaneSupportedDisplaysKHR(V.pd, i, &ndp, ds);
        for (uint32_t j = 0; j < ndp; j++) if (ds[j] == disp) { best = i; break; }
        free(ds);
    }
    if (best == UINT32_MAX) { rhi_log(1, "VK: no plane for the screen\n"); return -1; }
    VkDisplayPlaneCapabilitiesKHR pc; vkGetDisplayPlaneCapabilitiesKHR(V.pd, mode, best, &pc);
    VkDisplayPlaneAlphaFlagBitsKHR am = (VkDisplayPlaneAlphaFlagBitsKHR)0;
    if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_PREMULTIPLIED_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_PREMULTIPLIED_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_PER_PIXEL_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_GLOBAL_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_GLOBAL_BIT_KHR;
    else if (pc.supportedAlpha & VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR) am = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    VkDisplaySurfaceCreateInfoKHR si = { VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR, 0, 0, mode, best, pp[best].currentStackIndex, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, 1.0f, am, { width, height } };
    VkResult r = vkCreateDisplayPlaneSurfaceKHR(V.inst, &si, NULL, &V.surf);
    free(dp); free(pp);
    if (r != VK_SUCCESS) { rhi_log(1, "VK: vkCreateDisplayPlaneSurfaceKHR = %d\n", (int)r); return -1; }
    V.ps5_w = width; V.ps5_h = height; return 0;
}
#endif
/* Third party upscalers the 3D engine loads separately (NVIDIA DLSS): they ask for these device extensions and
   buffer device address. Only enabled if all are present; the rest of the backend does not use them. G3D_VK_NOUPSCALER=1 leaves them out. */
static int g_upx_exts;
static VkPhysicalDeviceVulkan12Features upx_f12;
static int upscaler_device_ext(const char **dext, int n, void **next, int rt_on) {
    static const char *want[] = { "VK_NVX_binary_import", "VK_NVX_image_view_handle", "VK_KHR_push_descriptor", "VK_KHR_buffer_device_address" };
    g_upx_exts = 0;
    if (getenv("G3D_VK_NOUPSCALER")) return n;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, NULL);
    VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof(*ep)); vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, ep);
    int found = 0;
    for (int w = 0; w < 4; w++) for (uint32_t i = 0; i < ne; i++) if (!strcmp(ep[i].extensionName, want[w])) { found++; break; }
    free(ep);
    if (found != 4) return n;
    if (!rt_on) {   /* with ray tracing it is already requested in its VkPhysicalDeviceVulkan12Features */
        VkPhysicalDeviceVulkan12Features q12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
        VkPhysicalDeviceFeatures2 q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q12 };
        vkGetPhysicalDeviceFeatures2(V.pd, &q);
        if (!q12.bufferDeviceAddress) return n;
        memset(&upx_f12, 0, sizeof(upx_f12)); upx_f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        upx_f12.bufferDeviceAddress = VK_TRUE; upx_f12.pNext = *next; *next = &upx_f12;
    }
    for (int w = 0; w < 4; w++) dext[n++] = want[w];
    g_upx_exts = 1;
    return n;
}
/* Is there a Vulkan loader on the machine? (PC: SDL opens it; a window with SDL_WINDOW_VULKAN needs it) */
int rhi_vk_available(void) {
#ifdef G3D_VK_PS5
    return 1;
#else
    return SDL_Vulkan_LoadLibrary(NULL) == 0;
#endif
}
const char *rhi_vk_device_name(void) { return V.ready ? V.props.deviceName : ""; }
int rhi_vk_has_compute(void) { return V.ready && !getenv("G3D_VK_NOCOMPUTE"); }      /* compute and storage images (Vulkan 1.3 always has them) */
int rhi_vk_has_tessellation(void) { return V.ready && V.has_tess && !getenv("G3D_VK_NOTESS"); }
int rhi_vk_max_texture_size(void) { return V.ready ? (int)V.props.limits.maxImageDimension2D : 0; }
int rhi_vk_device_type(void) { return V.ready ? (int)V.props.deviceType : -1; }
/* If startup fails halfway what was created is undone: 2D then goes back to OpenGL in a new window. */
static int init_rest(uint32_t host_w, uint32_t host_h);
static void host_screen_create(uint32_t w, uint32_t h);
static int init_fail(const char *why) {
    rhi_log(1, "VK: %s\n", why);
    if (V.dev) { vkDeviceWaitIdle(V.dev); smp_cache_free(); vkDestroyDevice(V.dev, NULL); V.dev = VK_NULL_HANDLE; }
    if (V.surf) { vkDestroySurfaceKHR(V.inst, V.surf, NULL); V.surf = VK_NULL_HANDLE; }
    if (V.inst) { vkDestroyInstance(V.inst, NULL); V.inst = VK_NULL_HANDLE; }
    return -1;
}
int rhi_vk_init(void *sdl_window) {
    memset(&V, 0, sizeof(V)); V.win = (SDL_Window *)sdl_window;
#ifdef G3D_VK_PS5
    vk_ps5_crash_install();
    if (volkInitializeCustom) volkInitializeCustom(vk_icdGetInstanceProcAddr);
    const char *ext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME }; unsigned ne = 2;
#else
    { void *gipa = SDL_Vulkan_GetVkGetInstanceProcAddr(); if (!gipa) return init_fail("no Vulkan loader");
      volkInitializeCustom((PFN_vkGetInstanceProcAddr)gipa); }
    unsigned ne = 0; SDL_Vulkan_GetInstanceExtensions(V.win, &ne, NULL); const char **ext = malloc(sizeof(char *) * (ne + 1)); SDL_Vulkan_GetInstanceExtensions(V.win, &ne, ext);
#endif
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "libmod_3d", 1, "libmod_3d", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ii = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &ai, 0, NULL, ne, ext };
    VkResult ir = vkCreateInstance(&ii, NULL, &V.inst);
#ifndef G3D_VK_PS5
    free(ext);
#endif
    if (ir != VK_SUCCESS) return init_fail("vkCreateInstance failed (driver without Vulkan 1.3?)");
    volkLoadInstance(V.inst);
#ifndef G3D_VK_PS5
    if (!SDL_Vulkan_CreateSurface(V.win, V.inst, &V.surf)) return init_fail(SDL_GetError());
#endif
    /* the GPU: a dedicated one if any, and it must reach Vulkan 1.3 (the backend uses dynamic rendering and synchronization2) */
    uint32_t np = 0; vkEnumeratePhysicalDevices(V.inst, &np, NULL); VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(V.inst, &np, pds);
    V.pd = VK_NULL_HANDLE; int best = -1;
    for (uint32_t i = 0; i < np; i++) {
        VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pds[i], &pr);
#ifndef G3D_VK_PS5
        if (pr.apiVersion < VK_API_VERSION_1_3) continue;
#endif
        int score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (score > best) { best = score; V.pd = pds[i]; }
    }
    if (!V.pd) return init_fail("no GPU with Vulkan 1.3");
#ifdef G3D_VK_PS5
    { uint32_t w = 1920, h = 1080; const char *r = getenv("G3D_PS5_RES"); if (r) sscanf(r, "%ux%u", &w, &h); if (create_display_surface(w, h)) return init_fail("no screen surface"); }
#endif
    vkGetPhysicalDeviceProperties(V.pd, &V.props); vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, NULL); VkQueueFamilyProperties qf[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, qf);
    { int qok = 0; for (uint32_t i = 0; i < nq; i++) { VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(V.pd, i, V.surf, &ok); if (ok && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { V.qfam = i; qok = 1; break; } }
      if (!qok) return init_fail("the GPU cannot present to this window"); }
    VkPhysicalDeviceFeatures pf; vkGetPhysicalDeviceFeatures(V.pd, &pf); V.has_wire = pf.fillModeNonSolid; V.has_tess = pf.tessellationShader; V.has_ifi = pf.drawIndirectFirstInstance;
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, V.qfam, 1, &prio };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES }; f13.dynamicRendering = VK_TRUE; f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13 };
    f2.features.fillModeNonSolid = pf.fillModeNonSolid; f2.features.tessellationShader = pf.tessellationShader; f2.features.samplerAnisotropy = pf.samplerAnisotropy; f2.features.textureCompressionBC = pf.textureCompressionBC;
    f2.features.drawIndirectFirstInstance = pf.drawIndirectFirstInstance;
    f2.features.independentBlend = pf.independentBlend; V.has_ib = pf.independentBlend;
    const char *dext[16] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME }; int ndext = 1;
    { void *nx = f13.pNext; ndext = rt_device_ext(dext, ndext, &nx); ndext = upscaler_device_ext(dext, ndext, &nx, RT.on); f13.pNext = nx; }   /* ray tracing (g_rhi_vk_rt.c) and upscalers, if available */
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, 0, NULL, (uint32_t)ndext, dext, NULL };
    if (vkCreateDevice(V.pd, &di, NULL, &V.dev) != VK_SUCCESS) { V.dev = VK_NULL_HANDLE; return init_fail("vkCreateDevice failed"); }
    if (pf.samplerAnisotropy) {
        const char *ea = getenv("G3D_ANISO"); float a = ea ? (float)atof(ea) : 16.0f;
        if (a > V.props.limits.maxSamplerAnisotropy) a = V.props.limits.maxSamplerAnisotropy;
        g_aniso = a;
    }
    volkLoadDevice(V.dev);
    vkGetDeviceQueue(V.dev, V.qfam, 0, &V.q);
    return init_rest(0, 0);
}
/* What both startups share, with the device and queue already set up */
static int init_rest(uint32_t host_w, uint32_t host_h) {
    vkGetPhysicalDeviceProperties(V.pd, &V.props); vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mp);
    V.cmdBeginRendering = (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(V.dev, "vkCmdBeginRendering");
    V.cmdEndRendering = (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(V.dev, "vkCmdEndRendering");
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, V.qfam };
    VKC(vkCreateCommandPool(V.dev, &pci, NULL, &V.pool)); VKC(vkCreateCommandPool(V.dev, &pci, NULL, &V.pool1));
    VkDescriptorPoolSize lps[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 4096 } };
    VkDescriptorPoolCreateInfo lpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2048, 1, lps };   /* (destroyed programs give back their sets) */ VKC(vkCreateDescriptorPool(V.dev, &lpi, NULL, &V.lpool));
    for (int f = 0; f < FRAMES; f++) {
        VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, V.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VKC(vkAllocateCommandBuffers(V.dev, &ca, &V.fr[f].cb));
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, VK_FENCE_CREATE_SIGNALED_BIT }; VKC(vkCreateFence(V.dev, &fi, NULL, &V.fr[f].fence));
        VkSemaphoreCreateInfo sm = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VKC(vkCreateSemaphore(V.dev, &sm, NULL, &V.fr[f].avail));
        dp_ntypes = RT.on ? 4 : 3; V.fr[f].dpool[0] = dp_create(); V.fr[f].ndp = V.fr[f].dpool[0] ? 1 : 0; V.fr[f].cdp = 0;
        mk_buffer(UBO_RING, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &V.fr[f].ubo[0], &V.fr[f].umem[0], (void **)&V.fr[f].umap[0]); V.fr[f].nuc = 1; V.fr[f].cuc = 0;
        mk_buffer(STAGE_RING, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &V.fr[f].sbuf, &V.fr[f].smem, (void **)&V.fr[f].smap);
    }
    V.pipes = calloc(MAX_PIPES, sizeof(*V.pipes));
    if (V.host) host_screen_create(host_w, host_h); else create_swapchain();
    { /* filler textures for unbound samplers */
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
    rt_after_init();
    rhi_log(3, "VK: %s, %ux%u%s\n", V.props.deviceName, V.scw, V.sch, V.host ? " (host device)" : "");
    return 0;
}

/* ============================ Host with its own Vulkan ============================
   BennuGD3: the window, instance and device belong to sdl-gpu's Vulkan renderer. 3D adds what it needs when the
   device is created (rhi_vk_host_device_request, from the GPU_SetVulkanDeviceRequest callback), uses its device and queue
   (rhi_vk_init_host) and draws into an RGBA8 image of its own that the host draws like any other graphic: after rhi_vk_present it is
   submitted to the queue and in VK_IMAGE_LAYOUT_GENERAL. There is no swapchain or presentation here. */
static struct { VkPhysicalDeviceVulkan13Features f13; VkPhysicalDeviceFeatures2 f2; const char *ext[24]; int ok; } H;
int rhi_vk_host_device_request(void *instance, void *physical, void *get_instance_proc_addr, uint32_t api_version, void *device_create_info) {
    VkDeviceCreateInfo *di = (VkDeviceCreateInfo *)device_create_info;
    H.ok = 0;
    if (api_version < VK_API_VERSION_1_3) { rhi_log(1, "VK: the host gives Vulkan %u.%u, the 3D needs 1.3\n", VK_API_VERSION_MAJOR(api_version), VK_API_VERSION_MINOR(api_version)); return -1; }
    if (di->enabledExtensionCount > 8 || di->pEnabledFeatures) { rhi_log(1, "VK: unexpected request from the host\n"); return -1; }
    volkInitializeCustom((PFN_vkGetInstanceProcAddr)get_instance_proc_addr); volkLoadInstance((VkInstance)instance);
    V.pd = (VkPhysicalDevice)physical;
    VkPhysicalDeviceVulkan13Features q13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    VkPhysicalDeviceFeatures2 q2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q13 };
    vkGetPhysicalDeviceFeatures2(V.pd, &q2);
    if (!q13.dynamicRendering || !q13.synchronization2) { rhi_log(1, "VK: the GPU lacks dynamicRendering/synchronization2\n"); return -1; }
    memset(&H.f13, 0, sizeof(H.f13)); H.f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    H.f13.dynamicRendering = VK_TRUE; H.f13.synchronization2 = VK_TRUE; H.f13.pNext = (void *)di->pNext;
    memset(&H.f2, 0, sizeof(H.f2)); H.f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2; H.f2.pNext = &H.f13;
    H.f2.features.fillModeNonSolid = q2.features.fillModeNonSolid; H.f2.features.tessellationShader = q2.features.tessellationShader;
    H.f2.features.drawIndirectFirstInstance = q2.features.drawIndirectFirstInstance;
    H.f2.features.independentBlend = q2.features.independentBlend;
    H.f2.features.textureCompressionBC = q2.features.textureCompressionBC;
    int n = 0; for (uint32_t i = 0; i < di->enabledExtensionCount; i++) H.ext[n++] = di->ppEnabledExtensionNames[i];   /* the host's (swapchain) */
    { void *nx = H.f13.pNext; n = rt_device_ext(H.ext, n, &nx); n = upscaler_device_ext(H.ext, n, &nx, RT.on); H.f13.pNext = nx; }   /* ray tracing and upscalers, if available */
    di->pNext = &H.f2; di->enabledExtensionCount = (uint32_t)n; di->ppEnabledExtensionNames = H.ext;
    H.ok = 1;
    return 0;
}
/* The 3D screen: RGBA8 color (what the host accepts) and depth */
static void host_screen_create(uint32_t w, uint32_t h) {
    rhi_sampler_desc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP };
    rhi_texture *c = tex_alloc(RHI_FMT_RGBA8, w, h, 1, 1, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &sd);
    V.screen_tex[0] = *c; free(c);
    rhi_texture *d = tex_alloc(RHI_FMT_D32F, w, h, 1, 1, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &sd);
    V.screen_depth = *d; free(d);
    V.scfmt = V.screen_tex[0].vkfmt; g_objgen++; g_txgen++; V.scn = 1; V.scidx = 0; V.scw = w; V.sch = h;
    V.scview[0] = V.screen_tex[0].view;   /* passes over the screen use the "swapchain" view */
    V.screen.w = w; V.screen.h = h; V.screen.is_screen = 1; V.screen.depth = &V.screen_depth; V.screen.color = &V.screen_tex[0];
}
/* 0 = ready. The pointers are the host's Vulkan objects (VkInstance, VkPhysicalDevice, VkDevice, VkQueue). */
int rhi_vk_init_host(void *instance, void *physical, void *device, void *queue, uint32_t queue_family, void *get_instance_proc_addr, int w, int h) {
    if (!H.ok) { rhi_log(1, "VK: the host device was created without what the 3D needs\n"); return -1; }
    if (w <= 0 || h <= 0) return -1;
    memset(&V, 0, sizeof(V)); V.host = 1;
    V.inst = (VkInstance)instance; V.pd = (VkPhysicalDevice)physical; V.dev = (VkDevice)device; V.q = (VkQueue)queue; V.qfam = queue_family;
    volkInitializeCustom((PFN_vkGetInstanceProcAddr)get_instance_proc_addr); volkLoadInstance(V.inst); volkLoadDevice(V.dev);
    V.has_wire = H.f2.features.fillModeNonSolid; V.has_tess = H.f2.features.tessellationShader; V.has_ifi = H.f2.features.drawIndirectFirstInstance; V.has_ib = H.f2.features.independentBlend;
    return init_rest((uint32_t)w, (uint32_t)h);
}
/* The host changed resolution: the 3D screen is rebuilt on the next frame */
void rhi_vk_host_resize(int w, int h) {
    if (!V.ready || !V.host || w <= 0 || h <= 0 || ((uint32_t)w == V.scw && (uint32_t)h == V.sch)) return;
    vkDeviceWaitIdle(V.dev);
    tex_free(&V.screen_tex[0]); tex_free(&V.screen_depth); run_deferred(1);
    if (V.last) { tex_free(V.last); free(V.last); V.last = NULL; }
    host_screen_create((uint32_t)w, (uint32_t)h);
    rhi_log(3, "VK: screen %ux%u\n", V.scw, V.sch);
}
/* The image the host draws: VkImage, VkImageView and size (0 = none yet) */
int rhi_vk_host_screen(uint64_t *image, uint64_t *view, int *w, int *h) {
    if (!V.ready || !V.host) return -1;
    *image = (uint64_t)V.screen_tex[0].img; *view = (uint64_t)V.screen_tex[0].view; *w = (int)V.scw; *h = (int)V.sch;
    return 0;
}
int rhi_vk_is_host(void) { return V.ready && V.host; }

/* ============================ Native access for external libraries ============================
   For code that records its own Vulkan commands (e.g. a third party upscaler): the device objects, those of
   a texture and a command buffer outside passes with the textures already in the layout those libraries expect. */
int rhi_vk_native(rhi_vk_native_info *o) {
    if (!V.ready || !o) return -1;
    memset(o, 0, sizeof(*o));
    o->instance = V.inst; o->physical = V.pd; o->device = V.dev; o->queue = V.q; o->queue_family = V.qfam;
    o->get_instance_proc_addr = (void *)vkGetInstanceProcAddr; o->get_device_proc_addr = (void *)vkGetDeviceProcAddr;
    o->upscaler_exts = g_upx_exts;
    return 0;
}
int rhi_vk_texture_native(rhi_texture *t, uint64_t *image, uint64_t *view, uint32_t *vk_format, uint32_t *w, uint32_t *h) {
    if (!V.ready || !t) return -1;
    if (image) *image = (uint64_t)t->img; if (view) *view = (uint64_t)t->view; if (vk_format) *vk_format = (uint32_t)t->vkfmt;
    if (w) *w = t->w; if (h) *h = t->h;
    return 0;
}
/* Closes the open pass and leaves `read` in SHADER_READ_ONLY_OPTIMAL and `write` in GENERAL (storage image);
   returns the frame's VkCommandBuffer. Afterwards, rhi_vk_external_end. */
void *rhi_vk_external_begin(rhi_texture **read, int nread, rhi_texture **write, int nwrite) {
    if (!V.ready) return NULL;
    VkCommandBuffer cb = rec_begin();
    for (int i = 0; i < nread; i++) if (read[i]) tex_transition_cb(cb, read[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    for (int i = 0; i < nwrite; i++) if (write[i]) tex_transition_cb(cb, write[i], VK_IMAGE_LAYOUT_GENERAL);
    { VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL); }
    return (void *)cb;
}
/* What was recorded outside becomes visible to what follows, and the bound state is recorded again in full */
void rhi_vk_external_end(void) {
    if (!V.ready) return;
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cmd(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    V.lst.ok = 0; pq_mark("external");
}

void rhi_vk_screen_size(int *w, int *h) { *w = (int)V.scw; *h = (int)V.sch; }
/* Reads pixels of an RGBA8/BGRA8 texture (NULL = the current frame's screen) into dst as RGBA8, rows top to bottom.
   For get_pixel on GPU maps, screenshots, pathfinding...: submits what was recorded so far, copies and waits for the GPU, and the
   frame continues (draws bind everything again). It is slow: not for every frame. 0 = ok. */
/* Copy of the last frame shown: in OpenGL the back buffer keeps it after the swap (screen_get and screenshots read the screen
   before drawing the new frame); in Vulkan the freshly acquired image is empty. A GPU copy on present (~0.05 ms). */
static void keep_last(VkCommandBuffer cb, rhi_texture *st) {
    if (V.last && (V.last->w != st->w || V.last->h != st->h)) { tex_free(V.last); free(V.last); V.last = NULL; }
    if (!V.last) {
        if (st->vkfmt != VK_FORMAT_B8G8R8A8_UNORM && st->vkfmt != VK_FORMAT_B8G8R8A8_SRGB && st->vkfmt != VK_FORMAT_R8G8B8A8_UNORM && st->vkfmt != VK_FORMAT_R8G8B8A8_SRGB) return;
        V.last = tex_alloc(RHI_FMT_RGBA8, st->w, st->h, 1, 1, 0, 0, NULL);
        V.last->vkfmt = st->vkfmt;          /* same byte layout as the screen (only to read it); the image is RGBA8, copy compatible */
    }
    tex_transition_cb(cb, st, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); tex_transition_cb(cb, V.last, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy ic = { { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { st->w, st->h, 1 } };
    vkCmdCopyImage(cb, st->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.last->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
}
int rhi_vk_read_pixels(rhi_texture *t, int x, int y, int w, int h, void *dst) {
    if (!V.ready || w <= 0 || h <= 0) return -1;
    open_cb(); end_pass_apply_clear();
    rhi_texture *src = t ? t : &V.screen_tex[V.scidx];
    if (!t && src->layout == VK_IMAGE_LAYOUT_UNDEFINED && V.last) src = V.last;   /* nothing drawn yet this frame: the previous one */
    int bgra = src->vkfmt == VK_FORMAT_B8G8R8A8_UNORM || src->vkfmt == VK_FORMAT_B8G8R8A8_SRGB;
    if (!bgra && src->vkfmt != VK_FORMAT_R8G8B8A8_UNORM && src->vkfmt != VK_FORMAT_R8G8B8A8_SRGB) return -1;
    if (x < 0 || y < 0 || (uint32_t)(x + w) > src->w || (uint32_t)(y + h) > src->h) return -1;
    if (!t && src->layout == VK_IMAGE_LAYOUT_UNDEFINED) { memset(dst, 0, (size_t)w * h * 4); return 0; }   /* nada dibujado aun */
    VkBuffer sb; VkDeviceMemory sm; void *map; mk_buffer((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sb, &sm, &map);
    tex_transition_cb(cmd(), src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { x, y, 0 }, { (uint32_t)w, (uint32_t)h, 1 } };
    vkCmdCopyImageToBuffer(cmd(), src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &bc);
    VKC(vkEndCommandBuffer(cmd()));
    /* the frame's first submit waits for the screen image to be available (and the final one no longer does) */
    VkPipelineStageFlags wst = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; int w8 = !V.fr[V.cur].avail_used;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, w8 ? 1u : 0u, &V.fr[V.cur].avail, &wst, 1, &V.fr[V.cur].cb, 0, NULL };
    VKC(vkQueueSubmit(V.q, 1, &si, V.fr[V.cur].fence)); V.fr[V.cur].avail_used = 1;
    VKC(vkWaitForFences(V.dev, 1, &V.fr[V.cur].fence, VK_TRUE, UINT64_MAX));
    const uint8_t *px = map; uint8_t *o = dst;
    if (bgra) { for (int i = 0; i < w * h; i++) { o[i * 4] = px[i * 4 + 2]; o[i * 4 + 1] = px[i * 4 + 1]; o[i * 4 + 2] = px[i * 4]; o[i * 4 + 3] = px[i * 4 + 3]; } }
    else memcpy(o, px, (size_t)w * h * 4);
    vkDestroyBuffer(V.dev, sb, NULL); vkFreeMemory(V.dev, sm, NULL);
    V.fr[V.cur].open = 0; open_cb();          /* the same frame continues in a new command buffer (the fence is already signaled) */
    return 0;
}
void rhi_vk_gpu_mark(const char *label) { if (pq_on > 0) { pq_mark(label); snprintf(pq_stage, sizeof(pq_stage), "%s", label); } }
void rhi_vk_begin_frame(void) {
    if (V.host) {   /* our own image: nothing to acquire and no semaphore to wait for */
        open_cb(); V.fr[V.cur].avail_used = 1; V.scidx = 0;
        V.screen.color = &V.screen_tex[0];
        end_pass(); V.tgt = NULL; V.screen_tex[0].layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++;   /* previous content is not kept */
        V.vp[0] = 0; V.vp[1] = 0; V.vp[2] = (int)V.scw; V.vp[3] = (int)V.sch;
        return;
    }
#ifndef G3D_VK_PS5
    {   int w = 0, h = 0; SDL_Vulkan_GetDrawableSize(V.win, &w, &h);    /* minimized (0x0): keep going with the current one */
        if (w > 0 && h > 0 && (V.sc_dirty || (uint32_t)w != V.scw || (uint32_t)h != V.sch)) recreate_swapchain(); }
#endif
    open_cb();
    double ta_ = dbg_now();
    VkResult r = vkAcquireNextImageKHR(V.dev, V.sc, UINT64_MAX, V.fr[V.cur].avail, VK_NULL_HANDLE, &V.scidx);
    dbg_ms_acq += dbg_now() - ta_;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { recreate_swapchain(); r = vkAcquireNextImageKHR(V.dev, V.sc, UINT64_MAX, V.fr[V.cur].avail, VK_NULL_HANDLE, &V.scidx); }
    (void)r; V.fr[V.cur].avail_used = 0;
    V.screen.color = &V.screen_tex[V.scidx];
    end_pass(); V.tgt = NULL; V.screen_tex[V.scidx].layout = VK_IMAGE_LAYOUT_UNDEFINED; g_txgen++;
    V.vp[0] = 0; V.vp[1] = 0; V.vp[2] = (int)V.scw; V.vp[3] = (int)V.sch;
}

/* debugging: prints the central texel (RGBA16F) of a layer/level of a texture */
static float half2f(uint16_t h) { uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? 65504.0f : ldexpf((float)(m | 1024), (int)e - 25); return s ? -v : v; }
/* screen height if drawing to it with Vulkan (gl_FragCoord.y starts at the top), 0 otherwise (GL or own target) */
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
    if (t->depth) { fprintf(stderr, "IBL-TEXEL %s (depth) %g\n", name, ((const float *)map)[0]); vkDestroyBuffer(V.dev, b, NULL); vkFreeMemory(V.dev, m, NULL); return; }
    fprintf(stderr, "IBL-TEXEL %s level=%u layer=%u layout=%d: %g %g %g %g\n", name, level, layer, (int)old, half2f(hv[0]), half2f(hv[1]), half2f(hv[2]), half2f(hv[3]));
    vkDestroyBuffer(V.dev, b, NULL); vkFreeMemory(V.dev, m, NULL);
}
void rhi_vk_debug_clear_test(rhi_texture *t, uint32_t layer) {   /* writes (1,2,3,4) by transfer into level 0 of a layer (rebuilt on the next bake) */
    VkCommandBuffer cb = one_begin(); VkImageLayout old = t->layout;
    VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, old, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { t->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    VkClearColorValue c = { { 1.0f, 2.0f, 3.0f, 4.0f } }; VkImageSubresourceRange r = { t->aspect, 0, 1, layer, 1 };
    vkCmdClearColorImage(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &r);
    br.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; br.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; br.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; br.newLayout = old;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &br);
    one_end(cb);
}
/* G3D_VK_FPS: every 2 s, what each frame cost on the CPU and the GPU (also with the host's device) */
static void vk_fps_stats(void) {
    static int fps_on = -1; if (fps_on < 0) fps_on = getenv("G3D_VK_FPS") != NULL;
    if (fps_on) { static Uint32 t0; static int n; Uint32 t = SDL_GetTicks(); n++; if (t - t0 >= 2000) { fprintf(stderr, "VK-FPS %.1f | per frame: draws=%d fence_wait=%.1fms pipelines=%.1fms new=%d do_draw=%.1fms acquire=%.1fms submit+present=%.1fms new_buffers=%d gpu_updates=%d rebuilt=%d | GPU=%.2fms passes=%d barriers=%d\n", n * 1000.0 / (t - t0), dbg_draws / n, dbg_ms_wait / n, dbg_ms_pipe / n, dbg_pipes_new, dbg_ms_draw / n, dbg_ms_acq / n, dbg_ms_sub / n, dbg_alloc_n / n, dbg_upd_dev / n, dbg_respec / n, dbg_gpu_n ? dbg_ms_gpu / dbg_gpu_n : 0.0, dbg_passes / n, dbg_barriers / n); dbg_alloc_n = dbg_upd_dev = dbg_respec = 0; dbg_ms_gpu = 0; dbg_gpu_n = dbg_passes = dbg_barriers = 0; pq_print = 1; dbg_draws = 0; dbg_ms_wait = dbg_ms_pipe = dbg_ms_draw = dbg_ms_acq = dbg_ms_sub = 0; t0 = t; n = 0; } }
}
void rhi_vk_present(void) {
    open_cb(); end_pass();
    {   /* color test (G3D_COLOR_TEST=1, or on PS5 /data/g3d_color_test): red/green/blue/white/50% gray bands every 90 frames, replacing the image */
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
    end_pass(); if (st->layout != VK_IMAGE_LAYOUT_UNDEFINED) { keep_last(cmd(), st); pq_mark("copy of last frame"); }
    gpu_ts_close();
    if (V.host) {   /* submitted to the host's queue, which draws the image afterwards (its GPU_Flip reaches the same queue later) */
        tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_GENERAL);
        VKC(vkEndCommandBuffer(cmd()));
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, NULL, NULL, 1, &V.fr[V.cur].cb, 0, NULL };
        VKC(vkQueueSubmit(V.q, 1, &si, V.fr[V.cur].fence));
        V.fr[V.cur].open = 0; V.frame_no++; V.cur = (int)(V.frame_no % FRAMES);
        vk_fps_stats();
        return;
    }
    static int shot_every = -1; if (shot_every < 0) { const char *e = getenv("G3D_VK_SHOT_EVERY"); shot_every = e ? atoi(e) : 1; if (shot_every < 1) shot_every = 1; }
    if ((V.shot_path || getenv("G3D_VK_SHOT")) && V.frame_no % (uint64_t)shot_every == 0) {   /* dump of the frame to PPM (verification) */
        const char *path = V.shot_path ? V.shot_path : getenv("G3D_VK_SHOT");
        VkBuffer sb; VkDeviceMemory sm; void *map; mk_buffer((VkDeviceSize)V.scw * V.sch * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sb, &sm, &map);
        tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { V.scw, V.sch, 1 } };
        vkCmdCopyImageToBuffer(cmd(), st->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &bc);
        tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        VKC(vkEndCommandBuffer(cmd()));
        VkSubmitInfo si0 = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, V.fr[V.cur].avail_used ? 0u : 1u, &V.fr[V.cur].avail, (VkPipelineStageFlags[]){ VK_PIPELINE_STAGE_ALL_COMMANDS_BIT }, 1, &V.fr[V.cur].cb, 1, &V.scdone[V.scidx] };
        VKC(vkQueueSubmit(V.q, 1, &si0, V.fr[V.cur].fence)); VKC(vkWaitForFences(V.dev, 1, &V.fr[V.cur].fence, VK_TRUE, UINT64_MAX));
        char tmp[512]; snprintf(tmp, sizeof tmp, "%s.tmp", path); FILE *f = fopen(tmp, "wb"); if (f) { fprintf(f, "P6\n%u %u\n255\n", V.scw, V.sch); const uint8_t *px = map; for (uint32_t i = 0; i < V.scw * V.sch; i++) { fputc(px[i * 4 + 2], f); fputc(px[i * 4 + 1], f); fputc(px[i * 4], f); } fclose(f); rename(tmp, path); }
        vkDestroyBuffer(V.dev, sb, NULL); vkFreeMemory(V.dev, sm, NULL);
        VkPresentInfoKHR pi0 = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &V.scdone[V.scidx], 1, &V.sc, &V.scidx };
        vkQueuePresentKHR(V.q, &pi0); V.fr[V.cur].open = 0; V.frame_no++; V.cur = (int)(V.frame_no % FRAMES); return;
    }
    tex_transition_cb(cmd(), st, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    double ts_ = dbg_now();
    VKC(vkEndCommandBuffer(cmd()));
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, V.fr[V.cur].avail_used ? 0u : 1u, &V.fr[V.cur].avail, &wait, 1, &V.fr[V.cur].cb, 1, &V.scdone[V.scidx] };
    VKC(vkQueueSubmit(V.q, 1, &si, V.fr[V.cur].fence));
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &V.scdone[V.scidx], 1, &V.sc, &V.scidx };
    { VkResult pr = vkQueuePresentKHR(V.q, &pi); if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) V.sc_dirty = 1; }
    dbg_ms_sub += dbg_now() - ts_;
    V.fr[V.cur].open = 0; V.frame_no++; V.cur = (int)(V.frame_no % FRAMES);
    vk_fps_stats();
}
void rhi_vk_shutdown(void) { if (!V.ready) return; vkDeviceWaitIdle(V.dev); run_deferred(2); V.ready = 0; }

static uint32_t vk_texture_id(const rhi_texture *t) { rhi_texture *m = (rhi_texture *)t; if (!m->id) m->id = idreg_add(&g_ids_tex, m); return m->id; }
static uint32_t vk_target_fbo(const rhi_target *t) { rhi_target *m = (rhi_target *)t; if (m == &V.screen) return 0; if (!m->id) m->id = idreg_add(&g_ids_tgt, m); return m->id; }
static void vk_bind_fbo(uint32_t id) { vk_target_bind(id ? (rhi_target *)idreg_get(&g_ids_tgt, id) : NULL); }
static uint32_t vk_current_fbo(void) { return V.tgt ? vk_target_fbo(V.tgt) : 0; }
static void vk_bind_tex_id(uint32_t id, int unit) { vk_texture_bind((rhi_texture *)idreg_get(&g_ids_tex, id), unit); }
static uint32_t vk_buffer_id(const rhi_buffer *b) { return b->id; }
static uint32_t vk_geometry_vao(const rhi_geometry *g) { return g->id; }
static void vk_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd) {
    t->sd = *sd; t->smp = make_sampler(sd, t->levels); g_txgen++;   /* compartido (ver make_sampler) */
}
static rhi_texture *vk_target_color(rhi_target *t) { return t->color; }
static rhi_texture *vk_target_color2(rhi_target *t) { return t->color2; }
static rhi_texture *vk_target_depth(rhi_target *t) { return t->depth; }

const rhi_backend_ops rhi_vk_ops = {
    "vulkan",
    vk_buffer_create, vk_buffer_update, vk_buffer_destroy, vk_geometry_create, vk_geometry_create_multi, vk_buffer_respecify,
    vk_draw_indexed_instanced, vk_geometry_destroy, vk_draw_indexed, vk_draw, vk_geometry_unbind,
    vk_texture_create, vk_texture_upload_level, vk_texture_generate_mips, vk_texture_bind, vk_texture_update, vk_texture_bind_image, vk_texture_destroy,
    vk_target_create, vk_target_destroy, vk_target_bind, vk_target_create_view, vk_target_attach, vk_viewport, vk_clear,
    vk_program_create, vk_program_destroy, vk_program_use, vk_program_uniform_location,
    vk_uniform_mat4, vk_uniform_mat3, vk_uniform_f, vk_uniform_i, vk_dispatch, vk_image_barrier, vk_uniform_v4, vk_uniform_u4,
    vk_capture, vk_set_state, vk_read_viewport, vk_texture_id, vk_target_fbo, vk_bind_fbo, vk_current_fbo, vk_bind_tex_id, vk_buffer_id, vk_geometry_vao, vk_target_color, vk_target_depth, vk_read_state, vk_texture_set_sampler, vk_program_attrib_location,
    vk_buffer_bind_storage, vk_draw_indexed_indirect, vk_image_barrier, vk_gpu_driven, vk_compute_batch,
    vk_target_color2,
};

