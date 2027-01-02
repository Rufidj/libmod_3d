/* libmod_3d.c - BennuGD2 module of the 3D engine: ONLY the thin layer that converts
   the interpreter parameters (strings, 64-bit integers, packed floats, thousandths
   of a degree) to the C API (g3d.h), plus the hooks into the processes (locals
   x/y/z/angle..., C_3D) and into BennuGD's drawing. The whole engine is in the
   other .c files. The same file serves BennuGD3: what changes between hosts is in
   libmod_3d_host.h, and it is built by bgdmodules/libmod_3d/CMakeLists.txt of the BennuGD3 fork. */

unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include "g3d.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_log.h"
#include "libmod_3d_handle.h"
#include "libmod_3d.h"
#include "libmod_3d_water_wake.h"
#include "libmod_3d_water_render.h"
#include "libmod_3d_rhi.h"
#include "libmod_3d_wad.h"
#include "libmod_3d_build.h"
#include "libmod_3d_bsp.h"
#include "libmod_3d_host.h"     /* BennuGD2 or BennuGD3 (with __BGD3__) */
#include <SDL.h>
#include "SDL_gpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int64_t g3d_engine_obj_id = 0;

/* BennuGD3 with Vulkan: the 3D uses the device of sdl-gpu's Vulkan renderer (GPU_SetVulkanDeviceRequest and
   GPU_GetVulkanContext) and draws into its own image, which is drawn as a graphic in the 2D order. */
#if defined(__BGD3__) && defined(G3D_HAVE_VULKAN) && defined(SDL_GPU_HAS_VULKAN_CONTEXT)
#define G3D_VK_HOST 1
#include <bgdcore/sdl_interop.h>
#define G3D_VK_API_1_3 ((1u << 22) | (3u << 12))
static int g3d_vkh = 0;              /* 1 = the 3D draws with the host's Vulkan */
static GPU_Image *g3d_vkh_img;       /* its screen, wrapped for sdl-gpu */
static uint64_t g3d_vkh_vkimg, g3d_vkh_vkview; static int g3d_vkh_w, g3d_vkh_h;
typedef union { void (*(SDLCALL *f)(void *, const char *))(void); void *p; } g3d_vkh_gipa;
static void SDLCALL g3d_vkh_device_request(const GPU_VulkanContext *c, void *info, void *ud) {
    g3d_vkh_gipa g; g.f = c->get_instance_proc_addr; (void)ud;
    rhi_vk_host_device_request(c->instance, c->physical_device, g.p, c->api_version, info);
}
/* 1 = the 3D can draw with the current renderer (OpenGL, or Vulkan with the shared device) */
static int g3d_host_backend_ready(void) {
    const char *r = G3D_HOST_RENDERER();
    if (r && !strcmp(r, "opengl")) return 1;
    if (g3d_vkh) return 1;
    if (!r || strcmp(r, "vulkan") || renderer_scaled_width <= 0 || renderer_scaled_height <= 0) return 0;
    static int fallo = 0; if (fallo) return 0;
    GPU_VulkanContext c; g3d_vkh_gipa g;
    if (!GPU_GetVulkanContext(&c) || !c.request_accepted) {
        fallo = 1; g3d_log(G3D_LOG_ERROR, "BennuGD3's Vulkan device lacks what the 3D needs (Vulkan 1.3 with dynamicRendering): use VIDEO_RENDERER=opengl\n"); return 0;
    }
    g.f = c.get_instance_proc_addr;
    if (rhi_vk_init_host(c.instance, c.physical_device, c.device, c.queue, c.queue_family, g.p, (int)renderer_scaled_width, (int)renderer_scaled_height)) {
        fallo = 1; g3d_log(G3D_LOG_ERROR, "cannot use BennuGD3's Vulkan device: use VIDEO_RENDERER=opengl\n"); return 0;
    }
    rhi_select_backend(RHI_BACKEND_VULKAN);
    g3d_vkh = 1;
    g3d_log(G3D_LOG_INFO, "the 3D draws with BennuGD3's Vulkan device\n");
    return 1;
}
/* The 3D screen (already submitted) is drawn covering the logical resolution, in the 2D order */
static void g3d_vkh_blit(void) {
    uint64_t img, view; int w, h;
    if (rhi_vk_host_screen(&img, &view, &w, &h)) return;
    /* when the resolution changes the image is rebuilt and the driver may return the SAME VkImage value: sdl-gpu keeps
       the view and its descriptor in the wrapper, so comparing only the image kept drawing with the destroyed view
       (device lost, at random, when going fullscreen and back). Everything is compared. */
    if (!g3d_vkh_img || img != g3d_vkh_vkimg || view != g3d_vkh_vkview || w != g3d_vkh_w || h != g3d_vkh_h) {
        if (g3d_vkh_img) GPU_FreeImage(g3d_vkh_img);
        GPU_VulkanImage vi = { img, view, (Uint16)w, (Uint16)h };
        g3d_vkh_img = GPU_CreateImageUsingTexture((GPU_TextureHandle)&vi, GPU_FALSE);
        g3d_vkh_vkimg = img; g3d_vkh_vkview = view; g3d_vkh_w = w; g3d_vkh_h = h;
        if (!g3d_vkh_img) { g3d_log(G3D_LOG_ERROR, "GPU_CreateImageUsingTexture: %s\n", GPU_PopErrorCode().details); return; }
        GPU_SetBlending(g3d_vkh_img, GPU_FALSE);          /* opaque, like the 3D drawn on the screen with OpenGL */
        GPU_SetImageFilter(g3d_vkh_img, GPU_FILTER_LINEAR);
    }
    GPU_Target *t = bgc_gfx_gRenderer;
    GPU_Rect r = GPU_MakeRect(0, 0, (float)t->w, (float)t->h);
    GPU_BlitRect(g3d_vkh_img, NULL, t, &r);
}
#else
#define g3d_vkh 0
static int g3d_host_backend_ready(void) {
    const char *r = G3D_HOST_RENDERER();
    return r && !strcmp(r, "opengl");
}
#endif

#ifdef __BGD3__
BGD_ABI_EXPORT_EXACT   /* uses core structures (GRAPH->tex, control points): rebuilt with each BennuGD3 version */
#endif

/* C_3D ctype value — must match the constant exported in libmod_3d_exports.h */
#define C_3D_CTYPE 2

/* Indices into libmod_3d locals_fixup[] (same order as DLVARFIXUP in exports) */
enum {
    LOC3D_CSUBTYPE = 0,
    LOC3D_COORDX,
    LOC3D_COORDY,
    LOC3D_COORDZ,
    LOC3D_ANGLE_X,
    LOC3D_ANGLE_Y,
    LOC3D_ANGLE_Z,
    LOC3D_SIZE,
    LOC3D_SIZE_X,
    LOC3D_SIZE_Y,
    LOC3D_SIZE_Z,
    LOC3D_ENTITY,
    LOC3D_TARGET_X,
    LOC3D_TARGET_Y,
    LOC3D_TARGET_Z,
    LOC3D_FOV,
    LOC3D_INTENSITY,
    LOC3D_RANGE,
    LOC3D_CONE_ANGLE,
    LOC3D_WIND,
    LOC3D_DRAW_DIST,
    LOC3D_SOLID,
    LOC3D_W_WAVES,
    LOC3D_W_LEN,
    LOC3D_W_SPEED,
    LOC3D_W_FOAM,
    LOC3D_W_SURF,
    LOC3D_W_SPLASH,
    LOC3D_W_EVAP,
    LOC3D_W_FLOW,
    LOC3D_ALPHA,
    LOC3D_COLORR,
    LOC3D_COLORG,
    LOC3D_COLORB,
    LOC3D_BLENDMODE,
    LOC3D_BLEND_SRC_RGB,
    LOC3D_BLEND_DST_RGB,
    LOC3D_BLEND_SRC_ALPHA,
    LOC3D_BLEND_DST_ALPHA,
    LOC3D_BLEND_EQ_RGB,
    LOC3D_BLEND_EQ_ALPHA,
    LOC3D_FILE,
    LOC3D_GRAPH,
    LOC3D_FLAGS,
    LOC3D_SPR_COLS,
    LOC3D_SPR_ROWS,
    LOC3D_SPR_FRAME
};

DLVARFIXUP __bgdexport( libmod_3d, locals_fixup )[] = {
    { "csubtype"  , NULL, -1, -1 },
    { "x"         , NULL, -1, -1 },
    { "y"         , NULL, -1, -1 },
    { "z"         , NULL, -1, -1 },
    { "angle_x"   , NULL, -1, -1 },
    { "angle_y"   , NULL, -1, -1 },
    { "angle_z"   , NULL, -1, -1 },
    { "size"      , NULL, -1, -1 },
    { "size_x"    , NULL, -1, -1 },
    { "size_y"    , NULL, -1, -1 },
    { "size_z"    , NULL, -1, -1 },
    { "entity"    , NULL, -1, -1 },
    { "target_x"  , NULL, -1, -1 },
    { "target_y"  , NULL, -1, -1 },
    { "target_z"  , NULL, -1, -1 },
    { "fov"       , NULL, -1, -1 },
    { "intensity" , NULL, -1, -1 },
    { "range"     , NULL, -1, -1 },
    { "cone_angle", NULL, -1, -1 },
    { "wind"      , NULL, -1, -1 },
    { "draw_dist" , NULL, -1, -1 },
    { "solid"     , NULL, -1, -1 },
    { "water.waves"      , NULL, -1, -1 },
    { "water.wave_len"   , NULL, -1, -1 },
    { "water.wave_speed" , NULL, -1, -1 },
    { "water.foam"       , NULL, -1, -1 },
    { "water.surf"       , NULL, -1, -1 },
    { "water.splash"     , NULL, -1, -1 },
    { "water.evaporation", NULL, -1, -1 },
    { "water.flow"       , NULL, -1, -1 },
    /* BennuGD's per-graphic locals (declared by libbggfx) - resolved by NAME to
       the SAME process storage, so g3d entities can obey the standard alpha /
       color / blend locals with the normal LOCBYTE/LOCINT64 macros. */
    { "alpha"     , NULL, -1, -1 },
    { "color_r"   , NULL, -1, -1 },
    { "color_g"   , NULL, -1, -1 },
    { "color_b"   , NULL, -1, -1 },
    { "blendmode" , NULL, -1, -1 },
    { "custom_blendmode.src_rgb"       , NULL, -1, -1 },
    { "custom_blendmode.dst_rgb"       , NULL, -1, -1 },
    { "custom_blendmode.src_alpha"     , NULL, -1, -1 },
    { "custom_blendmode.dst_alpha"     , NULL, -1, -1 },
    { "custom_blendmode.equation_rgb"  , NULL, -1, -1 },
    { "custom_blendmode.equation_alpha", NULL, -1, -1 },
    /* A 3D sprite is driven by the usual locals: 'file' and 'graph' choose the
       graphic (animating = changing graph) and 'flags' the mirroring. */
    { "file"      , NULL, -1, -1 },
    { "graph"     , NULL, -1, -1 },
    { "flags"     , NULL, -1, -1 },
    /* Sprite sheet: a single graphic split into cells (cols x rows) of which
       frame 'sprite.frame' is drawn. With 0 columns the whole graphic is used,
       which is the FPG case. */
    { "sprite.cols" , NULL, -1, -1 },
    { "sprite.rows" , NULL, -1, -1 },
    { "sprite.frame", NULL, -1, -1 },
    { NULL        , NULL, -1, -1 }
};

static void g3d_ensure_init(void) {
    if (g3d_engine_initialized()) return;
    if (renderer_scaled_width > 0 && renderer_scaled_height > 0 && g3d_host_backend_ready()) {
        g3d_engine_init((int)renderer_scaled_width, (int)renderer_scaled_height);
        if (g3d_vkh) g3d_renderer_set_viewport_physical(0, 0, (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);
        else g3d_renderer_set_viewport_physical((uint32_t)renderer_offset_x, (uint32_t)renderer_offset_y,
                                                (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);
    }
}

#define G3D_RF(x) ({ float _v = (x); (int64_t) * (int32_t *)&_v; })

/* ALL_* (id 0): above the size of every pool; the destroy functions ignore ids that are not in use */
#define G3D_ID_LIMIT 65536

int64_t g3d_scene_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_scene_create(__S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_scene_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_scene_destroy(id); return 1; }   /* ALL_* */
   
    int64_t __r = g3d_scene_destroy((int)params[0]);
    return __r;
}
int64_t g3d_scene_set_active_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_scene_set_active((int)params[0]);
    return __r;
}
int64_t g3d_entity_spawn_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_spawn((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return __r;
}
int64_t g3d_entity_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_entity_destroy(id); return 1; }   /* ALL_* */
   
    int64_t __r = g3d_entity_destroy((int)params[0]);
    return __r;
}
int64_t g3d_model_despawn_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_despawn((int)params[0]);
    return __r;
}
int64_t g3d_entity_set_position_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_position((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_entity_set_rotation_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_rotation((int)params[0], G3D_MD2RAD(*(float *)&params[1]), G3D_MD2RAD(*(float *)&params[2]), G3D_MD2RAD(*(float *)&params[3]));
    return __r;
}
int64_t g3d_entity_set_scale_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_scale((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_entity_get_rotation_bgd(INSTANCE *my, int64_t *params) {
    float p = 0, y = 0, r = 0;
    int64_t __r = g3d_entity_get_rotation((int)params[0], &p, &y, &r);
    if (params[1]) *(float *)(intptr_t)params[1] = G3D_RAD2MD(p);
    if (params[2]) *(float *)(intptr_t)params[2] = G3D_RAD2MD(y);
    if (params[3]) *(float *)(intptr_t)params[3] = G3D_RAD2MD(r);
    return __r;
}
int64_t g3d_entity_get_position_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_get_position((int)params[0], (float *)params[1], (float *)params[2], (float *)params[3]);
    return __r;
}
int64_t g3d_entity_set_material_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_material((int)params[0], (int)params[1]);
    return __r;
}
int64_t g3d_entity_set_alpha_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_alpha((int)params[0], params[1]);
    return __r;
}
int64_t g3d_entity_set_color_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_color((int)params[0], params[1], params[2], params[3]);
    return __r;
}
int64_t g3d_entity_set_blend_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_blend(params[0], params[1]);
    return __r;
}
int64_t g3d_entity_set_xray_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_xray(params[0], params[1]);
    return __r;
}
int64_t g3d_xray_update_bgd(INSTANCE *my, int64_t *params) {
    float v[9];
    for (int i = 0; i < 9; i++) v[i] = *(float *)&params[i];
    g3d_xray_update(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    return 1;
}
int64_t g3d_entity_set_parent_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_parent((int)params[0], (int)params[1]);
    return __r;
}
int64_t g3d_entity_set_shadow_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_shadow(params[0], params[1]);
    return __r;
}
int64_t g3d_camera_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    int64_t __r = g3d_camera_create();
    return __r;
}
int64_t g3d_camera_set_active_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_set_active(params[0]);
    return __r;
}
int64_t g3d_camera_set_position_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_set_position(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_camera_look_at_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_look_at(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6]);
    return __r;
}
int64_t g3d_light_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_light_destroy(id); return 1; }   /* ALL_LIGHT */
    return g3d_light_destroy((int)params[0]);
}
int64_t g3d_material_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_material_destroy(id); return 1; }   /* ALL_MATERIAL */
    return g3d_material_destroy((int)params[0]);
}
int64_t g3d_camera_free_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_camera_release(id); return 1; }   /* ALL_* */
    return g3d_camera_release(params[0]); }
int64_t g3d_camera_update_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    if (!cam)
        return 0;
    g3d_camera_update(cam);
    return 1;
}
int64_t g3d_entity_set_mesh_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_mesh((int)params[0], G3D_AS(G3DMesh, params[1]));
    return __r;
}
int64_t g3d_primitive_cube_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_cube();
    return __r;
}
int64_t g3d_primitive_column_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_column(params[0]);
    return __r;
}
int64_t g3d_lvl_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();   /* bind the host's device before creating any GPU resource */
    const char *path = (const char *)string_get(params[0]);
    G3DLvl *l = g3d_lvl_load(path);
    if (!l) g3d_load_failed(__func__, path);
    string_discard(params[0]);
    return l ? (int64_t)(intptr_t)l : 0;
}
/* Errors for the program (libmod_3d_handle.c): G3D_ERROR() = last message; G3D_SET_STRICT(1) = a failed load
   is also an error (in BennuGD3 it goes to ONERROR), not just a -1. */
int64_t g3d_error_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_last_error());
    string_use(str);
    return str;
}
int64_t g3d_set_strict_bgd(INSTANCE *my, int64_t *params) { g3d_set_strict((int)params[0]); return 1; }
int64_t g3d_set_check_bgd(INSTANCE *my, int64_t *params) { g3d_set_check((int)params[0]); return 1; }
int64_t g3d_set_log_level_bgd(INSTANCE *my, int64_t *params) { return g3d_set_log_level((int)params[0]); }
int64_t g3d_lvl_free_bgd(INSTANCE *my, int64_t *params) { g3d_lvl_free(G3D_AS(G3DLvl, params[0])); return 1; }
int64_t g3d_lvl_planes_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_lvl_planes(params[0]);
    return __r;
}
int64_t g3d_lvl_w_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_lvl_w(params[0], params[1]);
    return __r;
}
int64_t g3d_lvl_h_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_lvl_h(params[0], params[1]);
    return __r;
}
int64_t g3d_lvl_cell_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lvl_cell(G3D_AS(G3DLvl, params[0]), (int)params[1], (int)params[2], (int)params[3], (int)params[4]);
}
int64_t g3d_lvl_links_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_lvl_links(G3D_AS(G3DLvl, params[0])));
    string_use(str);
    return str;
}
int64_t g3d_set_spawn_parent_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_spawn_parent(params[0]);
    return __r;
}
int64_t g3d_primitive_wedge_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_wedge();
    return __r;
}
int64_t g3d_primitive_sphere_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_sphere((int)params[0]);
    return __r;
}
int64_t g3d_primitive_plane_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_plane();
    return __r;
}
int64_t g3d_primitive_terrain_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_terrain((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], (unsigned int)params[4]);
    return __r;
}
int64_t g3d_terrain_get_height_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float h = g3d_terrain_get_height(mesh, x, z);
    return (int64_t) * (int32_t *)&h;
}
int64_t g3d_terrain_raise_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float strength = *(float *)&params[4];
    return g3d_terrain_raise(mesh, x, z, radius, strength);
}
int64_t g3d_terrain_hole_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_terrain_hole(G3D_AS(G3DMesh, params[0]), *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], params[4]);
    return __r;
}
int64_t g3d_terrain_smooth_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float amount = *(float *)&params[4];
    return g3d_terrain_smooth(mesh, x, z, radius, amount);
}
int64_t g3d_terrain_flatten_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    float x = *(float *)&params[1];
    float z = *(float *)&params[2];
    float radius = *(float *)&params[3];
    float target = *(float *)&params[4];
    float amount = *(float *)&params[5];
    return g3d_terrain_flatten(mesh, x, z, radius, target, amount);
}
int64_t g3d_terrain_load_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    const char *path = (const char *)string_get(params[1]);
    int r = g3d_terrain_load(mesh, path);
    string_discard(params[1]);
    return r;
}
int64_t g3d_scene_set_terrain_collider_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *mesh = G3D_AS(G3DMesh, params[0]);
    return g3d_scene_set_terrain_collider(mesh);
}
int64_t g3d_zone_init_bgd(INSTANCE *my, int64_t *params) {
    g3d_zone_init((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_zone_load_bgd(INSTANCE *my, int64_t *params) {
    const char *path = (const char *)string_get(params[0]);
    int r = g3d_zone_load(path);
    string_discard(params[0]);
    return r;
}
int64_t g3d_zone_blocked_bgd(INSTANCE *my, int64_t *params) {
    return g3d_zone_blocked(*(float *)&params[0], *(float *)&params[1], (int)params[2]);
}
int64_t g3d_primitive_cliffs_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_cliffs((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], (unsigned int)params[4], *(float *)&params[5], *(float *)&params[6]);
    return __r;
}
int64_t g3d_primitive_mountain_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_primitive_mountain((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], (unsigned int)params[4], *(float *)&params[5]);
    return __r;
}
int64_t g3d_material_set_texture_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_texture((int)params[0], (int)params[1], G3D_AS(G3DTexture, params[2]));
    return __r;
}
int64_t g3d_material_set_outline_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_outline(params[0], params[1]);
    return __r;
}
int64_t g3d_material_set_parallax_bgd(INSTANCE *my, int64_t *params) { return g3d_material_set_parallax(params[0], *(float *)&params[1]); }
int64_t g3d_material_set_world_uv_bgd(INSTANCE *my, int64_t *params) { return g3d_material_set_world_uv(params[0], *(float *)&params[1]); }
int64_t g3d_material_set_notile_bgd(INSTANCE *my, int64_t *params) { return g3d_material_set_notile(params[0], *(float *)&params[1]); }
int64_t g3d_material_set_translucency_bgd(INSTANCE *my, int64_t *params) { return g3d_material_set_translucency(params[0], *(float *)&params[1]); }
int64_t g3d_material_set_map_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_map(params[0], params[1], params[2]);
    return __r;
}
int64_t g3d_texture_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_texture_load(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_load_tr_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_load_tr(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_tr_probe_bgd(INSTANCE *my, int64_t *params) {
    const char *filename = (const char *)string_get(params[0]);
    int v = g3d_tr_probe(filename);
    string_discard(params[0]);
    return (int64_t)v;
}
int64_t g3d_model_load_gltf_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_model_load_gltf(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_model_unload_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_unload(params[0]);
    return __r;
}
int64_t g3d_gltf_set_recenter_bgd(INSTANCE *my, int64_t *params) {
    g3d_gltf_set_recenter((int)params[0]);
    return 1;
}
int64_t g3d_fbx_set_recenter_bgd(INSTANCE *my, int64_t *params) {
    g3d_fbx_set_recenter((int)params[0]);
    return 1;
}
int64_t g3d_gltf_set_chunking_bgd(INSTANCE *my, int64_t *params) {
    g3d_gltf_set_chunking(*(float *)&params[0]);
    return 1;
}
int64_t g3d_model_load_gltf_fractured_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_model_load_gltf_fractured(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_model_load_obj_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_model_load_obj(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
/* ---- DIV2 mode 8 maps (.wld): the textures are the graphics of a BennuGD FPG, by code ---- */
static void *g3d_wld_texture_from_fpg(void *user, int code, int *w, int *h) {
    int64_t fpg = *(int64_t *)user;
    GRAPH *gr = bitmap_get(fpg, code);
    if (!gr) return NULL;
    SDL_Surface *s = (SDL_Surface *)gr->surface;
    int locked = 0;
#ifdef __BGD3__
    if (!s) { s = (SDL_Surface *)bgc_gfx_bitmap_lock(gr); locked = s != NULL; }   /* the graphic only lives on the GPU */
#else
    if (!s) { bitmap_update_surface(gr); s = (SDL_Surface *)gr->surface; }        /* sdl-gpu: read it back from the GPU */
#endif
    if (!s) return NULL;
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0);    /* R,G,B,A bytes */
#ifdef __BGD3__
    if (locked) bgc_gfx_bitmap_unlock(gr);
#endif
    if (!c) return NULL;
    int cw = c->w, ch = c->h;
    uint8_t *rgba = (uint8_t *)malloc((size_t)cw * ch * 4);
    if (!rgba) { SDL_FreeSurface(c); return NULL; }
    SDL_LockSurface(c);
    for (int y = 0; y < ch; y++) {
        memcpy(rgba + (size_t)y * cw * 4, (uint8_t *)c->pixels + (size_t)y * c->pitch, (size_t)cw * 4);
        for (int x = 0; x < cw; x++) rgba[((size_t)y * cw + x) * 4 + 3] = 255;   /* map surfaces are opaque (colour 0 too) */
    }
    SDL_UnlockSurface(c);
    SDL_FreeSurface(c);
    char name[32]; snprintf(name, sizeof(name), "wld_fpg%d_%d", (int)fpg, code);
    G3DTexture *t = g3d_texture_create_from_data(name, (uint32_t)cw, (uint32_t)ch, 4, rgba);
    free(rgba);
    if (!t) return NULL;
    g3d_texture_upload_gpu(t);
    *w = cw; *h = ch;
    return t;
}
/* the image files of a .wld with layers (its PNG textures) */
static void *g3d_wld_texture_from_file(const char *path, int *w, int *h) {
    G3DTexture *t = g3d_texture_load_impl(path);
    if (!t) return NULL;
    g3d_texture_upload_gpu(t);
    *w = (int)t->width; *h = (int)t->height;
    return t;
}
/* ---- Doom maps (WAD files): see libmod_3d_wad.h. The WAD stays open while its map is the loaded one (its graphics are
   read from it: "wad:T/NAME", "wad:F/NAME") ---- */
static G3DWad *g_wad;
static char g_wad_key[1024];
static void *g3d_wld_texture_from_file(const char *path, int *w, int *h);
static G3DWad *g3d_wad_get(const char *iwad, const char *pwad) {
    char key[1024]; snprintf(key, sizeof(key), "%s|%s", iwad ? iwad : "", pwad ? pwad : "");
    if (g_wad && !strcmp(key, g_wad_key)) return g_wad;
    g3d_wad_close(g_wad);
    g_wad = g3d_wad_open(iwad, pwad && pwad[0] ? pwad : NULL);
    snprintf(g_wad_key, sizeof(g_wad_key), "%s", g_wad ? key : "");
    return g_wad;
}
static G3DBuild *g_build;
static char g_build_key[1024];
static G3DBuild *g3d_build_get(const char *data) {
    if (!data) data = "";
    if (g_build && !strcmp(data, g_build_key)) return g_build;
    g3d_build_close(g_build);
    g_build = g3d_build_open(data);
    snprintf(g_build_key, sizeof(g_build_key), "%s", g_build ? data : "");
    return g_build;
}
static void *g3d_wad_texture_file(const char *path, int *w, int *h) {
    int wad = !strncmp(path, "wad:", 4), art = !strncmp(path, "art:", 4);
    if (!wad && !art) return g3d_wld_texture_from_file(path, w, h);
    int iw, ih;
    unsigned char *img = wad ? (g_wad ? g3d_wad_image(g_wad, path, &iw, &ih) : NULL)
                             : (g_build ? g3d_build_image(g_build, path, &iw, &ih) : NULL);
    if (!img) return NULL;
    G3DTexture *t = g3d_texture_create_from_data(path, (uint32_t)iw, (uint32_t)ih, 4, img);
    free(img);
    if (!t) return NULL;
    g3d_texture_upload_gpu(t);
    *w = iw; *h = ih;
    return t;
}
static void *g3d_wad_no_fpg(void *user, int code, int *w, int *h) { (void)user; (void)code; (void)w; (void)h; return NULL; }
/* G3D_LOAD_WAD(iwad, pwad, map): a Doom map ("MAP01", "E1M1") of the game's WAD (iwad) or of an add-on (pwad, "" =
   none) as a .wld map with layers: the same functions as G3D_LOAD_WLD's work on it. 1 unit = 1/32 m */
int64_t g3d_load_wad_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *iw = (const char *)string_get(params[0]), *pw = (const char *)string_get(params[1]), *mn = (const char *)string_get(params[2]);
    G3DModel *m = NULL;
    G3DWad *w = g3d_wad_get(iw, pw);
    G3DWldMap *map = w ? g3d_wad_map(w, mn, 0) : NULL;
    if (map) {
        g3d_wld_set_file_loader(g3d_wad_texture_file);
        m = g3d_wld_build(map, g3d_wad_no_fpg, NULL, mn);
        g3d_wldmap_free(map);
    }
    if (!m) g3d_load_failed(__func__, mn);
    string_discard(params[0]); string_discard(params[1]); string_discard(params[2]);
    return m ? (int64_t)(intptr_t)m : -1;
}
/* G3D_WAD_MAP_COUNT(iwad, pwad): how many maps; G3D_WAD_MAP_NAME(iwad, pwad, i): the name of map i ("" = none) */
int64_t g3d_wad_map_count_bgd(INSTANCE *my, int64_t *params) {
    G3DWad *w = g3d_wad_get((const char *)string_get(params[0]), (const char *)string_get(params[1]));
    string_discard(params[0]); string_discard(params[1]);
    return g3d_wad_map_count(w);
}
int64_t g3d_wad_map_name_bgd(INSTANCE *my, int64_t *params) {
    G3DWad *w = g3d_wad_get((const char *)string_get(params[0]), (const char *)string_get(params[1]));
    int64_t r = string_new(g3d_wad_map_name(w, (int)params[2]));
    string_use(r);
    string_discard(params[0]); string_discard(params[1]);
    return r;
}
/* G3D_WAD_CONVERT(iwad, pwad, map, destination): the map saved as a .wld with its graphics as PNG files in the folder
   <destination without .wld>_tex beside it, to open in the editor; 1 = done */
int64_t g3d_wad_convert_bgd(INSTANCE *my, int64_t *params) {
    G3DWad *w = g3d_wad_get((const char *)string_get(params[0]), (const char *)string_get(params[1]));
    const char *mn = (const char *)string_get(params[2]), *dst = (const char *)string_get(params[3]);
    int ok = w && g3d_wad_export(w, mn, 0, dst);
    if (!ok) g3d_load_failed(__func__, mn);
    string_discard(params[0]); string_discard(params[1]); string_discard(params[2]); string_discard(params[3]);
    return ok;
}
/* ---- Build maps (Duke Nukem 3D): see libmod_3d_build.h. data: the GRP, a folder with the game's files, or a .MAP
   file (its folder holds the graphics). Its graphics are read from it while its map is the loaded one ("art:N") ---- */
/* G3D_LOAD_BUILD(data, map): a map ("E1L1", or a .MAP file) as a .wld map with layers: the same functions as
   G3D_LOAD_WLD's work on it. 1 unit = 1/320 m */
int64_t g3d_load_build_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *dt = (const char *)string_get(params[0]), *mn = (const char *)string_get(params[1]);
    G3DModel *m = NULL;
    G3DBuild *b = g3d_build_get(dt);
    G3DWldMap *map = b ? g3d_build_map(b, mn, 0) : NULL;
    if (map) {
        g3d_wld_set_file_loader(g3d_wad_texture_file);
        m = g3d_wld_build(map, g3d_wad_no_fpg, NULL, mn);
        g3d_wldmap_free(map);
    }
    if (!m) g3d_load_failed(__func__, mn);
    string_discard(params[0]); string_discard(params[1]);
    return m ? (int64_t)(intptr_t)m : -1;
}
/* G3D_BUILD_MAP_COUNT(data): how many maps; G3D_BUILD_MAP_NAME(data, i): the name of map i ("" = none) */
int64_t g3d_build_map_count_bgd(INSTANCE *my, int64_t *params) {
    G3DBuild *b = g3d_build_get((const char *)string_get(params[0]));
    string_discard(params[0]);
    return g3d_build_map_count(b);
}
int64_t g3d_build_map_name_bgd(INSTANCE *my, int64_t *params) {
    G3DBuild *b = g3d_build_get((const char *)string_get(params[0]));
    int64_t r = string_new(g3d_build_map_name(b, (int)params[1]));
    string_use(r);
    string_discard(params[0]);
    return r;
}
/* G3D_BUILD_CONVERT(data, map, destination): the map saved as a .wld with its graphics as PNG files in the folder
   <destination without .wld>_tex beside it, to open in the editor; 1 = done */
int64_t g3d_build_convert_bgd(INSTANCE *my, int64_t *params) {
    G3DBuild *b = g3d_build_get((const char *)string_get(params[0]));
    const char *mn = (const char *)string_get(params[1]), *dst = (const char *)string_get(params[2]);
    int ok = b && g3d_build_export(b, mn, 0, dst);
    if (!ok) g3d_load_failed(__func__, mn);
    string_discard(params[0]); string_discard(params[1]); string_discard(params[2]);
    return ok;
}
/* ---- Quake and Half-Life maps (BSP): see libmod_3d_bsp.h. data: a .bsp, a .pak or a folder ---- */
static G3DBsp *g_bspd;
static char g_bspd_key[1024];
static G3DBsp *g3d_bsp_get(const char *data) {
    if (!data) data = "";
    if (g_bspd && !strcmp(data, g_bspd_key)) return g_bspd;
    g3d_bsp_close(g_bspd);
    g_bspd = g3d_bsp_open(data);
    snprintf(g_bspd_key, sizeof(g_bspd_key), "%s", g_bspd ? data : "");
    return g_bspd;
}
/* G3D_LOAD_BSP(data, map): a map ("e1m1", or "" for the .bsp given as data) as a static solid model. Its liquids:
   G3D_BSP_LIQUIDS(); its sky: G3D_BSP_SKY_TEXTURE(); its entities: G3D_BSP_ENTITY_*; its lights: G3D_BSP_LIGHTS */
int64_t g3d_load_bsp_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *dt = (const char *)string_get(params[0]), *mn = (const char *)string_get(params[1]);
    G3DBsp *b = g3d_bsp_get(dt);
    G3DModel *m = b ? g3d_bsp_load(b, mn && mn[0] ? mn : dt, 0) : NULL;
    if (!m) g3d_load_failed(__func__, mn && mn[0] ? mn : dt);
    string_discard(params[0]); string_discard(params[1]);
    return m ? (int64_t)(intptr_t)m : -1;
}
/* G3D_LOAD_MAP(file, wads): a .map (Quake's or Half-Life's source) as a static solid model, with the textures of
   the .wad files of `wads` (folders or files separated by ';'; "" = the folder of the map). Everything of G3D_BSP_*
   works on it */
static G3DBsp *g_mapw;
static char g_mapw_key[1024];
int64_t g3d_load_map_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *fl = (const char *)string_get(params[0]), *wd = (const char *)string_get(params[1]);
    char dir[1024];
    if (wd && wd[0]) snprintf(dir, sizeof(dir), "%s", wd);
    else {
        snprintf(dir, sizeof(dir), "%s", fl ? fl : "");
        char *sl = strrchr(dir, '/'), *bs = strrchr(dir, '\\');
        if (bs > sl) sl = bs;
        if (sl) *sl = 0; else snprintf(dir, sizeof(dir), ".");
    }
    if (!g_mapw || strcmp(dir, g_mapw_key)) {
        g3d_bsp_close(g_mapw);
        g_mapw = g3d_bsp_open_wads(dir);
        snprintf(g_mapw_key, sizeof(g_mapw_key), "%s", dir);
    }
    G3DModel *m = g3d_qmap_load(g_mapw, fl, 0);
    if (!m) g3d_load_failed(__func__, fl);
    string_discard(params[0]); string_discard(params[1]);
    return m ? (int64_t)(intptr_t)m : -1;
}
/* the map somebody went into by a trigger_changelevel ("" none); after loading it, G3D_BSP_ARRIVE(char) */
int64_t g3d_bsp_next_map_bgd(INSTANCE *my, int64_t *params) {
    int64_t r = string_new(g3d_bsp_next_map());
    string_use(r);
    return r;
}
int64_t g3d_bsp_arrive_bgd(INSTANCE *my, int64_t *params) { return g3d_bsp_arrive((int)params[0]); }
int64_t g3d_bsp_unload_bgd(INSTANCE *my, int64_t *params) { g3d_bsp_unload(); return 1; }
int64_t g3d_bsp_lightmaps_bgd(INSTANCE *my, int64_t *params) { g3d_bsp_set_lightmaps(*(float *)&params[0]); return 1; }
int64_t g3d_bsp_ride_turn_bgd(INSTANCE *my, int64_t *params) { float v = g3d_bsp_ride_turn((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_bsp_liquid_at_bgd(INSTANCE *my, int64_t *params) {
    return g3d_bsp_liquid_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_bsp_liquid_surface_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_bsp_liquid_surface(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_bsp_feet_bgd(INSTANCE *my, int64_t *params) { float v = g3d_bsp_feet(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_bsp_liquids_bgd(INSTANCE *my, int64_t *params) { G3DModel *m = g3d_bsp_liquids(); return m ? (int64_t)(intptr_t)m : 0; }
int64_t g3d_bsp_sky_texture_bgd(INSTANCE *my, int64_t *params) { void *t = g3d_bsp_sky_texture(); return t ? (int64_t)(intptr_t)t : 0; }
int64_t g3d_bsp_map_count_bgd(INSTANCE *my, int64_t *params) {
    G3DBsp *b = g3d_bsp_get((const char *)string_get(params[0]));
    string_discard(params[0]);
    return g3d_bsp_map_count(b);
}
int64_t g3d_bsp_map_name_bgd(INSTANCE *my, int64_t *params) {
    G3DBsp *b = g3d_bsp_get((const char *)string_get(params[0]));
    int64_t r = string_new(g3d_bsp_map_name(b, (int)params[1]));
    string_use(r);
    string_discard(params[0]);
    return r;
}
int64_t g3d_bsp_entity_count_bgd(INSTANCE *my, int64_t *params) { return g3d_bsp_entity_count(); }
int64_t g3d_bsp_entity_find_bgd(INSTANCE *my, int64_t *params) {
    int r = g3d_bsp_entity_find((const char *)string_get(params[0]), (int)params[1]);
    string_discard(params[0]);
    return r;
}
int64_t g3d_bsp_entity_value_bgd(INSTANCE *my, int64_t *params) {
    int64_t r = string_new(g3d_bsp_entity_value(g3d_bsp_entity((int)params[0]), (const char *)string_get(params[1])));
    string_use(r);
    string_discard(params[1]);
    return r;
}
static int64_t bsp_entity_f(int i, int k) {
    const G3DBspEntity *e = g3d_bsp_entity(i);
    float v = e ? (k < 3 ? e->pos[k] : e->yaw) : 0.0f;
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_bsp_entity_x_bgd(INSTANCE *my, int64_t *params) { return bsp_entity_f((int)params[0], 0); }
int64_t g3d_bsp_entity_y_bgd(INSTANCE *my, int64_t *params) { return bsp_entity_f((int)params[0], 1); }
int64_t g3d_bsp_entity_z_bgd(INSTANCE *my, int64_t *params) { return bsp_entity_f((int)params[0], 2); }
int64_t g3d_bsp_entity_yaw_bgd(INSTANCE *my, int64_t *params) { return bsp_entity_f((int)params[0], 3); }
int64_t g3d_bsp_lights_bgd(INSTANCE *my, int64_t *params) { g3d_bsp_set_lights(*(float *)&params[0]); return g3d_bsp_light_count(); }
/* its doors, platforms, buttons and triggers in a scene: how many move (they work by themselves each frame) */
int64_t g3d_bsp_movers_bgd(INSTANCE *my, int64_t *params) { return g3d_bsp_movers_spawn((int)params[0]); }
int64_t g3d_bsp_movers_clear_bgd(INSTANCE *my, int64_t *params) { g3d_bsp_movers_clear(); return 1; }
/* uses what has that targetname, as a button would: how many (a door opens, a platform goes...) */
int64_t g3d_bsp_fire_bgd(INSTANCE *my, int64_t *params) {
    const char *n = string_get(params[0]);
    int r = g3d_bsp_fire(n);
    string_discard(params[0]);
    return r;
}
/* G3D_LOAD_WLD(file, fpg, scale): a DIV2 .wld as a static model; scale = world units per map unit (0 = 1/40: a 64-unit DIV character is 1.6 m) */
int64_t g3d_load_wld_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t fpg = params[1];
    g3d_wld_set_file_loader(g3d_wld_texture_from_file);
    G3DModel *m = g3d_wld_load(__S0, *(float *)&params[2], g3d_wld_texture_from_fpg, &fpg);
    if (!m) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return m ? (int64_t)(intptr_t)m : -1;
}
/* G3D_WLD_CONVERT(source, destination, scale): any .wld (a DIV one too) saved in the format with layers; 1 = done */
int64_t g3d_wld_convert_bgd(INSTANCE *my, int64_t *params) {
    const char *src = (const char *)string_get(params[0]), *dst = (const char *)string_get(params[1]);
    G3DWldMap *map = g3d_wldmap_load(src, *(float *)&params[2]);
    int ok = map && g3d_wldmap_save(map, dst);
    if (!map) g3d_load_failed(__func__, src);
    g3d_wldmap_free(map);
    string_discard(params[0]); string_discard(params[1]);
    return ok;
}
static int64_t g3d_wld_flag_axis(int number, int axis) {
    float v[3] = { 0, 0, 0 };
    g3d_wld_flag(number, &v[0], &v[1], &v[2]);
    return (int64_t) * (int32_t *)&v[axis];
}
int64_t g3d_wld_flag_x_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_flag_axis((int)params[0], 0); }
int64_t g3d_wld_flag_y_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_flag_axis((int)params[0], 1); }
int64_t g3d_wld_flag_z_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_flag_axis((int)params[0], 2); }
int64_t g3d_wld_floor_bgd(INSTANCE *my, int64_t *params) {
    float f = 0, c = 0;
    g3d_wld_heights(*(float *)&params[0], *(float *)&params[1], &f, &c);
    return (int64_t) * (int32_t *)&f;
}
int64_t g3d_wld_ceil_bgd(INSTANCE *my, int64_t *params) {
    float f = 0, c = 0;
    g3d_wld_heights(*(float *)&params[0], *(float *)&params[1], &f, &c);
    return (int64_t) * (int32_t *)&c;
}
/* G3D_WLD_FLOOR_AT / CEIL_AT (x, y, z): with a height, for maps with several floors; G3D_WLD_TAG_AT: tag of the sector */
int64_t g3d_wld_floor_at_bgd(INSTANCE *my, int64_t *params) {
    float f = g3d_wld_floor_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return (int64_t) * (int32_t *)&f;
}
int64_t g3d_wld_ceil_at_bgd(INSTANCE *my, int64_t *params) {
    float c = g3d_wld_ceil_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return (int64_t) * (int32_t *)&c;
}
int64_t g3d_wld_tag_at_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_tag_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
/* G3D_WLD_USE(x, y, z, reach): use the nearest door or lift (feet of a character at x, y, z); 1 if there was one.
   G3D_WLD_MOVER_START(tag): use every door and lift with that tag; how many */
int64_t g3d_wld_use_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_use(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_wld_mover_start_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_mover_start((int)params[0]);
}
/* G3D_WLD_LIFT_CALL(tag, stop): send the closed lift with that tag to a floor (0 = the lowest); 1 if it exists.
   G3D_WLD_LIFT_STOP(tag): the floor it stands at, -1 while it moves */
int64_t g3d_wld_lift_call_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_call((int)params[0], (int)params[1]); }
int64_t g3d_wld_lift_stop_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_stop((int)params[0]); }
/* for a panel of buttons: G3D_WLD_LIFT_STOPS(tag) how many floors; G3D_WLD_LIFT_FLOOR(tag) the floor to show;
   G3D_WLD_LIFT_DIR(tag) 1 up, -1 down, 0 still; G3D_WLD_LIFT_CALLS(tag) the lit buttons (bit n = floor n);
   G3D_WLD_LIFT_AT(x, y, z) the tag of the cabin the point is in, -1 if none */
int64_t g3d_wld_lift_stops_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_stops((int)params[0]); }
int64_t g3d_wld_lift_floor_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_floor((int)params[0]); }
int64_t g3d_wld_lift_dir_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_dir((int)params[0]); }
int64_t g3d_wld_lift_calls_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_lift_calls((int)params[0]); }
/* G3D_WLD_USABLE(x, y, z, reach): what G3D_WLD_USE would do there (G3D_WLD_USABLE_*), 0 nothing: for a hint */
int64_t g3d_wld_usable_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_usable(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_wld_lift_at_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_lift_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
/* G3D_WLD_CHECK(file, scale): the problems of a map, one line each in the log; returns how many are errors (-1 if it
   does not load) */
int64_t g3d_wld_check_bgd(INSTANCE *my, int64_t *params) {
    const char *path = (const char *)string_get(params[0]);
    G3DWldMap *map = g3d_wldmap_load(path, *(float *)&params[1]);
    int errors = -1;
    if (map) {
        G3DWldIssue *is;
        int n = g3d_wld_check(map, &is);
        errors = 0;
        for (int i = 0; i < n; i++) {
            if (is[i].level == G3D_LOG_ERROR) errors++;
            g3d_log(is[i].level, "%s: %s (at %.2f, %.2f)\n", path, is[i].text, is[i].x, is[i].z);
        }
        free(is);
        g3d_wldmap_free(map);
    } else g3d_load_failed(__func__, path);
    string_discard(params[0]);
    return errors;
}
/* G3D_WLD_SKY_TEXTURE(fpg): the background graphic of the last .wld as a texture (for G3D_SKY_SET_TEXTURE); 0 if none */
int64_t g3d_wld_sky_texture_bgd(INSTANCE *my, int64_t *params) {
    int code = g3d_wld_sky_code();
    if (code <= 0) return 0;
    int64_t fpg = params[0];
    int w = 0, h = 0;
    if (g3d_wld_sky_path()[0]) {                                  /* an image of the map (a WAD's sky too) */
        void *t = g3d_wld_load_file(g3d_wld_sky_path(), &w, &h);
        return t ? (int64_t)(intptr_t)t : 0;
    }
    void *t = g3d_wld_texture_from_fpg(&fpg, code, &w, &h);
    return t ? (int64_t)(intptr_t)t : 0;
}
/* G3D_WLD_LIGHTS(strength, r, g, b): lights of the covered rooms of the last .wld (0 = off; r,g,b 0 = warm white) */
int64_t g3d_wld_lights_bgd(INSTANCE *my, int64_t *params) {
    g3d_wld_set_lights(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return g3d_wld_light_count();
}
int64_t g3d_wld_light_count_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_light_count(); }
/* G3D_WLD_OBJECTS(scene): the objects of the last .wld (models, lights, fires, smoke) into the scene; how many. It first
   takes away what it put before; G3D_WLD_OBJECTS_CLEAR takes them away */
int64_t g3d_wld_objects_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_objects_spawn((int)params[0]); }
int64_t g3d_wld_objects_clear_bgd(INSTANCE *my, int64_t *params) { g3d_wld_objects_clear(); return 1; }
/* G3D_WLD_OBJECT_COUNT(); G3D_WLD_OBJECT_FIND(name): the index of the first with that name, -1; and of object i:
   KIND (G3D_WLD_OBJ_*), TAG, NAME, X/Y/Z (where it stands), HANDLE (what G3D_WLD_OBJECTS made of it: the root entity
   of a model, the light, the entity of a fire or smoke; -1) */
int64_t g3d_wld_object_count_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_object_count(); }
int64_t g3d_wld_object_find_bgd(INSTANCE *my, int64_t *params) {
    int r = g3d_wld_object_find((const char *)string_get(params[0]));
    string_discard(params[0]);
    return r;
}
int64_t g3d_wld_object_kind_bgd(INSTANCE *my, int64_t *params) { const G3DWldObject *o = g3d_wld_object((int)params[0], NULL); return o ? o->kind : 0; }
int64_t g3d_wld_object_tag_bgd(INSTANCE *my, int64_t *params) { const G3DWldObject *o = g3d_wld_object((int)params[0], NULL); return o ? o->tag : 0; }
int64_t g3d_wld_object_handle_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_object_handle((int)params[0]); }
int64_t g3d_wld_object_name_bgd(INSTANCE *my, int64_t *params) {
    const G3DWldObject *o = g3d_wld_object((int)params[0], NULL);
    int64_t str = string_new(o ? o->name : "");
    string_use(str);
    return str;
}
/* G3D_WLD_OBJECT_ACTION(i): what a zone does when someone comes in (G3D_WLD_ZONE_*), 0 nothing */
int64_t g3d_wld_object_action_bgd(INSTANCE *my, int64_t *params) { const G3DWldObject *o = g3d_wld_object((int)params[0], NULL); return o ? o->action : 0; }
/* G3D_WLD_OBJECT_TEXT(i): the message of a zone ("" if none) */
int64_t g3d_wld_object_text_bgd(INSTANCE *my, int64_t *params) {
    const G3DWldObject *o = g3d_wld_object((int)params[0], NULL);
    int64_t str = string_new(o ? o->text : "");
    string_use(str);
    return str;
}
/* the file of an object (a model, a sound), as the game opens it: next to the map */
int64_t g3d_wld_object_path_bgd(INSTANCE *my, int64_t *params) {
    const G3DWldObject *o = g3d_wld_object((int)params[0], NULL);
    char path[512] = "";
    if (o && o->path[0]) {
        int abs = o->path[0] == '/' || o->path[0] == '\\' || o->path[1] == ':';
        snprintf(path, sizeof(path), "%s%s", abs ? "" : g3d_wld_dir(), o->path);
    }
    int64_t str = string_new(path);
    string_use(str);
    return str;
}
static int64_t g3d_f2i(float v) { return (int64_t) * (int32_t *)&v; }
/* changing map: G3D_WLD_NEXT_MAP() the map of the exit somebody went into ("" none; G3D_WLD_LEAVING() 1 if it names
   none); after loading it, G3D_WLD_ARRIVE(char). G3D_WLD_UNLOAD(model): the last map out of memory */
int64_t g3d_wld_next_map_bgd(INSTANCE *my, int64_t *params) {
    int64_t r = string_new(g3d_wld_next_map());
    string_use(r);
    return r;
}
int64_t g3d_wld_leaving_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_leaving(); }
/* keys (doors of a .wld, Doom, Duke, Quake): G3D_MAP_KEYS(G3D_KEY_BLUE | ...) the keys the player holds; a door
   that needs another does not open, and G3D_MAP_LOCKED() says (once) which key it wanted (0 none) */
int64_t g3d_map_keys_bgd(INSTANCE *my, int64_t *params) { g3d_map_set_keys((int)params[0]); return 1; }
int64_t g3d_map_locked_bgd(INSTANCE *my, int64_t *params) { return g3d_map_take_locked(); }
/* G3D_WLD_DIR(): the folder of the last map ("" = the current one), to load the maps beside it */
int64_t g3d_wld_dir_bgd(INSTANCE *my, int64_t *params) {
    int64_t r = string_new(g3d_wld_dir());
    string_use(r);
    return r;
}
int64_t g3d_wld_arrive_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_arrive((int)params[0]); }
int64_t g3d_wld_unload_bgd(INSTANCE *my, int64_t *params) {
    if (params[0] == 0 || params[0] == -1) { g3d_wld_unload(NULL); return 0; }
    g3d_wld_unload(G3D_AS(G3DModel, params[0]));
    return 1;
}
int64_t g3d_wld_liquid_at_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_liquid_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], NULL);
}
int64_t g3d_wld_liquid_surface_bgd(INSTANCE *my, int64_t *params) {
    float sf; g3d_wld_liquid_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], &sf);
    return g3d_f2i(sf);
}
int64_t g3d_wld_sound_gain_bgd(INSTANCE *my, int64_t *params) { return g3d_f2i(g3d_wld_sound_gain((int)params[0])); }
int64_t g3d_wld_sound_pan_bgd(INSTANCE *my, int64_t *params) { return g3d_f2i(g3d_wld_sound_pan((int)params[0])); }
int64_t g3d_wld_sound_active_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_sound_active((int)params[0]); }
int64_t g3d_wld_sound_next_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_sound_next(); }
int64_t g3d_wld_sound_play_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_sound_play((int)params[0]); }
static int64_t g3d_wld_object_axis(int i, int axis) {
    float p[3] = { 0, 0, 0 };
    g3d_wld_object(i, p);
    return (int64_t) * (int32_t *)&p[axis];
}
int64_t g3d_wld_object_x_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_object_axis((int)params[0], 0); }
int64_t g3d_wld_object_y_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_object_axis((int)params[0], 1); }
int64_t g3d_wld_object_z_bgd(INSTANCE *my, int64_t *params) { return g3d_wld_object_axis((int)params[0], 2); }
/* G3D_WLD_ZONE_AT(x, y, z): the zone the point is in (feet of a character): its object index, -1 if none */
int64_t g3d_wld_zone_at_bgd(INSTANCE *my, int64_t *params) {
    return g3d_wld_zone_at(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], 0);
}
int64_t g3d_model_load_fbx_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_model_load_fbx(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_model_mesh_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_mesh(G3D_AS(G3DModel, params[0]));
    return __r;
}
int64_t g3d_model_texture_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_texture(G3D_AS(G3DModel, params[0]));
    return __r;
}
int64_t g3d_model_orient_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = G3D_AS(G3DModel, params[0]);
    float rx = *(float *)&params[1];
    float ry = *(float *)&params[2];
    float rz = *(float *)&params[3];
    g3d_model_orient(model, rx, ry, rz);
    return 1;
}
int64_t g3d_model_submesh_count_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh_count(G3D_AS(G3DModel, params[0]));
    return __r;
}
int64_t g3d_model_submesh_lod_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh_lod(G3D_AS(G3DModel, params[0]), (int)params[1], (int)params[2]);
    return __r;
}
int64_t g3d_model_anim_count_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_anim_count(G3D_AS(G3DModel, params[0]));
    return __r;
}
int64_t g3d_model_anim_duration_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_anim_duration(G3D_AS(G3DModel, params[0]), (int)params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_animate_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = G3D_AS(G3DModel, params[0]);
    int anim = (int)params[1];
    float time = *(float *)&params[2];
    int loop = (int)params[3];
    g3d_model_animate(model, anim, time, loop);
    return 1;
}
int64_t g3d_model_animate_blend_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = G3D_AS(G3DModel, params[0]);
    g3d_model_animate_blend(model, (int)params[1], *(float *)&params[2],
                            (int)params[3], *(float *)&params[4],
                            *(float *)&params[5], (int)params[6]);
    return 1;
}
int64_t g3d_model_animate_all_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = G3D_AS(G3DModel, params[0]);
    float time = *(float *)&params[1];
    int loop = (int)params[2];
    g3d_model_animate_all(model, time, loop);
    return 1;
}
int64_t g3d_model_pose_begin_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_begin(G3D_AS(G3DModel, params[0]));
    return 1;
}
int64_t g3d_model_pose_add_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_add(G3D_AS(G3DModel, params[0]), (int)params[1], *(float *)&params[2], (int)params[3]);
    return 1;
}
int64_t g3d_model_pose_apply_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_pose_apply(G3D_AS(G3DModel, params[0]));
    return 1;
}
int64_t g3d_model_rest_pose_bgd(INSTANCE *my, int64_t *params) {
    G3DModel *model = G3D_AS(G3DModel, params[0]);
    g3d_model_rest_pose(model);
    return 1;
}
int64_t g3d_model_lock_root_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_lock_root(G3D_AS(G3DModel, params[0]), params[1]);
    return __r;
}
int64_t g3d_entity_set_collider_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_entity_set_collider(params[0], params[1]);
    return __r;
}
int64_t g3d_collide_move_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_collide_move(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6]);
    return __r;
}
int64_t g3d_collide_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_collide_x();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_collide_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_collide_z();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_collide_floor_bgd(INSTANCE *my, int64_t *params) {
    float x = *(float *)&params[0];
    float z = *(float *)&params[1];
    float radius = *(float *)&params[2];
    float feet = *(float *)&params[3];
    float v = g3d_collide_floor(x, z, radius, feet);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_raycast_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_raycast(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], (void *)(intptr_t)params[7], (void *)(intptr_t)params[8]);
    return __r;
}
int64_t g3d_ray_hit_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ray_hit_x();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_ray_hit_y_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ray_hit_y();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_ray_hit_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ray_hit_z();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_ray_entity_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_ray_entity();
    return __r;
}
int64_t g3d_model_height_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_height(G3D_AS(G3DModel, params[0]));
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_size_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_size(G3D_AS(G3DModel, params[0]));
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh(G3D_AS(G3DModel, params[0]), (int)params[1]);
    return __r;
}
int64_t g3d_model_submesh_map_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh_map(G3D_AS(G3DModel, params[0]), params[1], params[2]);
    return __r;
}
int64_t g3d_model_set_material_map_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_material_map(G3D_AS(G3DModel, params[0]), __S1, (int)params[2], params[3]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_set_material_parallax_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_material_parallax(G3D_AS(G3DModel, params[0]), __S1, *(float *)&params[2]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_set_material_world_uv_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_material_world_uv(G3D_AS(G3DModel, params[0]), __S1, *(float *)&params[2]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_set_material_notile_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_material_notile(G3D_AS(G3DModel, params[0]), __S1, *(float *)&params[2]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_set_terrain_rules_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_terrain_rules(G3D_AS(G3DModel, params[0]), __S1, *(float *)&params[2], *(float *)&params[3],
                                              *(float *)&params[4], *(float *)&params[5]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_set_material_splat_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_set_material_splat(G3D_AS(G3DModel, params[0]), __S1, params[2], params[3], params[4],
                                               params[5], params[6], *(float *)&params[7]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_submesh_material_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_model_submesh_material_name(G3D_AS(G3DModel, params[0]), (int)params[1]));
    string_use(str);
    return str;
}
int64_t g3d_model_submesh_texture_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh_texture(G3D_AS(G3DModel, params[0]), (int)params[1]);
    return __r;
}
int64_t g3d_model_submesh_is_water_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_model_submesh_is_water(G3D_AS(G3DModel, params[0]), (int)params[1]);
    return __r;
}
int64_t g3d_model_node_find_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_model_node_find_ci(G3D_AS(G3DModel, params[0]), __S1);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_model_node_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_node_x(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_node_y_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_node_y(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_node_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_node_z(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_cx_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_cx(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_cy_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_cy(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_cz_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_cz(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_hx_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_hx(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_hy_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_hy(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_model_submesh_hz_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_model_submesh_hz(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rigidbody_set_model_offset_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_model_offset((int)params[0], *(float*)&params[1], *(float*)&params[2], *(float*)&params[3]);
    return 1;
}
int64_t g3d_screen_create_bgd(INSTANCE *my, int64_t *params) {
#ifdef USE_SDL2_GPU
    /* the GRAPH belongs to BennuGD: its GL texture is taken here and the engine builds the screen */
    GRAPH *gr = bitmap_get(params[7], params[8]);
    if (!gr || !gr->tex || g3d_vkh) return -1;   /* with Vulkan, GPU_GetTextureHandle gives a VkImage: not used yet */
    return g3d_screen_create((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                             *(float *)&params[4], *(float *)&params[5], *(float *)&params[6],
                             (unsigned int)GPU_GetTextureHandle(gr->tex), (int)gr->width, (int)gr->height);
#else
    (void)my; (void)params;
    return -1;
#endif
}
int64_t g3d_model_spawn_bgd(INSTANCE *my, int64_t *params) {
    int scene_id = (int)params[0];
    void *model = G3D_AS(G3DModel, params[1]);
    return g3d_model_spawn(scene_id, model, *(float *)&params[2], *(float *)&params[3],
                           *(float *)&params[4], *(float *)&params[5], G3D_MD2RAD(*(float *)&params[6]));
}
int64_t g3d_model_load_md3_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *__S0 = (const char *)string_get(params[0]);
    int64_t __r = g3d_model_load_md3(__S0);
    if (__r == 0 || __r == -1) g3d_load_failed(__func__, __S0);
    string_discard(params[0]);
    return __r;
}
int64_t g3d_material_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    int64_t __r = g3d_material_create();
    return __r;
}
int64_t g3d_material_set_color_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_color((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return __r;
}
int64_t g3d_material_set_metallic_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_metallic((int)params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_material_set_roughness_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_material_set_roughness((int)params[0], *(float *)&params[1]);
    return __r;
}

int64_t g3d_material_set_lava_bgd(INSTANCE *my, int64_t *params) {
    return g3d_material_set_lava((int)params[0], *(float *)&params[1]);
}
int64_t g3d_material_set_emissive_bgd(INSTANCE *my, int64_t *params) {
    return g3d_material_set_emissive((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_entity_dent_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_dent(params[0], __S1, *(float *)&params[2], *(float *)&params[3], *(float *)&params[4],
                                  *(float *)&params[5], *(float *)&params[6], *(float *)&params[7],
                                  *(float *)&params[8], *(float *)&params[9], *(float *)&params[10]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_dent_local_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_dent_local(params[0], __S1, *(float *)&params[2], *(float *)&params[3], *(float *)&params[4],
                                        *(float *)&params[5], *(float *)&params[6], *(float *)&params[7],
                                        *(float *)&params[8], *(float *)&params[9], *(float *)&params[10]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_dent_prepare_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_dent_prepare(params[0], __S1);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_dent_reset_bgd(INSTANCE *my, int64_t *params) { return g3d_entity_dent_reset(params[0]); }
int64_t g3d_entity_set_part_axis_bgd(INSTANCE *my, int64_t *params) {   /* angle in thousandths of a degree */
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_set_part_axis(params[0], __S1, *(float *)&params[2], *(float *)&params[3], *(float *)&params[4],
                                           *(float *)&params[5], *(float *)&params[6], *(float *)&params[7], G3D_MD2RAD(*(float *)&params[8]));
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_set_part_turn_bgd(INSTANCE *my, int64_t *params) {   /* angles in thousandths of a degree, like the rest */
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_set_part_turn(params[0], __S1, G3D_MD2RAD(*(float *)&params[2]), G3D_MD2RAD(*(float *)&params[3]));
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_set_part_emissive_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_set_part_emissive(params[0], __S1, *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_entity_follow_body_bgd(INSTANCE *my, int64_t *params) { return g3d_entity_follow_body(params[0], params[1]); }
int64_t g3d_entity_set_part_burnt_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    int64_t __r = g3d_entity_set_part_burnt(params[0], __S1, *(float *)&params[2]);
    string_discard(params[1]);
    return __r;
}
int64_t g3d_physics_body_create_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_physics_body_create(params[0], params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_physics_body_set_velocity_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_physics_body_set_velocity(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_physics_step_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_physics_step(*(float *)&params[0]);
    return __r;
}
int64_t g3d_renderer_set_camera_bgd(INSTANCE *my, int64_t *params) {
    G3DCamera *cam = G3D_AS(G3DCamera, params[0]);
    g3d_renderer_set_camera(cam);
    return 1;
}
int64_t g3d_set_clear_color_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_clear_color(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_set_ambient_light_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_ambient_light(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_set_atmosphere_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_atmosphere((int)params[0]);
}
int64_t g3d_atmosphere_params_bgd(INSTANCE *my, int64_t *params) {
    return g3d_atmosphere_set_params(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_set_fog_sky_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_fog_sky(*(float *)&params[0]);
}
int64_t g3d_set_fog_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_fog((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return __r;
}
int64_t g3d_sky_set_gradient_bgd(INSTANCE *my, int64_t *params) {
    float tr = *(float *)&params[0];
    float tg = *(float *)&params[1];
    float tb = *(float *)&params[2];
    float hr = *(float *)&params[3];
    float hg = *(float *)&params[4];
    float hb = *(float *)&params[5];
    g3d_sky_set_gradient(tr, tg, tb, hr, hg, hb);
    return 1;
}
int64_t g3d_sky_set_clouds_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_clouds(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sky_set_low_clouds_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_low_clouds(*(float *)&params[0], *(float *)&params[1],
                           *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_sky_set_cloud_type_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_cloud_type(*(float *)&params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_cloud_hole_bgd(INSTANCE *my, int64_t *params) {
    float f[8]; for (int i = 0; i < 8; i++) f[i] = *(float *)&params[i + 1];
    g3d_cloud_hole((int)params[0], f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
    return 1;
}
int64_t g3d_sky_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = G3D_AS(G3DTexture, params[0]);
    g3d_sky_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}
int64_t g3d_sky_set_enabled_bgd(INSTANCE *my, int64_t *params) {
    g3d_sky_set_enabled((int)params[0]);
    return 1;
}
int64_t g3d_mouse_capture_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_mouse_capture((int)params[0]);
    return __r;
}
int64_t g3d_mouse_update_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_mouse_update();
    return __r;
}
int64_t g3d_mouse_dx_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_mouse_dx();
    return __r;
}
int64_t g3d_mouse_dy_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_mouse_dy();
    return __r;
}
int64_t g3d_set_auto_relief_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_auto_relief(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_wireframe_mode_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_wireframe_mode((int)params[0]);
    return __r;
}
int64_t g3d_set_shadows_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_shadows((int)params[0]);
    return __r;
}
int64_t g3d_set_shadow_resolution_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_shadow_resolution(params[0]);
    return __r;
}
int64_t g3d_set_hdr_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_hdr(params[0]);
    return __r;
}
int64_t g3d_set_ibl_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_ibl(params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_set_occlusion_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_occlusion(params[0]);
    return __r;
}
int64_t g3d_set_smaa_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_smaa(params[0]);
    return __r;
}
int64_t g3d_set_fsr_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_fsr((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_set_output_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_output(params[0], params[1], params[2]);
    return __r;
}
int64_t g3d_set_fsr_height_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_fsr_height((int)params[0], (int)params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_render_width_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_render_width();
    return __r;
}
int64_t g3d_render_height_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_render_height();
    return __r;
}
int64_t g3d_ibl_refresh_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_ibl_refresh();
    return __r;
}
int64_t g3d_set_exposure_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_exposure(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_bloom_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_bloom(params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_set_raytracing_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_raytracing(params[0]);
    return __r;
}
int64_t g3d_set_auto_lights_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_auto_lights(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_sky_occlusion_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_sky_occlusion(*(float *)&params[0]);
    return __r;
}
int64_t g3d_raytracing_available_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_raytracing_available();
    return __r;
}
int64_t g3d_set_detail_cull_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_detail_cull(*(float *)&params[0]);
}
int64_t g3d_gpu_integrated_bgd(INSTANCE *my, int64_t *params) {
    g3d_host_backend_ready();         /* with the host's Vulkan, the device is known once it is bound */
    return g3d_gpu_integrated();
}
int64_t g3d_set_tonemap_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_tonemap(params[0]);
    return __r;
}
int64_t g3d_set_ssao_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_ssao(params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_set_contact_shadows_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_contact_shadows(params[0], *(float *)&params[1]);
}
int64_t g3d_set_terrain_detail_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_terrain_detail(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_set_ssr_bgd(INSTANCE *my, int64_t *params) {
    return g3d_set_ssr(params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_water_set_ssr_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_ssr((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_set_underwater_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_underwater(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return __r;
}
int64_t g3d_water_set_field_max_bgd(INSTANCE *my, int64_t *params) {
    g3d_waterfield_set_max_side((int)params[0]);
    return 1;
}
int64_t g3d_water_set_ocean_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_ocean(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_water_set_surf_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_surf(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_water_set_curl_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_curl(*(float *)&params[0]);
    return 1;
}

int64_t g3d_water_set_surf_wave_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_surf_wave(*(float *)&params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_water_set_foam_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_foam(*(float *)&params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_water_set_splash_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_splash(*(float *)&params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_draw_calls_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_draw_calls();
    return __r;
}
int64_t g3d_triangles_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_triangles();
    return __r;
}
int64_t g3d_culled_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_culled();
    return __r;
}
int64_t g3d_scatter_group_bgd(INSTANCE *my, int64_t *params) {
    const char *a = string_get(params[0]);
    int k = a ? g3d_scatter_group(a) : -1;
    string_discard(params[0]);
    return k;
}
int64_t g3d_scatter_load_bgd(INSTANCE *my, int64_t *params) {
    const char *path = string_get(params[0]);
    int n = path ? g3d_scatter_load(path, *(float *)&params[1]) : 0;
    string_discard(params[0]);
    return n;
}
int64_t g3d_watersim_add_source_bgd(INSTANCE *my, int64_t *params) {
    return g3d_watersim_add_source(*(float *)&params[0], *(float *)&params[1],
                                   *(float *)&params[2]);
}
int64_t g3d_watersim_set_viscosity_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_watersim_set_viscosity(*(float *)&params[0]);
    return __r;
}
int64_t g3d_watersim_settle_bgd(INSTANCE *my, int64_t *params) {
    g3d_watersim_settle(*(float *)&params[0]);
    return 1;
}
int64_t g3d_watersim_set_evaporation_bgd(INSTANCE *my, int64_t *params) {
    g3d_watersim_set_evaporation(*(float *)&params[0]);
    return 1;
}
int64_t g3d_water_set_inland_bgd(INSTANCE *my, int64_t *params) {
    return g3d_water_set_inland(*(float *)&params[0]);
}
int64_t g3d_water_style_new_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_new();
    return __r;
}
int64_t g3d_water_style_free_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_free(params[0]);
    return __r;
}
int64_t g3d_water_style_color_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_color(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], *(float *)&params[7]);
    return __r;
}
int64_t g3d_water_style_foam_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_foam(params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_water_style_ripples_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_ripples(params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_water_style_texture_bgd(INSTANCE *my, int64_t *params) {
    const char *__S1 = (const char *)string_get(params[1]);
    const char *__S2 = (const char *)string_get(params[2]);
    int64_t __r = g3d_water_style_texture(params[0], __S1, __S2);
    string_discard(params[1]);
    string_discard(params[2]);
    return __r;
}
int64_t g3d_water_set_styles_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_styles(params[0], params[1], params[2]);
    return __r;
}
int64_t g3d_water_style_zone_circle_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_zone_circle(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return __r;
}
int64_t g3d_water_style_zone_box_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_zone_box(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return __r;
}
int64_t g3d_water_style_zones_clear_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_style_zones_clear();
    return __r;
}
int64_t g3d_water_set_caustics_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_caustics(*(float *)&params[0]);
    return __r;
}
int64_t g3d_water_set_underwater_look_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_water_set_underwater_look(*(float *)&params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_water_volume_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_water_volume_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                                *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], *(float *)&params[7],
                                *(float *)&params[8], *(float *)&params[9], *(float *)&params[10]);
}
int64_t g3d_water_volume_clear_bgd(INSTANCE *my, int64_t *params) { return g3d_water_volume_clear(); }
int64_t g3d_water_set_tessellation_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_tessellation((int)params[0]);
    return 1;
}
int64_t g3d_fire_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_fire_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_fx_emit_bgd(INSTANCE *my, int64_t *params) {
    g3d_fx_emit((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                *(float *)&params[6], *(float *)&params[7], *(float *)&params[8], *(float *)&params[9], *(float *)&params[10],
                *(float *)&params[11], *(float *)&params[12], *(float *)&params[13], *(float *)&params[14], *(float *)&params[15]);
    return 1;
}
int64_t g3d_fx_clear_bgd(INSTANCE *my, int64_t *params) { g3d_fx_clear(); return 1; }
int64_t g3d_fx_explosion_bgd(INSTANCE *my, int64_t *params) {
    g3d_fx_explosion(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
#include "libmod_3d_heat.h"
int64_t g3d_set_heat_haze_bgd(INSTANCE *my, int64_t *params) { g3d_heat_set_enabled((int)params[0]); return 1; }
#include "libmod_3d_decal.h"
#include "libmod_3d_cascade.h"
#include "libmod_3d_water_field.h"
int64_t g3d_decal_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_decal_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4],
                         *(float *)&params[5], *(float *)&params[6], *(float *)&params[7], *(float *)&params[8], *(float *)&params[9],
                         *(float *)&params[10], *(float *)&params[11]);
}
int64_t g3d_decal_add_round_bgd(INSTANCE *my, int64_t *params) {
    float f[12]; for (int i = 0; i < 12; i++) f[i] = *(float *)&params[i];
    return g3d_decal_add_round(f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11]);
}
int64_t g3d_decal_clear_bgd(INSTANCE *my, int64_t *params) { g3d_decal_clear(); return 1; }
int64_t g3d_decal_count_bgd(INSTANCE *my, int64_t *params) { return g3d_decal_count(); }

/* navegacion (libmod_3d_nav) */
#include "libmod_3d_nav.h"
int64_t g3d_nav_set_sources_bgd(INSTANCE *my, int64_t *params) { g3d_nav_set_sources((int)params[0]); return 1; }
int64_t g3d_nav_build_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_build(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]); }
int64_t g3d_nav_rebuild_area_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_rebuild_area(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_nav_clear_bgd(INSTANCE *my, int64_t *params) { g3d_nav_clear(); return 1; }
int64_t g3d_nav_ready_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_ready(); }
int64_t g3d_nav_save_bgd(INSTANCE *my, int64_t *params) { int r = g3d_nav_save(string_get(params[0])); string_discard(params[0]); return r; }
int64_t g3d_nav_load_bgd(INSTANCE *my, int64_t *params) { int r = g3d_nav_load(string_get(params[0])); string_discard(params[0]); return r; }
int64_t g3d_nav_path_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_path(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]); }
int64_t g3d_nav_path_x_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_path_point((int)params[0], &v, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_path_y_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_path_point((int)params[0], 0, &v, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_path_z_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_path_point((int)params[0], 0, 0, &v); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_path_partial_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_path_partial(); }
int64_t g3d_nav_nearest_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_nearest(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_nav_random_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_random(); }
int64_t g3d_nav_random_near_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_random_near(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_nav_raycast_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_raycast(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]); }
int64_t g3d_nav_point_x_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_point(&v, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_point_y_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_point(0, &v, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_point_z_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_point(0, 0, &v); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_add_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_agent_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]); }
int64_t g3d_nav_agent_remove_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_nav_agent_remove(id); return 1; }   /* ALL_* */
    g3d_nav_agent_remove((int)params[0]); return 1; }
int64_t g3d_nav_agent_target_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_agent_target((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_nav_agent_stop_bgd(INSTANCE *my, int64_t *params) { g3d_nav_agent_stop((int)params[0]); return 1; }
int64_t g3d_nav_agent_teleport_bgd(INSTANCE *my, int64_t *params) { g3d_nav_agent_teleport((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }
int64_t g3d_nav_agent_set_speed_bgd(INSTANCE *my, int64_t *params) { g3d_nav_agent_set_speed((int)params[0], *(float *)&params[1]); return 1; }
int64_t g3d_nav_agent_x_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], &v, 0, 0, 0, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_y_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], 0, &v, 0, 0, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_z_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], 0, 0, &v, 0, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_vx_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], 0, 0, 0, &v, 0, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_vy_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], 0, 0, 0, 0, &v, 0); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_vz_bgd(INSTANCE *my, int64_t *params) { float v = 0.0f; g3d_nav_agent_get((int)params[0], 0, 0, 0, 0, 0, &v); float __r = v; return (int64_t)*(int32_t *)&__r; }
int64_t g3d_nav_agent_state_bgd(INSTANCE *my, int64_t *params) { return g3d_nav_agent_state((int)params[0]); }
int64_t g3d_nav_update_bgd(INSTANCE *my, int64_t *params) { g3d_nav_update(*(float *)&params[0]); return 1; }
int64_t g3d_nav_debug_bgd(INSTANCE *my, int64_t *params) { g3d_nav_debug((int)params[0]); return 1; }
int64_t g3d_weather_puddle_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_weather_puddle(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_weather_wetness_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_weather_wetness(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_weather_cover_bgd(INSTANCE *my, int64_t *params) { float v = g3d_weather_cover(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_weather_shelter_bgd(INSTANCE *my, int64_t *params) { float v = g3d_weather_shelter(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_weather_set_bgd(INSTANCE *my, int64_t *params) { g3d_weather_set((int)params[0], *(float *)&params[1]); return 1; }
int64_t g3d_weather_wind_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_weather_wind(*(float *)&params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_weather_style_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_weather_style(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return __r;
}
int64_t g3d_fire_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_fire_clear();
    return 1;
}
int64_t g3d_collider_set_box_bgd(INSTANCE *my, int64_t *params) {
    g3d_collider_set_box((int)params[0], *(float *)&params[1], *(float *)&params[2],
                         *(float *)&params[3], *(float *)&params[4],
                         *(float *)&params[5], *(float *)&params[6]);
    return 1;
}
int64_t g3d_collider_remove_box_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_collider_remove_box(id); return 1; }   /* ALL_* */
   
    g3d_collider_remove_box((int)params[0]);
    return 1;
}
int64_t g3d_sprite_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    return g3d_sprite_create((int)params[0], *(float *)&params[1],
                             *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_sprite_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_sprite_destroy(id); return 1; }   /* ALL_* */
   
    g3d_sprite_destroy((int)params[0]);
    return 1;
}
int64_t g3d_sprite_set_height_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_height((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sprite_set_ppu_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_sprite_set_ppu(params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_sprite_set_anchor_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_anchor((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_sprite_set_billboard_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_billboard((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_cutout_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_cutout((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_sprite_set_shadow_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_shadow((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_smooth_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_smooth((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_lit_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_lit((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_snap_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_snap((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_sprite_set_cell_bgd(INSTANCE *my, int64_t *params) {
    g3d_sprite_set_cell((int)params[0], (int)params[1], (int)params[2],
                        (int)params[3], (int)params[4]);
    return 1;
}
int64_t g3d_sprite_dir_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_sprite_dir(params[0], G3D_MD2RAD(*(float *)&params[1]), params[2]);
    return __r;
}
int64_t g3d_water_create_bgd(INSTANCE *my, int64_t *params) {
    float level = *(float *)&params[0];
    float size = *(float *)&params[1];
    int subdiv = (int)params[2];
    return g3d_water_create(level, size, subdiv);
}
int64_t g3d_fluid_add_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_fluid_add(*(float *)&params[0], *(float *)&params[1],
                                  *(float *)&params[2], *(float *)&params[3],
                                  *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_fluid_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_fluid_clear();
    return 1;
}
int64_t g3d_river_begin_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_begin(*(float *)&params[0], *(float *)&params[1]);
}
int64_t g3d_river_point_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_point(*(float *)&params[0], *(float *)&params[1]);
}
int64_t g3d_river_end_bgd(INSTANCE *my, int64_t *params) {
    return g3d_river_end();
}
int64_t g3d_water_wake_enable_bgd(INSTANCE *my, int64_t *params) {
    return g3d_water_wake_enable(*(float *)&params[0], (int)params[1]);
}
int64_t g3d_water_wake_center_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_wake_center(*(float *)&params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_water_wake_push_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_wake_push(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                        *(float *)&params[4], *(float *)&params[5], *(float *)&params[6]);
    return 1;
}
int64_t g3d_water_wake_impulse_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_wake_impulse(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); return 1;
}
int64_t g3d_entity_set_wake_bgd(INSTANCE *my, int64_t *params) {
    return g3d_entity_set_wake((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_water_wake_height_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_water_wake_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_water_wake_foam_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_water_wake_foam(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_water_wake_set_style_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_wake_set_style(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_water_hull_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_render_set_hull((int)params[0], *(float *)&params[1], *(float *)&params[2],
                              *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_water_surf_height_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_water_surf_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_water_level_at_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_water_level_at(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_lake_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lake_add(*(float *)&params[0], *(float *)&params[1],
                        *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_lake_add_r_bgd(INSTANCE *my, int64_t *params) {
    return g3d_lake_add_r(*(float *)&params[0], *(float *)&params[1],
                          *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_lake_spill_level_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_lake_spill_level(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_fluid_add_file_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    const char *filename = (const char *)string_get(params[0]);
    int r = g3d_fluid_add_file(filename, *(float *)&params[1]);
    string_discard(params[0]);
    return (int64_t)r;
}
int64_t g3d_fluid_kind_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_fluid_kind(params[0]);
    return __r;
}
int64_t g3d_fluid_style_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_fluid_style(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], *(float *)&params[7], *(float *)&params[8], *(float *)&params[9]);
    return __r;
}
int64_t g3d_water_set_waves_bgd(INSTANCE *my, int64_t *params) {
    float amp = *(float *)&params[0];
    float len = *(float *)&params[1];
    float speed = *(float *)&params[2];
    g3d_water_set_waves(amp, len, speed);
    return 1;
}
int64_t g3d_water_set_color_bgd(INSTANCE *my, int64_t *params) {
    float dr = *(float *)&params[0];
    float dg = *(float *)&params[1];
    float db = *(float *)&params[2];
    float sr = *(float *)&params[3];
    float sg = *(float *)&params[4];
    float sb = *(float *)&params[5];
    g3d_water_set_color(dr, dg, db, sr, sg, sb);
    return 1;
}
int64_t g3d_water_destroy_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_destroy();
    return 1;
}

int64_t g3d_water_set_enabled_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_enabled((int)params[0]);
    return 1;
}
int64_t g3d_water_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = G3D_AS(G3DTexture, params[0]);
    g3d_water_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}
int64_t g3d_fluid_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = G3D_AS(G3DTexture, params[0]);
    g3d_fluid_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}
int64_t g3d_water_set_reflection_bgd(INSTANCE *my, int64_t *params) {
    int enable = (int)params[0];
    float strength = *(float *)&params[1];
    g3d_water_set_reflection(enable, strength);
    return 1;
}
int64_t g3d_water_set_reflection_flip_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_set_reflection_flip((int)params[0]);
    return 1;
}
int64_t g3d_water_ripple_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_ripple(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_water_add_ripple_source_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_add_ripple_source(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_water_clear_ripple_sources_bgd(INSTANCE *my, int64_t *params) {
    (void)params;
    g3d_water_clear_ripple_sources();
    return 1;
}
int64_t g3d_water_splash_bgd(INSTANCE *my, int64_t *params) {
    g3d_water_splash(*(float *)&params[0], *(float *)&params[1],
                     *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_fluid_block_reset_bgd(INSTANCE *my, int64_t *params) {
    (void)params; g3d_fluid_block_reset(); return 1;
}
int64_t g3d_river_block_bgd(INSTANCE *my, int64_t *params) {
    (void)params; return g3d_river_block();
}
int64_t g3d_river_falls_bgd(INSTANCE *my, int64_t *params) {
    (void)params; return g3d_river_falls();
}
int64_t g3d_mirror_create_bgd(INSTANCE *my, int64_t *params) {
    float px = *(float *)&params[0];
    float py = *(float *)&params[1];
    float pz = *(float *)&params[2];
    float nx = *(float *)&params[3];
    float ny = *(float *)&params[4];
    float nz = *(float *)&params[5];
    float w = *(float *)&params[6];
    float h = *(float *)&params[7];
    return (int64_t)g3d_mirror_create(px, py, pz, nx, ny, nz, w, h);
}
int64_t g3d_mirror_set_flip_bgd(INSTANCE *my, int64_t *params) {
    g3d_mirror_set_flip((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_mirror_set_tint_bgd(INSTANCE *my, int64_t *params) {
    int idx = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    g3d_mirror_set_tint(idx, r, g, b);
    return 1;
}
int64_t g3d_mirror_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_mirror_clear();
    return 1;
}
int64_t g3d_mirror_set_distance_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_mirror_set_distance(*(float *)&params[0]);
    return __r;
}
int64_t g3d_instances_create_bgd(INSTANCE *my, int64_t *params) {
    void *mesh = G3D_AS(G3DMesh, params[0])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    void *tex = G3D_AS(G3DTexture, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    return (int64_t)g3d_instances_create(mesh, tex);
}
int64_t g3d_instances_add_bgd(INSTANCE *my, int64_t *params) {
    int group = (int)params[0];
    float x = *(float *)&params[1];
    float y = *(float *)&params[2];
    float z = *(float *)&params[3];
    float yaw = *(float *)&params[4];
    float scale = *(float *)&params[5];
    return (int64_t)g3d_instances_add(group, x, y, z, yaw, scale);
}
int64_t g3d_instances_set_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set((int)params[0], (int)params[1], *(float *)&params[2],
                      *(float *)&params[3], *(float *)&params[4],
                      *(float *)&params[5], *(float *)&params[6]);
    return 1;
}
int64_t g3d_instances_create_skinned_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_instances_create_skinned(G3D_AS(G3DMesh, params[0]),
                                                 G3D_AS(G3DTexture, params[1]),
                                                 G3D_AS(G3DModel, params[2]));
}
int64_t g3d_model_set_gpu_skin_bgd(INSTANCE *my, int64_t *params) {
    g3d_model_set_gpu_skin(G3D_AS(G3DModel, params[0]), (int)params[1]);
    return 1;
}
int64_t g3d_instances_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_wind((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_instances_set_alpha_cut_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_alpha_cut((int)params[0], (int)params[1]);
    return 1;
}
int64_t g3d_set_lod_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_lod(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_lod_screen_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_lod_screen(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_impostor_screen_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_impostor_screen(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_shadow_lod_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_shadow_lod(*(float *)&params[0]);
    return __r;
}
int64_t g3d_set_culling_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_culling(params[0]);
    return __r;
}
int64_t g3d_set_backface_cull_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_backface_cull(params[0]);
    return __r;
}
int64_t g3d_world_rebase_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_world_rebase(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_stream_init_bgd(INSTANCE *my, int64_t *params) {
    g3d_stream_init(*(float *)&params[0], (int)params[1]); return 1;
}
int64_t g3d_stream_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_stream_update(*(float *)&params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_stream_load_count_bgd(INSTANCE *my, int64_t *params)   { return (int64_t)g3d_stream_load_count(); }
int64_t g3d_stream_load_x_bgd(INSTANCE *my, int64_t *params)       { return (int64_t)g3d_stream_load_x((int)params[0]); }
int64_t g3d_stream_load_z_bgd(INSTANCE *my, int64_t *params)       { return (int64_t)g3d_stream_load_z((int)params[0]); }
int64_t g3d_stream_unload_count_bgd(INSTANCE *my, int64_t *params) { return (int64_t)g3d_stream_unload_count(); }
int64_t g3d_stream_unload_x_bgd(INSTANCE *my, int64_t *params)     { return (int64_t)g3d_stream_unload_x((int)params[0]); }
int64_t g3d_stream_unload_z_bgd(INSTANCE *my, int64_t *params)     { return (int64_t)g3d_stream_unload_z((int)params[0]); }
int64_t g3d_stream_loaded_count_bgd(INSTANCE *my, int64_t *params) { return (int64_t)g3d_stream_loaded_count(); }
int64_t g3d_worldgen_set_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_worldgen_height_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_worldgen_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_worldgen_tile_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_worldgen_tile((int)params[0], (int)params[1], (int)params[2],
                                      *(float *)&params[3], (int)params[4],
                                      *(float *)&params[5], *(float *)&params[6],
                                      G3D_AS(G3DTexture, params[7]));
}
int64_t g3d_worldgen_tile_free_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_tile_free((int)params[0]); return 1;
}
int64_t g3d_worldgen_set_water_depth_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set_water_depth(*(float *)&params[0]); return 1;
}
int64_t g3d_worldgen_set_biome_textures_bgd(INSTANCE *my, int64_t *params) {
    g3d_worldgen_set_biome_textures(G3D_AS(G3DTexture, params[0]), G3D_AS(G3DTexture, params[1]),
                                    G3D_AS(G3DTexture, params[2]), G3D_AS(G3DTexture, params[3]),
                                    *(float *)&params[4]);
    return 1;
}
int64_t g3d_instances_set_distance_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_distance((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_instances_set_shadow_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_shadow((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_instances_set_lod_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_set_lod((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_instances_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_instances_clear((int)params[0]);
    return 1;
}
int64_t g3d_instances_count_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_instances_count((int)params[0]);
}
int64_t g3d_scatter_model_bgd(INSTANCE *my, int64_t *params) {
    void *model = G3D_AS(G3DModel, params[0])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    void *terrain = G3D_AS(G3DMesh, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    int count = (int)params[2];
    float area = *(float *)&params[3];
    float target_h = *(float *)&params[4];
    float scale_var = *(float *)&params[5];
    float wind = *(float *)&params[6];
    unsigned int seed = (unsigned int)params[7];
    return (int64_t)g3d_scatter_model(model, terrain, count, area, target_h,
                                      scale_var, wind, seed);
}
int64_t g3d_prefab_create_bgd(INSTANCE *my, int64_t *params) {
    const char *name = (const char *)string_get(params[0]);
    int id = g3d_prefab_create(name);
    string_discard(params[0]);
    return id;
}
int64_t g3d_prefab_add_box_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    float px = *(float *)&params[1], py = *(float *)&params[2], pz = *(float *)&params[3];
    float sx = *(float *)&params[4], sy = *(float *)&params[5], sz = *(float *)&params[6];
    float rx = *(float *)&params[7], ry = *(float *)&params[8], rz = *(float *)&params[9];
    float r = *(float *)&params[10], g = *(float *)&params[11], b = *(float *)&params[12];
    int collider = (int)params[13];
    return g3d_prefab_add_box(prefab, px, py, pz, sx, sy, sz, rx, ry, rz, r, g, b, collider);
}
int64_t g3d_prefab_piece_texture_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    const char *path = (const char *)string_get(params[1]);
    g3d_prefab_piece_texture(prefab, path);
    string_discard(params[1]);
    return 1;
}
int64_t g3d_prefab_save_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    const char *file = (const char *)string_get(params[1]);
    int r = g3d_prefab_save(prefab, file);
    string_discard(params[1]);
    return r;
}
int64_t g3d_prefab_load_bgd(INSTANCE *my, int64_t *params) {
    const char *file = (const char *)string_get(params[0]);
    int id = g3d_prefab_load(file);
    string_discard(params[0]);
    return id;
}
int64_t g3d_prefab_instantiate_bgd(INSTANCE *my, int64_t *params) {
    int prefab = (int)params[0];
    int scene = (int)params[1];
    float x = *(float *)&params[2], y = *(float *)&params[3], z = *(float *)&params[4];
    float yaw = *(float *)&params[5];
    return g3d_prefab_instantiate(prefab, scene, x, y, z, yaw);
}
int64_t g3d_prefab_count_bgd(INSTANCE *my, int64_t *params) {
    return g3d_prefab_count((int)params[0]);
}
int64_t g3d_scene_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();   /* bind the host's device before creating any GPU resource */
    const char *file = (const char *)string_get(params[0]);
    int id = g3d_scene_load(file);
    string_discard(params[0]);
    return id;
}
int64_t g3d_scene_terrain_height_bgd(INSTANCE *my, int64_t *params) {
    float h = g3d_scene_terrain_height(*(float *)&params[0], *(float *)&params[1]);
    return (int64_t) * (int32_t *)&h;
}
int64_t g3d_scene_water_level_bgd(INSTANCE *my, int64_t *params) {
    float l = g3d_scene_water_level();
    return (int64_t) * (int32_t *)&l;
}
int64_t g3d_voxterrain_floor_bgd(INSTANCE *my, int64_t *params) {
    float f = g3d_voxterrain_floor(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return (int64_t) * (int32_t *)&f;
}
int64_t g3d_voxterrain_solid_bgd(INSTANCE *my, int64_t *params) {
    return g3d_voxterrain_solid(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
}
int64_t g3d_voxterrain_blocked_bgd(INSTANCE *my, int64_t *params) {
    return g3d_voxterrain_blocked(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                  *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_voxterrain_worldsize_bgd(INSTANCE *my, int64_t *params) {
    float w = g3d_voxterrain_worldsize();
    return (int64_t) * (int32_t *)&w;
}
int64_t g3d_voxterrain_walk_bgd(INSTANCE *my, int64_t *params) {
    g3d_voxterrain_walk(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                        *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                        *(float *)&params[6], *(float *)&params[7]);
    return 1;
}
int64_t g3d_voxterrain_walkx_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walkx(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_voxterrain_walky_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walky(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_voxterrain_walkz_bgd(INSTANCE *my, int64_t *params) { float v = g3d_voxterrain_walkz(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_has_spawn_bgd(INSTANCE *my, int64_t *params) { return g3d_scene_has_spawn(); }
int64_t g3d_scene_spawn_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_x(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_spawn_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_y(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_spawn_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_spawn_z(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_radius_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_radius(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_height_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_height(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_scene_player_climb_bgd(INSTANCE *my, int64_t *params) { float v = g3d_scene_player_climb(); return (int64_t) * (int32_t *)&v; }
int64_t g3d_pick_terrain_bgd(INSTANCE *my, int64_t *params) {
    extern G3DCamera *g3d_bgd_camera_get(int id);
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    float sx = *(float *)&params[1];
    float sy = *(float *)&params[2];
    float w = *(float *)&params[3];
    float h = *(float *)&params[4];
    G3DMesh *terrain = G3D_AS(G3DMesh, params[5])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    return g3d_pick_terrain(cam, sx, sy, w, h, terrain);
}
int64_t g3d_pick_entity_bgd(INSTANCE *my, int64_t *params) {
    extern G3DCamera *g3d_bgd_camera_get(int id);
    G3DCamera *cam = g3d_bgd_camera_get((int)params[0]);
    float sx = *(float *)&params[1];
    float sy = *(float *)&params[2];
    float w = *(float *)&params[3];
    float h = *(float *)&params[4];
    return g3d_pick_entity(cam, sx, sy, w, h);   /* hit point via g3d_pick_x/y/z */
}
int64_t g3d_pick_x_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_x(); return (int64_t) * (int32_t *)&v;
}
int64_t g3d_pick_y_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_y(); return (int64_t) * (int32_t *)&v;
}
int64_t g3d_pick_z_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_pick_z(); return (int64_t) * (int32_t *)&v;
}
int64_t g3d_paint_create_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = g3d_paint_create((int)params[0], (int)params[1]);
    return (int64_t)(intptr_t)c;
}
int64_t g3d_paint_fill_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = G3D_AS(G3DPaintCanvas, params[0]);
    G3DTexture *src = G3D_AS(G3DTexture, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    float tiling = *(float *)&params[2];
    g3d_paint_fill(c, src, tiling);
    g3d_paint_upload(c);
    return 1;
}
int64_t g3d_terrain_paint_bgd(INSTANCE *my, int64_t *params) {
    G3DMesh *terrain = G3D_AS(G3DMesh, params[0]);
    G3DPaintCanvas *c = G3D_AS(G3DPaintCanvas, params[1]);
    G3DTexture *src = G3D_AS(G3DTexture, params[2])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    float st = *(float *)&params[3];
    float wx = *(float *)&params[4];
    float wz = *(float *)&params[5];
    float radius = *(float *)&params[6];
    float opacity = *(float *)&params[7];
    return g3d_terrain_paint(terrain, c, src, st, wx, wz, radius, opacity);
}
int64_t g3d_paint_get_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = G3D_AS(G3DPaintCanvas, params[0]);
    return (int64_t)(intptr_t)g3d_paint_get_texture(c);
}
int64_t g3d_paint_save_bgd(INSTANCE *my, int64_t *params) {
    G3DPaintCanvas *c = G3D_AS(G3DPaintCanvas, params[0]);
    const char *file = (const char *)string_get(params[1]);
    int r = g3d_paint_save(c, file);
    string_discard(params[1]);
    return r;
}
int64_t g3d_cloth_create_bgd(INSTANCE *my, int64_t *params) {
    float w = *(float *)&params[0], h = *(float *)&params[1];
    int nx = (int)params[2], ny = (int)params[3];
    float px = *(float *)&params[4], py = *(float *)&params[5], pz = *(float *)&params[6];
    return g3d_cloth_create(w, h, nx, ny, px, py, pz);
}
int64_t g3d_cloth_create_oriented_bgd(INSTANCE *my, int64_t *params) {
    float w = *(float *)&params[0], h = *(float *)&params[1];
    int nx = (int)params[2], ny = (int)params[3];
    float px = *(float *)&params[4], py = *(float *)&params[5], pz = *(float *)&params[6];
    float dirx = *(float *)&params[7], dirz = *(float *)&params[8];
    return g3d_cloth_create_oriented(w, h, nx, ny, px, py, pz, dirx, dirz);
}
int64_t g3d_cloth_pin_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_pin((int)params[0], (int)params[1]); return 1;
}
int64_t g3d_cloth_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_wind((int)params[0], *(float *)&params[1], *(float *)&params[2],
                       *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_cloth_set_collider_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_collider((int)params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_cloth_set_capsule_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_capsule((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3],
                          *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], *(float *)&params[7],
                          *(float *)&params[8]);
    return 1;
}
int64_t g3d_cloth_set_way_out_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_way_out((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_cloth_set_pushes_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_set_pushes((int)params[0], (int)params[1]); return 1;
}
int64_t g3d_cloth_clear_collider_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_clear_collider((int)params[0]); return 1;
}
int64_t g3d_cloth_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *t = G3D_AS(G3DTexture, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    g3d_cloth_set_texture_tex((int)params[0], t);
    return 1;
}
int64_t g3d_rope_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                           (int)params[6], *(float *)&params[7], *(float *)&params[8]);
}
int64_t g3d_rope_pin_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_pin((int)params[0], (int)params[1], (int)params[2]); return 1;
}
int64_t g3d_rope_pin_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_pin_move((int)params[0], (int)params[1],
                      *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_rope_set_texture_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_set_texture((int)params[0], (unsigned int)params[1]); return 1;
}
int64_t g3d_rope_set_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_set((int)params[0], (int)params[1], *(float *)&params[2]);
}
int64_t g3d_rope_get_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_rope_get((int)params[0], (int)params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rope_set_model_bgd(INSTANCE *my, int64_t *params) {
    void *model = G3D_AS(G3DModel, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    return g3d_rope_set_model((int)params[0], model);
}
int64_t g3d_rope_set_piece_length_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_set_piece_length((int)params[0], *(float *)&params[1]);
}
int64_t g3d_rope_grab_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_grab(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6], *(float *)&params[7]);
}
int64_t g3d_rope_hang_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_hang((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]); return 1;
}
int64_t g3d_rope_hang_push_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_hang_push((int)params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_animator_node_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_node_pos((int)params[0], (int)params[1], 0);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_node_y_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_node_pos((int)params[0], (int)params[1], 1);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_node_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_node_pos((int)params[0], (int)params[1], 2);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rope_release_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_release((int)params[0]); return 1;
}
int64_t g3d_rope_points_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rope_points((int)params[0]);
}
int64_t g3d_rope_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_rope_x(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rope_y_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_rope_y(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rope_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_rope_z(params[0], params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_rope_load_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_load((int)params[0], (int)params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_rope_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_update((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_rope_set_wind_bgd(INSTANCE *my, int64_t *params) {
    g3d_rope_set_wind((int)params[0], *(float *)&params[1], *(float *)&params[2],
                      *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_rope_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_rope_destroy(id); return 1; }   /* ALL_* */
   
    g3d_rope_destroy((int)params[0]); return 1;
}
int64_t g3d_cloth_pin_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_pin_move((int)params[0], (int)params[1], (int)params[2],
                       *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_cloth_push_capsule_bgd(INSTANCE *my, int64_t *params) {
    return g3d_cloth_push_capsule(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                  *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                                  *(float *)&params[6]);
}
int64_t g3d_cloth_push_bgd(INSTANCE *my, int64_t *params) {
    return g3d_cloth_push(*(float *)&params[0], *(float *)&params[1],
                          *(float *)&params[2], *(float *)&params[3]);
}
int64_t g3d_cloth_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_cloth_update((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_scatter_mesh_bgd(INSTANCE *my, int64_t *params) {
    void *mesh = G3D_AS(G3DMesh, params[0])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    void *tex = G3D_AS(G3DTexture, params[1])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    void *terrain = G3D_AS(G3DMesh, params[2])  /* 0/-1 = none; on Android arm64 valid pointers are < 0 (tagged) */;
    int count = (int)params[3];
    float area = *(float *)&params[4];
    float smin = *(float *)&params[5];
    float smax = *(float *)&params[6];
    float wind = *(float *)&params[7];
    unsigned int seed = (unsigned int)params[8];
    return (int64_t)g3d_scatter_mesh(mesh, tex, terrain, count, area, smin, smax,
                                     wind, seed);
}
int64_t g3d_cascade_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_cascade_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                           *(float *)&params[4], *(float *)&params[5], *(float *)&params[6]);
}
int64_t g3d_cascade_set_style_bgd(INSTANCE *my, int64_t *params) {
    g3d_cascade_set_style((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_cascade_set_launch_bgd(INSTANCE *my, int64_t *params) {
    g3d_cascade_set_launch((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_cascade_set_obstacle_bgd(INSTANCE *my, int64_t *params) {
    g3d_cascade_set_obstacle((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                             *(float *)&params[4]);
    return 1;
}

int64_t g3d_cascade_set_volume_bgd(INSTANCE *my, int64_t *params) {
    g3d_cascade_set_volume((int)params[0], *(float *)&params[1]);
    return 1;
}

int64_t g3d_cascade_set_color_bgd(INSTANCE *my, int64_t *params) {
    g3d_cascade_set_color((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_cascade_remove_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_cascade_remove(id); return 1; }   /* ALL_* */
    g3d_cascade_remove((int)params[0]); return 1; }
int64_t g3d_cascade_clear_bgd(INSTANCE *my, int64_t *params) { g3d_cascade_clear(); return 1; }
int64_t g3d_flow_add_bgd(INSTANCE *my, int64_t *params) {
    float tx = *(float *)&params[0];
    float ty = *(float *)&params[1];
    float tz = *(float *)&params[2];
    float bx = *(float *)&params[3];
    float by = *(float *)&params[4];
    float bz = *(float *)&params[5];
    float width = *(float *)&params[6];
    float speed = *(float *)&params[7];
    float tiling = *(float *)&params[8];
    return g3d_flow_add(tx, ty, tz, bx, by, bz, width, speed, tiling);
}
int64_t g3d_flow_add_river_bgd(INSTANCE *my, int64_t *params) {
    void *terrain = G3D_AS(G3DMesh, params[0]);
    float x0 = *(float *)&params[1];
    float z0 = *(float *)&params[2];
    float x1 = *(float *)&params[3];
    float z1 = *(float *)&params[4];
    float width = *(float *)&params[5];
    float y_offset = *(float *)&params[6];
    float speed = *(float *)&params[7];
    float tiling = *(float *)&params[8];
    return g3d_flow_add_river(terrain, x0, z0, x1, z1, width, y_offset, speed,
                              tiling);
}
int64_t g3d_flow_set_texture_bgd(INSTANCE *my, int64_t *params) {
    G3DTexture *tex = G3D_AS(G3DTexture, params[0]);
    g3d_flow_set_texture(tex ? tex->gl_handle : 0);
    return 1;
}
int64_t g3d_flow_set_color_bgd(INSTANCE *my, int64_t *params) {
    float r = *(float *)&params[0];
    float g = *(float *)&params[1];
    float b = *(float *)&params[2];
    g3d_flow_set_color(r, g, b);
    return 1;
}
int64_t g3d_flow_set_foam_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_set_foam(*(float *)&params[0]);
    return 1;
}
int64_t g3d_flow_set_speed_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_set_speed(*(float *)&params[0]);
    return 1;
}
int64_t g3d_waterfall_add_bgd(INSTANCE *my, int64_t *params) {
    return g3d_waterfall_add(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                             *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                             *(float *)&params[6]);
}
int64_t g3d_flow_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_flow_clear();
    return 1;
}
int64_t g3d_flow_set_clip_bgd(INSTANCE *my, int64_t *params) {
    float y = *(float *)&params[0];
    g3d_flow_set_clip(y);
    return 1;
}
int64_t g3d_particles_create_bgd(INSTANCE *my, int64_t *params) {
    float x = *(float *)&params[0];
    float y = *(float *)&params[1];
    float z = *(float *)&params[2];
    float ex = *(float *)&params[3];
    float ey = *(float *)&params[4];
    float ez = *(float *)&params[5];
    float vx = *(float *)&params[6];
    float vy = *(float *)&params[7];
    float vz = *(float *)&params[8];
    float spread = *(float *)&params[9];
    float gravity = *(float *)&params[10];
    float size = *(float *)&params[11];
    float life = *(float *)&params[12];
    int count = (int)params[13];
    return g3d_particles_create(x, y, z, ex, ey, ez, vx, vy, vz, spread, gravity,
                                size, life, count);
}
int64_t g3d_particles_set_color_bgd(INSTANCE *my, int64_t *params) {
    int id = (int)params[0];
    float r = *(float *)&params[1];
    float g = *(float *)&params[2];
    float b = *(float *)&params[3];
    g3d_particles_set_color(id, r, g, b);
    return 1;
}
int64_t g3d_particles_set_floor_bgd(INSTANCE *my, int64_t *params) {
    int id = (int)params[0];
    float y = *(float *)&params[1];
    g3d_particles_set_floor(id, y);
    return 1;
}
int64_t g3d_particles_set_origin_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_set_origin((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_particles_set_velocity_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_set_velocity((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_particles_set_rate_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_set_rate((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_particles_set_style_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_set_style((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_particles_clear_bgd(INSTANCE *my, int64_t *params) {
    g3d_particles_clear();
    return 1;
}
int64_t g3d_light_create_type_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    int64_t __r = g3d_light_create_type(params[0]);
    return __r;
}
int64_t g3d_light_create_bgd(INSTANCE *my, int64_t *params) {
    g3d_ensure_init();
    int64_t __r = g3d_light_create((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_light_set_position_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_position((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_light_set_direction_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_direction((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_light_set_intensity_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_intensity((int)params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_light_set_color_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_color((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return __r;
}
int64_t g3d_set_sun_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_set_sun(*(float *)&params[0]);
    return __r;
}
int64_t g3d_light_set_range_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_range((int)params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_light_set_cone_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_cone((int)params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_light_enable_shadow_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_enable_shadow((int)params[0], (int)params[1]);
    return __r;
}
int64_t g3d_light_set_shadow_quality_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_light_set_shadow_quality((int)params[0], (int)params[1]);
    return __r;
}
int64_t g3d_camera_set_projection_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_set_projection(params[0], params[1]);
    return __r;
}
int64_t g3d_camera_set_fov_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_set_fov(params[0], *(float *)&params[1]);
    return __r;
}
int64_t g3d_camera_set_clip_bgd(INSTANCE *my, int64_t *params) {
    int64_t __r = g3d_camera_set_clip(params[0], *(float *)&params[1], *(float *)&params[2]);
    return __r;
}
int64_t g3d_char_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_char_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_char_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_char_destroy(id); return 1; }   /* ALL_* */
    g3d_char_destroy((int)params[0]); return 1; }
int64_t g3d_char_move_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_move((int)params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_jump_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_jump((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_char_set_water_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_water((int)params[0], (int)params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_update((int)params[0], *(float *)&params[1]); return 1;
}
int64_t g3d_char_set_push_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_push((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_char_set_position_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_position((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_char_set_tuning_bgd(INSTANCE *my, int64_t *params) {
    g3d_char_set_tuning((int)params[0], *(float *)&params[1], *(float *)&params[2]); return 1;
}
int64_t g3d_char_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_char_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_char_grounded_bgd(INSTANCE *my, int64_t *params) { return g3d_char_grounded((int)params[0]); }
int64_t g3d_physics_set_gravity_bgd(INSTANCE *my, int64_t *params) { g3d_physics_set_gravity(*(float *)&params[0]); return 1; }
int64_t g3d_camera_safe_distance_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_camera_safe_distance(*(float *)&params[0], *(float *)&params[1],
                                       *(float *)&params[2], *(float *)&params[3],
                                       *(float *)&params[4], *(float *)&params[5],
                                       *(float *)&params[6], *(float *)&params[7]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_debug_line_bgd(INSTANCE *my, int64_t *params) {
    return g3d_debug_line(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                          *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                          (int)params[6], (int)params[7], (int)params[8]);
}
int64_t g3d_debug_clear_bgd(INSTANCE *my, int64_t *params) { g3d_debug_clear(); return 1; }
int64_t g3d_collider_add_box_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_box(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_collider_clear_bgd(INSTANCE *my, int64_t *params) { g3d_collider_clear(); return 1; }
#ifdef USE_JOLT
extern void g3d_jolt_set_ground(int on);
int64_t g3d_jolt_ground_bgd(INSTANCE *my, int64_t *params) { g3d_jolt_set_ground((int)params[0]); return 1; }
extern float g3d_jolt_ray_dist(float ox, float oy, float oz, float dx, float dy, float dz, float maxd);
int64_t g3d_wall_ray_bgd(INSTANCE *my, int64_t *params) {
    float v = g3d_jolt_ray_dist(*(float*)&params[0], *(float*)&params[1], *(float*)&params[2], *(float*)&params[3], *(float*)&params[4], *(float*)&params[5], *(float*)&params[6]);
    return (int64_t) * (int32_t *)&v;
}
int64_t g3d_collider_add_model_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_model(G3D_AS(G3DModel, params[0]), *(float*)&params[1],
                                  *(float*)&params[2], *(float*)&params[3], *(float*)&params[4]);
}
int64_t g3d_collider_add_model_yaw_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_model_yaw(G3D_AS(G3DModel, params[0]), *(float*)&params[1], *(float*)&params[2],
                                      *(float*)&params[3], *(float*)&params[4], *(float*)&params[5]);
}
int64_t g3d_rigidbody_create_convex_model_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_convex_model(*(float*)&params[0], *(float*)&params[1],
                                             *(float*)&params[2], G3D_AS(G3DModel, params[3]),
                                             *(float*)&params[4], *(float*)&params[5]);
}
#else
int64_t g3d_jolt_ground_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return 0; }
int64_t g3d_wall_ray_bgd(INSTANCE *my, int64_t *params) { (void)my; float v = *(float*)&params[6]; return (int64_t) * (int32_t *)&v; }
int64_t g3d_collider_add_model_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
int64_t g3d_collider_add_model_yaw_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
int64_t g3d_rigidbody_create_convex_model_bgd(INSTANCE *my, int64_t *params) { (void)my; (void)params; return -1; }
#endif
#include "libmod_3d_ledge.h"
int64_t g3d_ledge_set_bgd(INSTANCE *my, int64_t *params) {
    g3d_ledge_set(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_ledge_find_bgd(INSTANCE *my, int64_t *params) {
    return g3d_ledge_find(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                          *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_ledge_x_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ledge_x();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_ledge_y_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ledge_y();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_ledge_z_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_ledge_z();
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_scatter_clear_bgd(INSTANCE *my, int64_t *params) { g3d_scatter_clear(); return 1; }
int64_t g3d_zone_clear_bgd(INSTANCE *my, int64_t *params) { g3d_zone_clear(); return 1; }
int64_t g3d_watersim_clear_sources_bgd(INSTANCE *my, int64_t *params) { g3d_watersim_clear_sources(); return 1; }
int64_t g3d_char_clear_all_bgd(INSTANCE *my, int64_t *params) { g3d_char_clear_all(); return 1; }
int64_t g3d_vehicle_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_vehicle_create(*(float *)&params[0], *(float *)&params[1],
                              *(float *)&params[2], G3D_MD2RAD(*(float *)&params[3]));
}
int64_t g3d_vehicle_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_vehicle_destroy(id); return 1; }   /* ALL_* */
    g3d_vehicle_destroy((int)params[0]); return 1; }
int64_t g3d_vehicle_update_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_update((int)params[0], *(float *)&params[1], *(float *)&params[2],
                       *(float *)&params[3], *(float *)&params[4]);
    return 1;
}
int64_t g3d_vehicle_set_geometry_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_set_geometry((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_vehicle_set_tuning_bgd(INSTANCE *my, int64_t *params) {
    g3d_vehicle_set_tuning((int)params[0], *(float *)&params[1], *(float *)&params[2],
                           *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
    return 1;
}
int64_t g3d_vehicle_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_yaw_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_yaw((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_pitch_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_pitch((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_roll_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_vehicle_roll((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_vehicle_speed_bgd(INSTANCE *my, int64_t *params) { float v = g3d_vehicle_speed((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_create_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                *(float *)&params[3], *(float *)&params[4], *(float *)&params[5],
                                *(float *)&params[6]);
}
int64_t g3d_rigidbody_create_sphere_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_sphere(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                       *(float *)&params[3], *(float *)&params[4]);
}
int64_t g3d_rigidbody_create_capsule_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_capsule(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                        *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_create_cylinder_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_cylinder(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                         *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_create_convex_bgd(INSTANCE *my, int64_t *params) {
    return g3d_rigidbody_create_convex(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2],
                                       G3D_AS(G3DModel, params[3]), (int)params[4],
                                       *(float *)&params[5], *(float *)&params[6]);
}
int64_t g3d_rigidbody_set_ccd_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_ccd((int)params[0], (int)params[1]); return 1;
}
int64_t g3d_collider_add_mesh_bgd(INSTANCE *my, int64_t *params) {
    return g3d_collider_add_mesh(G3D_AS(G3DModel, params[0]), (int)params[1],
                                 *(float *)&params[2], *(float *)&params[3],
                                 *(float *)&params[4], *(float *)&params[5]);
}
int64_t g3d_rigidbody_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_rigidbody_destroy(id); return 1; }   /* ALL_* */
    g3d_rigidbody_destroy((int)params[0]); return 1; }
int64_t g3d_rigidbody_clear_bgd(INSTANCE *my, int64_t *params) { g3d_rigidbody_clear(); return 1; }
int64_t g3d_rigidbody_step_bgd(INSTANCE *my, int64_t *params) { g3d_rigidbody_step(*(float *)&params[0]); return 1; }
int64_t g3d_rigidbody_apply_impulse_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_apply_impulse((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_buoyancy_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_buoyancy((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_set_upright_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_upright((int)params[0], *(float *)&params[1]);
    return 1;
}
int64_t g3d_rigidbody_apply_angular_impulse_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_apply_angular_impulse((int)params[0], *(float *)&params[1],
                                        *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_damping_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_damping((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_set_velocity_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_velocity((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_set_bounce_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_bounce((int)params[0], *(float *)&params[1], *(float *)&params[2]);
    return 1;
}
int64_t g3d_rigidbody_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_grounded_bgd(INSTANCE *my, int64_t *params) { return g3d_rigidbody_grounded((int)params[0]); }
int64_t g3d_rigidbody_set_angular_velocity_bgd(INSTANCE *my, int64_t *params) {
    g3d_rigidbody_set_angular_velocity((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]);
    return 1;
}
int64_t g3d_rigidbody_angle_x_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_x((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_angle_y_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_y((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_angle_z_bgd(INSTANCE *my, int64_t *params) { float v = G3D_RAD2MD(g3d_rigidbody_angle_z((int)params[0])); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_x_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_x((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_y_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_y((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_rigidbody_render_z_bgd(INSTANCE *my, int64_t *params) { float v = g3d_rigidbody_render_z((int)params[0]); return (int64_t) * (int32_t *)&v; }
int64_t g3d_road_create_bgd(INSTANCE *my, int64_t *params)  { return g3d_road_create((int)params[0]); }
int64_t g3d_road_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_road_destroy(id); return 1; }   /* ALL_* */
    g3d_road_destroy((int)params[0]); return 1; }
int64_t g3d_road_clear_bgd(INSTANCE *my, int64_t *params)   { g3d_road_clear(); return 1; }
int64_t g3d_road_add_node_bgd(INSTANCE *my, int64_t *params) {
    return g3d_road_add_node((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3],
                             *(float *)&params[4], *(float *)&params[5], (int)params[6], *(float *)&params[7], (int)params[8]);
}
int64_t g3d_road_set_tangent_bgd(INSTANCE *my, int64_t *params) { g3d_road_set_tangent((int)params[0], (int)params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }
int64_t g3d_road_build_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_build((int)params[0]); }
int64_t g3d_road_count_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_count(); }
int64_t g3d_road_nodes_bgd(INSTANCE *my, int64_t *params)   { return g3d_road_nodes((int)params[0]); }
int64_t g3d_road_closed_bgd(INSTANCE *my, int64_t *params)  { return g3d_road_closed((int)params[0]); }
int64_t g3d_road_length_bgd(INSTANCE *my, int64_t *params)  { return G3D_RF(g3d_road_length((int)params[0])); }
int64_t g3d_road_x_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_x((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_y_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_y((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_z_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_z((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_yaw_bgd(INSTANCE *my, int64_t *params)     { return G3D_RF(G3D_RAD2MD(g3d_road_yaw((int)params[0], *(float *)&params[1]))); }
int64_t g3d_road_width_bgd(INSTANCE *my, int64_t *params)   { return G3D_RF(g3d_road_width((int)params[0], *(float *)&params[1])); }
int64_t g3d_road_surface_bgd(INSTANCE *my, int64_t *params) { return g3d_road_surface((int)params[0], *(float *)&params[1]); }
int64_t g3d_road_nearest_near_bgd(INSTANCE *my, int64_t *params) { return g3d_road_nearest_near((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]); }
int64_t g3d_road_nearest_bgd(INSTANCE *my, int64_t *params) { return g3d_road_nearest(*(float *)&params[0], *(float *)&params[1]); }
int64_t g3d_road_near_dist_bgd(INSTANCE *my, int64_t *params)    { return G3D_RF(g3d_road_near_dist()); }
int64_t g3d_road_near_offset_bgd(INSTANCE *my, int64_t *params)  { return G3D_RF(g3d_road_near_offset()); }
int64_t g3d_road_near_y_bgd(INSTANCE *my, int64_t *params)       { return G3D_RF(g3d_road_near_y()); }
int64_t g3d_road_near_width_bgd(INSTANCE *my, int64_t *params)   { return G3D_RF(g3d_road_near_width()); }
int64_t g3d_road_near_surface_bgd(INSTANCE *my, int64_t *params) { return g3d_road_near_surface(); }
int64_t g3d_road_near_on_bgd(INSTANCE *my, int64_t *params)      { return g3d_road_near_on(); }
int64_t g3d_road_near_yaw_bgd(INSTANCE *my, int64_t *params)     { return G3D_RF(G3D_RAD2MD(g3d_road_near_yaw())); }
int64_t g3d_road_show_bgd(INSTANCE *my, int64_t *params)       { return g3d_road_show((int)params[0], (int)params[1]); }
int64_t g3d_road_set_ground_bgd(INSTANCE *my, int64_t *params) { g3d_road_set_ground((int)params[0], (int)params[1]); return 1; }
int64_t g3d_road_hide_bgd(INSTANCE *my, int64_t *params)       { g3d_road_hide((int)params[0]); return 1; }
int64_t g3d_road_entity_bgd(INSTANCE *my, int64_t *params)     { return g3d_road_entity((int)params[0], (int)params[1]); }
int64_t g3d_road_set_color_bgd(INSTANCE *my, int64_t *params)  { g3d_road_set_color((int)params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }

extern void g3d_prof_mark_pub(const char *name);
static int g3d_object_info(void *what, REGION *clip, int64_t *key, int64_t *ready) {
    g3d_prof_mark_pub("A_script_exec+frame_start");
    *key = INT64_MAX; /* Highest Z -> draws first / at the bottom */
    *ready = 1;
    { static int n = 0; if (n < 4) { n++; g3d_log(G3D_LOG_DEBUG, "object_info #%d scaled=%dx%d init=%d\n", n, (int)renderer_scaled_width, (int)renderer_scaled_height, g3d_engine_initialized()); } }

    if (!renderer_scaled_width || !renderer_scaled_height)
        return 0;
    {   /* the 3D needs SDL_gpu's OpenGL context, or its Vulkan with the shared device */
        if (!g3d_host_backend_ready()) {
            const char *r = G3D_HOST_RENDERER();
            static int avisado = 0;
            if (!avisado && r && *r) { avisado = 1; g3d_log(G3D_LOG_ERROR, "the 3D cannot draw on a '%s' window: nothing is drawn (use set_mode(w, h, MODE_OPENGL) or VIDEO_RENDERER=opengl)\n", r); }
            return 0;
        }
    }

    /* Initialize the engine on the first frame if not done yet */
    if (!g3d_engine_initialized()) {
        g3d_engine_init(renderer_scaled_width, renderer_scaled_height);
    }

    /* Keep the 3D viewport in sync with BGD's scaled physical viewport */
#ifdef G3D_VK_HOST
    if (g3d_vkh) {   /* its own image, at physical size; drawn later where it belongs */
        rhi_vk_host_resize((int)renderer_scaled_width, (int)renderer_scaled_height);
        g3d_renderer_set_viewport_physical(0, 0, (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);
        return 1;
    }
#endif
    g3d_renderer_set_viewport_physical((uint32_t)renderer_offset_x, (uint32_t)renderer_offset_y,
                                       (uint32_t)renderer_scaled_width, (uint32_t)renderer_scaled_height);

    return 1;
}

#ifndef G3D_HOST_NO_DEFERRED_CLEAR
extern int gr_defer_clear;
#endif
#ifdef __BGD3__
#include <bgdcore/sdl_interop.h>
#include <GL/gl.h>
#endif
static void g3d_object_draw(void *what, REGION *clip) {
    g3d_prof_mark_pub("B_info_to_draw(2d_below)");
    { static int n = 0; if (n < 4) { n++; g3d_log(G3D_LOG_DEBUG, "object_draw #%d init=%d\n", n, g3d_engine_initialized()); } }
#ifdef G3D_VK_HOST
    if (g3d_engine_initialized() && g3d_vkh) {
        rhi_vk_begin_frame();
        g3d_engine_render();
        rhi_vk_present();          /* into sdl-gpu's queue: its GPU_Flip comes later */
        g3d_vkh_blit();
        g3d_prof_mark_pub("C_after_3d_reset");
        return;
    }
#endif
    if (g3d_engine_initialized()) {
        /* Flush any queued 2D rendering (e.g. GPU_Clear or background map) */
        GPU_FlushBlitBuffer();

#ifdef __BGD3__
        /* BennuGD3 may be drawing into an offscreen target that it blits over the window when presenting:
           render into the framebuffer SDL_gpu has bound, not always into the window. */
        {
            GLint fbo = 0;
            glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &fbo);
            g3d_renderer_set_target((uint32_t)fbo);
            g3d_renderer_set_flip(0);   /* SDL_gpu targets keep the GL orientation */
            if (fbo && bgc_gfx_gRenderer)
                g3d_renderer_set_viewport_physical(0, 0, (uint32_t)bgc_gfx_gRenderer->w, (uint32_t)bgc_gfx_gRenderer->h);
        }
#endif
        /* Render directly into FBO 0 */
        g3d_engine_render();

        /* Reset SDL_gpu state so 2D sprites can draw correctly on top */
        GPU_ResetRendererState();
#if (defined(__PROSPERO__) || defined(__vita__)) && !defined(G3D_HOST_NO_DEFERRED_CLEAR)
        gr_defer_clear = 1;   /* next frame: the 3D resolve clears the screen late (see g_frame.c) */
#endif
    }
    g3d_prof_mark_pub("C_after_3d_reset");
}

/* ============================================================================
   PROCESS INSTANCE HOOK — called by libbggfx for every C_3D process each frame
   (during the info phase, before draw). Syncs 3D transforms from local vars.
   ============================================================================
 */

static void g3d_process_instance_hook( INSTANCE * i ) {
    int64_t csubtype = LOCQWORD( libmod_3d, i, LOC3D_CSUBTYPE );
    int entity_id = (int) LOCQWORD( libmod_3d, i, LOC3D_ENTITY );

    /* The 'entity' local is -1 while the process binds no entity. Careful:
       0 can NOT be used as "unbound", because cameras, lights and entities start
       numbering at 0, and the FIRST of each type has a legitimate id 0. With 0 as
       the sentinel, that first camera/light was not drawn (black screen with the
       camera as a process). */
    if ( entity_id < 0 ) return;

    /* World-space position from standard x/y/z BGD locals */
    float px = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDX );
    float py = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDY );
    float pz = (float) LOCDOUBLE( libmod_3d, i, LOC3D_COORDZ );

    /* Rotation — stored as BGD millidegrees, convert to radians */
    float rx = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_X ) );
    float ry = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_Y ) );
    float rz = G3D_MD2RAD( LOCDOUBLE( libmod_3d, i, LOC3D_ANGLE_Z ) );

    /* Scale — same priority logic as 2D: scale_x/y/z > size_x/size_y > size */
    double size = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE );
    double sx = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_X );
    double sy = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_Y );
    double sz = LOCDOUBLE( libmod_3d, i, LOC3D_SIZE_Z );
    sx = ( sx != 100.0 ) ? sx : size;
    sy = ( sy != 100.0 ) ? sy : size;
    sz = ( sz != 100.0 ) ? sz : size;
    /* Convert percentage to factor (100 = 1.0) */
    float fsx = (float)( sx * 0.01 );
    float fsy = (float)( sy * 0.01 );
    float fsz = (float)( sz * 0.01 );

    /* Target for Lights / Cameras */
    float tx = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X );
    float ty = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y );
    float tz = (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z );

    switch ( csubtype ) {
        case 1: { /* C3D_ENTITY */
            g3d_entity_impl_set_position( entity_id, px, py, pz );
            g3d_entity_impl_set_rotation( entity_id, rx, ry, rz );
            g3d_entity_impl_set_scale(    entity_id, fsx, fsy, fsz );
            /* Standard BennuGD per-graphic locals -> obeyed automatically. */
            g3d_entity_impl_set_alpha( entity_id, LOCBYTE( libmod_3d, i, LOC3D_ALPHA ) / 255.0f );
            g3d_entity_impl_set_color( entity_id,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f,
                                       LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f );
            int bmode = (int) LOCINT64( libmod_3d, i, LOC3D_BLENDMODE );
            g3d_entity_impl_set_blend( entity_id, bmode );
            if ( bmode == G3D_BLEND_CUSTOM )
                g3d_entity_impl_set_blend_custom( entity_id,
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_SRC_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_DST_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_SRC_ALPHA ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_DST_ALPHA ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_EQ_RGB ),
                    (int) LOCINT64( libmod_3d, i, LOC3D_BLEND_EQ_ALPHA ) );
            break;
        }
        case 6: { /* C3D_SPRITE: a BennuGD2 2D graphic planted in the 3D world */
            g3d_sprite_set_position( entity_id, px, py, pz );
            g3d_sprite_set_scale( entity_id, fsy );      /* the 'size' local */
            g3d_sprite_set_tint( entity_id,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f,
                                 LOCBYTE( libmod_3d, i, LOC3D_ALPHA ) / 255.0f );
            g3d_sprite_set_flip( entity_id, ( LOCINT64( libmod_3d, i, LOC3D_FLAGS ) & 1 ) ? 1 : 0 );

            g3d_sprite_set_grid( entity_id,
                                 (int) LOCINT64( libmod_3d, i, LOC3D_SPR_COLS ),
                                 (int) LOCINT64( libmod_3d, i, LOC3D_SPR_ROWS ) );
            g3d_sprite_set_frame( entity_id, (int) LOCINT64( libmod_3d, i, LOC3D_SPR_FRAME ) );

            /* The graphic rules, as in 2D: the GRAPH already loaded by BennuGD2
               (fpg_load/map_load) is taken and ITS OWN OpenGL texture is used,
               loading nothing twice. Changing 'graph' = changing the frame. */
            int64_t gfile  = LOCINT64( libmod_3d, i, LOC3D_FILE );
            int64_t ggraph = LOCINT64( libmod_3d, i, LOC3D_GRAPH );
            if ( ggraph ) {
                GRAPH * gr = bitmap_get( gfile, ggraph );
#ifdef USE_SDL2_GPU
                /* gr->tex is SDL_gpu's GPU_Image (w/h/texture_w/texture_h and
                   GPU_GetTextureHandle) - only exists in that representation
                   when BennuGD2 itself renders through SDL_gpu. On a plain
                   USE_SDL2 build gr->tex is a different, opaque type, so this
                   C3D_SPRITE texture bridge has nothing to attach to there;
                   the sprite still gets position/scale/tint/frame above, it
                   just renders untextured instead of using its 2D graphic. */
                if ( gr && gr->tex && !g3d_vkh ) {   /* with Vulkan, GPU_GetTextureHandle gives a VkImage: not used yet */
                    /* The texture may be larger than the graphic (padded to a
                       power of two), so the cut is proportional. */
                    float uw = gr->tex->texture_w ? (float)gr->tex->w / (float)gr->tex->texture_w : 1.0f;
                    float vh = gr->tex->texture_h ? (float)gr->tex->h / (float)gr->tex->texture_h : 1.0f;
                    g3d_sprite_set_texture( entity_id,
                                            (unsigned int) GPU_GetTextureHandle( gr->tex ),
                                            (int) gr->width, (int) gr->height, uw, vh );
                    /* Control point 0 (center_set) is the one planted at x,y,z:
                       put it at the feet and the character stands on the
                       ground. Without it, bottom center. */
                    if ( gr->ncpoints > 0 && gr->cpoints &&
                         gr->cpoints[0].x != CPOINT_UNDEFINED && gr->width && gr->height )
                        g3d_sprite_set_anchor( entity_id,
                                               (float) gr->cpoints[0].x / (float) gr->width,
                                               (float) gr->cpoints[0].y / (float) gr->height );
                }
#else
                (void) gr;
#endif
            }
            break;
        }
        case 5: { /* C3D_WATER: the process IS the water of the world */
            /* All these settings are cheap writes -- they store a value the shader
               reads. If any of them started triggering heavy work it would have
               to compare first: a local that rebuilds something every frame is a
               performance trap (we learned it with the sky). */
            g3d_water_render_set_waves((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_WAVES ),
                                       (float) LOCDOUBLE( libmod_3d, i, LOC3D_W_LEN ),
                                       (float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SPEED ),
                                       1.0f);
            g3d_water_render_set_detail((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_FOAM ), 1.0f);
            g3d_water_render_set_surf_wave((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SURF ),
                                           (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ));
            g3d_water_splash_set_amount((float) LOCDOUBLE( libmod_3d, i, LOC3D_W_SPLASH ));
            /* The simulation only if the process sets it: -1 means "do not touch
               what the scene left set", so a water process does not overwrite by
               accident the settings it was composed with. */
            double ev = LOCDOUBLE( libmod_3d, i, LOC3D_W_EVAP );
            if ( ev >= 0.0 ) g3d_waterfield_set_evaporation( (float) ev );
            double fl = LOCDOUBLE( libmod_3d, i, LOC3D_W_FLOW );
            if ( fl >= 0.0 ) g3d_waterfield_set_viscosity( (float) fl );
            break;
        }

        case 7: { /* C3D_CLOTH: the process IS the cloth (flag, curtain, awning) */
            /* The wind comes from the locals: 'wind' the strength and target_x/y/z
               the direction, as with vegetation. Changing them on the fly (a gust,
               a storm) shows on the next frame. */
            g3d_cloth_set_wind( entity_id,
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z ),
                                (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ) );
            /* And the simulation steps. The step is measured here because the hook
               does not receive the frame time: if two cloths fall in the same
               millisecond, the second reuses the step of the first (which is
               right: it is the same frame). Capped at 50 ms so a hitch does not
               blow the cloth apart. */
            {
                static Uint32 ultimo = 0;
                static float  paso   = 1.0f / 60.0f;
                Uint32 ahora = g3d_ticks();
                if ( ahora != ultimo ) {
                    if ( ultimo ) {
                        paso = ( ahora - ultimo ) / 1000.0f;
                        if ( paso > 0.05f ) paso = 0.05f;
                        if ( paso <= 0.0f ) paso = 1.0f / 60.0f;
                    }
                    ultimo = ahora;
                }
                g3d_cloth_update( entity_id, paso );
            }
            break;
        }

        case 8: { /* C3D_ROPE: the process IS the rope */
            g3d_rope_set_wind( entity_id,
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_X ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Y ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_TARGET_Z ),
                               (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ) );
            {   /* the same time step as the cloths: measured here, once per frame */
                static Uint32 ultimo = 0;
                static float  paso   = 1.0f / 60.0f;
                Uint32 ahora = g3d_ticks();
                if ( ahora != ultimo ) {
                    if ( ultimo ) {
                        paso = ( ahora - ultimo ) / 1000.0f;
                        if ( paso > 0.05f ) paso = 0.05f;
                        if ( paso <= 0.0f ) paso = 1.0f / 60.0f;
                    }
                    ultimo = ahora;
                }
                g3d_rope_update( entity_id, paso );
            }
            break;
        }

        case 4: { /* C3D_SCATTER: the process IS the whole scattered species */
            g3d_scatter_kind_apply(entity_id,
                                   (float) LOCDOUBLE( libmod_3d, i, LOC3D_WIND ),
                                   (float) LOCDOUBLE( libmod_3d, i, LOC3D_DRAW_DIST ),
                                   (int)   LOCINT64(  libmod_3d, i, LOC3D_SOLID ));
            break;
        }

        case 2: { /* C3D_LIGHT */
            g3d_light_impl_set_position( entity_id, px, py, pz );

            float dx = tx - px;
            float dy = ty - py;
            float dz = tz - pz;
            if ( dx != 0.0f || dy != 0.0f || dz != 0.0f ) {
                g3d_light_impl_set_direction( entity_id, dx, dy, dz );
            }

            float intensity = (float) LOCDOUBLE( libmod_3d, i, LOC3D_INTENSITY );
            g3d_light_impl_set_intensity( entity_id, intensity );

            float range = (float) LOCDOUBLE( libmod_3d, i, LOC3D_RANGE );
            g3d_light_impl_set_range( entity_id, range );

            float cone = (float) LOCDOUBLE( libmod_3d, i, LOC3D_CONE_ANGLE );
            g3d_light_impl_set_cone( entity_id, cone );

            float r = LOCBYTE( libmod_3d, i, LOC3D_COLORR ) / 255.0f;
            float g = LOCBYTE( libmod_3d, i, LOC3D_COLORG ) / 255.0f;
            float b = LOCBYTE( libmod_3d, i, LOC3D_COLORB ) / 255.0f;
            g3d_light_impl_set_color( entity_id, r, g, b );
            break;
        }
        case 3: { /* C3D_CAMERA */
            G3DCamera *cam = g3d_bgd_camera_get( entity_id );
            if ( cam ) {
                g3d_camera_set_position_impl( cam, vec3_make( px, py, pz ) );

                /* Only call look_at when target is different from position to avoid
                   a zero-length direction vector which produces a degenerate view matrix */
                float ddx = tx - px;
                float ddy = ty - py;
                float ddz = tz - pz;
                float dist2 = ddx*ddx + ddy*ddy + ddz*ddz;
                if ( dist2 > 1e-10f ) {
                    g3d_camera_look_at_impl( cam, vec3_make( tx, ty, tz ), vec3_make( 0.0f, 1.0f, 0.0f ) );
                }

                float fov = (float) LOCDOUBLE( libmod_3d, i, LOC3D_FOV );
                if (fov <= 0.0f) fov = 60.0f;
                g3d_camera_set_perspective( cam, fov, 16.0f / 9.0f, cam->near_plane, cam->far_plane );
            }
            break;
        }
        default:
            break;
    }

}

#if defined(__BGD3__) && !defined(G3D_NATIVE)
/* In BennuGD3 the core calls the hook with its object (bgc_instance); the interpreter's goes in 'user'.
   In native C the process IS the bgc_instance and the hook is registered directly. */
static void g3d_process_instance_hook_bgd3( bgc_instance * ci ) {
    if ( ci && ci->user ) g3d_process_instance_hook( ( INSTANCE * ) ci->user );
}
#endif

void __bgdexport( libmod_3d, module_initialize )() {
    g3d_log(G3D_LOG_DEBUG, "module_initialize\n");
    /* The RHI lives in libbggfx; its GL backend is here. If the 2D already started with Vulkan, this one is not chosen
       (rhi_register_backend only makes it the default while there is none). */
    { extern const rhi_backend_ops rhi_gl_ops; rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops); }
    /* the screen clear that libbggfx defers on PS5/Vita is done by the 3D (see g_frame.c) */
#ifndef G3D_HOST_NO_DEFERRED_CLEAR
    { extern int gr_clear_was_deferred; g3d_renderer_set_deferred_clear_flag(&gr_clear_was_deferred); }
#endif
#ifdef G3D_VK_HOST
    /* BennuGD3 chooses Vulkan if it can: it is asked for a device with what the 3D needs (if it does not give it, the 3D
       says so). G3D_BGD3_VULKAN=0 asks for OpenGL again as before. */
    if (!(getenv("G3D_BGD3_VULKAN") && !strcmp(getenv("G3D_BGD3_VULKAN"), "0"))) {
        GPU_SetVulkanDeviceRequest(G3D_VK_API_1_3, g3d_vkh_device_request, NULL);
    } else
#endif
#ifdef __BGD3__
    /* BennuGD3 chooses Vulkan if it can, and then the 3D (OpenGL) cannot draw. If the user has not chosen
       a backend, OpenGL is requested through the public variable set_mode reads. */
    if (!getenv("VIDEO_RENDERER")) {
#ifdef _WIN32
        _putenv("VIDEO_RENDERER=opengl");
#else
        setenv("VIDEO_RENDERER", "opengl", 1);
#endif
        g3d_log(G3D_LOG_INFO, "libmod_3d draws with OpenGL (VIDEO_RENDERER=opengl)\n");
    }
#endif
    g3d_engine_obj_id = gr_new_object(INT64_MAX, g3d_object_info, g3d_object_draw, NULL);
    /* Register per-process hook for all C_3D instances */
#if defined(__BGD3__) && !defined(G3D_NATIVE)
    gr_register_instance_ctype_hook( C_3D_CTYPE, g3d_process_instance_hook_bgd3 );
#else
    gr_register_instance_ctype_hook( C_3D_CTYPE, g3d_process_instance_hook );
#endif
}

void __bgdexport( libmod_3d, module_finalize )() {
    if (g3d_engine_obj_id) {
        gr_destroy_object(g3d_engine_obj_id);
        g3d_engine_obj_id = 0;
    }
#ifdef G3D_VK_HOST
    {   /* BennuGD3 closes sdl-gpu (and its Vulkan device) before the modules: without a device nothing can be freed on
           the GPU. The process is ending and the driver reclaims that memory. */
        GPU_VulkanContext c;
        if (g3d_vkh && !GPU_GetVulkanContext(&c)) { g3d_log(G3D_LOG_WARN, "the Vulkan device is already closed: the 3D leaves its GPU resources\n"); return; }
    }
#endif
    g3d_engine_shutdown();
}

#ifndef G3D_NATIVE
#include "libmod_3d_exports.h"
#endif

/* ---- Animador (libmod_3d_animator.c) ---- */
#include "libmod_3d_animator.h"
#define F(i) (*(float *)&params[i])
int64_t g3d_animator_create_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_animator_create(G3D_AS(G3DModel, params[0]));
}
int64_t g3d_animator_destroy_bgd(INSTANCE *my, int64_t *params) {
    if (!params[0]) { for (int id = 1; id <= G3D_ID_LIMIT; id++) g3d_animator_destroy(id); return 1; }   /* ALL_* */
   
    return (int64_t)(g3d_animator_destroy((int)params[0]), 0);
}
int64_t g3d_animator_set_entity_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_set_entity((int)params[0], (int)params[1]), 0);
}
int64_t g3d_animator_find_bgd(INSTANCE *my, int64_t *params) {
    int64_t r = g3d_animator_find((int)params[0], string_get(params[1]));
    string_discard(params[1]);
    return r;
}
int64_t g3d_animator_play_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_play((int)params[0], (int)params[1], (int)params[2], F(3), (int)params[4]), 0);
}
int64_t g3d_animator_speed_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_set_speed((int)params[0], (int)params[1], F(2)), 0);
}
int64_t g3d_animator_blend_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_blend((int)params[0], (int)params[1], (int)params[2], F(3)), 0);
}
int64_t g3d_animator_mask_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_mask((int)params[0], (int)params[1], (int)params[2]), 0);
}
int64_t g3d_animator_weight_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_weight((int)params[0], (int)params[1], F(2), F(3)), 0);
}
int64_t g3d_animator_update_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_update((int)params[0], F(1)), 0);
}
int64_t g3d_animator_time_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_time((int)params[0], (int)params[1]);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_finished_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_animator_finished((int)params[0], (int)params[1]);
}
int64_t g3d_animator_current_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)g3d_animator_current((int)params[0], (int)params[1]);
}
int64_t g3d_animator_root_motion_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_root_motion((int)params[0], (int)params[1]), 0);
}
int64_t g3d_animator_root_dx_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_root_delta((int)params[0], 0);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_root_dy_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_root_delta((int)params[0], 1);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_root_dz_bgd(INSTANCE *my, int64_t *params) {
    float __r = g3d_animator_root_delta((int)params[0], 2);
    return (int64_t) * (int32_t *)&__r;
}
int64_t g3d_animator_ik_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_ik((int)params[0], (int)params[1], (int)params[2], F(3), F(4), F(5), F(6)), 0);
}
int64_t g3d_animator_ik_pole_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_ik_pole((int)params[0], (int)params[1], F(2), F(3), F(4)), 0);
}
int64_t g3d_animator_hand_bgd(INSTANCE *my, int64_t *params) {
    const float fingers[3] = { F(3), F(4), F(5) }, palm[3] = { F(6), F(7), F(8) }, rad = 3.14159265f / 180000.0f;
    g3d_animator_hand((int)params[0], (int)params[1], (int)params[2], fingers, palm, F(9) * rad, F(10) * rad,
                      F(11) * rad, F(12));
    return 0;
}
int64_t g3d_animator_aim_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_aim((int)params[0], (int)params[1], (int)params[2], F(3), F(4), F(5), F(6)), 0);
}
int64_t g3d_animator_look_at_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_look_at((int)params[0], (int)params[1], (int)params[2], F(3), F(4), F(5), F(6), F(7) * 3.14159265f / 180000.0f), 0);
}
int64_t g3d_animator_ik_off_bgd(INSTANCE *my, int64_t *params) {
    return (int64_t)(g3d_animator_ik_off((int)params[0], (int)params[1]), 0);
}
#undef F

/* ---- TAA (libmod_3d_taa.c) ---- */
#include "libmod_3d_taa.h"
int64_t g3d_set_taa_bgd(INSTANCE *my, int64_t *params) { g3d_taa_set_enabled((int)params[0]); return 0; }
int64_t g3d_taa_blend_bgd(INSTANCE *my, int64_t *params) { g3d_taa_set_blend(*(float *)&params[0]); return 0; }
int64_t g3d_taa_reset_bgd(INSTANCE *my, int64_t *params) { g3d_taa_reset(); g3d_fsr3_reset(); g3d_dlss_reset(); return 0; }
int64_t g3d_set_dlss_model_bgd(INSTANCE *my, int64_t *params) { return g3d_set_dlss_model((int)params[0]); }
int64_t g3d_set_dlss_bgd(INSTANCE *my, int64_t *params) { return g3d_set_dlss((int)params[0], (int)params[1]); }
int64_t g3d_set_fsr3_bgd(INSTANCE *my, int64_t *params) { return g3d_set_fsr3((int)params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_set_auto_exposure_bgd(INSTANCE *my, int64_t *params) { return g3d_set_auto_exposure(params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_set_exposure_range_bgd(INSTANCE *my, int64_t *params) { return g3d_set_exposure_range(*(float *)&params[0], *(float *)&params[1]); }
int64_t g3d_set_grading_bgd(INSTANCE *my, int64_t *params) { return g3d_set_grading(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_set_lens_bgd(INSTANCE *my, int64_t *params) { return g3d_set_lens(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_set_local_exposure_bgd(INSTANCE *my, int64_t *params) { return g3d_set_local_exposure(params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_set_color_balance_bgd(INSTANCE *my, int64_t *params) { return g3d_set_color_balance(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5], *(float *)&params[6]); }
int64_t g3d_set_dof_bgd(INSTANCE *my, int64_t *params) { return g3d_set_dof(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_set_motion_blur_bgd(INSTANCE *my, int64_t *params) { return g3d_set_motion_blur(params[0], *(float *)&params[1]); }
int64_t g3d_set_volumetric_fog_bgd(INSTANCE *my, int64_t *params) { return g3d_set_volumetric_fog(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4]); }
int64_t g3d_set_volumetric_quality_bgd(INSTANCE *my, int64_t *params) { return g3d_set_volumetric_quality(params[0], params[1]); }
int64_t g3d_set_volumetric_fog_noise_bgd(INSTANCE *my, int64_t *params) { return g3d_set_volumetric_fog_noise(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_set_grass_bgd(INSTANCE *my, int64_t *params) { return g3d_set_grass(params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_grass_color_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_color(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3], *(float *)&params[4], *(float *)&params[5]); }
int64_t g3d_grass_params_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_params(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); }
int64_t g3d_grass_ground_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_ground(params[0], *(float *)&params[1]); }
int64_t g3d_grass_refresh_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_refresh(); }
int64_t g3d_grass_pusher_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_pusher(params[0], *(float *)&params[1]); }
int64_t g3d_grass_trail_bgd(INSTANCE *my, int64_t *params) { return g3d_grass_trail(*(float *)&params[0]); }
int64_t g3d_set_volumetric_fog_distance_bgd(INSTANCE *my, int64_t *params) { return g3d_set_volumetric_fog_distance(*(float *)&params[0]); }
int64_t g3d_set_volumetric_fog_light_bgd(INSTANCE *my, int64_t *params) { return g3d_set_volumetric_fog_light(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2]); }
int64_t g3d_set_lut_bgd(INSTANCE *my, int64_t *params) {
    const char *path = (const char *)string_get(params[0]);
    int64_t r = g3d_set_lut(path, *(float *)&params[1]);
    string_discard(params[0]);
    return r;
}

/* ---- effects clock, settled snow and replays ---- */
#include "libmod_3d_replay.h"
int64_t g3d_set_time_scale_bgd(INSTANCE *my, int64_t *params) { g3d_set_time_scale(*(float *)&params[0]); return 1; }
int64_t g3d_get_time_scale_bgd(INSTANCE *my, int64_t *params) { float f = g3d_get_time_scale(); return *(int32_t *)&f; }
int64_t g3d_weather_snow_bgd(INSTANCE *my, int64_t *params) { g3d_weather_snow(*(float *)&params[0]); return 1; }
int64_t g3d_entity_set_snow_bgd(INSTANCE *my, int64_t *params) { return g3d_entity_impl_set_snow((int)params[0], *(float *)&params[1]); }
int64_t g3d_weather_hole_bgd(INSTANCE *my, int64_t *params) { g3d_weather_hole(*(float *)&params[0], *(float *)&params[1], *(float *)&params[2], *(float *)&params[3]); return 1; }
int64_t g3d_replay_rec_bgd(INSTANCE *my, int64_t *params) { return g3d_replay_rec((int)params[0], (int)params[1], *(float *)&params[2]); }
int64_t g3d_replay_track_bgd(INSTANCE *my, int64_t *params) { g3d_replay_track((int)params[0], (int)params[1]); return 1; }
int64_t g3d_replay_value_bgd(INSTANCE *my, int64_t *params) { g3d_replay_value((int)params[0], *(float *)&params[1]); return 1; }
int64_t g3d_replay_capture_bgd(INSTANCE *my, int64_t *params) { return g3d_replay_capture(*(float *)&params[0]); }
int64_t g3d_replay_stop_bgd(INSTANCE *my, int64_t *params) { g3d_replay_stop(); return 1; }
int64_t g3d_replay_clear_bgd(INSTANCE *my, int64_t *params) { g3d_replay_clear(); return 1; }
int64_t g3d_replay_recording_bgd(INSTANCE *my, int64_t *params) { return g3d_replay_recording(); }
int64_t g3d_replay_save_bgd(INSTANCE *my, int64_t *params) {
    int r = g3d_replay_save(string_get(params[0]), string_get(params[1]));
    string_discard(params[0]); string_discard(params[1]);
    return r;
}
int64_t g3d_replay_load_bgd(INSTANCE *my, int64_t *params) {
    int r = g3d_replay_load(string_get(params[0]));
    string_discard(params[0]);
    return r;
}
int64_t g3d_replay_info_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_replay_info()); string_use(str); return str;
}
int64_t g3d_replay_peek_bgd(INSTANCE *my, int64_t *params) {
    int64_t str = string_new(g3d_replay_peek(string_get(params[0])));
    string_discard(params[0]); string_use(str); return str;
}
int64_t g3d_replay_start_bgd(INSTANCE *my, int64_t *params) { float f = g3d_replay_start(); return *(int32_t *)&f; }
int64_t g3d_replay_length_bgd(INSTANCE *my, int64_t *params) { float f = g3d_replay_length(); return *(int32_t *)&f; }
int64_t g3d_replay_frames_bgd(INSTANCE *my, int64_t *params) { return g3d_replay_frames(); }
int64_t g3d_replay_apply_bgd(INSTANCE *my, int64_t *params) { g3d_replay_apply(*(float *)&params[0]); return 1; }
int64_t g3d_replay_get_bgd(INSTANCE *my, int64_t *params) { float f = g3d_replay_get((int)params[0], *(float *)&params[1]); return *(int32_t *)&f; }
int64_t g3d_replay_get_step_bgd(INSTANCE *my, int64_t *params) { float f = g3d_replay_get_step((int)params[0], *(float *)&params[1]); return *(int32_t *)&f; }
