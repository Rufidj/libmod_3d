/*
 * libmod_3d_renderer.c - Forward Rendering Pipeline Implementation
 *
 * Core rendering: frustum culling, shadow pass, forward rendering
 */

#ifdef __vita__
#define VITA_SHADOW_SIZE 1024
#endif
/* PS5: refresh shadow maps every 2nd frame by default (same look at 50+ fps, ~3 fps cheaper); desktop: every frame. */
/* PS Vita: every frame. At 20-30 fps, skipping one leaves a kart's shadow more than a meter behind: it flickers. */
#if defined(__PROSPERO__)
#define G3D_SHADOW_EVERY_DEFAULT 2
#else
#define G3D_SHADOW_EVERY_DEFAULT 1
#endif
static int g3d_dev_cfg(const char *key, int def);
static float g_fog_sky;               /* G3D_SET_FOG_SKY (definida junto a g3d_renderer_set_fog) */
static void fog_apply_sky(void);
static int g_renderer_phong_rt;   /* phong_shader with ray tracing (libmod_3d_rt.c): 1 = shadows, 2 = and reflections */
static int volfog_wants_shadow(void);   /* the volumetric fog reads the sun shadow map */
#include "libmod_3d_renderer.h"
#include "libmod_3d_jobs.h"
#include "libmod_3d_gi.h"
#include "libmod_3d_log.h"
#include "libmod_3d_sprite.h"
#include "libmod_3d_glcaps.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_light.h"
#include "libmod_3d_wld.h"
#include "libmod_3d_water.h"
#include "libmod_3d_watersim.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_voxterrain.h"
#include "libmod_3d_flow.h"
#include "libmod_3d_cascade.h"
#include <SDL.h>
#include "libmod_3d_particles.h"
#include "libmod_3d_water_splash.h"
#include "libmod_3d_water_wake.h"
#include "libmod_3d_fire.h"
#include "libmod_3d_heat.h"
#include "libmod_3d_fx.h"
#include "libmod_3d_weather.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_atmosphere.h"
#include "libmod_3d_grass.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_occlusion.h"
#ifdef G3D_HAVE_VULKAN
#ifdef __cplusplus
extern "C"
#endif
int rhi_vk_screen_flip_h(void);
#endif
#include "libmod_3d_smaa.h"
#include "libmod_3d_fsr.h"
#include "libmod_3d_taa.h"
#include "libmod_3d_fsr3.h"
#include "libmod_3d_dlss.h"
#include "libmod_3d_post.h"
#include "libmod_3d_cluster.h"
#include "libmod_3d_cloud_glsl.h"
#include "libmod_3d_clouds.h"
#include "libmod_3d_mirror.h"
#include "libmod_3d_instance.h"
#include "libmod_3d_softocc.h"
#include "libmod_3d_bench.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef VITA
#include "libmod_ray_vita_gl.h"
#elif defined(_WIN32)
/* Windows (MSYS2): opengl32 only exports GL 1.1; GLEW loads the GL 2.0+ entry points */
#include <GL/glew.h>
#else
/* GL_GLEXT_PROTOTYPES: real prototypes for GL 2.0+ calls (glUniform*, VAO/FBO
   functions). Without them float args to glUniform3f/1f get promoted to double
   and the uniforms receive garbage. */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

#ifdef __PROSPERO__
#include <stdio.h>
#endif
#endif

/* ============================================================================
   GLOBAL RENDERER STATE
   ============================================================================
 */

static G3DRenderer g_renderer = {0};
/* GPU skinning (libmod_3d_anim.c): PBR and shadows with the mesh deformed by the bones. Created on the first frame
   (with the device ready); until then, or if they cannot be created, skinned meshes move on the CPU. */
static G3DShaderProgram *g_skin_phong, *g_skin_shadow;
/* the PBR of meshes with baked light (lightmaps): one for each ray tracing mode (0 none, 1 shadows, 2 and
   reflections), made the first time one is drawn; g_lm_fail: it could not be made (they are drawn without it) */
static G3DShaderProgram *g_lm_phong[3]; static int g_lm_fail[3];
static G3DShaderProgram *g_phong_opaque; static int g_phong_opaque_fail;
static G3DShaderProgram *g_phong_lite; static int g_phong_lite_fail;   /* the PBR without discard (solid textures) */
#define G3D_LM_UNIT 24
static G3DShaderProgram *g_skin_phong_rt;   /* the ray traced PBR for skinned meshes (the mode of g_renderer_phong_rt) */
static int g_skin_phong_rt_modo;
static void view_consts_forget(void);   /* see view_consts_fresh */
static int g_skin_state = -1;      /* -1 not tried, 0 none, 1 ready */
/* with ray tracing its skinned variant is also needed; without it skinned meshes move on the CPU */
int g3d_renderer_gpu_skin_ok(void) { return g_skin_state == 1 && (!g_renderer_phong_rt || g_skin_phong_rt); }
static void skin_shaders_try(void) {
    if (g_skin_state >= 0) return;
#if defined(VITA) || defined(__vita__)
    g_skin_state = 0;
#else
    g_skin_phong = g3d_shader_load_skinned(G3D_SHADER_PHONG);
    g_skin_shadow = g3d_shader_load_skinned(G3D_SHADER_SHADOW);
    g_skin_state = (g_skin_phong && g_skin_shadow) ? 1 : 0;
    if (!g_skin_state) {
        if (g_skin_phong) g3d_shader_free(g_skin_phong);
        if (g_skin_shadow) g3d_shader_free(g_skin_shadow);
        g_skin_phong = g_skin_shadow = NULL;
        g3d_log(G3D_LOG_WARN, "no GPU skinning shaders: skinned meshes are animated on the CPU\n");
    } else g3d_log(G3D_LOG_INFO, "GPU skinning ready (up to %d bones)\n", G3D_SKIN_MAX_BONES);
#endif
}
/* The mesh is drawn deformed on the GPU: returns its model (bones) or NULL */
static G3DModel *skin_gpu_model(const G3DMesh *m) {
    if (!m || !m->skin_gpu || !m->skin_model || g_skin_state != 1 || (g_renderer_phong_rt && !g_skin_phong_rt)) return NULL;
    return (G3DModel *)m->skin_model;
}
/* For motion vectors: the skinned model even if it is deformed on the CPU (with ray tracing), because the velocity pass
   deforms the rest mesh on the GPU with the same matrices and gives the same position */
static G3DModel *skin_motion_model(const G3DMesh *m) {
    if (!m || !m->skinned || !m->skin_model || !m->bind_pos || !m->bind_nrm || !m->vjoints || !m->vweights) return NULL;
    const G3DModel *mo = (const G3DModel *)m->skin_model;
    if (mo->joint_count <= 0 || mo->joint_count > G3D_SKIN_MAX_BONES) return NULL;   /* more bones than fit: no vector of its own */
    return (G3DModel *)m->skin_model;
}
static void skin_set_bones(G3DShaderProgram *sh, const G3DModel *mo) {
    int n = mo->joint_count < G3D_SKIN_MAX_BONES ? mo->joint_count : G3D_SKIN_MAX_BONES;
    g3d_shader_set_mat4_array(sh, "uBones", mo->joint_matrix, n);
    g3d_shader_set_int(sh, "uBoneCount", n);
    g3d_shader_set_vec3(sh, "uSkinOffset", vec3_make(mo->skin_offset[0], mo->skin_offset[1], mo->skin_offset[2]));
}
#ifdef __vita__
static G3DShaderProgram *g_vita_recorte = NULL;   /* textures with holes, see libmod_3d_shader.c */
static G3DShaderProgram *g_vita_faro[2];           /* with headlights: [0] normal, [1] with holes */
/* the frame lights the Vita uses: the strongest spotlight (the player's kart headlights) and the glow that goes with it */
static struct { unsigned int gen; int faro, sin_sombra; float pos[3], dir[3], col[3], halo[4], halocol[3]; } g_vita_luz;
static unsigned int g_vita_gen = 1;   /* frame, for the short drawing path */
#endif

/* ============================================================================
   INITIALIZATION
   ============================================================================
 */

void g3d_probe_variants(const char *when);
#define G3D_CLOUD_SHADOW_UNIT 23   /* PBR texture unit of the cloud shadow map */
/* this frame's layer (g3d_renderer_cloud_shadow_pass fills it at the start of the frame) */
static struct {
    int on; float L[6];           /* cover base thick speed type density */
    float area[4];                /* shadow map: centre x, z, 1/size, strength */
    rhi_target *shadow_rt;
} g_cl;

#if !defined(VITA) && !defined(__vita__)
/* Shadow maps of the spotlights (up to 4 torches), the same size as the sun's. With G3D_SPOT_ARRAY it is a single
   4-layer texture and one target-view per layer. */
static void create_spot_shadow_targets(void) {
    uint32_t sz = g_renderer.shadow_map_width;
#ifdef G3D_SPOT_ARRAY
    rhi_texture_desc d = {0};
    d.format = RHI_FMT_D32F; d.width = d.height = sz; d.mip_levels = 1; d.layers = 4;
    d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_BORDER_WHITE;
    g_renderer.spot_rhi = rhi_texture_create(&d);
    for (int sc = 0; sc < 4; sc++) {
        g_renderer.spot_rt[sc] = rhi_target_create_view();
        rhi_target_attach(g_renderer.spot_rt[sc], g_renderer.spot_rhi, 0, (uint32_t)sc);
        g_renderer.spot_shadow_texture[sc] = rhi_gl_texture_id(g_renderer.spot_rhi);
        g_renderer.spot_shadow_framebuffer[sc] = rhi_gl_target_fbo(g_renderer.spot_rt[sc]);
    }
    rhi_target_bind(NULL);
#else
    for (int sc = 0; sc < 4; sc++) {
        rhi_target_desc td = {0};
        td.width = td.height = sz; td.color_format = RHI_FMT_D32F;
        td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_BORDER_WHITE;
        g_renderer.spot_rt[sc] = rhi_target_create(&td);
        if (!g_renderer.spot_rt[sc]) { g3d_log(G3D_LOG_ERROR, "Spot shadow framebuffer %d incomplete\n", sc); continue; }
        g_renderer.spot_shadow_framebuffer[sc] = rhi_gl_target_fbo(g_renderer.spot_rt[sc]);
        g_renderer.spot_shadow_texture[sc] = rhi_gl_texture_id(rhi_target_color(g_renderer.spot_rt[sc]));
    }
#endif
}

static void destroy_spot_shadow_targets(void) {
    for (int sc = 0; sc < 4; sc++) { rhi_target_destroy(g_renderer.spot_rt[sc]); g_renderer.spot_rt[sc] = NULL; }
    rhi_texture_destroy(g_renderer.spot_rhi); g_renderer.spot_rhi = NULL;
}
#endif

int g3d_renderer_init(uint32_t width, uint32_t height) {
    g3d_probe_variants("renderer_init");
    if (g_renderer.initialized) {
        g3d_log(G3D_LOG_WARN, "Renderer already initialized\n");
        return 0;
    }

    g3d_log(G3D_LOG_INFO, "Initializing renderer: %ux%u\n", width, height);

    /* The GL backend of the RHI lives in this engine. The BennuGD module registers it when it is loaded; programs that use
       the engine straight from C (g3d.h, the editor, the tests) did not, and the first shader crashed. Registering it
       again is harmless, and it does not replace a backend already chosen (Vulkan). */
    { extern const rhi_backend_ops rhi_gl_ops; rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops); }

#if defined(_WIN32) && !defined(VITA)
    /* Loads the modern GL entry points (the context is current at this point). */
    /* With Vulkan there is no GL context and GLEW would leave the GL 2.0+ entry points NULL; there are still loose GL calls
       (glActiveTexture...) that on Linux do nothing without a context, but here they would jump to NULL. A hidden GL
       context makes them just as harmless. */
    if (!SDL_GL_GetCurrentContext()) {
        SDL_Window *gw = SDL_CreateWindow("g3d-gl", 0, 0, 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        SDL_GLContext gc = gw ? SDL_GL_CreateContext(gw) : NULL;
        if (gc) SDL_GL_MakeCurrent(gw, gc);
        else g3d_log(G3D_LOG_WARN, "no shared GL context: %s\n", SDL_GetError());
    }
    glewExperimental = GL_TRUE;
    GLenum gerr = glewInit();
    if (gerr != GLEW_OK)
        g3d_log(G3D_LOG_ERROR, "glewInit failed: %s\n", glewGetErrorString(gerr));
#endif

    memset(&g_renderer, 0, sizeof(G3DRenderer));

    g_renderer.display_width = width;
    g_renderer.display_height = height;
    g_renderer.render_scale = 1.0f;
    g_renderer.render_width = width;
    g_renderer.render_height = height;

    /* Load shaders */
    g_renderer.phong_shader =
        (void *)g3d_shader_load_builtin(G3D_SHADER_PHONG);
    g_renderer.shadow_shader =
        (void *)g3d_shader_load_builtin(G3D_SHADER_SHADOW);
#ifdef __vita__
    {   extern G3DShaderProgram *g3d_shader_vita_variante(int recorte, int faro);
        g_vita_recorte = g3d_shader_vita_variante(1, 0);
        g_vita_faro[0] = g3d_shader_vita_variante(0, 1); g_vita_faro[1] = g3d_shader_vita_variante(1, 1); }
#endif

    if (!g_renderer.phong_shader || !g_renderer.shadow_shader) {
        g3d_log(G3D_LOG_ERROR, "Failed to load shaders\n");
        return 0;
    }

    /* Shadow mapping setup (1024² is plenty and much cheaper than 2048²) */
    g_renderer.shadow_enabled = 0;
    g_renderer.shadow_map_width = 1024;
    g_renderer.shadow_map_height = 1024;

#ifndef VITA
#ifdef __vita__
    glGenFramebuffers(1, &g_renderer.shadow_framebuffer);
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.shadow_framebuffer));
    /* PS Vita (vitaGL): no depth textures. A single 1024 cascade: depth is packed into an RGBA8 texture (written by the
       shadow shader of vita/gl_vita.c) and the depth test uses a renderbuffer. */
    glGenTextures(1, &g_renderer.shadow_texture);
    glBindTexture(GL_TEXTURE_2D, g_renderer.shadow_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, VITA_SHADOW_SIZE, VITA_SHADOW_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_renderer.shadow_texture, 0);
    {
        GLuint rb = 0;
        glGenRenderbuffers(1, &rb);
        glBindRenderbuffer(GL_RENDERBUFFER, rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, VITA_SHADOW_SIZE, VITA_SHADOW_SIZE);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb);
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        g3d_log(G3D_LOG_DEBUG, "Vita shadow framebuffer %s (0x%x)\n", st == GL_FRAMEBUFFER_COMPLETE ? "ok" : "INCOMPLETE", st);
        rhi_gl_target_bind_raw((uint32_t)(0));
    }
#else
    /* Directional shadow map (atlas: near + far cascade), depth only */
    {
        rhi_target_desc td = {0};
        td.width = g_renderer.shadow_map_width + g_renderer.shadow_map_width / 2; td.height = g_renderer.shadow_map_height;
        td.color_format = RHI_FMT_D32F;
        td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_BORDER_WHITE;     /* outside the light frustum: depth 1.0 (lit) */
        g_renderer.shadow_rt = rhi_target_create(&td);
        if (!g_renderer.shadow_rt) g3d_log(G3D_LOG_ERROR, "Shadow framebuffer incomplete\n");
        else {
            g_renderer.shadow_framebuffer = rhi_gl_target_fbo(g_renderer.shadow_rt);
            g_renderer.shadow_texture = rhi_gl_texture_id(rhi_target_color(g_renderer.shadow_rt));
        }
    }
#endif /* __vita__ */

#ifndef __vita__
    create_spot_shadow_targets();
#endif

    /* Planar reflection colour target (display-sized) */
    {
        rhi_target_desc td = {0};
        td.width = width; td.height = height; td.color_format = RHI_FMT_RGBA8; td.has_depth = 1;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_renderer.refl_rt = rhi_target_create(&td);
        if (!g_renderer.refl_rt) g3d_log(G3D_LOG_ERROR, "Reflection framebuffer incomplete\n");
        else {
            g_renderer.refl_framebuffer = rhi_gl_target_fbo(g_renderer.refl_rt);
            g_renderer.refl_texture = rhi_gl_texture_id(rhi_target_color(g_renderer.refl_rt));
        }
    }

    /* 1x1 white fallback albedo texture */
    {
        unsigned char white[4] = {255, 255, 255, 255};
        rhi_texture_desc wd = {0};
        wd.format = RHI_FMT_RGBA8; wd.width = wd.height = 1; wd.mip_levels = 1;
        wd.sampler.min_filter = wd.sampler.mag_filter = RHI_FILTER_NEAREST;
        g_renderer.white_rhi = rhi_texture_create(&wd);
        rhi_texture_upload_level(g_renderer.white_rhi, 0, 1, 1, white, 0);
        g_renderer.default_white_tex = rhi_gl_texture_id(g_renderer.white_rhi);
    }
#endif

    /* Default settings */
    g_renderer.frustum_culling_enabled = 1;
    g_renderer.ambient_color[0] = 0.2f;
    g_renderer.ambient_color[1] = 0.2f;
    g_renderer.ambient_color[2] = 0.2f;
    g_renderer.ambient_intensity = 1.0f;
    g_renderer.fog_enabled = 0;
    g_renderer.fog_color[0] = 0.6f;
    g_renderer.fog_color[1] = 0.7f;
    g_renderer.fog_color[2] = 0.8f;
    g_renderer.fog_start = 30.0f;
    g_renderer.fog_end = 120.0f;
    g_renderer.wireframe_mode = 0;
    g_renderer.show_normals = 0;
    g_renderer.show_bounding_boxes = 0;

    /* HDR post pipeline defaults (neutral tonemap so the base look is unchanged; the
       visible win is bloom). */
    g_renderer.hdr_active = 1;
    g_renderer.exposure = 1.0f;
    g_renderer.bloom_enabled = 1;
    g_renderer.bloom_amount = 0.5f;
    g_renderer.bloom_threshold = 0.8f;
    g_renderer.tonemap_mode = 0;
    g_renderer.ssao_enabled = 1;
    g_renderer.ssao_radius = 0.5f;
    g_renderer.ssao_power = 1.2f;

    g_renderer.initialized = 1;

#ifndef VITA
    { int mt_ = g3d_dev_cfg("maxtier", -1); if (mt_ >= 0) g3d_glcaps_set_max_tier(mt_); }
#ifdef __PROSPERO__
    /* PS5: query-based occlusion cost 3-8 ms per frame (the GPU is already tight) and does not pay off; occlusion=1 in g3d.cfg turns it on */
    g3d_occlusion_set_enabled(g3d_dev_cfg("occlusion", 0));
#endif
    if (g3d_dev_cfg("renderscale_pct", 0)) g3d_renderer_set_render_scale(g3d_dev_cfg("renderscale_pct", 0) / 100.0f);
    g3d_glcaps_print();   /* GL version, feature flags and the chosen quality tier */
    /* depuracion: G3D_OFF=hdr,smaa,ssao,bloom,shadow,ibl desactiva esas etapas */
    { const char *o = getenv("G3D_OFF");
      if (o) { if (strstr(o, "hdr")) g3d_renderer_set_hdr(0); if (strstr(o, "smaa")) g3d_smaa_set_enabled(0); if (strstr(o, "ssao")) g3d_renderer_set_ssao(0, 1, 1);
               if (strstr(o, "bloom")) g3d_renderer_set_bloom(0, 0, 1); if (strstr(o, "shadow")) g3d_renderer_set_shadows(0);
               if (strstr(o, "ibl")) g3d_ibl_set_enabled(0); if (strstr(o, "occl")) g3d_occlusion_set_enabled(0); } }
#endif
    g3d_log(G3D_LOG_INFO, "Renderer initialized\n");

    return 1;
}

void g3d_renderer_shutdown(void) {
    if (!g_renderer.initialized)
        return;

    g3d_log(G3D_LOG_INFO, "Shutting down renderer\n");
    g3d_gi_shutdown();

#ifndef VITA
    if (g_renderer.shadow_rt) { rhi_target_destroy(g_renderer.shadow_rt); g_renderer.shadow_rt = NULL; }
    else {
        if (g_renderer.shadow_framebuffer) glDeleteFramebuffers(1, &g_renderer.shadow_framebuffer);
        if (g_renderer.shadow_texture) glDeleteTextures(1, &g_renderer.shadow_texture);
    }
    if (g_renderer.refl_rt) { rhi_target_destroy(g_renderer.refl_rt); g_renderer.refl_rt = NULL; }
    if (g_cl.shadow_rt) { rhi_target_destroy(g_cl.shadow_rt); g_cl.shadow_rt = NULL; }
    g_cl.on = 0; g3d_clouds_shutdown();
#ifndef __vita__
    destroy_spot_shadow_targets();
#endif
#endif

    if (g_renderer.phong_shader) {
        g3d_shader_free((G3DShaderProgram *)g_renderer.phong_shader);
    }
    g_renderer_phong_rt = 0;
    if (g_renderer.shadow_shader) {
        g3d_shader_free((G3DShaderProgram *)g_renderer.shadow_shader);
    }
    for (int k = 0; k < 3; k++) { if (g_lm_phong[k]) g3d_shader_free(g_lm_phong[k]); g_lm_phong[k] = NULL; g_lm_fail[k] = 0; }
    if (g_phong_opaque) g3d_shader_free(g_phong_opaque);
    g_phong_opaque = NULL; g_phong_opaque_fail = 0;
    if (g_phong_lite) g3d_shader_free(g_phong_lite);
    g_phong_lite = NULL; g_phong_lite_fail = 0;
    if (g_skin_phong) g3d_shader_free(g_skin_phong);
    if (g_skin_shadow) g3d_shader_free(g_skin_shadow);
    if (g_skin_phong_rt) g3d_shader_free(g_skin_phong_rt);
    g_skin_phong = g_skin_shadow = g_skin_phong_rt = NULL;
    g_skin_phong_rt_modo = 0;
    view_consts_forget();
    g_skin_state = -1;
    g3d_taa_shutdown();
    g3d_fsr3_shutdown();
    g3d_dlss_shutdown();
    g3d_post_shutdown();
    g3d_cluster_shutdown();

    memset(&g_renderer, 0, sizeof(G3DRenderer));
}

/* ============================================================================
   CONFIGURATION
   ============================================================================
 */

/* The active camera, for whoever needs it outside the renderer (sprites use it
   to know where they are seen from). */
G3DCamera *g3d_renderer_get_camera(void) { return g_renderer.active_camera; }

/* The ambient light of the scene, for whoever needs it outside the renderer
   (sprites use it so they are not always at full brightness). */
void g3d_renderer_get_ambient(float *rgb, float *intensity) {
    if (rgb) {
        rgb[0] = g_renderer.ambient_color[0];
        rgb[1] = g_renderer.ambient_color[1];
        rgb[2] = g_renderer.ambient_color[2];
    }
    if (intensity) *intensity = g_renderer.ambient_intensity;
}

void g3d_renderer_set_camera(G3DCamera *camera) {
    if (!camera)
        return;

    g_renderer.active_camera = camera;
}

void g3d_renderer_set_target(uint32_t fbo) {
    g_renderer.target_fbo = fbo;
    /* With HDR off the scene renders straight into the host FBO (legacy path). With HDR
       on, begin_frame points framebuffer at the internal HDR buffer and end resolves here. */
    if (!g_renderer.hdr_active) g_renderer.framebuffer = fbo;
    /* Default: flip Y when rendering into a non-zero FBO (the BennuGD GRAPH,
       sampled top-left by SDL_gpu). An external host (e.g. the Qt editor) can
       override with g3d_renderer_set_flip() after setting its own FBO target. */
    g_renderer.flip_y = (fbo != 0) ? 1 : 0;
}

void g3d_renderer_set_flip(int flip) {
    g_renderer.flip_y = flip ? 1 : 0;
}

/* Recompute the internal render size from the display size and the scale. */
static void update_render_size(void) {
    float s = g_renderer.render_scale;
    if (s <= 0.0f || s > 1.0f) s = 1.0f;
    uint32_t w = (uint32_t)((float)g_renderer.display_width * s + 0.5f);
    uint32_t h = (uint32_t)((float)g_renderer.display_height * s + 0.5f);
    g_renderer.render_width  = w > 0 ? w : 1;
    g_renderer.render_height = h > 0 ? h : 1;
}

void g3d_renderer_set_viewport_size(uint32_t w, uint32_t h) {
    if (w > 0 && h > 0) {
        g_renderer.display_width = w;
        g_renderer.display_height = h;
        update_render_size();
    }
}

/* Render the 3D scene at `scale` of the display and upscale on the way out.
   1.0 = native. Only useful with an upscaler enabled (see libmod_3d_fsr.c),
   otherwise the image is just stretched. */
void g3d_renderer_set_render_scale(float scale) {
    if (g3d_dev_cfg("renderscale_pct", 0)) scale = g3d_dev_cfg("renderscale_pct", 0) / 100.0f;
    if (scale <= 0.0f || scale > 1.0f) scale = 1.0f;
    g_renderer.render_scale = scale;
    update_render_size();
}

float g3d_renderer_get_render_scale(void) { return g_renderer.render_scale; }

void g3d_renderer_get_render_size(uint32_t *w, uint32_t *h) {
    if (w) *w = g_renderer.render_width;
    if (h) *h = g_renderer.render_height;
}

void g3d_renderer_get_display_size(uint32_t *width, uint32_t *height) {
    if (width)
        *width = g_renderer.display_width;
    if (height)
        *height = g_renderer.display_height;
}

void g3d_renderer_set_viewport_physical(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    g_renderer.vp_x = x;
    g_renderer.vp_y = y;
    g_renderer.vp_w = w;
    g_renderer.vp_h = h;
}

/* ---- Dev tuning file: /app0/data/g3d.cfg (or G3D_CFG=file), lines "key=value" (read once). Lets us
   try quality/perf variants on the console by uploading a text file instead of a
   new build. Missing file or key = default (feature unchanged). ---- */
static int g3d_dev_cfg(const char *key, int def) {
    static int loaded = 0, n = 0;
    static char keys[16][24]; static int vals[16];
    if (!loaded) {
        loaded = 1;
        const char *cp = getenv("G3D_CFG");   /* on the PC: G3D_CFG=file, to compare variants */
        FILE *f = fopen(cp && *cp ? cp : "/app0/data/g3d.cfg", "rb");
        if (f) {
            char line[96];
            while (n < 16 && fgets(line, sizeof line, f)) {
                char *eq = strchr(line, '=');
                if (!eq || line[0] == '#') continue;
                *eq = 0;
                snprintf(keys[n], sizeof keys[n], "%s", line);
                vals[n] = atoi(eq + 1);
                g3d_log(G3D_LOG_INFO, "cfg %s=%d\n", keys[n], vals[n]);
                n++;
            }
            fclose(f);
        }
    }
    for (int i = 0; i < n; i++) if (!strcmp(keys[i], key)) return vals[i];
    return def;
}

int g3d_dev_cfg_pub(const char *key, int def) { return g3d_dev_cfg(key, def); }

void g3d_renderer_enable_shadows(int enabled, uint32_t resolution) {
    if (g3d_dev_cfg("noshadow", 0)) enabled = 0;
    if (g3d_dev_cfg("shadow_res", 0)) resolution = (uint32_t)g3d_dev_cfg("shadow_res", 0);
#ifdef __PROSPERO__
    if (resolution > 2048 && !g3d_dev_cfg("shadow_res", 0)) resolution = 2048;   /* PS5: 4096 means 4 spotlight maps + the sun's at 4096^2 every frame: too much */
#endif
#ifdef __vita__
    resolution = VITA_SHADOW_SIZE;
#endif
    g_renderer.shadow_enabled = enabled;
    g_renderer.shadow_map_width = resolution;
    g_renderer.shadow_map_height = resolution;
}

void g3d_renderer_set_shadows(int enabled) {
    if (g3d_dev_cfg("noshadow", 0)) enabled = 0;
    g_renderer.shadow_enabled = enabled;
}

/* Changes the resolution of the directional shadow map (and the spotlights', which
   is tied to it). The engine starts at 1024 (cheap, but the teeth show when the
   shadow covers a lot of terrain); raising it to 2048/4096 sharpens them. The
   texture is already mutable storage (created with glTexImage2D), so reallocating
   it at the new size is enough; the framebuffer keeps pointing to the same id. */
uint32_t g3d_renderer_get_shadow_resolution(void) { return g_renderer.shadow_map_width; }
void g3d_renderer_set_shadow_resolution(uint32_t resolution) {
    if (g3d_dev_cfg("shadow_res", 0)) resolution = (uint32_t)g3d_dev_cfg("shadow_res", 0);
#ifdef __PROSPERO__
    if (resolution > 2048 && !g3d_dev_cfg("shadow_res", 0)) resolution = 2048;   /* ver g3d_renderer_enable_shadows */
#endif
    if (resolution < 512) resolution = 512;
    if (resolution > 8192) resolution = 8192;
#ifdef __vita__
    resolution = VITA_SHADOW_SIZE;                           /* tamano fijo */
#endif
    if (resolution == g_renderer.shadow_map_width) return;
    g_renderer.shadow_map_width = resolution;
    g_renderer.shadow_map_height = resolution;
#ifndef VITA
    if (!g_renderer.initialized) return;
    /* the targets are recreated with the new size (on Vulkan images are immutable) */
    rhi_target_destroy(g_renderer.shadow_rt);
    {
        rhi_target_desc td = {0};
        td.width = resolution + resolution / 2; td.height = resolution;     /* two-cascade atlas */
        td.color_format = RHI_FMT_D32F; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_BORDER_WHITE;
        g_renderer.shadow_rt = rhi_target_create(&td);
        g_renderer.shadow_framebuffer = rhi_gl_target_fbo(g_renderer.shadow_rt);
        g_renderer.shadow_texture = rhi_gl_texture_id(rhi_target_color(g_renderer.shadow_rt));
    }
#if !defined(__vita__)                                   /* on Vita there are no spotlight shadows (see create_spot_shadow_targets) */
    destroy_spot_shadow_targets();
    create_spot_shadow_targets();
#endif
#endif
}

void g3d_renderer_get_clear_color(float out[4]) { for (int i = 0; i < 4; i++) out[i] = g_renderer.clear_color[i]; }
void g3d_renderer_set_clear_color(float r, float g, float b, float a) {
    g_renderer.clear_color[0] = r;
    g_renderer.clear_color[1] = g;
    g_renderer.clear_color[2] = b;
    g_renderer.clear_color[3] = a;
#ifndef VITA
#endif
}

void g3d_renderer_set_wireframe_mode(int enabled) {
    g_renderer.wireframe_mode = enabled;

#ifndef VITA
    rhi_set_wireframe(enabled);
#endif
}

void g3d_renderer_set_frustum_culling(int enabled) {
    g_renderer.frustum_culling_enabled = enabled;
}

static int g_backface_cull = 0;
void g3d_renderer_set_backface_cull(int enabled) { g_backface_cull = enabled ? 1 : 0; }

/* Opacity + RGB tint for the mesh currently being drawn (set per entity by the
   forward pass; read by render_mesh -> uOpacity / uEntityColor). */
static float g_tdetail[3] = { 0.0f, 40.0f, 0.0f };   /* G3D_SET_TERRAIN_DETAIL: relief m, distance m, height blend */
void g3d_renderer_set_terrain_detail(float relief, float distance, float blend) {
    g_tdetail[0] = relief < 0.0f ? 0.0f : relief;
    g_tdetail[1] = distance > 1.0f ? distance : 40.0f;
    g_tdetail[2] = blend < 0.0f ? 0.0f : blend;
}
static float g_draw_opacity = 1.0f;
static float g_draw_snow = 1.0f;     /* snow of the entity being drawn (G3D_ENTITY_SET_SNOW) */
static float g_draw_tint[3] = { 1.0f, 1.0f, 1.0f };

/* A real blend mode (anything except NONE/NORMAL/DISABLED) must go through the
   transparent pass even at full alpha (e.g. additive glow). */
static int blend_is_special(int mode) {
    return !(mode == G3D_BLEND_NORMAL || mode == G3D_BLEND_NONE ||
             mode == G3D_BLEND_DISABLED);
}
#ifndef VITA
/* The blend modes of the processes arrive as raw GL enums (custom_blendmode): translated to the RHI's. */
static rhi_blend_factor gl_to_bf(int e) {
    switch (e) {
        case GL_ZERO: return RHI_BF_ZERO;                       case GL_ONE: return RHI_BF_ONE;
        case GL_SRC_COLOR: return RHI_BF_SRC_COLOR;             case GL_ONE_MINUS_SRC_COLOR: return RHI_BF_ONE_MINUS_SRC_COLOR;
        case GL_SRC_ALPHA: return RHI_BF_SRC_ALPHA;             case GL_ONE_MINUS_SRC_ALPHA: return RHI_BF_ONE_MINUS_SRC_ALPHA;
        case GL_DST_ALPHA: return RHI_BF_DST_ALPHA;             case GL_ONE_MINUS_DST_ALPHA: return RHI_BF_ONE_MINUS_DST_ALPHA;
        case GL_DST_COLOR: return RHI_BF_DST_COLOR;             case GL_ONE_MINUS_DST_COLOR: return RHI_BF_ONE_MINUS_DST_COLOR;
        case GL_SRC_ALPHA_SATURATE: return RHI_BF_SRC_ALPHA_SATURATE;
        default: return RHI_BF_ONE;
    }
}
static rhi_blend_op gl_to_bop(int e) {
    switch (e) { case GL_FUNC_SUBTRACT: return RHI_BOP_SUBTRACT; case GL_FUNC_REVERSE_SUBTRACT: return RHI_BOP_REVERSE_SUBTRACT;
                 case GL_MIN: return RHI_BOP_MIN; case GL_MAX: return RHI_BOP_MAX; default: return RHI_BOP_ADD; }
}
/* Set the blend state for an entity, replicating BennuGD's 2D blend modes
   (same src/dst factors + equation as gr_set_blend), incl. CUSTOM. */
static void apply_entity_blend(const G3DEntity *e) {
    int srgb, drgb, salpha, dalpha, ergb = GL_FUNC_ADD, ealpha = GL_FUNC_ADD;
    switch (e->blend_mode) {
        case G3D_BLEND_PREMULTIPLIED_ALPHA:
            srgb = GL_ONE;       drgb = GL_ONE_MINUS_SRC_ALPHA;
            salpha = GL_ONE;     dalpha = GL_ONE_MINUS_SRC_ALPHA; break;
        case G3D_BLEND_MULTIPLY:
            srgb = GL_DST_COLOR; drgb = GL_ZERO;
            salpha = GL_SRC_ALPHA; dalpha = GL_ONE_MINUS_SRC_ALPHA; break;
        case G3D_BLEND_ADD:
            srgb = GL_SRC_ALPHA; drgb = GL_ONE;
            salpha = GL_SRC_ALPHA; dalpha = GL_ONE; break;
        case G3D_BLEND_SUBTRACT:
            srgb = GL_ONE;       drgb = GL_ONE;   ergb = GL_FUNC_SUBTRACT;
            salpha = GL_ONE;     dalpha = GL_ONE; ealpha = GL_FUNC_SUBTRACT; break;
        case G3D_BLEND_MOD_ALPHA:
            srgb = GL_ZERO;      drgb = GL_ONE;
            salpha = GL_ZERO;    dalpha = GL_SRC_ALPHA; break;
        case G3D_BLEND_SET_ALPHA:
            srgb = GL_ZERO;      drgb = GL_ONE;
            salpha = GL_ONE;     dalpha = GL_ZERO; break;
        case G3D_BLEND_SET:
            srgb = GL_ONE;       drgb = GL_ZERO;
            salpha = GL_ONE;     dalpha = GL_ZERO; break;
        case G3D_BLEND_NORMAL_KEEP_ALPHA:
            srgb = GL_SRC_ALPHA; drgb = GL_ONE_MINUS_SRC_ALPHA;
            salpha = GL_ZERO;    dalpha = GL_ONE; break;
        case G3D_BLEND_NORMAL_ADD_ALPHA:
            srgb = GL_SRC_ALPHA; drgb = GL_ONE_MINUS_SRC_ALPHA;
            salpha = GL_ONE;     dalpha = GL_ONE; break;
        case G3D_BLEND_NORMAL_FACTOR_ALPHA:
            srgb = GL_SRC_ALPHA; drgb = GL_ONE_MINUS_SRC_ALPHA;
            salpha = GL_ONE_MINUS_DST_ALPHA; dalpha = GL_ONE; break;
        case G3D_BLEND_ALPHA_MASK:
            srgb = GL_ZERO;      drgb = GL_ONE;
            salpha = GL_ZERO;    dalpha = GL_ONE_MINUS_SRC_ALPHA; break;
        case G3D_BLEND_CUSTOM:  /* raw GL enums from the process' custom_blendmode */
            srgb = e->blend_custom[0]; drgb = e->blend_custom[1];
            salpha = e->blend_custom[2]; dalpha = e->blend_custom[3];
            ergb = e->blend_custom[4];   ealpha = e->blend_custom[5]; break;
        default: /* NORMAL / NONE / DISABLED -> standard alpha */
            srgb = GL_SRC_ALPHA; drgb = GL_ONE_MINUS_SRC_ALPHA;
            salpha = GL_SRC_ALPHA; dalpha = GL_ONE_MINUS_SRC_ALPHA; break;
    }
    rhi_set_blend_custom(gl_to_bf(srgb), gl_to_bf(drgb), gl_to_bf(salpha), gl_to_bf(dalpha), gl_to_bop(ergb), gl_to_bop(ealpha));
}
#endif

/* ============================================================================
   FRAME RENDERING
   ============================================================================
 */

#ifndef VITA
static void ensure_hdr_targets(uint32_t w, uint32_t h);
#endif

void rhi_gl_gpupass_frame(void);
static unsigned int g_frame_serial = 1, g_depth_serial = 0;   /* depth copy of THIS frame? (soft particles) */
void g3d_renderer_begin_frame(void) {
    if (!g_renderer.initialized)
        return;
    g_frame_serial++;
    if (rhi_backend_current() == RHI_BACKEND_GL) rhi_gl_gpupass_frame();

#ifndef VITA
    /* Refresh the IBL environment before binding our targets (it captures the
       sky into its own FBO). No-op unless the sky changed. */
    {   extern void g3d_prof_mark_pub(const char *name); g3d_prof_mark_pub("r_bf_start");
        g3d_atmosphere_update(g_renderer.active_camera);   /* the physical sky first: the IBL captures it */
        g3d_ibl_update();
        g3d_prof_mark_pub("r_bf_ibl"); }

    /* HDR on: the scene renders into the internal RGBA16F buffer; end resolves to the host
       FBO. HDR off: render straight into the host FBO (legacy path). */
    if (g_renderer.hdr_active) {
        ensure_hdr_targets(g_renderer.render_width, g_renderer.render_height);
        g_renderer.framebuffer = g_renderer.hdr_ready ? g_renderer.hdr_fbo : g_renderer.target_fbo;
    } else {
        g_renderer.framebuffer = g_renderer.target_fbo;
    }
    /* Bind target framebuffer (0 = screen, or a GRAPH-backed FBO) */
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    if (g_renderer.framebuffer == g_renderer.target_fbo) {
        rhi_viewport(g_renderer.vp_x, g_renderer.vp_y, g_renderer.vp_w, g_renderer.vp_h);
    } else {
        rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    }

    /* SDL_gpu leaves GL state that breaks raw rendering: scissor test may be
       enabled (clipping everything), clear color/masks may be changed. Reset
       the state we depend on every frame. */
    rhi_state_sync();      /* the 2D (SDL_gpu) touched the state: the real one is read again before going on with the RHI tracking */
    rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_set_color_write(1);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
    /* Backface culling is OFF by default (everything is two-sided). Maps with
       single-sided quads (GTA-style signs) enable it so you don't see mirrored
       backs. flip_y (GRAPH render) inverts winding, so pick the front face to match. */
    if (g_backface_cull) {
        rhi_set_cull(RHI_CULL_BACK);
        rhi_set_front_cw(g_renderer.flip_y);
    } else {
        rhi_set_cull(RHI_CULL_NONE);
    }

    {   extern void g3d_prof_mark_pub(const char *name); g3d_prof_mark_pub("r_bf_targets"); }
    /* Re-apply our clear color (SDL_gpu may have reset it) and clear */
    rhi_clear(RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, g_renderer.clear_color[0], g_renderer.clear_color[1],
                 g_renderer.clear_color[2], g_renderer.clear_color[3]);

    /* Enable depth testing */
    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
#endif

    /* Reset stats */
    g_renderer.draw_calls = 0;
    g_renderer.triangles_rendered = 0;
    g_renderer.entities_culled = 0;
}

/* ---- SUN SHADOW IN TWO CASCADES (atlas) ----
   The shadow map is a single texture 1.5 W wide by H high (W = shadow_map_width):
     - NEAR cascade: takes x 0..W, y 0..H     (SHADOW_NEAR_EXTENT m radius: sharp, around the camera)
     - FAR cascade:  takes x W..1.5W, y 0..H/2 (SHADOW_FAR_EXTENT m radius: distant shadows without popping in)
   The shaders choose the cascade by distance to the camera, blend them at the border and fade the far one at its limit.
   Each cascade centers its window on a multiple of the texel (no flicker when the camera moves). The far one is redrawn
   every 2 frames (it barely changes). */
#ifdef __vita__
#define SHADOW_NEAR_EXTENT 24.0f                             /* a single cascade: 48 m in 1024 = 5 cm per texel */
#else
#define SHADOW_NEAR_EXTENT 60.0f
#endif
#define SHADOW_FAR_EXTENT  300.0f
#define SHADOW_DIST        120.0f
/* Depth of the far cascade (on each side of the center, along the light). With 120 m, like the near one, and a low sun
   (almost horizontal light) what was more than 120 m towards the sun within its 300 m width was clipped: mountain
   shadows popped in as you got closer. The shader biases (calculateShadow) are measured for these two sizes. */
#define SHADOW_FAR_DIST    300.0f

#ifdef __vita__
static void vita_luces(void) {
    if (g_vita_luz.gen == g_vita_gen) return;
    memset(&g_vita_luz, 0, sizeof g_vita_luz);
    g_vita_luz.gen = g_vita_gen;
    int n = 0; int *ids = g3d_scene_impl_get_lights(&n);
    G3DLight *foco = NULL; float sol = -1.0f;
    for (int i = 0; i < n; i++) {
        G3DLight *l = g3d_light_impl_get(ids[i]);
        if (!l || !l->active) continue;
        if (l->type == G3D_LIGHT_TYPE_SPOT && l->intensity > 0.3f && (!foco || l->intensity > foco->intensity)) foco = l;
        if (l->type == G3D_LIGHT_TYPE_DIRECTIONAL && sol < 0.0f) sol = l->intensity * (0.3f * l->color[0] + 0.6f * l->color[1] + 0.1f * l->color[2]);
    }
    g_vita_luz.sin_sombra = sol >= 0.0f && sol < 0.32f;
    if (!foco || !g_vita_faro[0] || !g_vita_faro[1]) return;
    g_vita_luz.faro = 1;
    Vec3 d = vec3_normalize(foco->direction);
    float k = foco->intensity * 0.19f; if (k > 0.9f) k = 0.9f;
    g_vita_luz.pos[0] = foco->position.x; g_vita_luz.pos[1] = foco->position.y; g_vita_luz.pos[2] = foco->position.z;
    g_vita_luz.dir[0] = d.x; g_vita_luz.dir[1] = d.y; g_vita_luz.dir[2] = d.z;
    for (int c = 0; c < 3; c++) g_vita_luz.col[c] = foco->color[c] * k;
    /* the glow: the lit point light closest to the spotlight */
    float mejor = 15.0f * 15.0f; G3DLight *halo = NULL;
    for (int i = 0; i < n; i++) {
        G3DLight *l = g3d_light_impl_get(ids[i]);
        if (!l || !l->active || l->type != G3D_LIGHT_TYPE_POINT || l->intensity <= 0.05f) continue;
        Vec3 q = vec3_sub(l->position, foco->position); float d2 = vec3_dot(q, q);
        if (d2 < mejor) { mejor = d2; halo = l; }
    }
    if (halo) {
        float r = halo->range > 1.0f ? halo->range : 20.0f, hk = halo->intensity * 0.07f; if (hk > 0.14f) hk = 0.14f;
        g_vita_luz.halo[0] = halo->position.x; g_vita_luz.halo[1] = halo->position.y; g_vita_luz.halo[2] = halo->position.z; g_vita_luz.halo[3] = 1.0f / (r * r);
        for (int c = 0; c < 3; c++) g_vita_luz.halocol[c] = halo->color[c] * hk;
    }
}
#endif

uint32_t g3d_renderer_shadow_atlas_width(void) { return g_renderer.shadow_map_width + g_renderer.shadow_map_width / 2; }

#ifndef VITA
/* Does the volume of the mesh (sphere enclosing its box) touch the cascade window? lsm is orthographic.
   On every platform: without this, on PC each cascade drew ALL the entities (a 6 km chunked scenery and the traffic:
   7-8 ms of shadow pass). */
static int shadow_caster_inside(Mat4 lsm, Mat4 world, const G3DEntity *e, G3DMesh *m, float extent) {
    Vec3 c; float r;
    if (e->box_stamp && e->box_stamp == g3d_entity_world_stamp) {   /* prepared this frame */
        c = vec3_make(e->wsph[0], e->wsph[1], e->wsph[2]); r = e->wsph[3] / extent;
    } else {
        Vec3 lo = vec3_make(m->aabb_min[0], m->aabb_min[1], m->aabb_min[2]), hi = vec3_make(m->aabb_max[0], m->aabb_max[1], m->aabb_max[2]);
        c = mat4_transform_point(world, vec3_scale(vec3_add(lo, hi), 0.5f));
        Vec3 k = mat4_transform_point(world, hi);
        Vec3 d = vec3_sub(k, c);
        r = sqrtf(vec3_dot(d, d)) / extent;
    }
#ifdef __vita__
    if (r * extent > 25.0f) return 0;      /* huge chunks (ground, track, hills): they receive shadows but do not cast them */
#endif
    Vec3 p = mat4_transform_point(lsm, c);
    return fabsf(p.x) <= 1.0f + r && fabsf(p.y) <= 1.0f + r;
}

/* Draws the scene depth from the sun into the rectangle (vx, vy, vw, vh) of the atlas, with a window 2*extent wide. */
static Mat4 shadow_render_cascade(Vec3 dir, Vec3 center, float extent, float dist, int vx, int vy, int vw, int vh) {
    Vec3 up = (fabsf(dir.y) > 0.99f) ? vec3_make(0, 0, 1) : vec3_make(0, 1, 0);
    /* center snapped to the texel grid (in the plane perpendicular to the light): the shadow does not "swim" when the camera moves */
    Vec3 right = vec3_normalize(vec3_cross(dir, up));
    Vec3 upv = vec3_cross(right, dir);
    float texel = (2.0f * extent) / (float)vw;
    float cx = vec3_dot(center, right), cy = vec3_dot(center, upv);
    float sx = floorf(cx / texel + 0.5f) * texel, sy = floorf(cy / texel + 0.5f) * texel;
    center = vec3_add(center, vec3_add(vec3_scale(right, sx - cx), vec3_scale(upv, sy - cy)));
    Vec3 eye = vec3_sub(center, vec3_scale(dir, dist));
    Mat4 light_view = mat4_look_at(eye, center, up);
    Mat4 light_proj = mat4_ortho(-extent, extent, -extent, extent, 1.0f, dist * 2.0f);
    Mat4 lsm = mat4_multiply(light_proj, light_view);

    rhi_viewport(vx, vy, vw, vh);
#ifdef __vita__
    rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_depth_write(1);
    rhi_set_color_write(1);
    rhi_clear(RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 1.0f, 1.0f, 1.0f, 1.0f);
    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
#else
    rhi_set_scissor(1, vx, vy, vw, vh);
    rhi_clear(RHI_CLEAR_DEPTH, 0, 0, 0, 0);                        /* only the zone of this cascade */
    rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    rhi_set_color_write(0);
    rhi_set_depth_bias(2.0f, 4.0f);
#endif

    G3DShaderProgram *sh = (G3DShaderProgram *)g_renderer.shadow_shader;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uLightSpaceMatrix", lsm);

    int entity_count = 0;
    int *entities = g3d_scene_impl_get_entities(&entity_count);
    if (g_renderer_phong_rt && !volfog_wants_shadow()) entity_count = 0;    /* with ray tracing entities cast shadows by rays: here only instances and sprites (the volumetric fog does need the whole map) */
#ifdef __vita__
    int solo_marcadas = 0;                         /* with some entity marked (the karts), only those cast shadows */
    for (int i = 0; i < entity_count && !solo_marcadas; i++) {
        G3DEntity *e = g3d_entity_impl_get(entities[i]);
        if (e && e->active && e->sombra_marcada) solo_marcadas = 1;
    }
#endif
    for (int i = 0; i < entity_count; i++) {
        G3DEntity *e = g3d_entity_impl_get(entities[i]);
        if (!e || !e->active || !e->mesh)
            continue;
        if (((G3DMesh *)e->mesh)->blend_alpha > 0.0f) continue;      /* glass casts no shadow */
#ifdef __vita__
        if (solo_marcadas && !e->sombra_marcada) {
            G3DEntity *padre = e->parent_id >= 0 ? g3d_entity_impl_get(e->parent_id) : NULL;
            if (!padre || !padre->sombra_marcada) continue;
        }
        if (e->opacity < 0.8f) continue;           /* translucent things (tire marks, smoke) cast no shadow */
        if (((G3DMesh *)e->mesh)->sector && !((G3DMesh *)e->mesh)->gpu_uploaded) continue;
#endif
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 world = g3d_entity_impl_get_world_matrix(entities[i]);
        if (!shadow_caster_inside(lsm, world, e, m, extent)) continue;      /* outside the shadow window: not even submitted */
        G3DModel *smo = skin_gpu_model(m);
        rhi_geometry *sg = smo ? g3d_mesh_skin_geometry(m, 1) : NULL;
        if (sg) {   /* skinned on the GPU: its shader, then back to the normal one */
            g3d_shader_use(g_skin_shadow);
            g3d_shader_set_mat4(g_skin_shadow, "uLightSpaceMatrix", lsm);
            g3d_shader_set_mat4(g_skin_shadow, "uModel", world);
            skin_set_bones(g_skin_shadow, smo);
            rhi_draw_indexed(sg, RHI_TOPO_TRIANGLES, m->index_count, 0);
            g3d_shader_use(sh);
            continue;
        }
        g3d_shader_set_mat4(sh, "uModel", world);
        rhi_draw_indexed(m->rhi_geo, RHI_TOPO_TRIANGLES, m->index_count, 0);
    }
    rhi_geometry_unbind();
#ifdef __vita__
    return lsm;                                          /* instances and sprites do not write the packed depth */
#else

    /* Instanced vegetation/props also cast shadows */
    g3d_instances_render_depth(lsm);
    /* Sprites cast shadows too, with the same alpha cutout: it is what makes a drawn
       character really stand on the ground. */
    g3d_sprites_render_depth(lsm.m);

    rhi_set_depth_bias(0.0f, 0.0f);
    rhi_set_color_write(1);
    return lsm;
#endif
}
#endif

void g3d_renderer_shadow_pass(void) {
    {   /* dev tuning: refresh the sun shadow map only every Nth frame (map + matrix are kept) */
        static unsigned int n_ = 0;
        int ev_ = g3d_dev_cfg("shadow_every", G3D_SHADOW_EVERY_DEFAULT);
        if (ev_ > 1 && (n_++ % (unsigned)ev_)) return;
    }
    if (!g_renderer.initialized || !g_renderer.shadow_enabled)
        return;
#ifdef __vita__
    vita_luces();
    if (g_vita_luz.sin_sombra) return;          /* at night or in a storm the shadow is barely visible: we save the pass */
#endif

#ifndef VITA
    /* Find the main directional light to cast from */
    int light_count = 0;
    int *light_ids = g3d_scene_impl_get_lights(&light_count);
    G3DLight *main_light = NULL;
    for (int i = 0; i < light_count; i++) {
        G3DLight *l = g3d_light_impl_get(light_ids[i]);
        if (l && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
            main_light = l;
            break;
        }
    }
    if (!main_light)
        return;

    Vec3 dir = vec3_normalize(main_light->direction);
    /* Center the shadow region on the camera (ground level) so the player's
       surroundings cast shadows in a big open world, not just the origin. */
    Vec3 center = vec3_make(0.0f, 0.0f, 0.0f);
    if (g_renderer.active_camera) {
        center.x = g_renderer.active_camera->position.x;
        center.z = g_renderer.active_camera->position.z;
    }

#ifdef __vita__
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.shadow_framebuffer));
#else
    rhi_target_bind(g_renderer.shadow_rt);
#endif
    int W = (int)g_renderer.shadow_map_width, H = (int)g_renderer.shadow_map_height;
    g_renderer.light_space_matrix = shadow_render_cascade(dir, center, SHADOW_NEAR_EXTENT, SHADOW_DIST, 0, 0, W, H);
#ifdef __vita__
    rhi_gl_target_bind_raw((uint32_t)(0));
    return;                                           /* a single cascade */
#endif
#ifdef G3D_HAVE_VULKAN
    if (rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_gpu_mark("r_shadow_near");   /* GPU cost: near cascade / far one */
#endif
    static unsigned int far_n = 0;
    if (g3d_dev_cfg("far_every", 2) <= 1 || (far_n++ & 1) == 0 || far_n < 4)              /* the far one, every 2 frames (and the first times, so it exists) */
        g_renderer.light_space_matrix2 = shadow_render_cascade(dir, center, SHADOW_FAR_EXTENT, SHADOW_FAR_DIST, W, 0, W / 2, H / 2);
#endif
}

/* Render scene depth from the first spot light's point of view, so its lit cone
   can be tested for occlusion (moving shadows that follow the flashlight). */
void g3d_renderer_spot_shadow_pass(void) {
#ifdef __vita__
    g_renderer.num_shadow_casters = 0;                       /* no spotlight shadows on Vita */
    return;
#endif
    {   /* same for the torch/spot shadow maps (the caster list is kept between refreshes) */
        static unsigned int n_ = 0;
        int ev_ = g3d_dev_cfg("spotshadow_every", 1)   /* always every frame: the spotlight is a moving car, with the old map the shadow jumps */;
        if (ev_ > 1 && (n_++ % (unsigned)ev_)) return;
    }
    g_renderer.num_shadow_casters = 0;
    if (!g_renderer.initialized || !g_renderer.shadow_enabled)
        return;
    if (g3d_dev_cfg("spot_off", 0)) return;      /* dev: no spotlight shadows (to isolate a bug) */

#ifndef VITA
    int light_count = 0;
    int *light_ids = g3d_scene_impl_get_lights(&light_count);

    /* Pick up to 4 shadow casters: any spotlight, then the nearest point lights (torches)
       to the camera, so several torches cast shadows at once (no sudden pop-in). */
    Vec3 cam = g_renderer.active_camera ? g_renderer.active_camera->position : vec3_make(0, 0, 0);
    int cand_id[4]; float cand_d[4]; int ncand = 0;
    static int prev_caster[4] = { -1, -1, -1, -1 };
    int maxc = G3D_MAX_SC;
#ifdef __PROSPERO__
    maxc = g3d_dev_cfg("spot_casters", G3D_MAX_SC);     /* dev: limit how many spotlights cast shadows */
    if (maxc < 1) maxc = 1;
    if (maxc > G3D_MAX_SC) maxc = G3D_MAX_SC;
#endif
    for (int i = 0; i < light_count; i++) {
        G3DLight *l = g3d_light_impl_get(light_ids[i]);
        if (!l || !l->active || l->intensity <= 0.0f) continue;
        if (l->type != G3D_LIGHT_TYPE_SPOT && l->type != G3D_LIGHT_TYPE_POINT) continue;
        float dd;
        /* spotlights go before point lights, and among themselves by closeness to the camera: so the group of 4 that casts
           shadows is stable (in list order, when the headlights of several karts turned on in a tunnel the group changed from
           one frame to the next) */
        { Vec3 v = vec3_sub(l->position, cam); dd = v.x*v.x + v.y*v.y + v.z*v.z; }
        /* out of range: its light reaches nothing near the camera and its shadow would not be seen (tunnel lights 1 km away,
           headlights of distant cars); without this it paid up to 4 shadow maps for spotlights that light nothing visible */
        { float alc = (l->range > 0.0f ? l->range : 30.0f) * 1.5f + 40.0f; if (dd > alc * alc) continue; }
        /* hysteresis: the one already casting a shadow stays unless another is much closer (otherwise, when two karts cross,
           the tunnel shadow appears and disappears at once) */
        for (int k = 0; k < G3D_MAX_SC; k++) if (prev_caster[k] == light_ids[i]) { dd *= 0.35f; break; }
        if (l->type == G3D_LIGHT_TYPE_SPOT) dd -= 1.0e7f * (l->intensity + 1.0f);   /* the most powerful first (the player's headlight), without alternating with the rivals */
        if (ncand < maxc) { cand_id[ncand] = light_ids[i]; cand_d[ncand] = dd; ncand++; }
        else {
            int worst = 0; for (int k = 1; k < maxc; k++) if (cand_d[k] > cand_d[worst]) worst = k;
            if (dd < cand_d[worst]) { cand_id[worst] = light_ids[i]; cand_d[worst] = dd; }
        }
    }
    for (int k = 0; k < 4; k++) prev_caster[k] = (k < ncand) ? cand_id[k] : -1;
    if (ncand == 0) return;

    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    rhi_set_color_write(0);
    rhi_set_depth_bias(2.0f, 4.0f);
    G3DShaderProgram *sh = (G3DShaderProgram *)g_renderer.shadow_shader;
    g3d_shader_use(sh);
    int entity_count = 0;
    int *entities = g3d_scene_impl_get_entities(&entity_count);

    for (int c = 0; c < ncand; c++) {
        G3DLight *l = g3d_light_impl_get(cand_id[c]);
        if (!l) continue;
        int is_point = (l->type == G3D_LIGHT_TYPE_POINT);
        Vec3 eye = l->position;
        Vec3 dir = is_point ? vec3_make(0.0f, -1.0f, 0.0f) : vec3_normalize(l->direction);
        float fov = is_point ? 150.0f : (l->cone_angle + 8.0f);
        if (fov > 175.0f) fov = 175.0f;
        float range = (l->range > 1.0f) ? l->range : 30.0f;
        Vec3 target = vec3_add(eye, dir);
        Vec3 up = (fabsf(dir.y) > 0.99f) ? vec3_make(0, 0, 1) : vec3_make(0, 1, 0);
        Mat4 view = mat4_look_at(eye, target, up);
        Mat4 proj = mat4_perspective(fov, 1.0f, 0.5f, range);
        g_renderer.spot_light_space_matrix[c] = mat4_multiply(proj, view);
        g_renderer.shadow_caster_id[c] = cand_id[c];

        rhi_target_bind(g_renderer.spot_rt[c]);
        rhi_viewport(0, 0, g_renderer.shadow_map_width, g_renderer.shadow_map_height);
        rhi_clear(RHI_CLEAR_DEPTH, 0, 0, 0, 0);
        g3d_shader_set_mat4(sh, "uLightSpaceMatrix", g_renderer.spot_light_space_matrix[c]);
        for (int i = 0; i < entity_count; i++) {
            G3DEntity *e = g3d_entity_impl_get(entities[i]);
            if (!e || !e->active || !e->mesh) continue;
            G3DMesh *m = (G3DMesh *)e->mesh;
            Mat4 world = g3d_entity_impl_get_world_matrix(entities[i]);
            if (is_point) {
                float dx = world.m[12] - eye.x, dz = world.m[14] - eye.z;
                if (dx * dx + dz * dz < 9.0f) continue;   /* the torch that owns this light */
            }
            {   /* out of the light's range it cannot cast a shadow: not even submitted (before only on PS5; on PC each spotlight
                   drew the whole scene again, several ms per spotlight) */
                Vec3 mc; float mr;
                if (e->box_stamp && e->box_stamp == g3d_entity_world_stamp) { mc = vec3_make(e->wsph[0], e->wsph[1], e->wsph[2]); mr = e->wsph[3]; }
                else {
                    Vec3 lo = vec3_make(m->aabb_min[0], m->aabb_min[1], m->aabb_min[2]), hi = vec3_make(m->aabb_max[0], m->aabb_max[1], m->aabb_max[2]);
                    mc = mat4_transform_point(world, vec3_scale(vec3_add(lo, hi), 0.5f));
                    Vec3 mk = mat4_transform_point(world, hi), md = vec3_sub(mk, mc);
                    mr = sqrtf(vec3_dot(md, md));
                }
                Vec3 ml = vec3_sub(mc, eye);
                float dist = sqrtf(vec3_dot(ml, ml));
                if (dist - mr > range) continue;
                /* and outside the light's view volume either: it cannot write anything into its map (what is behind or to the
                   sides of some headlights is half the scene) */
                Vec3 pv = mat4_transform_point(view, mc);
                float zf = -pv.z, tf = tanf(fov * 0.5f * 3.14159265f / 180.0f), margen = mr * sqrtf(1.0f + tf * tf);
                if (zf + mr < 0.0f || fabsf(pv.x) > zf * tf + margen || fabsf(pv.y) > zf * tf + margen) continue;
            }
            G3DModel *smo = skin_gpu_model(m);
            rhi_geometry *sg = smo ? g3d_mesh_skin_geometry(m, 1) : NULL;
            if (sg) {
                g3d_shader_use(g_skin_shadow);
                g3d_shader_set_mat4(g_skin_shadow, "uLightSpaceMatrix", g_renderer.spot_light_space_matrix[c]);
                g3d_shader_set_mat4(g_skin_shadow, "uModel", world);
                skin_set_bones(g_skin_shadow, smo);
                rhi_draw_indexed(sg, RHI_TOPO_TRIANGLES, m->index_count, 0);
                g3d_shader_use(sh);
                continue;
            }
            g3d_shader_set_mat4(sh, "uModel", world);
            rhi_draw_indexed(m->rhi_geo, RHI_TOPO_TRIANGLES, m->index_count, 0);
        }
        rhi_geometry_unbind();
    }

    rhi_set_depth_bias(0.0f, 0.0f);
    rhi_set_color_write(1);
    g_renderer.num_shadow_casters = ncand;
#endif
}

uint32_t g3d_renderer_reflection_texture(void) { return g_renderer.refl_texture; }
uint32_t g3d_renderer_scene_texture(void) { return g_renderer.scene_texture; }
/* bind renderer textures without exposing GL ids (on Vita there is no RHI: direct GL) */
static void bind_gl2d(uint32_t id, int unit) { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, id); }
void g3d_renderer_bind_scene(int unit)       { if (g_renderer.scene_cap) rhi_texture_bind(g_renderer.scene_cap, unit); else bind_gl2d(g_renderer.scene_texture, unit); }
void g3d_renderer_bind_scene_depth(int unit) { if (g_renderer.scene_depth_cap) rhi_texture_bind(g_renderer.scene_depth_cap, unit); else bind_gl2d(g_renderer.scene_depth_tex, unit); }
void g3d_renderer_bind_reflection(int unit)  { if (g_renderer.refl_rt) rhi_texture_bind(rhi_target_color(g_renderer.refl_rt), unit); else bind_gl2d(g_renderer.refl_texture, unit); }
void g3d_renderer_bind_shadow(int unit)      { if (g_renderer.shadow_rt) rhi_texture_bind(rhi_target_color(g_renderer.shadow_rt), unit); else bind_gl2d(g_renderer.shadow_texture, unit); }

/* Rectangle the scene is actually being drawn into, which is what the screen-space
   passes (water refraction and SSR, mirrors) must capture.
 *
 * It is NOT always render_width x render_height: a host that renders into its own
 * framebuffer -- the editor draws the scene into its viewport texture -- sets the
 * physical viewport WITHOUT changing the nominal render size. Capturing the
 * nominal size then grabs a rectangle that does not line up with what was drawn,
 * and anything reconstructing a screen UV from clip space samples the wrong
 * texels, which shows up as hard screen-aligned rectangles across the water. */
static void renderer_capture_rect(int *x, int *y, uint32_t *w, uint32_t *h) {
    /* Ask GL what the viewport actually is, rather than reconstructing it from
       our own bookkeeping. A screen UV recovered from clip space is by definition
       relative to the live viewport, so this is the one answer that is always
       right -- including for hosts that never tell us their size. The editor is
       exactly that case: it sets the physical viewport for its scene panel but
       never calls g3d_renderer_set_viewport_size, so render_width stays at
       whatever the window was on startup. */
    GLint vp[4] = { 0, 0, 0, 0 };
    rhi_get_viewport(vp);
    if (vp[2] > 0 && vp[3] > 0) {
        *x = vp[0]; *y = vp[1];
        *w = (uint32_t)vp[2]; *h = (uint32_t)vp[3];
    } else {
        *x = 0; *y = 0;
        *w = g_renderer.render_width; *h = g_renderer.render_height;
    }
}

uint32_t g3d_renderer_capture_scene(void) {
#ifndef VITA
    int cx, cy; uint32_t w, h;
    renderer_capture_rect(&cx, &cy, &w, &h);
    if (w == 0 || h == 0) return 0;
    /* Copies the current color (the opaque scene) to a texture. With HDR on the source is RGBA16F: an 8-bit RGB target
       forces the PS5 driver to convert on the CPU (~140 ms/frame at 1080p); an RGBA16F one is a GPU copy. */
    rhi_format cap_fmt = (g_renderer.hdr_active && g_renderer.hdr_ready && !g3d_dev_cfg("capfmt_rgb", 0)) ? RHI_FMT_RGBA16F : RHI_FMT_RGBA8;
    g_renderer.scene_cap = rhi_capture(g_renderer.scene_cap, cap_fmt, cx, cy, (int)w, (int)h);
    g_renderer.scene_texture = rhi_gl_texture_id(g_renderer.scene_cap);
    g_renderer.scene_tex_w = w; g_renderer.scene_tex_h = h;
    return g_renderer.scene_texture;
#else
    return 0;
#endif
}

uint32_t g3d_renderer_capture_depth(void) {
#ifndef VITA
    int cx, cy; uint32_t w, h;
    renderer_capture_rect(&cx, &cy, &w, &h);   /* same rect as the colour copy */
    if (w == 0 || h == 0) return 0;
    g_renderer.scene_depth_cap = rhi_capture(g_renderer.scene_depth_cap, RHI_FMT_D32F, cx, cy, (int)w, (int)h);
    g_renderer.scene_depth_tex = rhi_gl_texture_id(g_renderer.scene_depth_cap);
    g_renderer.scene_depth_w = w; g_renderer.scene_depth_h = h;
    g_depth_serial = g_frame_serial;
    return g_renderer.scene_depth_tex;
#else
    return 0;
#endif
}
uint32_t g3d_renderer_scene_depth_texture(void) { return g_renderer.scene_depth_tex; }
void g3d_renderer_scene_depth_size(int *w, int *h) { *w = (int)g_renderer.scene_depth_w; *h = (int)g_renderer.scene_depth_h; }
/* Depth of the opaque scene for this frame, for soft particles (smoke and flames that fade where they
   meet the ground or a wall instead of cutting it with a hard line). Reuses the water's copy when it was
   already taken this frame; otherwise takes one. Returns 0 if there is none (Vita; PS5 unless
   cfg fx_depth=1, where the copy is a CPU blit of ~2 ms). */
int g3d_renderer_fresh_scene_depth(void) {
#ifdef __vita__
    return 0;
#else
    if (g_depth_serial == g_frame_serial && g_renderer.scene_depth_tex) return 1;
#ifdef __PROSPERO__
    if (!g3d_dev_cfg("fx_depth", 0)) return 0;
#else
    if (!g3d_dev_cfg("fx_depth", 1)) return 0;
#endif
    g3d_renderer_capture_depth();
    return g_depth_serial == g_frame_serial && g_renderer.scene_depth_tex;
#endif
}

void g3d_renderer_set_underwater(int on, float r, float g, float b, float strength) {
    g_renderer.underwater = on ? 1 : 0;
    g_renderer.underwater_tint[0] = r;
    g_renderer.underwater_tint[1] = g;
    g_renderer.underwater_tint[2] = b;
    g_renderer.underwater_strength = strength > 0.0f ? strength : 1.0f;
}

#ifndef VITA
static const char *post_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
static const char *post_frag_underwater =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uScene; uniform float uTime; uniform vec3 uTint; uniform float uStr;\n"
    "void main(){\n"
    "  vec2 uv = vUV;\n"
    "  uv.x += sin(uv.y * 26.0 + uTime * 2.0) * 0.006 * uStr;\n"
    "  uv.y += cos(uv.x * 30.0 + uTime * 1.7) * 0.006 * uStr;\n"
    "  vec3 c = texture(uScene, clamp(uv, 0.001, 0.999)).rgb;\n"
    "  c = mix(c, uTint, 0.38 * uStr);\n"            // water tint
    "  float d = distance(vUV, vec2(0.5));\n"
    "  c *= 1.0 - d * 0.7 * uStr;\n"                 // darken the edges
    "  F = vec4(c, 1.0);\n"
    "}\n";

/* Shared fullscreen triangle (post passes). */
static void ensure_fs_quad(void) {
    if (g_renderer.post_vao) return;
    float quad[] = { -1, -1,  3, -1,  -1, 3 };   /* one big triangle covers the screen */
    rhi_buffer *vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, sizeof(quad), quad);
    rhi_vertex_layout lay = {0};
    lay.stride = 2 * sizeof(float); lay.attr_count = 1;
    lay.attrs[0].location = 0; lay.attrs[0].components = 2; lay.attrs[0].type = RHI_ATTR_FLOAT;
    g_renderer.post_geo = rhi_geometry_create(&lay, vb, NULL, RHI_INDEX_NONE);
    g_renderer.post_vb = vb;
    g_renderer.post_vao = rhi_gl_geometry_vao(g_renderer.post_geo);
    g_renderer.post_vbo = rhi_gl_buffer_id(vb);
}

/* Fullscreen underwater pass: grab the frame and redraw it tinted + wobbling. */
void g3d_renderer_underwater_pass(void) {
    if (!g_renderer.underwater) return;
    if (!g_renderer.post_shader)
        g_renderer.post_shader = g3d_shader_create(post_vert, post_frag_underwater);
    ensure_fs_quad();
    if (!g_renderer.post_shader) return;
    /* Draw into the scene framebuffer (HDR fbo when HDR is on); a prior pass may
       have left another FBO bound, which would send the tint nowhere visible. */
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    g3d_renderer_capture_scene();   /* grab the current frame */
    G3DShaderProgram *sh = (G3DShaderProgram *)g_renderer.post_shader;
    g3d_shader_use(sh);
    rhi_texture_bind(g_renderer.scene_cap, 0);
    g3d_shader_set_int(sh, "uScene", 0);
    g3d_shader_set_float(sh, "uTime", (float)g3d_ticks() / 1000.0f);
    g3d_shader_set_float(sh, "uStr", g_renderer.underwater_strength);
    g3d_shader_set_vec3(sh, "uTint", vec3_make(g_renderer.underwater_tint[0],
                                               g_renderer.underwater_tint[1],
                                               g_renderer.underwater_tint[2]));
    rhi_set_depth_test(0);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_set_depth_test(1);
}
/* ---- HDR + bloom post pipeline (GL3.3) ---------------------------------- */
static const char *hdr_bright_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uHDR; uniform float uThresh;\n"
    "void main(){ vec3 c = texture(uHDR, vUV).rgb; if (any(isnan(c)) || any(isinf(c))) c = vec3(0.0);\n"
    "  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
    "  float k = max(l - uThresh, 0.0);\n"
    "  F = vec4(c * (k / max(l, 1e-4)), 1.0); }\n";
static const char *hdr_blur_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uTex; uniform float uDirX; uniform float uDirY;\n"
    "void main(){ float w[5] = float[](0.227027, 0.194595, 0.121622, 0.054054, 0.016216);\n"
    "  vec2 d = vec2(uDirX, uDirY);\n"
    "  vec3 c = texture(uTex, vUV).rgb * w[0];\n"
    "  for (int i = 1; i < 5; i++) {\n"
    "    c += texture(uTex, vUV + d * float(i)).rgb * w[i];\n"
    "    c += texture(uTex, vUV - d * float(i)).rgb * w[i]; }\n"
    "  F = vec4(c, 1.0); }\n";
static const char *hdr_resolve_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uHDR; uniform sampler2D uBloom; uniform sampler2D uAO; uniform sampler2D uExpTex; uniform sampler2D uLut;\n"
    "uniform float uExposure; uniform float uBloomAmt; uniform int uTonemap; uniform int uUseAO;\n"
    "uniform float uFlipH;\n"   /* Vulkan: on the screen gl_FragCoord.y starts at the top; uFlipH = screen height brings it back to the GL origin */
    /* libmod_3d_post.c: uAE = (auto, compensacion, min, max); uGrade = (temperatura, tinte, contraste, saturacion);
       uLens = (vineta, grano, aberracion, tiempo); uLutP = (N, fuerza) */
    "uniform vec4 uAE; uniform vec4 uGrade; uniform vec4 uLens; uniform vec2 uLutP; uniform vec2 uOutSize;\n"
    /* local exposure (uLocal = on, shadow, highlight; uLumTex = the 64x64 zones, (w*log2 L, w)) and color by tones */
    "uniform sampler2D uLumTex; uniform vec4 uLocal; uniform vec4 uBalS; uniform vec4 uBalH;\n"
    "const vec3 LW = vec3(0.2126, 0.7152, 0.0722);\n"
    "vec3 aces(vec3 x){ return clamp((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14), 0.0, 1.0); }\n"
    /* AgX (Troy Sobotka; polynomial fit of the base curve): linear light -> image already encoded for the screen */
    "vec3 agxc(vec3 x){ vec3 x2 = x*x; vec3 x4 = x2*x2; return 15.5*x4*x2 - 40.14*x4*x + 31.96*x4 - 6.868*x2*x + 0.4298*x2 + 0.1191*x - 0.00232; }\n"
    "vec3 agx(vec3 v){\n"
    "  v = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336,\n"
    "           0.0792237451477643, 0.0791661274605434, 0.879142973793104) * v;\n"
    "  v = (clamp(log2(max(v, vec3(1e-10))), -12.47393, 4.026069) + 12.47393) / 16.499999;\n"
    "  v = agxc(v);\n"
    "  v = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241,\n"
    "           -0.0990297440797205, -0.0989611768448433, 1.15107367264116) * v;\n"
    "  return clamp(v, 0.0, 1.0); }\n"
    /* Khronos PBR Neutral: leaves colors below 0.76 unchanged and only compresses the highlights */
    "vec3 neutral(vec3 c){ float x = min(c.r, min(c.g, c.b)); c -= x < 0.08 ? x - 6.25*x*x : 0.04;\n"
    "  float pk = max(c.r, max(c.g, c.b)); if (pk < 0.76) return c;\n"
    "  float np = 1.0 - 0.0576 / (pk - 0.52); c *= np / pk;\n"
    "  return mix(c, vec3(np), 1.0 - 1.0 / (0.15 * (pk - np) + 1.0)); }\n"
    "void main(){\n"
    "  float ao = (uUseAO >= 1) ? texture(uAO, vUV).r : 1.0;\n"   /* occlusion and contact shadows (g3d_renderer_ssao_pass) */
    "  vec2 fc = gl_FragCoord.xy; if (uFlipH > 0.0) fc.y = uFlipH - fc.y;\n"
    "  vec3 hdr = texelFetch(uHDR, ivec2(fc), 0).rgb; if (any(isnan(hdr)) || any(isinf(hdr))) hdr = vec3(0.0);\n"   /* 1:1, no bilinear softening */
    "  if (uLens.z > 0.0) { vec2 uv = (fc + 0.5) / vec2(textureSize(uHDR, 0)); vec2 d = (uv - 0.5) * uLens.z * 0.012;\n"
    "    hdr.r = texture(uHDR, uv + d).r; hdr.b = texture(uHDR, uv - d).b; }\n"
    "  float ae = 1.0;\n"   /* target: log average (center-weighted) of 2^-3.4 in linear light, tuned so a normal scene does not change */
    "  if (uAE.x > 0.5) { float ev = clamp(-3.4 - texelFetch(uExpTex, ivec2(0), 0).r + uAE.y, uAE.z, uAE.w); ae = exp2(ev / 2.2); }\n"
    "  float le = 1.0;\n"
    "  if (uLocal.x > 0.5) {\n"   /* everything in the space of the zones: before the automatic exposure */
    "    float lp = log2(max(dot(pow(max(hdr * uExposure, vec3(0.0)), vec3(2.2)), LW), 1e-5));\n"
    "    vec2 gp = (fc + 0.5) / vec2(textureSize(uHDR, 0)) * 64.0 - 0.5; ivec2 g0 = ivec2(floor(gp)); vec2 gf = gp - vec2(g0);\n"
    "    float sb = 0.0, sw = 0.0;\n"
    "    for (int y = -1; y <= 2; y++) for (int x = -1; x <= 2; x++) {\n"
    "      vec2 t = texelFetch(uLumTex, clamp(g0 + ivec2(x, y), ivec2(0), ivec2(63)), 0).rg; float cl = t.x / max(t.y, 1e-4);\n"
    "      vec2 dd = vec2(float(x), float(y)) - gf; float dl = cl - lp;\n"
    "      float wgt = exp(-dot(dd, dd) * 0.8) * (exp(-dl * dl * 0.5) + 0.02); sb += cl * wgt; sw += wgt; }\n"
    "    float base = sb / max(sw, 1e-5), d = base - texelFetch(uExpTex, ivec2(0), 0).r;\n"
    "    le = exp2(clamp(-d * (1.0 - (d > 0.0 ? uLocal.z : uLocal.y)), -3.0, 3.0) / 2.2); }\n"
    "  vec3 c = hdr * uExposure * ao * ae * le + texture(uBloom, vUV).rgb * uBloomAmt * (uAE.x > 0.5 ? uExposure * ae : 1.0);\n"
    "  if (uGrade.x != 0.0 || uGrade.y != 0.0) { vec3 wb = vec3(1.0 + 0.15*uGrade.x, 1.0 - 0.15*uGrade.y, 1.0 - 0.15*uGrade.x); c *= wb / dot(wb, LW); }\n"
    "  if (uTonemap == 1) c = aces(c);\n"
    "  else if (uTonemap == 2) c = agx(pow(max(c, vec3(0.0)), vec3(2.2)));\n"
    "  else if (uTonemap == 3) c = pow(max(neutral(pow(max(c, vec3(0.0)), vec3(2.2))), vec3(0.0)), vec3(1.0/2.2));\n"
    "  else c = min(c, vec3(1.0));\n"
    "  if (uGrade.z != 1.0) c = max((c - 0.5) * uGrade.z + 0.5, vec3(0.0));\n"
    "  if (uGrade.w != 1.0) c = max(mix(vec3(dot(c, LW)), c, uGrade.w), vec3(0.0));\n"
    "  if (uBalS.w > 0.5) { float y = dot(c, LW); vec3 t = mix(uBalS.rgb, uBalH.rgb, smoothstep(0.05, 0.8, y)); c *= t / max(dot(t, LW), 1e-3);\n"
    "    float mx = max(c.r, max(c.g, c.b)), sat = mx > 1e-4 ? (mx - min(c.r, min(c.g, c.b))) / mx : 0.0;\n"
    "    c = max(mix(vec3(dot(c, LW)), c, 1.0 + uBalH.w * (1.0 - sat)), vec3(0.0)); }\n"
    "  c = min(c, vec3(1.0));\n"
    "  if (uLutP.x > 1.5) { float n = uLutP.x; vec3 s = c * (n - 1.0); float z0 = floor(s.b); float z1 = min(z0 + 1.0, n - 1.0);\n"
    "    float v = (s.g + 0.5) / n;\n"
    "    vec3 l0 = texture(uLut, vec2((z0 * n + s.r + 0.5) / (n * n), v)).rgb, l1 = texture(uLut, vec2((z1 * n + s.r + 0.5) / (n * n), v)).rgb;\n"
    "    c = mix(c, mix(l0, l1, s.b - z0), uLutP.y); }\n"
    "  if (uLens.x > 0.0) { vec2 q = (vUV - 0.5) * vec2(uOutSize.x / uOutSize.y, 1.0); float r = length(q) / length(vec2(uOutSize.x / uOutSize.y, 1.0) * 0.5);\n"
    "    c *= 1.0 - min(uLens.x, 1.0) * 0.8 * smoothstep(0.3, 1.05, r); }\n"
    "  if (uLens.y > 0.0) { float h = fract(sin(dot(fc + fract(uLens.w * 7.31) * vec2(113.0, 71.0), vec2(12.9898, 78.233))) * 43758.5453) - 0.5;\n"
    "    c = clamp(c + h * uLens.y * 0.12 * (1.0 - 0.6 * dot(c, LW)), 0.0, 1.0); }\n"
    "  if (uUseAO == 2) c = vec3(texture(uAO, vUV).r);\n"   /* G3D_AO_DEBUG */
    "  F = vec4(c, 1.0); }\n";

static void ensure_hdr_targets(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return;
    if (w != g_renderer.hdr_w || h != g_renderer.hdr_h || !g_renderer.hdr_rt) {
        rhi_target_destroy(g_renderer.hdr_rt); rhi_target_destroy(g_renderer.bloom_rt[0]); rhi_target_destroy(g_renderer.bloom_rt[1]);
        g_renderer.hdr_rt = g_renderer.bloom_rt[0] = g_renderer.bloom_rt[1] = NULL;
        rhi_target_desc td = {0};
        td.width = w; td.height = h; td.color_format = RHI_FMT_RGBA16F; td.depth_sampled = 1;   /* SSAO reads the depth */
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        td.has_color2 = 1; td.color2_format = RHI_FMT_RGBA16F;   /* what the PBR leaves for the reflection pass (Vulkan; GL ignores it) */
        g_renderer.hdr_rt = rhi_target_create(&td);
        if (!g_renderer.hdr_rt) g3d_log(G3D_LOG_ERROR, "HDR framebuffer incomplete\n");
        uint32_t bw = w / 2 ? w / 2 : 1, bh = h / 2 ? h / 2 : 1;
        td.width = bw; td.height = bh; td.depth_sampled = 0;
        for (int i = 0; i < 2; i++) g_renderer.bloom_rt[i] = rhi_target_create(&td);
        g_renderer.hdr_fbo = rhi_gl_target_fbo(g_renderer.hdr_rt);
        g_renderer.hdr_color = rhi_gl_texture_id(rhi_target_color(g_renderer.hdr_rt));
        g_renderer.hdr_depth = rhi_gl_texture_id(rhi_target_depth(g_renderer.hdr_rt));
        for (int i = 0; i < 2; i++) {
            g_renderer.bloom_fbo[i] = rhi_gl_target_fbo(g_renderer.bloom_rt[i]);
            g_renderer.bloom_tex[i] = rhi_gl_texture_id(rhi_target_color(g_renderer.bloom_rt[i]));
        }
        g_renderer.hdr_w = w; g_renderer.hdr_h = h; g_renderer.bloom_w = bw; g_renderer.bloom_h = bh;
    }
    g_renderer.hdr_ready = 1;
}

/* Deferred screen clear: on PS5/Vita the host (libbggfx, g_frame.c) skips the clear at
   the start of the frame and leaves it to the 3D. The engine does not know the host:
   the host passes the address of its flag with g3d_renderer_set_deferred_clear_flag(). */
static int *g_deferred_clear_flag = NULL;
void g3d_renderer_set_deferred_clear_flag(int *flag) { g_deferred_clear_flag = flag; }
static void g3d_screen_clear_if_deferred(void) {
    if (!g_deferred_clear_flag || !*g_deferred_clear_flag) return;
    *g_deferred_clear_flag = 0;
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.target_fbo));
    rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_viewport(0, 0, g_renderer.display_width, g_renderer.display_height);
    rhi_clear(RHI_CLEAR_COLOR, 0.0f, 0.0f, 0.0f, 1.0f);
}

static void g3d_probe_fbo(const char *tag, GLuint fbo, int w, int h) {
    static int n = 0;
    if (n > 40 || !g3d_dev_cfg("glerr", 0)) return;
    n++;
    GLint prev = (GLint)rhi_gl_target_current();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    float px[4][4]; int xs[4] = { w/8, w/2, w*3/4, w/3 }, ys[4] = { h/8, h/2, h/3, h*2/3 };
    for (int i = 0; i < 4; i++) { px[i][0] = px[i][1] = px[i][2] = px[i][3] = -9; glReadPixels(xs[i], ys[i], 1, 1, GL_RGBA, GL_FLOAT, px[i]); }
    printf("G3D: PROBE %s fbo=%u %dx%d: %.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f | %.3f,%.3f,%.3f,%.3f err=0x%x\n", tag, fbo, w, h,
        px[0][0],px[0][1],px[0][2],px[0][3], px[1][0],px[1][1],px[1][2],px[1][3], px[2][0],px[2][1],px[2][2],px[2][3], px[3][0],px[3][1],px[3][2],px[3][3], (unsigned)glGetError());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev);
}

static void g3d_probe_variant(const char *label, const char *fs) {
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER), pr = glCreateProgram();
    glShaderSource(v, 1, &post_vert, NULL); glCompileShader(v);
    glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
    glAttachShader(pr, v); glAttachShader(pr, f); glLinkProgram(pr);
    GLint lk = 0, nu = 0, cf = 0; glGetProgramiv(pr, GL_LINK_STATUS, &lk); glGetProgramiv(pr, GL_ACTIVE_UNIFORMS, &nu); glGetShaderiv(f, GL_COMPILE_STATUS, &cf);
    printf("G3D: VARIANT %s: compiled=%d linked=%d active_uniforms=%d [", label, cf, lk, nu);
    for (GLint i = 0; i < nu && i < 12; i++) { char nm[48]; GLsizei l = 0; GLint sz = 0; GLenum ty = 0; glGetActiveUniform(pr, i, 48, &l, &sz, &ty, nm); printf("%s ", nm); }
    printf("]\n");
    glDeleteProgram(pr); glDeleteShader(v); glDeleteShader(f);
}
void g3d_probe_variants(const char *when) {
    static int done = 0; if (done >= 2 || !g3d_dev_cfg("glerr", 0)) return; done++;
    printf("G3D: VARIANTS pass=%s\n", when);
    {   extern float _mesa_strtof(const char *, char **) __attribute__((weak)); extern double _mesa_strtod(const char *, char **) __attribute__((weak));
        extern float strtof(const char *, char **);
        char *e1 = 0, *e2 = 0;
        float a = _mesa_strtof ? _mesa_strtof("0.5", &e1) : -1.0f; double b = _mesa_strtod ? _mesa_strtod("1.0", &e2) : -1.0; float c = strtof("0.5", NULL);
        printf("G3D: STRTOD mesa_strtof(0.5)=%f (consumed %ld) mesa_strtod(1.0)=%f (consumed %ld) libc strtof(0.5)=%f\n", a, e1 ? (long)(e1 - "0.5") : -1L, b, e2 ? (long)(e2 - "1.0") : -1L, c); }
    const char *H = "#version 330 core\nin vec2 vUV; out vec4 F;\n";
    char b[1024];
#if defined(__x86_64__) || defined(__i386__)   /* x86 FPU state (zink diagnostics on PS5) */
    {   unsigned int cw = 0; unsigned short x87 = 0; cw = __builtin_ia32_stmxcsr(); __asm__ volatile("fnstcw %0" : "=m"(x87));
        printf("G3D: FPSTATE mxcsr=0x%x x87cw=0x%x\n", cw, (unsigned)x87); }
#endif
    g3d_probe_variant("A_full_tonemap", hdr_resolve_frag);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; void main(){ F = vec4(texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb, 1.0); }\n", H); g3d_probe_variant("B_texelFetch_fragcoord", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; void main(){ F = vec4(texture(uHDR, vUV).rgb, 1.0); }\n", H); g3d_probe_variant("C_texture", b);
    snprintf(b, sizeof b, "%suniform float uE; void main(){ F = vec4(vec3(uE), 1.0); }\n", H); g3d_probe_variant("D_uniform_float", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform float uE; void main(){ vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; F = vec4(h * uE, 1.0); }\n", H); g3d_probe_variant("E_fetch_times_uniform", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform float uE; uniform int uU; void main(){ float ao = (uU == 1) ? 0.5 : 1.0; vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; F = vec4(h * uE * ao, 1.0); }\n", H); g3d_probe_variant("F_with_ao_branch", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform sampler2D uB; uniform float uE; uniform float uA; void main(){ vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; vec3 c = h * uE + texture(uB, vUV).rgb * uA; F = vec4(c, 1.0); }\n", H); g3d_probe_variant("G_plus_bloom", b);
#if defined(__x86_64__) || defined(__i386__)
    {   unsigned int saved = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr(0x1F80);
        snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform float uE; uniform int uU; void main(){ float ao = (uU == 1) ? 0.5 : 1.0; vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; F = vec4(h * uE * ao, 1.0); }\n", H);
        g3d_probe_variant("F_with_default_mxcsr", b); g3d_probe_variant("A_with_default_mxcsr", hdr_resolve_frag);
        __builtin_ia32_ldmxcsr(saved); }
#endif
    snprintf(b, sizeof b, "%suniform int uU; void main(){ F = vec4((uU == 1) ? 0.5 : 1.0); }\n", H); g3d_probe_variant("F2_int_cmp_only", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform float uE; uniform int uU; void main(){ vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; F = vec4(h * uE * float(uU), 1.0); }\n", H); g3d_probe_variant("F4_int_to_float_mul", b);
    snprintf(b, sizeof b, "%suniform sampler2D uHDR; uniform float uE; uniform float uU; void main(){ float ao = (uU > 0.5) ? 0.5 : 1.0; vec3 h = texelFetch(uHDR, ivec2(gl_FragCoord.xy), 0).rgb; F = vec4(h * uE * ao, 1.0); }\n", H); g3d_probe_variant("F5_float_cond", b);
}

void g3d_renderer_resolve_hdr(void) {
    g3d_probe_variants("resolve_hdr");
    if (g3d_dev_cfg("glerr", 0)) printf("G3D: resolve_hdr active=%d ready=%d target_fbo=%u render=%ux%u display=%dx%d vp=%d,%d,%d,%d\n", g_renderer.hdr_active, g_renderer.hdr_ready, g_renderer.target_fbo, (unsigned)g_renderer.render_width, (unsigned)g_renderer.render_height, (int)g_renderer.display_width, (int)g_renderer.display_height, g_renderer.vp_x, g_renderer.vp_y, g_renderer.vp_w, g_renderer.vp_h);
    if (!g_renderer.hdr_active || !g_renderer.hdr_ready) return;
    g3d_probe_fbo("hdr_before_tonemap", g_renderer.hdr_fbo, (int)g_renderer.render_width, (int)g_renderer.render_height);
    g3d_screen_clear_if_deferred();
    if (!g_renderer.tonemap_shader) {
        g_renderer.tonemap_shader = g3d_shader_create(post_vert, hdr_resolve_frag);
        g_renderer.bright_shader  = g3d_shader_create(post_vert, hdr_bright_frag);
        g_renderer.blur_shader    = g3d_shader_create(post_vert, hdr_blur_frag);
        ensure_fs_quad();
    }
    if (!g_renderer.tonemap_shader) return;
    /* Where the image ends up (rvp): the host's screen or, when drawing into a GRAPH, its whole size */
    int rw = (int)g_renderer.render_width, rh = (int)g_renderer.render_height;
    int rvp_x = g_renderer.vp_x, rvp_y = g_renderer.vp_y;
    int rvp_w = g_renderer.vp_w, rvp_h = g_renderer.vp_h;
    if (g_renderer.target_fbo != 0) {
        rvp_x = 0; rvp_y = 0;
        rvp_w = g_renderer.display_width; rvp_h = g_renderer.display_height;
    }
    /* TAA: the accumulated image replaces the frame's HDR in bloom and tonemapping.
       FSR 3.1: the same, but already at the output resolution (and then without SMAA or FSR 1) */
    g3d_post_frame();
    rhi_texture *hdr_src = rhi_target_color(g_renderer.hdr_rt);
    int fsr3_out = 0;
    rhi_texture *mv = NULL;
    if ((g3d_dlss_enabled() || g3d_fsr3_enabled()) && g_renderer.active_camera) {
        rhi_texture *depth = rhi_target_depth(g_renderer.hdr_rt);
        mv = (rhi_texture *)g3d_taa_motion_vectors(depth, rw, rh);
        if (mv) {
            static unsigned int t_prev = 0;
            unsigned int now = SDL_GetTicks();
            float dt = t_prev ? (float)(now - t_prev) / 1000.0f : 1.0f / 60.0f;
            t_prev = now;
            float jx, jy; g3d_taa_jitter_pixels(&jx, &jy);
            if (g_renderer.flip_y) jy = -jy;                  /* offset of the content in the texture, as FSR expects it */
            Mat4 pr = g3d_camera_get_projection(g_renderer.active_camera);
            int rst = g3d_taa_take_reset();
            rhi_texture *t = NULL;
            if (g3d_dlss_enabled()) t = (rhi_texture *)g3d_dlss_dispatch(hdr_src, depth, mv, rw, rh, rvp_w, rvp_h, jx, jy, dt, rst);
            if (!t && g3d_fsr3_enabled()) t = (rhi_texture *)g3d_fsr3_dispatch(hdr_src, depth, mv, rw, rh, rvp_w, rvp_h, pr, jx, jy, dt, rst);
            if (t) { hdr_src = t; fsr3_out = 1; }
        }
    } else {
        rhi_texture *t = (rhi_texture *)g3d_taa_resolve(hdr_src, rhi_target_depth(g_renderer.hdr_rt), rw, rh);
        if (t) hdr_src = t;
    }
    if (g_renderer.active_camera) {   /* depth of field and motion blur: in HDR, after antialiasing and before bloom */
        rhi_texture *depth = rhi_target_depth(g_renderer.hdr_rt);
        if (!mv && g3d_post_motion_blur_on()) mv = (rhi_texture *)g3d_taa_motion_vectors(depth, rw, rh);
        Mat4 pz = g3d_camera_get_projection(g_renderer.active_camera);
        hdr_src = (rhi_texture *)g3d_post_dof_mb(hdr_src, depth, mv, g_renderer.post_geo, fsr3_out ? rvp_w : rw, fsr3_out ? rvp_h : rh,
                                                 pz.m[10], pz.m[14], pz.m[11] != 0.0f);
    }
    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);

    int bloom_src = 0;
    if (g_renderer.bloom_enabled && g_renderer.bright_shader && g_renderer.blur_shader) {
        /* bright pass: HDR -> bloom_tex[0] at half res */
        rhi_viewport(0, 0, g_renderer.bloom_w, g_renderer.bloom_h);
        rhi_target_bind(g_renderer.bloom_rt[0]);
        G3DShaderProgram *bs = (G3DShaderProgram *)g_renderer.bright_shader;
        g3d_shader_use(bs);
        rhi_texture_bind(hdr_src, 0);
        g3d_shader_set_int(bs, "uHDR", 0);
        g3d_shader_set_float(bs, "uThresh", g_renderer.bloom_threshold);
        rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
        /* separable Gaussian blur, ping-pong */
        G3DShaderProgram *bl = (G3DShaderProgram *)g_renderer.blur_shader;
        g3d_shader_use(bl);
        int src = 0, dst = 1;
        for (int i = 0; i < 6; i++) {
            rhi_target_bind(g_renderer.bloom_rt[dst]);
            rhi_texture_bind(rhi_target_color(g_renderer.bloom_rt[src]), 0);
            g3d_shader_set_int(bl, "uTex", 0);
            g3d_shader_set_float(bl, "uDirX", (i & 1) ? 0.0f : 1.0f / (float)g_renderer.bloom_w);
            g3d_shader_set_float(bl, "uDirY", (i & 1) ? 1.0f / (float)g_renderer.bloom_h : 0.0f);
            rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
            int t = src; src = dst; dst = t;
        }
        bloom_src = src;
    }

    /* Tail of the frame: tonemap -> [SMAA] -> [FSR upscale] -> host target.
       Everything before the upscale runs at the render resolution; only the
       last step writes at display resolution.

       rvp = where the final image lands. smaa/fsr chain their intermediates at
       render res, so each stage writes to the next one's buffer and whoever is
       last writes to the real target. */
    /* FSR must upscale to the size of the viewport it will actually write into,
       not to the logical display size. RCAS is a 1:1 pass (texelFetch), so if
       the upscaled image is bigger than the output viewport it only reads a
       corner of it and the frame comes out cropped - which reads on screen as
       the image being magnified. */
    /* automatic exposure: measures the image going to the tonemap (before choosing where it writes, because it uses its own targets) */
    void *ae_tex = g3d_post_exposure(hdr_src, g_renderer.post_geo, rw, rh, g_renderer.exposure);
    unsigned int fsr_fbo  = fsr3_out ? 0 : g3d_fsr_input_fbo(rw, rh, rvp_w, rvp_h);
    unsigned int smaa_fbo = fsr3_out ? 0 : g3d_smaa_scene_fbo(rw, rh);
    /* Where the tonemap writes: SMAA's input if it's on, else FSR's, else out. */
    if (smaa_fbo) {
        rhi_gl_target_bind_raw((uint32_t)(smaa_fbo));
        rhi_viewport(0, 0, rw, rh);
    } else if (fsr_fbo) {
        rhi_gl_target_bind_raw((uint32_t)(fsr_fbo));
        rhi_viewport(0, 0, rw, rh);
    } else {
        rhi_gl_target_bind_raw((uint32_t)(g_renderer.target_fbo));
        rhi_viewport(rvp_x, rvp_y, rvp_w, rvp_h);
    }
    G3DShaderProgram *ts = (G3DShaderProgram *)g_renderer.tonemap_shader;
    /* a lower render resolution without FSR (G3D_SET_FSR_HEIGHT mode 2): the tonemap itself scales up, reading the HDR
       bilinear instead of 1:1 (its own program: the usual one, and its SPIR-V, do not change) */
    int upscale = !smaa_fbo && !fsr_fbo && !fsr3_out && (rw != rvp_w || rh != rvp_h) && rvp_w > 0 && rvp_h > 0;
    if (upscale) {
        static G3DShaderProgram *up = NULL; static int up_fail = 0;
        if (!up && !up_fail) {
            static const char one[] = "vec3 hdr = texelFetch(uHDR, ivec2(fc), 0).rgb;";
            const char *at = strstr(hdr_resolve_frag, one);
            char *src = at ? (char *)malloc(strlen(hdr_resolve_frag) + 256) : NULL;
            if (src) {
                size_t k = (size_t)(at - hdr_resolve_frag);
                memcpy(src, hdr_resolve_frag, k);
                strcpy(src + k, "vec3 hdr = texture(uHDR, (fc - uUp.xy) * uUp.zw).rgb;");
                strcat(src, at + strlen(one));
                char *u = strstr(src, "uniform float uFlipH;");   /* the new uniform, next to uFlipH */
                if (u) {
                    char *full = (char *)malloc(strlen(src) + 32);
                    if (full) {
                        size_t m = (size_t)(u - src);
                        memcpy(full, src, m); strcpy(full + m, "uniform vec4 uUp; "); strcat(full, u);
                        up = g3d_shader_create(post_vert, full); free(full);
                    }
                }
                free(src);
            }
            if (!up) { up_fail = 1; g3d_log(G3D_LOG_WARN, "tonemap: no upscaling program, the image stays 1:1\n"); }
        }
        if (up) {
            ts = up;
            g3d_shader_use(ts);
            g3d_shader_set_vec4(ts, "uUp", vec4_make((float)rvp_x, (float)rvp_y, 1.0f / (float)rvp_w, 1.0f / (float)rvp_h));
        }
    }
    g3d_shader_use(ts);
    g3d_post_bind(ts, ae_tex, g_renderer.white_rhi, rvp_w, rvp_h);
    rhi_texture_bind(hdr_src, 0);
    g3d_shader_set_int(ts, "uHDR", 0);
    rhi_texture_bind(rhi_target_color(g_renderer.bloom_rt[bloom_src]), 1);
    g3d_shader_set_int(ts, "uBloom", 1);
    int use_ao = (g_renderer.ssao_enabled && g_renderer.ssao_blur_tex) ? 1 : 0;
    rhi_texture_bind(use_ao ? rhi_target_color(g_renderer.ssao_rt[1]) : g_renderer.white_rhi, 2);
    g3d_shader_set_int(ts, "uAO", 2);
    {   static int aodbg = -1; if (aodbg < 0) { const char *e = getenv("G3D_AO_DEBUG"); aodbg = e ? atoi(e) : 0; }
        g3d_shader_set_int(ts, "uUseAO", use_ao && aodbg ? 2 : use_ao); }   /* G3D_AO_DEBUG=1: the occlusion/contact multiplier */
    g3d_shader_set_float(ts, "uExposure", g_renderer.exposure);
    g3d_shader_set_float(ts, "uBloomAmt", g_renderer.bloom_enabled ? g_renderer.bloom_amount : 0.0f);
    g3d_shader_set_int(ts, "uTonemap", g_renderer.tonemap_mode);
    {   /* without SMAA or FSR the tonemap writes straight to the screen: on Vulkan its gl_FragCoord goes top to bottom */
        float fh = 0.0f;
#ifdef G3D_HAVE_VULKAN
        fh = (float)rhi_vk_screen_flip_h();
#endif
        g3d_shader_set_float(ts, "uFlipH", fh);
    }
    if (g3d_dev_cfg("glerr", 0)) {
        static int dn = 0;
        if (dn++ < 4) {
            GLint vp[4] = {0}, sc = 0, scb[4] = {0}, fb = 0, prog = 0, vao = 0, en = 0, vb = 0, ds = 0, cull = 0, blend = 0, depth = 0; GLboolean cm[4] = {0};
            glGetIntegerv(GL_VIEWPORT, vp); sc = glIsEnabled(GL_SCISSOR_TEST); glGetIntegerv(GL_SCISSOR_BOX, scb);
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb); glGetIntegerv(GL_CURRENT_PROGRAM, &prog); glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
            glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en); glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &vb);
            glGetBooleanv(GL_COLOR_WRITEMASK, cm); glGetIntegerv(GL_DEPTH_FUNC, &ds);
            cull = glIsEnabled(GL_CULL_FACE); blend = glIsEnabled(GL_BLEND); depth = glIsEnabled(GL_DEPTH_TEST);
            printf("G3D: TONEMAP-STATE vp=%d,%d,%d,%d scissor=%d box=%d,%d,%d,%d fb=%d prog=%d(ts=%u) vao=%d(post=%u) attr0 en=%d vbo=%d cmask=%d%d%d%d cull=%d blend=%d depth=%d uHDR=%d uExp=%d tonemap_mode=%d exposure=%.3f err=0x%x\n",
                vp[0],vp[1],vp[2],vp[3], sc, scb[0],scb[1],scb[2],scb[3], fb, prog, ts->id, vao, g_renderer.post_vao, en, vb, cm[0],cm[1],cm[2],cm[3], cull, blend, depth,
                glGetUniformLocation(ts->id, "uHDR"), glGetUniformLocation(ts->id, "uExposure"), g_renderer.tonemap_mode, g_renderer.exposure, (unsigned)glGetError());
        }
    }
    if (g3d_dev_cfg("glerr", 0)) {
        static int dn3 = 0;
        if (dn3++ < 2) {
            GLint nu = -1, lk = -1; glGetProgramiv(ts->id, GL_ACTIVE_UNIFORMS, &nu); glGetProgramiv(ts->id, GL_LINK_STATUS, &lk);
            printf("G3D: TONEMAP-PROG id=%u linked=%d active_uniforms=%d isProgram=%d\n", ts->id, lk, nu, (int)glIsProgram(ts->id));
            for (GLint i = 0; i < nu && i < 16; i++) { char nm[64]; GLsizei l = 0; GLint sz = 0; GLenum ty = 0; glGetActiveUniform(ts->id, i, 64, &l, &sz, &ty, nm);
                printf("G3D:   active[%d]=%s loc=%d\n", i, nm, glGetUniformLocation(ts->id, nm)); }
#ifdef GL_CONTEXT_FLAGS
            GLint ct = 0; glGetIntegerv(GL_CONTEXT_FLAGS, &ct); printf("G3D: ctxflags=0x%x\n", ct);
#endif
        }
    }
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    if (g3d_dev_cfg("glerr", 0)) { static int dn2 = 0; if (dn2++ < 4) printf("G3D: TONEMAP draw err=0x%x\n", (unsigned)glGetError()); }
    rhi_geometry_unbind();

    /* SMAA hands off to FSR when it's on (a spatial upscaler needs an
       anti-aliased source), otherwise straight to the target. */
    if (smaa_fbo) {
        if (fsr_fbo) g3d_smaa_apply(fsr_fbo, 0, 0, rw, rh);
        else         g3d_smaa_apply(g_renderer.target_fbo, rvp_x, rvp_y, rvp_w, rvp_h);
    }
    if (fsr_fbo)
        g3d_fsr_apply(g_renderer.target_fbo, rvp_x, rvp_y, rvp_w, rvp_h);
    g3d_probe_fbo("target_after_tonemap", g_renderer.target_fbo, 1920, 1080);

    glActiveTexture(GL_TEXTURE0);
    rhi_geometry_unbind();
    rhi_set_depth_test(1);
}

/* ---- Ambient occlusion and contact shadows (from the depth texture, at half resolution) ----
   GTAO (Jimenez et al. 2016, as in XeGTAO): per pixel a few slices around the view direction; in each one the two
   horizons are searched in the depth and the visible arc, cosine weighted, is integrated exactly against the normal.
   With ray tracing (a TLAS in the scene) the occlusion is ray traced instead (RTAO: short rays around the normal, they
   also see what is off screen or hidden). Contact shadows: a short march towards the sun in the depth catches the
   small shadows the shadow map misses (feet on the ground, wheels, the foot of walls); not with ray traced shadows.
   Both go in a half resolution RG target; the full resolution upsample weighs them with the share of sun light in each
   pixel that the PBR leaves in the HDR alpha: the occlusion darkens only what does not come straight from the sun
   (the sun has its shadows) and the contact shadow only what does. */
static const char ssao_frag_head[] = "#version 330 core\n";
static const char ssao_frag_head_rt[] = "#version 330 core\n#extension GL_EXT_ray_query : require\n#define G3D_RTAO 1\nuniform accelerationStructureEXT uTLAS;\n";
static const char ssao_frag_body[] =
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uDepth;\n"
    "uniform mat4 uProj; uniform mat4 uInvProj; uniform mat4 uInvView;\n"
    "uniform vec2 uFull; uniform vec2 uFullTexel;\n"           /* the depth's (full) resolution */
    "uniform float uRadius; uniform float uPower; uniform float uFrame; uniform float uFlipY;\n"
    "uniform vec3 uSunV; uniform int uContact; uniform float uContactLen; uniform int uRays;\n"
    "uniform sampler2D uSpec; uniform int uHasSpec; uniform mat4 uView;\n"
    "float viewZ(float d) { return -uProj[3][2] / ((d * 2.0 - 1.0) + uProj[2][2]); }\n"
    /* the depth is read texel by texel (filtered, between two surfaces it would be a depth of neither: false steps) */
    "float depthAt(vec2 uv) { return texelFetch(uDepth, clamp(ivec2(uv * uFull), ivec2(0), ivec2(uFull) - 1), 0).r; }\n"
    "vec3 viewpos(vec2 uv) { ivec2 p = clamp(ivec2(uv * uFull), ivec2(0), ivec2(uFull) - 1); uv = (vec2(p) + 0.5) / uFull;\n"
    "  float d = texelFetch(uDepth, p, 0).r; vec4 v = uInvProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0); return v.xyz / v.w; }\n"
    "float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }\n"
    "float facos(float x) { float r = (-0.156583 * abs(x) + 1.5707963) * sqrt(max(1.0 - abs(x), 0.0)); return x >= 0.0 ? r : 3.14159265 - r; }\n"
    "void main() {\n"
    "  float d = depthAt(vUV);\n"
    "  if (d >= 1.0) { F = vec4(1.0, 0.0, 0.0, 1.0); return; }\n"          /* background: neither */
    "  vec3 pos = viewpos(vUV);\n"
    /* depth precision here: how far one step of the depth buffer is at this distance. Far away (hundreds of meters)
       it grows past the radius, and the steps of a sloped plane fall at regular screen intervals: steady vertical
       stripes on a distant mountainside. The occlusion fades out where the depth cannot resolve its radius */
    "  vec2 uvc = (floor(vUV * uFull) + 0.5) / uFull;\n"
    "  vec4 v2 = uInvProj * vec4(uvc * 2.0 - 1.0, (d + 2.0 / 16777216.0) * 2.0 - 1.0, 1.0);\n"
    "  float dstep = abs(v2.z / v2.w - pos.z);\n"
    "  float trust = 1.0 - smoothstep(0.04 * uRadius, 0.2 * uRadius, dstep);\n"
    "  if (trust <= 0.0) { F = vec4(1.0, 0.0, 0.0, 1.0); return; }\n"
    /* the normal: the one the PBR left (with its normal maps; Vulkan) or, if not, from the neighbours in the depth, on
       each axis the side with the smaller step (across an edge the other side belongs to something else); two texels
       apart: the depth of a far, grazing floor trembles from one texel to the next */
    "  vec3 V = normalize(-pos), N;\n"
    "  vec4 sp = uHasSpec == 1 ? texelFetch(uSpec, clamp(ivec2(vUV * uFull), ivec2(0), ivec2(uFull) - 1), 0) : vec4(0.0);\n"
    "  if (sp.z > 0.0) {\n"                                              /* the PBR's roughness is never 0: written */
    "    vec3 n = vec3(sp.x, 1.0 - abs(sp.x) - abs(sp.y), sp.y);\n"
    "    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);\n"
    "    N = normalize(mat3(uView) * normalize(n));\n"
    "  } else {\n"
    "    vec2 t2 = 2.0 * uFullTexel;\n"
    "    vec3 pl = viewpos(vUV - vec2(t2.x, 0.0)), pr = viewpos(vUV + vec2(t2.x, 0.0));\n"
    "    vec3 pd = viewpos(vUV - vec2(0.0, t2.y)), pu = viewpos(vUV + vec2(0.0, t2.y));\n"
    "    vec3 ddx = abs(pr.z - pos.z) < abs(pos.z - pl.z) ? pr - pos : pos - pl;\n"
    "    vec3 ddy = abs(pu.z - pos.z) < abs(pos.z - pd.z) ? pu - pos : pos - pd;\n"
    "    N = normalize(cross(ddx, ddy));\n"
    "  }\n"
    "  if (dot(N, V) < 0.0) N = -N;\n"
    "  float n1 = ign(gl_FragCoord.xy + uFrame * 5.588238), n2 = ign(gl_FragCoord.yx * 1.37 + uFrame * 3.1715 + 17.0);\n"
    "  float vis = 1.0;\n"
    "#ifdef G3D_RTAO\n"
    "  {   vec3 P = (uInvView * vec4(pos, 1.0)).xyz, Nw = normalize(mat3(uInvView) * N);\n"
    "      vec3 up = abs(Nw.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);\n"
    "      vec3 tx = normalize(cross(up, Nw)), ty = cross(Nw, tx);\n"
    "      float R = uRadius * 2.0, occ = 0.0;\n"
    "      vec3 o = P + Nw * (0.02 + 0.0008 * -pos.z);\n"
    "      float tmin = 0.08 + 0.002 * -pos.z;\n"                          /* not the layer just under it (road markings over the asphalt) */
    "      for (int k = 0; k < uRays; k++) {\n"                            /* cosine distributed around the normal */
    "        vec2 xi = fract(vec2(n1, n2) + vec2(0.754877669, 0.569840296) * float(k + 1));\n"
    "        float ph = 6.2831853 * xi.x, r = sqrt(xi.y);\n"
    "        vec3 dir = tx * (r * cos(ph)) + ty * (r * sin(ph)) + Nw * sqrt(max(1.0 - xi.y, 0.0));\n"
    "        rayQueryEXT q;\n"
    "        rayQueryInitializeEXT(q, uTLAS, gl_RayFlagsOpaqueEXT, 0xFF, o, tmin, dir, R);\n"
    "        while (rayQueryProceedEXT(q)) {}\n"
    "        if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT) {\n"
    "          float t = rayQueryGetIntersectionTEXT(q, true) / R; occ += 1.0 - t * t; }\n"   /* near walls darken more */
    "      }\n"
    "      vis = 1.0 - occ / float(uRays);\n"
    "  }\n"
    "#else\n"
    "  float rpx = uRadius * abs(uProj[1][1]) * 0.5 * uFull.y / max(-pos.z, 1e-3);\n"   /* the radius in pixels */
    "  if (rpx > 1.0) {\n"
    "    rpx = min(rpx, 0.1 * uFull.y);\n"
    "    float fr = 0.615 * uRadius, fmul = -1.0 / fr, fadd = (uRadius - fr) / fr + 1.0;\n"   /* far samples count less */
    "    float sum = 0.0, hb = 0.03 + 0.003 * -pos.z;\n"   /* what barely rises over the surface does not occlude (road seams, markings) */
    "    for (int sl = 0; sl < 3; sl++) {\n"
    "      float phi = (float(sl) + n1) * 1.04719755;\n"
    "      vec2 om = vec2(cos(phi), sin(phi));\n"
    "      vec3 dir = vec3(om.x, om.y * uFlipY, 0.0);\n"                 /* the same direction in view space */
    "      vec3 ortho = dir - dot(dir, V) * V;\n"
    "      vec3 axis = normalize(cross(ortho, V));\n"
    "      vec3 pn = N - axis * dot(N, axis); float pnl = length(pn);\n"
    "      float cn = clamp(dot(pn, V) / max(pnl, 1e-4), 0.0, 1.0);\n"
    "      float nang = (dot(ortho, pn) >= 0.0 ? 1.0 : -1.0) * facos(cn);\n"
    "      float lo0 = cos(nang + 1.5707963), lo1 = cos(nang - 1.5707963), h0c = lo0, h1c = lo1;\n"
    "      for (int j = 0; j < 6; j++) {\n"
    "        float t = (float(j) + fract(n2 + float(j) * 0.618034)) / 6.0;\n"
    "        vec2 off = om * max(t * t * rpx, float(j) + 1.0) * uFullTexel;\n"
    "        vec3 s0 = viewpos(vUV + off) - pos, s1 = viewpos(vUV - off) - pos;\n"
    "        float l0 = length(s0), l1 = length(s1);\n"
    "        float w0 = clamp(l0 * fmul + fadd, 0.0, 1.0) * smoothstep(hb, 2.0 * hb, dot(s0, N));\n"
    "        float w1 = clamp(l1 * fmul + fadd, 0.0, 1.0) * smoothstep(hb, 2.0 * hb, dot(s1, N));\n"
    "        h0c = max(h0c, mix(lo0, dot(s0, V) / max(l0, 1e-4), w0));\n"
    "        h1c = max(h1c, mix(lo1, dot(s1, V) / max(l1, 1e-4), w1));\n"
    "      }\n"
    "      float h0 = -facos(h1c), h1 = facos(h0c);\n"
    "      h0 = nang + clamp(h0 - nang, -1.5707963, 1.5707963); h1 = nang + clamp(h1 - nang, -1.5707963, 1.5707963);\n"
    "      float sn = sin(nang);\n"
    "      sum += pnl * ((cn + 2.0 * h0 * sn - cos(2.0 * h0 - nang)) + (cn + 2.0 * h1 * sn - cos(2.0 * h1 - nang))) * 0.25;\n"
    "    }\n"
    "    vis = clamp(sum / 3.0, 0.0, 1.0);\n"
    "  }\n"
    "#endif\n"
    "  vis = mix(1.0, pow(clamp(vis, 0.0, 1.0), uPower), trust);\n"
    /* contact shadow: march towards the sun; something in the depth just in front of the ray (not much thicker than an
       object: it is not a wall far in front) shadows the pixel */
    "  float cs = 0.0;\n"
    "  if (uContact == 1 && dot(N, uSunV) > 0.02 && -pos.z < 80.0) {\n"
    "    float L = uContactLen * (1.0 + 0.02 * -pos.z);\n"                  /* a pixel is bigger far away */
    "    vec3 o = pos + N * (0.01 + 0.002 * -pos.z);\n"
    "    float th = 0.2 + 0.02 * -pos.z, bias = 0.01 + 0.0015 * -pos.z;\n"
    "    for (int i = 0; i < 12; i++) {\n"
    "      float t = (float(i) + n1) / 12.0;\n"
    "      vec3 p = o + uSunV * (L * t);\n"
    "      vec4 h = uProj * vec4(p, 1.0); vec2 uv = h.xy / h.w * 0.5 + 0.5;\n"
    "      if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || h.w <= 0.0) break;\n"
    "      float dz = viewZ(depthAt(uv)) - p.z;\n"     /* > 0: the depth is in front of the ray */
    /* and it rises over the surface: not a layer lying on it (road markings drawn over the asphalt) */
    "      if (dz > bias && dz < th && dot(viewpos(uv) - pos, N) > 0.03 + 0.002 * -pos.z) { cs = 1.0 - t * t; break; }\n"
    "    }\n"
    "    cs *= 1.0 - smoothstep(50.0, 80.0, -pos.z);\n"
    "  }\n"
    "  F = vec4(vis, cs, 0.0, 1.0); }\n";
/* Depth-aware (bilateral) upsample + blur: each full-resolution pixel averages the 4x4 half-resolution texels around it,
   weighted by how close their view depth is to its own: the occlusion of the background does not bleed onto the edge of
   what is in front. Then the sun share of the pixel (HDR alpha, see above) mixes occlusion and contact shadow. */
static const char *ssao_blur_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uTex; uniform sampler2D uDepth; uniform sampler2D uScene; uniform mat4 uInvProj;\n"
    "uniform float uTexelX; uniform float uTexelY; uniform int uSunA; uniform float uAOStr; uniform float uSunShadow; uniform int uDebug;\n"
    "float vz(vec2 uv){ float d = texture(uDepth, uv).r; vec4 v = uInvProj * vec4(uv*2.0-1.0, d*2.0-1.0, 1.0); return v.z / v.w; }\n"
    "void main(){\n"
    "  if (texture(uDepth, vUV).r >= 1.0) { F = vec4(1.0); return; }\n"
    "  float z0 = vz(vUV), tol = 0.02 * abs(z0) + 0.05; vec2 tx = vec2(uTexelX, uTexelY);\n"
    "  vec2 r = vec2(0.0); float ws = 0.0;\n"
    "  for (int x = -2; x < 2; x++) for (int y = -2; y < 2; y++) {\n"
    "    vec2 uv = vUV + (vec2(float(x), float(y)) + 0.5) * tx;\n"
    "    float w = exp(-abs(vz(uv) - z0) / tol);\n"
    "    r += texture(uTex, uv).rg * w; ws += w; }\n"
    "  r = ws > 1e-4 ? r / ws : vec2(1.0, 0.0);\n"
    "  float s = uSunA == 1 ? clamp(1.0 - texture(uScene, vUV).a, 0.0, 1.0) : 0.0;\n"
    "  float ao = mix(1.0, r.x, uAOStr);\n"
    "  F = vec4(vec3(mix(ao, 1.0, s) * (1.0 - uSunShadow * r.y * s)), 1.0);\n"
    /* G3D_AO_DEBUG: 2 the occlusion alone, 3 the contact shadow alone, 4 the sun share */
    "  if (uDebug == 2) F = vec4(vec3(r.x), 1.0); else if (uDebug == 3) F = vec4(vec3(1.0 - r.y), 1.0); else if (uDebug == 4) F = vec4(vec3(s), 1.0); }\n";

static int g_contact_on = 1; static float g_contact_len = 0.6f;
void g3d_renderer_set_contact_shadows(int on, float length) {
    g_contact_on = on ? 1 : 0;
    if (length > 0.0f) g_contact_len = length;
}

void g3d_renderer_ssao_pass(void) {
    if (!g_renderer.hdr_active || !g_renderer.ssao_enabled || !g_renderer.hdr_ready) return;
    if (!g_renderer.active_camera) return;
    /* the occlusion at half resolution (a quarter of the pixels: ~4x cheaper, what matters at 4K on PS5) and the
       bilateral upsample at full resolution keeps edges sharp; dev cfg ssao_full 1 = all at full resolution */
    uint32_t fw = g_renderer.render_width, fh = g_renderer.render_height;
    if (fw == 0 || fh == 0) return;
    int half = !g3d_dev_cfg("ssao_full", 0);
    uint32_t sw = half ? (fw + 1) / 2 : fw, sh = half ? (fh + 1) / 2 : fh;

    /* ray traced occlusion where there is a TLAS (G3D_RTAO=0 / dev cfg rtao 0: GTAO always) */
    static int rtao_cfg = -1, fallo_rt = 0;
    if (rtao_cfg < 0) { const char *e = getenv("G3D_RTAO"); rtao_cfg = e ? atoi(e) : g3d_dev_cfg("rtao", 1); }
    int rt = rtao_cfg && !fallo_rt && g_renderer_phong_rt != 0;
    static G3DShaderProgram *sh_ao_v[2];
    if (!g_renderer.ssao_blur_shader) {
        g_renderer.ssao_blur_shader = g3d_shader_create(post_vert, ssao_blur_frag);
        ensure_fs_quad();
    }
    if (!sh_ao_v[rt]) {
        size_t n = sizeof(ssao_frag_head_rt) + sizeof(ssao_frag_body);
        char *f = (char *)malloc(n);
        if (f) { strcpy(f, rt ? ssao_frag_head_rt : ssao_frag_head); strcat(f, ssao_frag_body);
                 sh_ao_v[rt] = g3d_shader_create(post_vert, f); free(f); }
        if (!sh_ao_v[rt]) {
            if (rt) { fallo_rt = 1; rt = 0; g3d_log(G3D_LOG_WARN, "no ray traced occlusion: GTAO\n"); }
            if (!sh_ao_v[rt]) { char *f0 = (char *)malloc(n); if (f0) { strcpy(f0, ssao_frag_head); strcat(f0, ssao_frag_body); sh_ao_v[0] = g3d_shader_create(post_vert, f0); free(f0); } }
        }
    }
    G3DShaderProgram *sh_ao = sh_ao_v[rt];
    g_renderer.ssao_shader = sh_ao;
    if (!sh_ao || !g_renderer.ssao_blur_shader) return;
    if (!g_renderer.ssao_rt[0] || sw != g_renderer.ssao_w || sh != g_renderer.ssao_h) {
        rhi_target_desc td = {0};
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        for (int i = 0; i < 2; i++) {
            td.width = i ? fw : sw; td.height = i ? fh : sh;          /* [0] occlusion + contact shadow, [1] the result at full resolution */
            td.color_format = i ? RHI_FMT_R8 : RHI_FMT_RG8;
            rhi_target_destroy(g_renderer.ssao_rt[i]); g_renderer.ssao_rt[i] = rhi_target_create(&td); }
        g_renderer.ssao_fbo = rhi_gl_target_fbo(g_renderer.ssao_rt[0]);
        g_renderer.ssao_tex = rhi_gl_texture_id(rhi_target_color(g_renderer.ssao_rt[0]));
        g_renderer.ssao_blur_fbo = rhi_gl_target_fbo(g_renderer.ssao_rt[1]);
        g_renderer.ssao_blur_tex = rhi_gl_texture_id(rhi_target_color(g_renderer.ssao_rt[1]));
        g_renderer.ssao_w = sw; g_renderer.ssao_h = sh;
    }

    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 invproj = mat4_inverse(proj);
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    /* the sun, towards it in view space; the contact shadows only with shadow maps (the rays already see contacts) */
    Vec3 sunv = vec3_make(0.0f, 1.0f, 0.0f); int have_sun = 0;
    {   int lc = 0; int *ids = g3d_scene_impl_get_lights(&lc);
        for (int i = 0; i < lc && ids; i++) {
            G3DLight *l = g3d_light_impl_get(ids[i]);
            if (!l || !l->active || l->type != G3D_LIGHT_TYPE_DIRECTIONAL || l->intensity <= 0.0f) continue;
            float x = -l->direction.x, y = -l->direction.y, z = -l->direction.z;
            sunv = vec3_make(view.m[0] * x + view.m[4] * y + view.m[8] * z, view.m[1] * x + view.m[5] * y + view.m[9] * z, view.m[2] * x + view.m[6] * y + view.m[10] * z);
            float ln = sqrtf(sunv.x * sunv.x + sunv.y * sunv.y + sunv.z * sunv.z); if (ln > 1e-6f) { sunv.x /= ln; sunv.y /= ln; sunv.z /= ln; have_sun = 1; }
            break;
        } }
    int contact = g_contact_on && have_sun && g_renderer_phong_rt == 0 && g_renderer.shadow_enabled;
    static float frame = 0.0f; frame += 1.0f; if (frame > 4096.0f) frame = 0.0f;
    int jitter = g3d_taa_enabled() || g3d_fsr3_enabled() || g3d_dlss_enabled();   /* without a temporal pass the noise stays still */

    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    rhi_viewport(0, 0, sw, sh);
    rhi_target_bind(g_renderer.ssao_rt[0]);
    g3d_shader_use(sh_ao);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 0); g3d_shader_set_int(sh_ao, "uDepth", 0);
    g3d_shader_set_mat4(sh_ao, "uProj", proj);
    g3d_shader_set_mat4(sh_ao, "uInvProj", invproj);
    g3d_shader_set_mat4(sh_ao, "uInvView", mat4_inverse(view));
    g3d_shader_set_mat4(sh_ao, "uView", view);
    {   rhi_texture *spec = rhi_target_color2(g_renderer.hdr_rt);   /* the PBR's normals (Vulkan) */
        rhi_texture_bind(spec ? spec : g_renderer.white_rhi, 1); g3d_shader_set_int(sh_ao, "uSpec", 1);
        g3d_shader_set_int(sh_ao, "uHasSpec", spec != NULL); }
    g3d_shader_set_vec2(sh_ao, "uFull", (float)fw, (float)fh);
    g3d_shader_set_vec2(sh_ao, "uFullTexel", 1.0f / (float)fw, 1.0f / (float)fh);
    g3d_shader_set_float(sh_ao, "uRadius", g_renderer.ssao_radius);
    g3d_shader_set_float(sh_ao, "uPower", g_renderer.ssao_power);
    g3d_shader_set_float(sh_ao, "uFrame", jitter ? frame : 0.0f);
    g3d_shader_set_float(sh_ao, "uFlipY", g_renderer.flip_y ? -1.0f : 1.0f);
    g3d_shader_set_vec3(sh_ao, "uSunV", sunv);
    g3d_shader_set_int(sh_ao, "uContact", contact);
    g3d_shader_set_float(sh_ao, "uContactLen", g_contact_len);
    g3d_shader_set_int(sh_ao, "uRays", jitter ? 2 : 4);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    /* bilateral upsample + blur to full resolution, with the sun share */
    rhi_target_bind(g_renderer.ssao_rt[1]);
    rhi_viewport(0, 0, fw, fh);
    G3DShaderProgram *sh_bl = (G3DShaderProgram *)g_renderer.ssao_blur_shader;
    g3d_shader_use(sh_bl);
    rhi_texture_bind(rhi_target_color(g_renderer.ssao_rt[0]), 0); g3d_shader_set_int(sh_bl, "uTex", 0);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 1); g3d_shader_set_int(sh_bl, "uDepth", 1);
    rhi_texture_bind(rhi_target_color(g_renderer.hdr_rt), 2); g3d_shader_set_int(sh_bl, "uScene", 2);
    g3d_shader_set_mat4(sh_bl, "uInvProj", invproj);
    g3d_shader_set_float(sh_bl, "uTexelX", 1.0f / (float)sw);
    g3d_shader_set_float(sh_bl, "uTexelY", 1.0f / (float)sh);
    /* the HDR alpha is the sun share, except with the old ray traced puddles (it holds their weight then) */
    g3d_shader_set_int(sh_bl, "uSunA", !(g_renderer_phong_rt == 2 && !g3d_renderer_ssr_active()));
    g3d_shader_set_float(sh_bl, "uAOStr", 0.75f);   /* 75 %: darken crevices, keep open areas clean */
    g3d_shader_set_float(sh_bl, "uSunShadow", g3d_gi_active() ? 1.0f : 0.7f);   /* as much as the shadow map takes away */
    {   static int dbg = -1; if (dbg < 0) { const char *e = getenv("G3D_AO_DEBUG"); dbg = e ? atoi(e) : 0; }
        g3d_shader_set_int(sh_bl, "uDebug", dbg);
        static int dicho = -1; if (dbg && dicho != rt * 2 + contact) { dicho = rt * 2 + contact; fprintf(stderr, "G3D AO: %s, contact shadows %s\n", rt ? "ray traced" : "GTAO", contact ? "on" : "off"); } }
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    glActiveTexture(GL_TEXTURE0);
    rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    rhi_set_depth_test(1);
}

/* ray traced reflections (g3d_renderer_rt_refl_pass): their blend over the HDR goes in the clouds pass */
static int g_cl_steps;   /* most steps of the volumetric clouds (0 = default; G3D_SET_VOLUMETRIC_QUALITY) */
static struct { rhi_target *rt; G3DShaderProgram *csh; int pend; } g_rt_refl;
static void rt_refl_composite_draw(void);

/* the holes punched through the low clouds (g3d_cloud_hole), for every shader that samples them */
static void set_cloud_holes(G3DShaderProgram *sh) {
    const float *h = g3d_cloud_holes();
    g3d_shader_set_vec4(sh, "uCloudHole0A", (Vec4){ h[0], h[1], h[2], h[3] });
    g3d_shader_set_vec4(sh, "uCloudHole0B", (Vec4){ h[4], h[5], h[6], h[7] });
    g3d_shader_set_vec4(sh, "uCloudHole1A", (Vec4){ h[8], h[9], h[10], h[11] });
    g3d_shader_set_vec4(sh, "uCloudHole1B", (Vec4){ h[12], h[13], h[14], h[15] });
}

/* ---- Volumetric clouds (Nubis-like): one layer of real clouds over a curved Earth ----
   Density from noise volumes (libmod_3d_clouds.c) shaped by a weather map and a height profile per cloud type;
   light towards the sun with several scattering orders, two-lobe phase (silver lining + back light), "powder"
   darkening of the thin edges, ambient from the sky above and the ground below, and aerial perspective in the
   distance. Drawn at reduced resolution with jittered steps; the temporal pass adds the frames up. */
#define G3D_CLOUD_UNIT_SHAPE   5
#define G3D_CLOUD_UNIT_DETAIL  6
#define G3D_CLOUD_UNIT_WEATHER 7
static const char *cloud_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uDepth;\n"
    "uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform vec3 uSunDir; uniform vec3 uSunColor; uniform vec3 uAmbTop; uniform vec3 uAmbBottom; uniform vec3 uHorizon;\n"
    "uniform float uTime; uniform float uFrame; uniform float uFadeDist;\n"
    "uniform vec3 uClSteps;\n"   /* fewest and most steps, step length x (quality) */
    G3D_CLOUD_GLSL
    G3D_CLOUDVOL_GLSL
    "float hgp(float c, float g){ float g2=g*g; return (1.0-g2)/pow(max(1.0+g2-2.0*g*c,1e-4),1.5); }\n"   /* 1 = isotropic */
    "float phase2(float c, float k){ return mix(hgp(c,0.75*k), hgp(c,-0.25*k), 0.3); }\n"
    "vec2 sph(vec3 ro, vec3 rd, float R){ vec3 oc=ro-uClCenter; float b=dot(oc,rd); float c=dot(oc,oc)-R*R; float h=b*b-c;\n"
    "  if (h<0.0) return vec2(-1.0); h=sqrt(h); return vec2(-b-h,-b+h); }\n"
    "float hfrac(vec3 p){ return (length(p-uClCenter)-(CL_R+uClA.y))/uClA.z; }\n"
    "void main(){\n"
    "  vec4 nf = uInvViewProj*vec4(vUV*2.0-1.0, 1.0, 1.0); vec3 rd = normalize(nf.xyz/nf.w - uCamPos);\n"
    "  ivec2 ds = textureSize(uDepth, 0); float sd = texelFetch(uDepth, min(ivec2(vUV*vec2(ds)), ds-1), 0).r; float maxT = 60000.0;\n"
    "  if (sd < 1.0){ vec4 ns=uInvViewProj*vec4(vUV*2.0-1.0, sd*2.0-1.0, 1.0); maxT=length(ns.xyz/ns.w-uCamPos); }\n"
    "  float Rin=CL_R+uClA.y, Rout=Rin+uClA.z, hc=length(uCamPos-uClCenter);\n"
    "  vec2 si=sph(uCamPos,rd,Rin), so=sph(uCamPos,rd,Rout); float t0, t1;\n"
    "  if (hc<Rin){ t0=si.y; t1=so.y; }\n"
    "  else if (hc<=Rout){ t0=0.0; t1=si.x>0.0 ? si.x : so.y; }\n"
    "  else { if (so.x<0.0){ F=vec4(0.0,0.0,0.0,1.0); return; } t0=so.x; t1=si.x>0.0 ? si.x : so.y; }\n"
    "  t1=min(t1, maxT);\n"
    "  if (t1<=t0){ F=vec4(0.0,0.0,0.0,1.0); return; }\n"
    /* more steps along long grazing paths; the first ones are short so near clouds keep their shape */
    "  float len=t1-t0; int N=int(clamp(len/(uClA.z*0.04*uClSteps.z), uClSteps.x, uClSteps.y)); float dt=len/float(N);\n"
    "  float ign=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(0.06711056,0.00583715))));\n"
    "  float t=t0+fract(ign+uFrame*0.618034)*dt;\n"
    "  vec3 sunN=normalize(uSunDir); float cs=dot(rd,sunN);\n"
    "  float ph0=phase2(cs,1.0), ph1=phase2(cs,0.5), ph2=phase2(cs,0.25);\n"
    "  float T=1.0; vec3 scat=vec3(0.0); float dsum=0.0, wsum=0.0;\n"
    "  float lstep=uClA.z*0.045;\n"
    "  for(int i=0;i<N;i++){\n"
    "    if (t>t1) break;\n"
    "    vec3 p=uCamPos+rd*t; float hf=hfrac(p);\n"
    "    float dc=clDensity(p,hf,false);\n"
    "    if (dc>0.0){\n"
    "      float d=clDensity(p,hf,true);\n"
    "      if (d>0.001){\n"
    /* optical depth towards the sun: 6 growing steps (the cone of light that reaches this point) */
    "        float od=0.0, lt=0.0, st=lstep;\n"
    "        for(int j=0;j<6;j++){ lt+=st; vec3 q=p+sunN*(lt-0.5*st); od+=clDensity(q,hfrac(q),false)*st; st*=1.55; }\n"
    "        od*=CL_EXT;\n"
    /* scattering orders (each one weaker, less absorbed and more isotropic): the inside of a big cloud is not black */
    "        float E = exp(-od)*ph0 + 0.5*exp(-od*0.25)*ph1 + 0.25*exp(-od*0.0625)*ph2;\n"
    "        float sig=d*CL_EXT;\n"
    "        float powder=1.0-exp(-sig*90.0);\n"                                  /* thin edges hold less light */
    "        E*=mix(1.0, powder, 0.55*(0.5-0.5*cs));\n"
    "        vec3 amb=mix(uAmbBottom, uAmbTop, clamp(hf*1.4,0.0,1.0));\n"
    "        vec3 S=(uSunColor*E + amb + vec3(6.0,2.2,0.6)*cloudHoleHeat(p))*sig;\n"
    "        float Tr=exp(-sig*dt);\n"
    "        scat+=T*(S-S*Tr)/max(sig,1e-6);\n"                                 /* energy-conserving step */
    "        float a=T*(1.0-Tr); dsum+=t*a; wsum+=a;\n"
    "        T*=Tr;\n"
    "        if (T<0.01) break;\n"
    "      }\n"
    "      t+=dt;\n"
    "    } else t+=dt*1.6;\n"                                                    /* empty air: longer strides */
    "  }\n"
    /* aerial perspective: far away the clouds melt into the horizon */
    "  float dist = wsum>0.0 ? dsum/wsum : t1;\n"
    "  float f=1.0-exp(-dist*dist/(uFadeDist*uFadeDist));\n"
    "  float keep=1.0-0.6*f;\n"
    "  scat=mix(scat, uHorizon*(1.0-T), f*0.7)*keep; T=1.0-(1.0-T)*keep;\n"
    "  F = vec4(scat, T);\n"                 /* blend GL_ONE, GL_SRC_ALPHA -> dst*T + scat */
    "}\n";

/* Transmittance of the clouds towards the sun on a grid around the camera (seen from height 0): the scene
   reads it in cloudShadow() instead of marching the clouds at every pixel. */
static const char *cloud_shadow_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform vec3 uSunDir; uniform vec4 uArea;\n"
    G3D_CLOUD_GLSL
    G3D_CLOUDVOL_GLSL
    "void main(){\n"
    "  vec3 s=normalize(uSunDir); if (s.y<0.03){ F=vec4(1.0); return; }\n"
    "  vec3 p0=vec3(uArea.x+(vUV.x-0.5)*uArea.z, 0.0, uArea.y+(vUV.y-0.5)*uArea.z);\n"
    "  float ta=uClA.y/s.y, tb=(uClA.y+uClA.z)/s.y; const int N=14; float dt=(tb-ta)/float(N); float od=0.0;\n"
    "  for(int i=0;i<N;i++){ vec3 p=p0+s*(ta+(float(i)+0.5)*dt); od+=clDensity(p,(p.y-uClA.y)/uClA.z,false)*dt; }\n"
    "  F=vec4(exp(-od*CL_EXT*0.6));\n"
    "}\n";

/* Temporal accumulation of the clouds: this frame's raymarch (few steps, jittered) mixed with the history moved
   to where it was last frame (reprojected at the cloud layer, or at the scene if it is closer), clamped to the
   neighbourhood of this frame so nothing leaves a trail. Many frames of samples, at the cost of one. */
static const char *cloud_temporal_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uCur; uniform sampler2D uHist; uniform sampler2D uDepth;\n"
    "uniform mat4 uInvViewProj; uniform mat4 uPrevViewProj; uniform vec3 uCamPos;\n"
    "uniform float uCloudMid; uniform vec2 uTexel; uniform float uHistOK;\n"
    "void main(){\n"
    "  vec4 cur=texture(uCur,vUV); vec4 mn=cur, mx=cur;\n"
    /* only neighbours on the same side of a silhouette: with the others in, the history kept a rim behind it */
    "  ivec2 ds=textureSize(uDepth,0); bool sky=texelFetch(uDepth,min(ivec2(vUV*vec2(ds)),ds-1),0).r>=1.0;\n"
    "  for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){ if(x==0&&y==0) continue; vec2 nu=vUV+vec2(x,y)*uTexel;\n"
    "    if((texelFetch(uDepth,clamp(ivec2(nu*vec2(ds)),ivec2(0),ds-1),0).r>=1.0)!=sky) continue; vec4 s=texture(uCur,nu); mn=min(mn,s); mx=max(mx,s); }\n"
    "  vec4 nf=uInvViewProj*vec4(vUV*2.0-1.0,1.0,1.0); vec3 rd=normalize(nf.xyz/nf.w-uCamPos);\n"
    "  float t=abs(rd.y)>1e-4 ? (uCloudMid-uCamPos.y)/rd.y : 40000.0; if (t<=0.0) t=40000.0; t=min(t,60000.0);\n"
    "  float sd=texelFetch(uDepth,min(ivec2(vUV*vec2(ds)),ds-1),0).r;\n"
    "  if (sd<1.0){ vec4 ns=uInvViewProj*vec4(vUV*2.0-1.0,sd*2.0-1.0,1.0); t=min(t,length(ns.xyz/ns.w-uCamPos)); }\n"
    "  vec4 pc=uPrevViewProj*vec4(uCamPos+rd*t,1.0); vec2 puv=pc.xy/pc.w*0.5+0.5;\n"
    "  float w=(uHistOK>0.5 && pc.w>0.0 && puv.x>0.0 && puv.y>0.0 && puv.x<1.0 && puv.y<1.0) ? 0.9 : 0.0;\n"
    "  vec4 h=clamp(texture(uHist,puv),mn,mx);\n"
    "  F=mix(cur,h,w);\n"
    "}\n";
static rhi_target *g_cl_hist[2]; static int g_cl_cur, g_cl_hist_ok; static Mat4 g_cl_prev_vp; static float g_cl_frame;

/* Upscale composite: samples the reduced (scat,T) target; the GL_ONE,GL_SRC_ALPHA
   blend then does dst*T + scat, identical to the full-res path. */
static const char *cloud_plain_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uClouds;\n"
    "void main(){ F = texture(uClouds, vUV); }\n";
/* The upscale goes to a target of its own: it reads the scene's depth, which cannot be read while drawing on the
   scene (the sampler got a blank texture) */
static rhi_target *g_cl_full; static uint32_t g_cl_full_w, g_cl_full_h;
static const char *cloud_composite_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uClouds; uniform sampler2D uDepth; uniform vec2 uFullSize; uniform vec2 uLowSize;\n"
    /* each pixel takes only the low texels that saw what it sees, sky or something solid: a plain bilinear
       upscale drew a halo round every silhouette against the sky */
    "void main(){\n"
    "  bool sky = texelFetch(uDepth, min(ivec2(vUV*uFullSize), ivec2(uFullSize)-1), 0).r >= 1.0;\n"
    "  vec2 hc = vUV*uLowSize - 0.5; ivec2 b = ivec2(floor(hc)); vec2 f = hc - vec2(b);\n"
    "  vec4 acc = vec4(0.0); float wsum = 0.0;\n"
    "  for (int y = -1; y <= 2; y++) for (int x = -1; x <= 2; x++) {\n"
    "    ivec2 q = clamp(b + ivec2(x, y), ivec2(0), ivec2(uLowSize) - 1);\n"
    "    ivec2 at = min(ivec2((vec2(q) + 0.5) / uLowSize * uFullSize), ivec2(uFullSize) - 1);\n"
    "    if ((texelFetch(uDepth, at, 0).r >= 1.0) != sky) continue;\n"
    "    vec2 d = abs(vec2(float(x), float(y)) - f);\n"
    "    float w = max(0.0, 1.0 - d.x) * max(0.0, 1.0 - d.y) + 0.001 * exp(-dot(d, d));\n"   /* bilinear; farther ones only if alone */
    "    acc += texelFetch(uClouds, q, 0) * w; wsum += w;\n"
    "  }\n"
    "  F = wsum > 0.0 ? acc / wsum : (sky ? texture(uClouds, vUV) : vec4(0.0, 0.0, 0.0, 1.0));\n"
    "}\n";


/* size of the shape noise tile: about 4 layer thicknesses (cumulus as wide as tall), at most 4 km (cells of ~1 km) */
static float cloud_tile(void) { float t = g_cl.L[2] * 4.0f; return t < 48.0f ? 48.0f : t > 4000.0f ? 4000.0f : t; }
static void cloud_set_layer(G3DShaderProgram *sh, Vec3 cam) {
    float *L = g_cl.L, tile = cloud_tile();
    float tm = (float)g3d_ticks() / 1000.0f, sp = L[3];
    g3d_shader_set_vec4(sh, "uClA", (Vec4){ L[0], L[1], L[2], L[5] });
    {   /* the accumulation over time fills in between: 64 by default looks as 112 did and costs 0.3 ms less (720p) */
        float mx = (float)(g_cl_steps > 0 ? g_cl_steps : g3d_dev_cfg("clouds_steps", 64)); if (mx < 16.0f) mx = 16.0f;
        g3d_shader_set_vec3(sh, "uClSteps", vec3_make(mx * 0.357f, mx, 112.0f / mx));
    }
    g3d_shader_set_vec4(sh, "uClB", (Vec4){ L[4], 1.0f / tile, 8.0f / tile, 1.0f / (tile * 8.0f) });
    g3d_shader_set_vec4(sh, "uClWind", (Vec4){ fmodf(tm * sp * 9.0f, tile * 64.0f), fmodf(tm * sp * 3.0f, tile * 64.0f),
                                                fmodf(tm * sp * 6.0f, tile * 64.0f), fmodf(tm * sp * 2.0f, tile * 64.0f) });
    g3d_shader_set_vec3(sh, "uClCenter", vec3_make(cam.x, -6360000.0f, cam.z));
    g3d_clouds_bind(G3D_CLOUD_UNIT_SHAPE, G3D_CLOUD_UNIT_DETAIL, G3D_CLOUD_UNIT_WEATHER);
    g3d_shader_set_int(sh, "uCloudShape", G3D_CLOUD_UNIT_SHAPE);
    g3d_shader_set_int(sh, "uCloudDetail", G3D_CLOUD_UNIT_DETAIL);
    g3d_shader_set_sampler2d(sh, "uCloudWeather", G3D_CLOUD_UNIT_WEATHER);
    set_cloud_holes(sh);
}

/* For every shader that includes G3D_CLOUD_GLSL and lights with the sun: the cloud shadow map */
static void cloud_shadow_bind(G3DShaderProgram *sh) {
    if (g_cl.shadow_rt) rhi_texture_bind(rhi_target_color(g_cl.shadow_rt), G3D_CLOUD_SHADOW_UNIT);
    g3d_shader_set_sampler2d(sh, "uCloudShadowTex", G3D_CLOUD_SHADOW_UNIT);
    g3d_shader_set_vec4(sh, "uCloudShadowArea", g_cl.shadow_rt && g_cl.on ? (Vec4){ g_cl.area[0], g_cl.area[1], g_cl.area[2], g_cl.area[3] } : (Vec4){ 0, 0, 0, 0 });
}

/* Start of the frame, before the opaque things: decides whether there are clouds and makes their shadow map. */
void g3d_renderer_cloud_shadow_pass(void) {
    static G3DShaderProgram *sh = NULL; static int fallo = 0;
    g_cl.on = 0;
    if (!g_renderer.hdr_active || !g_renderer.active_camera || fallo) { g3d_sky_set_volumetric(0); return; }
    {   static int off = -1; if (off < 0) { const char *e = getenv("G3D_CLOUDS"); off = (e && e[0] == '0') ? 1 : 0; }
        if (off || !g3d_sky_cloud_layer(g_cl.L) || !g3d_clouds_ready()) { g3d_sky_set_volumetric(0); return; } }
    if (!sh) { sh = g3d_shader_create(post_vert, cloud_shadow_frag); ensure_fs_quad(); if (!sh) { fallo = 1; g3d_sky_set_volumetric(0); return; } }
    if (!g_cl.shadow_rt) {
        rhi_target_desc td = {0};
        td.width = td.height = 256; td.color_format = RHI_FMT_R8;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_cl.shadow_rt = rhi_target_create(&td);
        if (!g_cl.shadow_rt) { fallo = 1; g3d_sky_set_volumetric(0); return; }
    }
    g_cl.on = 1;
    g3d_sky_set_volumetric(1);
    Mat4 invview = mat4_inverse(g3d_camera_get_view(g_renderer.active_camera));
    Vec3 cam = vec3_make(invview.m[12], invview.m[13], invview.m[14]);
    float size = cloud_tile() * 3.0f, texel = size / 256.0f;   /* 3 tiles (12 km) around the camera, snapped to its texels (no swimming) */
    g_cl.area[0] = floorf(cam.x / texel) * texel; g_cl.area[1] = floorf(cam.z / texel) * texel;
    g_cl.area[2] = 1.0f / size; g_cl.area[3] = 0.85f;
    float sdir[3], scol[3]; g3d_sky_get_sun(sdir, scol);
    rhi_target_bind(g_cl.shadow_rt);
    rhi_viewport(0, 0, 256, 256);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(sh);
    cloud_set_layer(sh, cam);
    g3d_shader_set_vec3(sh, "uSunDir", vec3_make(sdir[0], sdir[1], sdir[2]));
    g3d_shader_set_vec4(sh, "uArea", (Vec4){ g_cl.area[0], g_cl.area[1], size, 0.0f });
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}

void g3d_renderer_cloud_pass(void) {
    if (!g_cl.on || !g_renderer.hdr_active || !g_renderer.hdr_ready || !g_renderer.active_camera) return;

    static G3DShaderProgram *sh = NULL, *csh = NULL, *tsh = NULL, *psh = NULL; static int fallo = 0;
    if (fallo) return;
    if (!sh)  { sh = g3d_shader_create(post_vert, cloud_frag); ensure_fs_quad(); }
    if (!csh) { csh = g3d_shader_create(post_vert, cloud_composite_frag); }
    if (!psh) { psh = g3d_shader_create(post_vert, cloud_plain_frag); }
    if (!tsh) { tsh = g3d_shader_create(post_vert, cloud_temporal_frag); }
    if (!sh || !csh || !psh) { fallo = 1; g3d_log(G3D_LOG_WARN, "no volumetric clouds (shader)\n"); return; }

    /* Reduced target: G3D_CLOUD_SCALE / clouds_scale = 1/N of the width and height. 3 by default (1/9 of the
       pixels: 0.75 ms at 720p on an RTX 2070 SUPER, hardly softer than 2, which costs twice); 4 on the console at 4K. */
    static int esc = 0;
    if (!esc) { const char *e = getenv("G3D_CLOUD_SCALE"); esc = e ? atoi(e) : g3d_dev_cfg("clouds_scale",
#ifdef __PROSPERO__
            4
#else
            3
#endif
        ); if (esc < 1) esc = 1; if (esc > 4) esc = 4; }
    uint32_t hw = g_renderer.render_width / (uint32_t)esc, hh = g_renderer.render_height / (uint32_t)esc;
    if (hw < 1) hw = 1; if (hh < 1) hh = 1;
    if (!g_renderer.cloud_rt || g_renderer.cloud_w != hw || g_renderer.cloud_h != hh) {
        rhi_target_destroy(g_renderer.cloud_rt);
        rhi_target_desc td = {0};
        td.width = hw; td.height = hh; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_renderer.cloud_rt = rhi_target_create(&td);
        g_renderer.cloud_fbo = rhi_gl_target_fbo(g_renderer.cloud_rt);
        g_renderer.cloud_tex = rhi_gl_texture_id(rhi_target_color(g_renderer.cloud_rt));
        g_renderer.cloud_w = hw; g_renderer.cloud_h = hh;
        for (int k = 0; k < 2; k++) { rhi_target_destroy(g_cl_hist[k]); g_cl_hist[k] = rhi_target_create(&td); }
        g_cl_hist_ok = 0;
    }

    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 vp = mat4_multiply(proj, view);
    Mat4 invvp = mat4_inverse(vp);
    Mat4 invview = mat4_inverse(view);
    Vec3 cam = vec3_make(invview.m[12], invview.m[13], invview.m[14]);   /* world camera pos */
    float sdir[3], scol[3], hz[3];
    g_cl_frame += 1.0f; if (g_cl_frame > 4096.0f) g_cl_frame = 0.0f;
    g3d_sky_get_sun(sdir, scol);
    if (!g3d_sky_horizon_color(hz)) g3d_sky_get_ambient(hz);
    float top[3], bot[3];
    {   float a[3]; g3d_sky_get_ambient(a);
        for (int i = 0; i < 3; i++) { top[i] = a[i] * 1.15f; bot[i] = hz[i] * 0.45f; } }
    {   float sy = sdir[1] / sqrtf(sdir[0] * sdir[0] + sdir[1] * sdir[1] + sdir[2] * sdir[2] + 1e-12f);   /* sun behind the hills: */
        float k = sy < -0.02f ? 0.0f : sy < 0.08f ? (sy + 0.02f) / 0.1f : 1.0f;                               /* no direct light */
        for (int i = 0; i < 3; i++) scol[i] *= k; }

    /* Pass 1: raymarch into the reduced target (overwrite, no blend). */
    rhi_target_bind(g_renderer.cloud_rt);
    rhi_viewport(0, 0, hw, hh);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    rhi_clear(RHI_CLEAR_COLOR, 0.0f, 0.0f, 0.0f, 1.0f);   /* scat=0, T=1 */
    g3d_shader_use(sh);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 0); g3d_shader_set_int(sh, "uDepth", 0);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCamPos", cam);
    g3d_shader_set_vec3(sh, "uSunDir", vec3_make(sdir[0], sdir[1], sdir[2]));
    g3d_shader_set_vec3(sh, "uSunColor", vec3_make(scol[0], scol[1], scol[2]));
    g3d_shader_set_vec3(sh, "uAmbTop", vec3_make(top[0], top[1], top[2]));
    g3d_shader_set_vec3(sh, "uAmbBottom", vec3_make(bot[0], bot[1], bot[2]));
    g3d_shader_set_vec3(sh, "uHorizon", vec3_make(hz[0], hz[1], hz[2]));
    g3d_shader_set_float(sh, "uTime", (float)g3d_ticks() / 1000.0f);
    g3d_shader_set_float(sh, "uFrame", g_cl_frame);
    g3d_shader_set_float(sh, "uFadeDist", 30000.0f);
    cloud_set_layer(sh, cam);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    /* Pass 1b: temporal accumulation into the history (ping-pong) */
    rhi_target *acc = g_renderer.cloud_rt;
    static int taa_on = -1;
    if (taa_on < 0) { const char *e = getenv("G3D_CLOUD_TAA"); taa_on = (e && e[0] == '0') ? 0 : 1; }   /* 0: to compare */
    if (taa_on && tsh && g_cl_hist[0] && g_cl_hist[1]) {
        int prev = g_cl_cur, cur = 1 - g_cl_cur;
        rhi_target_bind(g_cl_hist[cur]);
        rhi_viewport(0, 0, hw, hh);
        g3d_shader_use(tsh);
        rhi_texture_bind(rhi_target_color(g_renderer.cloud_rt), 0); g3d_shader_set_int(tsh, "uCur", 0);
        rhi_texture_bind(rhi_target_color(g_cl_hist[prev]), 1);    g3d_shader_set_int(tsh, "uHist", 1);
        rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 2);   g3d_shader_set_int(tsh, "uDepth", 2);
        g3d_shader_set_mat4(tsh, "uInvViewProj", invvp);
        g3d_shader_set_mat4(tsh, "uPrevViewProj", g_cl_hist_ok ? g_cl_prev_vp : vp);
        g3d_shader_set_vec3(tsh, "uCamPos", cam);
        g3d_shader_set_float(tsh, "uCloudMid", g_cl.L[1] + 0.35f * g_cl.L[2]);
        g3d_shader_set_vec2(tsh, "uTexel", 1.0f / (float)hw, 1.0f / (float)hh);
        g3d_shader_set_float(tsh, "uHistOK", g_cl_hist_ok ? 1.0f : 0.0f);
        rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
        acc = g_cl_hist[cur]; g_cl_cur = cur; g_cl_hist_ok = 1; g_cl_prev_vp = vp;
    }

    /* Pass 2: upscale to render size, keeping to each side of the silhouettes */
    uint32_t fw = g_renderer.render_width, fh = g_renderer.render_height;
    if (!g_cl_full || g_cl_full_w != fw || g_cl_full_h != fh) {
        rhi_target_destroy(g_cl_full);
        rhi_target_desc td = {0};
        td.width = fw; td.height = fh; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_cl_full = rhi_target_create(&td); g_cl_full_w = fw; g_cl_full_h = fh;
    }
    rhi_target_bind(g_cl_full);
    rhi_viewport(0, 0, fw, fh);
    rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(csh);
    rhi_texture_bind(rhi_target_color(acc), 0); g3d_shader_set_int(csh, "uClouds", 0);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 1); g3d_shader_set_int(csh, "uDepth", 1);
    g3d_shader_set_vec2(csh, "uFullSize", (float)fw, (float)fh);
    g3d_shader_set_vec2(csh, "uLowSize", (float)hw, (float)hh);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    /* Pass 3: composite into HDR with the cloud blend */
    rhi_target_bind(g_renderer.hdr_rt);
    rhi_viewport(0, 0, fw, fh);
    rt_refl_composite_draw();                /* the wet ground reflection, below the clouds */
    rhi_set_blend(RHI_BLEND_ONE_SRCALPHA);   /* dst*T + scat */
    g3d_shader_use(psh);
    rhi_texture_bind(rhi_target_color(g_cl_full), 0); g3d_shader_set_int(psh, "uClouds", 0);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    rhi_set_blend(RHI_BLEND_ALPHA); rhi_set_blend(RHI_BLEND_NONE);
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}
/* sun light, ambient, IBL, fog, clouds and point lights for a screen pass that shades ray hits (rtReflect): the same
   as the PBR sees (render_mesh) */
static void refl_light_uniforms(G3DShaderProgram *sh) {
    g3d_shader_set_vec3(sh, "uLightDirection", vec3_make(0.0f, -1.0f, 0.0f)); g3d_shader_set_float(sh, "uLightIntensity", 0.0f);
    g3d_shader_set_vec3(sh, "uLightColor", vec3_make(1, 1, 1));
    Vec3 sun_toward = vec3_make(0.0f, 1.0f, 0.0f);
    int light_count = 0, npl = 0;
    int *light_ids = g3d_scene_impl_get_lights(&light_count);
    for (int i = 0; i < light_count && light_ids; i++) {
        G3DLight *l = g3d_light_impl_get(light_ids[i]);
        if (!l || !l->active) continue;
        if (l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
            g3d_shader_set_vec3(sh, "uLightDirection", l->direction);
            g3d_shader_set_vec3(sh, "uLightColor", vec3_make(l->color[0], l->color[1], l->color[2]));
            g3d_shader_set_float(sh, "uLightIntensity", l->intensity);
            sun_toward = vec3_scale(vec3_normalize(l->direction), -1.0f);
        }
    }
    {   /* point lights: those reaching the camera's surroundings (what puddles reflect is near) */
        Vec3 c = g_renderer.active_camera->position; int pick[8];   /* the reflections pass has MAX_PL 8 */
        float mn[3] = { c.x - 60.0f, c.y - 30.0f, c.z - 60.0f }, mx[3] = { c.x + 60.0f, c.y + 30.0f, c.z + 60.0f };
        int np = g3d_frame_lights_pick(mn, mx, NULL, pick, 8);
        for (int q = 0; q < np; q++) {
            const G3DFrameLight *l = g3d_frame_light(pick[q]);
            if (!l) continue;
            char n[32]; float outer = (l->cone > 0.5f) ? l->cone : 40.0f;
            snprintf(n, sizeof(n), "uPLType[%d]", npl); g3d_shader_set_int(sh, n, l->type);
            snprintf(n, sizeof(n), "uPLPos[%d]", npl); g3d_shader_set_vec3(sh, n, l->pos);
            snprintf(n, sizeof(n), "uPLDir[%d]", npl); g3d_shader_set_vec3(sh, n, l->dir);
            snprintf(n, sizeof(n), "uPLCol[%d]", npl); g3d_shader_set_vec3(sh, n, vec3_make(l->col[0], l->col[1], l->col[2]));
            snprintf(n, sizeof(n), "uPLInt[%d]", npl); g3d_shader_set_float(sh, n, l->intensity);
            snprintf(n, sizeof(n), "uPLRange[%d]", npl); g3d_shader_set_float(sh, n, l->range);
            snprintf(n, sizeof(n), "uPLCosOut[%d]", npl); g3d_shader_set_float(sh, n, cosf(outer * 0.5f * 3.14159265f / 180.0f));
            snprintf(n, sizeof(n), "uPLCosIn[%d]", npl); g3d_shader_set_float(sh, n, cosf(outer * 0.5f * 0.75f * 3.14159265f / 180.0f));
            npl++;
        }
    }
    g3d_shader_set_int(sh, "uNumPL", npl);
    g3d_shader_set_vec3(sh, "uAmbientLight", vec3_make(g_renderer.ambient_color[0], g_renderer.ambient_color[1], g_renderer.ambient_color[2]));
    g3d_shader_set_float(sh, "uAmbientIntensity", g_renderer.ambient_intensity);
    if (g3d_ibl_bind(15, 16, 17)) {
        g3d_shader_set_int(sh, "uHasIBL", 1); g3d_shader_set_int(sh, "uIrradiance", 15); g3d_shader_set_int(sh, "uPrefilter", 16);
        g3d_shader_set_float(sh, "uIBLIntensity", g3d_ibl_intensity());
    } else g3d_shader_set_int(sh, "uHasIBL", 0);
    g3d_shader_set_int(sh, "uFogEnabled", g_renderer.fog_enabled);
    g3d_shader_set_vec3(sh, "uFogColor", vec3_make(g_renderer.fog_color[0], g_renderer.fog_color[1], g_renderer.fog_color[2]));
    g3d_shader_set_float(sh, "uFogStart", g_renderer.fog_start); g3d_shader_set_float(sh, "uFogEnd", g_renderer.fog_end);
    {   float cover = 0.0f, base = 0.0f, thick = 1.0f, speed = 1.0f;
        g3d_sky_low_clouds(&cover, &base, &thick, &speed);
        g3d_shader_set_float(sh, "uTime", (float)g3d_ticks() / 1000.0f); g3d_shader_set_vec3(sh, "uSunDir", sun_toward);
        g3d_shader_set_float(sh, "uCloudCover", cover); g3d_shader_set_float(sh, "uCloudBase", base);
        g3d_shader_set_float(sh, "uCloudThick", thick); g3d_shader_set_float(sh, "uCloudSpeed", speed); set_cloud_holes(sh); cloud_shadow_bind(sh); }
}
/* ---- Reflections: screen space, plus rays for what the screen does not hold (G3D_SET_SSR) ----
   Every opaque PBR pixel leaves normal, roughness and specular weight in the second HDR target. Here, per pixel, the
   reflected ray is marched over the depth buffer (SSR); what it misses (off screen, hidden) is asked to the ray traced
   scene if there is ray tracing, otherwise it stays as the environment the PBR already put. Output: what to ADD to the
   HDR, blended on top. It replaces the old ways: per fragment rays on glossy surfaces (paid again for every overdrawn
   fragment) and the puddle-only pass. Off: G3D_SSR=0 / G3D_SET_SSR(0). Vulkan only (GL has no second target). */
static int g_ssr_want = -1;          /* -1 = not decided yet (env G3D_SSR, dev cfg "ssr", on by default) */
static float g_ssr_dist = 60.0f, g_ssr_rough = 0.6f;
void g3d_renderer_set_ssr(int on, float max_dist, float max_rough) {
    g_ssr_want = on ? 1 : 0;
    if (max_dist > 0.0f) g_ssr_dist = max_dist;
    if (max_rough > 0.0f) g_ssr_rough = max_rough > 1.0f ? 1.0f : max_rough;
}
static int ssr_active(void) {
    if (g_ssr_want < 0) { const char *e = getenv("G3D_SSR"); g_ssr_want = e ? atoi(e) != 0 : g3d_dev_cfg("ssr", 1) != 0; }
    return g_ssr_want && g_renderer.hdr_active && g_renderer.hdr_rt && rhi_target_color2(g_renderer.hdr_rt) != NULL;
}
int g3d_renderer_ssr_active(void) { return ssr_active(); }
void g3d_renderer_ssr_pass(void) {
    if (!ssr_active() || !g_renderer.hdr_ready || !g_renderer.active_camera) return;
    int rt = (g_renderer_phong_rt == 2);   /* ray traced variant with reflections: rays for the misses */
    static G3DShaderProgram *sh[2], *csh; static int fallo[2];
    static rhi_target *out; static uint32_t ow, oh; static int escala = 0; static float frame = 0.0f;
    if (fallo[rt]) { if (!rt || fallo[0]) return; rt = 0; }
    if (!sh[rt]) {
        char *f = g3d_shader_ssr_frag(rt);
        sh[rt] = f ? g3d_shader_create(post_vert, f) : NULL; free(f);
        if (!csh) csh = g3d_shader_create(post_vert, cloud_composite_frag);
        ensure_fs_quad();
        if (!sh[rt] || !csh) { fallo[rt] = 1; g3d_log(G3D_LOG_WARN, "no reflection pass (%s)\n", rt ? "rays" : "screen space"); return; }
    }
    if (!g3d_ibl_bind(15, 16, 17)) return;   /* what it subtracts is the IBL environment */
    if (!escala) { const char *e = getenv("G3D_SSR_SCALE"); escala = e ? atoi(e) : g3d_dev_cfg("ssr_scale",
#ifdef __PROSPERO__
            2   /* console: 4K, at half resolution */
#else
            1
#endif
            ); if (escala < 1) escala = 1; if (escala > 4) escala = 4; }
    uint32_t w = g_renderer.render_width / (uint32_t)escala, h = g_renderer.render_height / (uint32_t)escala;
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (!out || ow != w || oh != h) {
        rhi_target_destroy(out);
        rhi_target_desc td = {0};
        td.width = w; td.height = h; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        out = rhi_target_create(&td); ow = w; oh = h;
        if (!out) return;
    }
    G3DShaderProgram *p = sh[rt];
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 invview = mat4_inverse(view);
    frame += 1.0f; if (frame > 4096.0f) frame = 0.0f;

    rhi_target_bind(out);
    rhi_viewport(0, 0, w, h);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(p);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 0); g3d_shader_set_int(p, "uDepth", 0);
    rhi_texture_bind(rhi_target_color(g_renderer.hdr_rt), 1); g3d_shader_set_int(p, "uScene", 1);
    rhi_texture_bind(rhi_target_color2(g_renderer.hdr_rt), 2); g3d_shader_set_int(p, "uSpec", 2);
    g3d_shader_set_mat4(p, "uProj", proj);
    g3d_shader_set_mat4(p, "uInvProj", mat4_inverse(proj));
    g3d_shader_set_mat4(p, "uView", view);
    g3d_shader_set_mat4(p, "uInvView", invview);
    g3d_shader_set_mat4(p, "uInvViewProj", mat4_inverse(mat4_multiply(proj, view)));
    g3d_shader_set_vec2(p, "uTexel", 1.0f / (float)g_renderer.render_width, 1.0f / (float)g_renderer.render_height);
    g3d_shader_set_vec2(p, "uSize", (float)g_renderer.render_width, (float)g_renderer.render_height);
    g3d_shader_set_vec3(p, "uCameraPosition", vec3_make(invview.m[12], invview.m[13], invview.m[14]));
    g3d_shader_set_float(p, "uFrame", frame);
    g3d_shader_set_float(p, "uJitter", g3d_taa_enabled() ? 1.0f : 0.0f);   /* without TAA a jittered ray is only noise */
    g3d_shader_set_float(p, "uMaxDist", g_ssr_dist);
    g3d_shader_set_float(p, "uMaxRough", g_ssr_rough);
    g3d_shader_set_float(p, "uPrefilterMips", g3d_ibl_prefilter_mips());
    static int dbg = -1; if (dbg < 0) { const char *e = getenv("G3D_SSR_DEBUG"); dbg = e ? atoi(e) : 0; }
    g3d_shader_set_int(p, "uDebug", dbg);
    refl_light_uniforms(p);   /* (also IBL and fog; the ray hits are shaded with them) */
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    /* added on top of the scene */
    rhi_target_bind(g_renderer.hdr_rt);
    rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    rhi_set_blend(dbg ? RHI_BLEND_NONE : RHI_BLEND_ONE_ONE);
    g3d_shader_use(csh);
    rhi_texture_bind(rhi_target_color(out), 0); g3d_shader_set_int(csh, "uClouds", 0);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_set_blend(RHI_BLEND_NONE);
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    rhi_set_depth_test(1);
}
/* ---- Ray traced reflections of the wet ground (PBR variant with reflections) ----
   The PBR leaves in the HDR alpha how much each pixel reflects; here one ray is cast per visible pixel (not per drawn
   fragment) and blended. G3D_RT_REFL_ESCALA / raytracing_refl_scale = 2 traces it at half resolution. */
void g3d_renderer_rt_refl_pass(void) {
    if (g_renderer_phong_rt != 2 || !g_renderer.hdr_active || !g_renderer.hdr_ready || !g_renderer.active_camera) return;
    if (ssr_active()) return;   /* the reflection pass already does puddles (g3d_renderer_ssr_pass) */
    static G3DShaderProgram *sh = NULL, *csh = NULL; static int fallo = 0;
    static rhi_target *rt = NULL; static uint32_t rw = 0, rh = 0; static int escala = 0, ver = -1;
    if (fallo) return;
    if (!sh) {
        char *f = g3d_shader_rt_refl_pass_frag();
        sh = f ? g3d_shader_create(post_vert, f) : NULL; free(f);
        csh = g3d_shader_create(post_vert, cloud_composite_frag);
        ensure_fs_quad();
        if (!sh || !csh) { fallo = 1; g3d_log(G3D_LOG_WARN, "no ray-traced reflection pass\n"); return; }
    }
    if (!escala) { const char *e = getenv("G3D_RT_REFL_ESCALA"); escala = e ? atoi(e) : g3d_dev_cfg("raytracing_refl_scale",
#ifdef __PROSPERO__
            2   /* consola: 4K, a media resolucion */
#else
            1
#endif
            ); if (escala < 1) escala = 1; if (escala > 4) escala = 4; }
    if (ver < 0) ver = getenv("G3D_RT_VERREFL") != NULL;
    uint32_t w = g_renderer.render_width / (uint32_t)escala, h = g_renderer.render_height / (uint32_t)escala;
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (!rt || rw != w || rh != h) {
        rhi_target_destroy(rt);
        rhi_target_desc td = {0};
        td.width = w; td.height = h; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        rt = rhi_target_create(&td); rw = w; rh = h;
        if (!rt) return;
    }
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 invvp = mat4_inverse(mat4_multiply(proj, view));
    Mat4 invview = mat4_inverse(view);
    Vec3 cam = vec3_make(invview.m[12], invview.m[13], invview.m[14]);

    /* 1: the ray of each pixel (reflected color + weight) */
    rhi_target_bind(rt);
    rhi_viewport(0, 0, w, h);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(sh);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 0); g3d_shader_set_int(sh, "uDepth", 0);
    rhi_texture_bind(rhi_target_color(g_renderer.hdr_rt), 1); g3d_shader_set_int(sh, "uScene", 1);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec2(sh, "uTexel", 1.0f / (float)g_renderer.render_width, 1.0f / (float)g_renderer.render_height);
    g3d_shader_set_vec3(sh, "uCameraPosition", cam);
    g3d_shader_set_int(sh, "uVer", ver);
    refl_light_uniforms(sh);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    /* 2: the blend over the scene is left pending: the clouds pass does it in its pass over the HDR (or
       rt_refl_composite_pending if there are no clouds). The HDR depth cannot be read while drawing into it. */
    g_rt_refl.rt = rt; g_rt_refl.csh = csh; g_rt_refl.pend = 1;
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}
/* with the HDR already bound as the target: blends the traced reflection (RHI_BLEND_ALPHA) */
static void rt_refl_composite_draw(void) {
    if (!g_rt_refl.pend) return;
    g_rt_refl.pend = 0;
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_ALPHA);
    g3d_shader_use(g_rt_refl.csh);
    rhi_texture_bind(rhi_target_color(g_rt_refl.rt), 0); g3d_shader_set_int(g_rt_refl.csh, "uClouds", 0);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_set_blend(RHI_BLEND_NONE);
}
static void rt_refl_composite_pending(void) {
    if (!g_rt_refl.pend) return;
    rhi_target_bind(g_renderer.hdr_rt);
    rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    rt_refl_composite_draw();
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}
/* ---- Volumetric fog (light scattering in the air): sun shafts with its shadow, halos of point lights ----
   At half resolution: each pixel walks its ray up to what blocks it (or uFogDist in the sky) in 32 steps (closer
   together near the camera) with a different offset per pixel and frame; it accumulates the scattered light (sun with the
   cascaded shadow, lights of the cluster grid, ambient) and the transmittance. The blend (an edge-aware upscale by depth)
   does dst*T + light. */
static struct { int on; float density, height, falloff, aniso, dist; rhi_target *rt, *hist[2]; uint32_t w, h; G3DShaderProgram *sh, *csh, *tsh; unsigned int frame; int cur, have_prev; Mat4 prev_vp; float k_sun, k_lights, k_amb;
                 float noise, nsize, wind_x, wind_z; int steps; } g_vf = { 0, 0.02f, 0.0f, 0.15f, 0.6f, 120.0f };
void g3d_renderer_set_volumetric_fog(int on, float density, float height, float falloff, float aniso) {
    g_vf.on = on ? 1 : 0;
    g_vf.density = density > 0.0f ? density : 0.0f;
    g_vf.height = height;
    g_vf.falloff = falloff > 0.0f ? falloff : 0.0f;
    g_vf.aniso = aniso < -0.95f ? -0.95f : (aniso > 0.95f ? 0.95f : aniso);
}
/* Wisps: the density varies in patches of `size` meters (amount 0 = uniform, 1 = from nothing to twice as dense) that the
   wind (m/s) drags along */
void g3d_renderer_set_volumetric_quality(int fog_steps, int cloud_steps) {
    g_vf.steps = fog_steps <= 0 ? 0 : (fog_steps < 8 ? 8 : (fog_steps > 64 ? 64 : fog_steps));
    g_cl_steps = cloud_steps <= 0 ? 0 : (cloud_steps < 16 ? 16 : (cloud_steps > 160 ? 160 : cloud_steps));
}
void g3d_renderer_set_volumetric_fog_noise(float amount, float size, float wind_x, float wind_z) {
    g_vf.noise = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    g_vf.nsize = size > 0.1f ? size : 0.1f; g_vf.wind_x = wind_x; g_vf.wind_z = wind_z;
}
void g3d_renderer_set_volumetric_fog_distance(float dist) { g_vf.dist = dist > 1.0f ? dist : 1.0f; }
static int volfog_wants_shadow(void) { return g_vf.on && g_vf.density > 0.0f; }
static int g_vf_k_set = 0;
void g3d_renderer_set_volumetric_fog_light(float sun, float lights, float ambient) {
    g_vf.k_sun = sun > 0.0f ? sun : 0.0f; g_vf.k_lights = lights > 0.0f ? lights : 0.0f; g_vf.k_amb = ambient > 0.0f ? ambient : 0.0f; g_vf_k_set = 1;
}
static const char *volfog_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uDepth; uniform sampler2D uShadowMap;\n"
    "uniform mat4 uInvViewProj; uniform vec3 uCamPos; uniform vec2 uFullSize; uniform float uFrame;\n"
    "uniform vec3 uSunL; uniform vec3 uSunRad; uniform int uCastShadow; uniform mat4 uLightSpaceMatrix; uniform mat4 uLightSpaceMatrix2;\n"
    "uniform vec3 uAmb; uniform int uHasIBL; uniform samplerCube uIrradiance; uniform float uIBLIntensity;\n"
    "uniform vec4 uFog;\n"            /* density, height, falloff with height, anisotropy */
    "uniform float uFogDist; uniform int uUseCl; uniform vec3 uK;\n"
    "uniform vec4 uNoise;\n"          /* amount, 1/size, wind offset x, z (m) */
    "uniform int uSteps;\n"            /* steps along the ray (quality) */
    "uniform sampler2D uCloudShadowTex; uniform vec4 uCloudShadowArea;\n"   /* the clouds' shadow: sun beams through them */
    G3D_CLUSTER_GLSL
    "float sunVis(vec3 p){\n"
    "  if (uCastShadow == 0) return 1.0;\n"
    "  vec4 n4 = uLightSpaceMatrix * vec4(p, 1.0); vec3 nc = n4.xyz / n4.w * 0.5 + 0.5;\n"
    "  float en = max(abs(nc.x - 0.5), abs(nc.y - 0.5)) * 2.0;\n"
    "  if (en < 0.97 && nc.z <= 1.0) return nc.z - 0.005 > texture(uShadowMap, vec2(nc.x * (2.0 / 3.0), nc.y)).r ? 0.0 : 1.0;\n"
    "  vec4 f4 = uLightSpaceMatrix2 * vec4(p, 1.0); vec3 fc = f4.xyz / f4.w * 0.5 + 0.5;\n"
    "  float ef = max(abs(fc.x - 0.5), abs(fc.y - 0.5)) * 2.0;\n"
    "  if (ef < 0.97 && fc.z <= 1.0) return fc.z - 0.0032 > texture(uShadowMap, vec2(2.0 / 3.0 + fc.x / 3.0, fc.y * 0.5)).r ? 0.0 : 1.0;\n"
    "  return 1.0;\n"
    "}\n"
    "float hg(float c, float g){ float g2 = g * g; return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5); }\n"   /* x4pi: 1 = isotropa */
    "float h3(vec3 p){ p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }\n"
    "float vn3(vec3 p){ vec3 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(mix(h3(i), h3(i + vec3(1,0,0)), f.x), mix(h3(i + vec3(0,1,0)), h3(i + vec3(1,1,0)), f.x), f.y),\n"
    "             mix(mix(h3(i + vec3(0,0,1)), h3(i + vec3(1,0,1)), f.x), mix(h3(i + vec3(0,1,1)), h3(i + vec3(1,1,1)), f.x), f.y), f.z); }\n"
    "float dens(vec3 p){ float d = uFog.x * exp(-max(p.y - uFog.y, 0.0) * uFog.z);\n"
    "  if (uNoise.x > 0.0 && d > 0.0) { vec3 q = (p + vec3(uNoise.z, 0.0, uNoise.w)) * uNoise.y;\n"
    "    float n = vn3(q) * 0.65 + vn3(q * 2.7 + 7.3) * 0.35;\n"
    "    d *= max(1.0 + uNoise.x * (n * 2.0 - 1.0) * 1.6, 0.0); }\n"   /* patches from nothing to ~2x */
    "  return d; }\n"
    "float cloudSh(vec3 p){\n"
    "  if (uCloudShadowArea.w <= 0.0 || uSunL.y < 0.03) return 1.0;\n"
    "  vec2 g = p.xz - uSunL.xz * (p.y / uSunL.y); vec2 uv = (g - uCloudShadowArea.xy) * uCloudShadowArea.z + 0.5;\n"
    "  if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return 1.0;\n"
    "  return mix(1.0, texture(uCloudShadowTex, uv).r, uCloudShadowArea.w); }\n"
    "void main(){\n"
    "  ivec2 hp = ivec2(vUV * uFullSize * 0.5);\n"        /* by vUV, not gl_FragCoord: the vertical origin differs between GL and Vulkan */
    "  ivec2 fp = hp * 2;\n"                                 /* the depth pixel it represents (the composite uses the same one) */
    "  fp = min(fp, ivec2(uFullSize) - 1);\n"
    "  vec2 uv = (vec2(fp) + 0.5) / uFullSize;\n"
    "  float sd = texelFetch(uDepth, fp, 0).r;\n"
    "  vec4 nf = uInvViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0); vec3 rd = normalize(nf.xyz / nf.w - uCamPos);\n"
    "  float maxT = uFogDist;\n"
    "  if (sd < 1.0) { vec4 ns = uInvViewProj * vec4(uv * 2.0 - 1.0, sd * 2.0 - 1.0, 1.0); maxT = min(length(ns.xyz / ns.w - uCamPos), uFogDist); }\n"
    "  float jit = fract(52.9829189 * fract(dot(vec2(hp) + 0.5, vec2(0.06711056, 0.00583715))) + uFrame * 0.61803399);\n"
    "  vec3 amb = uAmb;\n"
    "  if (uHasIBL == 1) amb += (texture(uIrradiance, vec3(0.0, 1.0, 0.0)).rgb + texture(uIrradiance, vec3(0.0, -1.0, 0.0)).rgb) * 0.5 * uIBLIntensity;\n"
    "  amb *= uK.z;\n"
    "  float phSun = hg(dot(rd, uSunL), uFog.w) * uK.x;\n"
    "  int N = uSteps;\n"
    "  float T = 1.0, tPrev = 0.0; vec3 S = vec3(0.0);\n"
    "  for (int i = 0; i < N; i++) {\n"
    "    float u = (float(i) + jit) / float(N); float t = maxT * u * u;\n"     /* more steps near the camera */
    "    float dt = t - tPrev; tPrev = t;\n"
    "    vec3 p = uCamPos + rd * t;\n"
    "    float s = dens(p);\n"
    "    if (s < 1e-6) continue;\n"
    "    vec3 L = amb + uSunRad * phSun * sunVis(p) * cloudSh(p);\n"
    "    if (uUseCl == 1) {\n"
    "      vec4 hc = clFetch(clCell(p)); int o0 = int(hc.x), nc = min(int(hc.y), 24);\n"
    "      for (int j = 0; j < nc; j++) {\n"
    "        int li = clIndex(o0 + j); vec4 la = clLight(li, 0);\n"
    "        vec3 toL = la.xyz - p; float d2 = dot(toL, toL);\n"
    "        if (d2 >= la.w * la.w) continue;\n"
    "        vec4 lb = clLight(li, 1); float d = sqrt(d2); vec3 Ld = toL / max(d, 1e-4);\n"
    "        float att = 1.0 - d / la.w; att *= att;\n"
    "        if (lb.w > -1.5) { vec4 lc = clLight(li, 2); att *= clamp((dot(normalize(lc.xyz), -Ld) - lc.w) / max(lb.w - lc.w, 1e-4), 0.0, 1.0); }\n"
    "        L += lb.rgb * (att * hg(dot(rd, Ld), uFog.w) * uK.y);\n"
    "      }\n"
    "    }\n"
    "    float tr = exp(-s * dt);\n"
    "    S += T * L * (1.0 - tr);\n"              /* exact integral of the constant light over the segment (scattering = extinction) */
    "    T *= tr;\n"
    "    if (T < 0.01) break;\n"
    "  }\n"
    "  F = vec4(S, T);\n"
    "}\n";
/* Without TAA: accumulates the fog over time (the per-pixel offset noise averages out). The end point of the ray is
   projected to the previous frame; the history is clamped to the min/max of the 3x3 current neighbours (no trails if
   something changes). */
static const char *volfog_temporal_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uCur; uniform sampler2D uHist; uniform sampler2D uDepth;\n"
    "uniform mat4 uInvViewProj; uniform mat4 uPrevViewProj; uniform vec3 uCamPos; uniform vec2 uFullSize; uniform vec2 uHalfSize;\n"
    "uniform float uFogDist; uniform int uValid;\n"
    "void main(){\n"
    "  ivec2 hp = min(ivec2(vUV * uHalfSize), ivec2(uHalfSize) - 1);\n"
    "  vec4 c = texelFetch(uCur, hp, 0); if (any(isnan(c)) || any(isinf(c))) c = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "  if (uValid == 0) { F = c; return; }\n"
    "  vec4 mn = c, mx = c;\n"
    "  for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {\n"
    "    vec4 q = texelFetch(uCur, clamp(hp + ivec2(x, y), ivec2(0), ivec2(uHalfSize) - 1), 0); mn = min(mn, q); mx = max(mx, q); }\n"
    "  ivec2 fp = min(hp * 2, ivec2(uFullSize) - 1); vec2 uv = (vec2(fp) + 0.5) / uFullSize;\n"
    "  float sd = texelFetch(uDepth, fp, 0).r;\n"
    "  vec4 nf = uInvViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0); vec3 rd = normalize(nf.xyz / nf.w - uCamPos);\n"
    "  vec3 wp = uCamPos + rd * uFogDist;\n"
    "  if (sd < 1.0) { vec4 ns = uInvViewProj * vec4(uv * 2.0 - 1.0, sd * 2.0 - 1.0, 1.0); wp = ns.xyz / ns.w; }\n"
    "  vec4 pc = uPrevViewProj * vec4(wp, 1.0);\n"
    "  if (pc.w <= 1e-5) { F = c; return; }\n"
    "  vec2 pu = pc.xy / pc.w * 0.5 + 0.5;\n"
    "  if (any(lessThan(pu, vec2(0.0))) || any(greaterThan(pu, vec2(1.0)))) { F = c; return; }\n"
    "  vec4 h = texture(uHist, pu); if (any(isnan(h)) || any(isinf(h))) h = c; h = clamp(h, mn, mx);\n"
    "  F = mix(c, h, 0.9);\n"
    "}\n";
static const char *volfog_comp_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uFogTex; uniform sampler2D uDepth;\n"
    "uniform vec2 uFullSize; uniform vec2 uHalfSize; uniform vec2 uZ;\n"   /* linearize: z = uZ.x / (d*2-1 + uZ.y) */
    "float lin(float d){ return d >= 1.0 ? 1e6 : uZ.x / ((d * 2.0 - 1.0) + uZ.y); }\n"
    "void main(){\n"
    "  ivec2 p = min(ivec2(vUV * uFullSize), ivec2(uFullSize) - 1);\n"
    "  float z0 = lin(texelFetch(uDepth, p, 0).r);\n"
    "  vec2 hc = (vec2(p) + 0.5) * 0.5 - 0.5; ivec2 b = ivec2(floor(hc)); vec2 f = hc - vec2(b);\n"
    "  vec4 acc = vec4(0.0); float wsum = 0.0;\n"
    "  for (int y = -1; y <= 2; y++) for (int x = -1; x <= 2; x++) {\n"
    "    ivec2 q = clamp(b + ivec2(x, y), ivec2(0), ivec2(uHalfSize) - 1);\n"
    "    float zq = lin(texelFetch(uDepth, min(q * 2, ivec2(uFullSize) - 1), 0).r);\n"
    "    vec2 dd = vec2(float(x), float(y)) - f;\n"
    "    float w = exp(-dot(dd, dd) * 0.9) * exp(-abs(zq - z0) / max(0.05 * min(z0, 1e4), 0.05) * 2.0);\n"
    "    acc += texelFetch(uFogTex, q, 0) * w; wsum += w;\n"
    "  }\n"
    "  F = wsum > 1e-5 ? acc / wsum : texelFetch(uFogTex, clamp(b, ivec2(0), ivec2(uHalfSize) - 1), 0);\n"
    "}\n";
/* Aerial perspective of the physical sky over the opaque scene (libmod_3d_atmosphere.c) */
void g3d_renderer_aerial_pass(void) {
    if (!g3d_atmosphere_active() || !g_renderer.hdr_active || !g_renderer.hdr_ready || !g_renderer.active_camera) return;
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 invvp = mat4_inverse(mat4_multiply(proj, view));
    Mat4 invview = mat4_inverse(view);
    Vec3 cam = vec3_make(invview.m[12], invview.m[13], invview.m[14]);
    g3d_atmosphere_aerial_pass(rhi_target_depth(g_renderer.hdr_rt), invvp, cam,
                               (int)g_renderer.render_width, (int)g_renderer.render_height, g_renderer.hdr_rt);
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}

void g3d_renderer_volfog_pass(void) {
    if (!g_vf.on || g_vf.density <= 0.0f || !g_renderer.hdr_active || !g_renderer.hdr_ready || !g_renderer.active_camera) return;
    if (!g_vf.sh)  { g_vf.sh = g3d_shader_create(post_vert, volfog_frag); ensure_fs_quad(); }
    if (!g_vf.csh) g_vf.csh = g3d_shader_create(post_vert, volfog_comp_frag);
    if (!g_vf.sh || !g_vf.csh) { g_vf.on = 0; return; }
    uint32_t fw = g_renderer.render_width, fh = g_renderer.render_height;
    uint32_t hw = (fw + 1) / 2, hh = (fh + 1) / 2;
    if (!g_vf.rt || g_vf.w != hw || g_vf.h != hh) {
        if (g_vf.rt) rhi_target_destroy(g_vf.rt);
        rhi_target_desc td = {0};
        td.width = hw; td.height = hh; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_vf.rt = rhi_target_create(&td); g_vf.w = hw; g_vf.h = hh;
        if (!g_vf.rt) { g_vf.on = 0; return; }
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR;   /* the history is read reprojected: bilinear */
        for (int i = 0; i < 2; i++) { if (g_vf.hist[i]) rhi_target_destroy(g_vf.hist[i]); g_vf.hist[i] = rhi_target_create(&td); }
        g_vf.have_prev = 0;
    }
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 invvp = mat4_inverse(mat4_multiply(proj, view));
    Mat4 invview = mat4_inverse(view);
    Vec3 cam = vec3_make(invview.m[12], invview.m[13], invview.m[14]);
    Vec3 sunL = vec3_make(0.0f, 1.0f, 0.0f), sunRad = vec3_make(0.0f, 0.0f, 0.0f);
    {   int lc = 0; int *ids = g3d_scene_impl_get_lights(&lc);
        for (int i = 0; i < lc && ids; i++) { G3DLight *l = g3d_light_impl_get(ids[i]);
            if (l && l->active && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
                sunL = vec3_scale(vec3_normalize(l->direction), -1.0f);
                sunRad = vec3_make(l->color[0] * l->intensity, l->color[1] * l->intensity, l->color[2] * l->intensity);
                break; } } }
    G3DShaderProgram *sh = g_vf.sh;
    rhi_target_bind(g_vf.rt);
    rhi_viewport(0, 0, (int)hw, (int)hh);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(sh);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 0); g3d_shader_set_int(sh, "uDepth", 0);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCamPos", cam);
    g3d_shader_set_vec2(sh, "uFullSize", (float)fw, (float)fh);
    g3d_shader_set_float(sh, "uFrame", (float)(g_vf.frame++ % 1024u));
    g3d_shader_set_vec3(sh, "uSunL", sunL);
    g3d_shader_set_vec3(sh, "uSunRad", sunRad);
    if (g_renderer.shadow_enabled && g_renderer.shadow_rt) {
        g3d_renderer_bind_shadow(1); g3d_shader_set_int(sh, "uShadowMap", 1);
        g3d_shader_set_mat4(sh, "uLightSpaceMatrix", g_renderer.light_space_matrix);
        g3d_shader_set_mat4(sh, "uLightSpaceMatrix2", g_renderer.light_space_matrix2);
        g3d_shader_set_int(sh, "uCastShadow", 1);
    } else {
        rhi_texture_bind(g_renderer.white_rhi, 1); g3d_shader_set_int(sh, "uShadowMap", 1);
        g3d_shader_set_int(sh, "uCastShadow", 0);
    }
    g3d_shader_set_vec3(sh, "uAmb", vec3_make(g_renderer.ambient_color[0] * g_renderer.ambient_intensity,
                                              g_renderer.ambient_color[1] * g_renderer.ambient_intensity,
                                              g_renderer.ambient_color[2] * g_renderer.ambient_intensity));
    if (g3d_ibl_bind(15, 16, 17)) {
        g3d_shader_set_int(sh, "uHasIBL", 1); g3d_shader_set_int(sh, "uIrradiance", 15);
        g3d_shader_set_float(sh, "uIBLIntensity", g3d_ibl_intensity());
    } else g3d_shader_set_int(sh, "uHasIBL", 0);
    g3d_shader_set_vec4(sh, "uFog", vec4_make(g_vf.density, g_vf.height, g_vf.falloff, g_vf.aniso));
    g3d_shader_set_float(sh, "uFogDist", g_vf.dist);
    {   float tm = (float)g3d_ticks() / 1000.0f;   /* the wind's offset, wrapped so the floats keep their precision */
        float ns = g_vf.nsize > 0.1f ? g_vf.nsize : 30.0f;
        float wx = fmodf(-g_vf.wind_x * tm, ns * 512.0f), wz = fmodf(-g_vf.wind_z * tm, ns * 512.0f);
        g3d_shader_set_vec4(sh, "uNoise", vec4_make(g_vf.noise, 1.0f / ns, wx, wz)); }
        g3d_shader_set_int(sh, "uSteps", g_vf.steps > 0 ? g_vf.steps : g3d_dev_cfg("volfog_steps", 24));   /* 24: the time accumulation hides the rest (32 = +0.3 ms at 720p) */
    cloud_shadow_bind(sh);
    if (!g_vf_k_set) { g_vf.k_sun = g_vf.k_lights = g_vf.k_amb = 1.0f; g_vf_k_set = 1; }
    g3d_shader_set_vec3(sh, "uK", vec3_make(g_vf.k_sun, g_vf.k_lights, g_vf.k_amb));
    {   Mat4 cv = view;   /* the grid is valid if it belongs to this camera and projection */
        int cl = g3d_cluster_matches(&cv, &proj) && g3d_cluster_count() > 0;
        if (cl) g3d_cluster_bind(sh);
        else { rhi_texture_bind(g_renderer.white_rhi, G3D_CL_UNIT_GRID); rhi_texture_bind(g_renderer.white_rhi, G3D_CL_UNIT_LIGHTS);
               g3d_shader_set_int(sh, "uClusterTex", G3D_CL_UNIT_GRID); g3d_shader_set_int(sh, "uLightTex", G3D_CL_UNIT_LIGHTS); }
        g3d_shader_set_int(sh, "uUseCl", cl);
    }
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);

    /* without TAA nor FSR3: its own temporal accumulation */
    rhi_target *fog_src = g_vf.rt;
    Mat4 vp_now = mat4_multiply(proj, view);
    if (!g3d_taa_enabled() && !g3d_fsr3_enabled() && !g3d_dlss_enabled() && g_vf.hist[0] && g_vf.hist[1]) {
        if (!g_vf.tsh) g_vf.tsh = g3d_shader_create(post_vert, volfog_temporal_frag);
        if (g_vf.tsh) {
            int dst = g_vf.cur ^ 1;
            G3DShaderProgram *ts = g_vf.tsh;
            rhi_target_bind(g_vf.hist[dst]);
            rhi_viewport(0, 0, (int)hw, (int)hh);
            g3d_shader_use(ts);
            rhi_texture_bind(rhi_target_color(g_vf.rt), 0); g3d_shader_set_int(ts, "uCur", 0);
            rhi_texture_bind(rhi_target_color(g_vf.hist[g_vf.cur]), 1); g3d_shader_set_int(ts, "uHist", 1);
            rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 2); g3d_shader_set_int(ts, "uDepth", 2);
            g3d_shader_set_mat4(ts, "uInvViewProj", invvp);
            g3d_shader_set_mat4(ts, "uPrevViewProj", g_vf.prev_vp);
            g3d_shader_set_vec3(ts, "uCamPos", cam);
            g3d_shader_set_vec2(ts, "uFullSize", (float)fw, (float)fh);
            g3d_shader_set_vec2(ts, "uHalfSize", (float)hw, (float)hh);
            g3d_shader_set_float(ts, "uFogDist", g_vf.dist);
            g3d_shader_set_int(ts, "uValid", g_vf.have_prev);
            rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
            fog_src = g_vf.hist[dst]; g_vf.cur = dst; g_vf.have_prev = 1;
        }
    } else g_vf.have_prev = 0;
    g_vf.prev_vp = vp_now;

    /* The upscale reads the scene's depth, so it goes to a target of its own (as the clouds'), and then over the
       HDR: dst*T + light */
    static G3DShaderProgram *plain = NULL;
    static rhi_target *full; static uint32_t full_w, full_h;
    if (!plain) plain = g3d_shader_create(post_vert, cloud_plain_frag);
    if (!full || full_w != fw || full_h != fh) {
        rhi_target_destroy(full);
        rhi_target_desc td = {0};
        td.width = fw; td.height = fh; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        full = rhi_target_create(&td); full_w = fw; full_h = fh;
    }
    rhi_target_bind(full);
    rhi_viewport(0, 0, (int)fw, (int)fh);
    rhi_set_blend(RHI_BLEND_NONE);
    G3DShaderProgram *csh = g_vf.csh;
    g3d_shader_use(csh);
    rhi_texture_bind(rhi_target_color(fog_src), 0); g3d_shader_set_int(csh, "uFogTex", 0);
    rhi_texture_bind(rhi_target_depth(g_renderer.hdr_rt), 1); g3d_shader_set_int(csh, "uDepth", 1);
    g3d_shader_set_vec2(csh, "uFullSize", (float)fw, (float)fh);
    g3d_shader_set_vec2(csh, "uHalfSize", (float)hw, (float)hh);
    {   float m10 = proj.m[10], m14 = proj.m[14];
        if (proj.m[11] != 0.0f) g3d_shader_set_vec2(csh, "uZ", m14, m10);   /* z = m14 / (ndc + m10) */
        else g3d_shader_set_vec2(csh, "uZ", 1.0f, 1e6f);                  /* orthographic: no depth weight */
    }
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_target_bind(g_renderer.hdr_rt);
    rhi_viewport(0, 0, (int)fw, (int)fh);
    rhi_set_blend(RHI_BLEND_ONE_SRCALPHA);
    g3d_shader_use(plain);
    rhi_texture_bind(rhi_target_color(full), 0); g3d_shader_set_int(plain, "uClouds", 0);
    rhi_draw(g_renderer.post_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_set_blend(RHI_BLEND_NONE);
    glActiveTexture(GL_TEXTURE0); rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    rhi_set_depth_test(1);
}
#else
void g3d_renderer_underwater_pass(void) {}
void g3d_renderer_resolve_hdr(void) {}
void g3d_renderer_volfog_pass(void) {}
void g3d_renderer_aerial_pass(void) {}
static int volfog_wants_shadow(void) { return 0; }
void g3d_renderer_set_volumetric_fog(int on, float density, float height, float falloff, float aniso) { (void)on; (void)density; (void)height; (void)falloff; (void)aniso; }
void g3d_renderer_set_volumetric_fog_distance(float dist) { (void)dist; }
void g3d_renderer_set_volumetric_quality(int fog_steps, int cloud_steps) { (void)fog_steps; (void)cloud_steps; }
void g3d_renderer_set_volumetric_fog_noise(float amount, float size, float wind_x, float wind_z) { (void)amount; (void)size; (void)wind_x; (void)wind_z; }
void g3d_renderer_set_volumetric_fog_light(float sun, float lights, float ambient) { (void)sun; (void)lights; (void)ambient; }
void g3d_renderer_ssao_pass(void) {}
void g3d_renderer_set_contact_shadows(int on, float length) { (void)on; (void)length; }
void g3d_renderer_cloud_pass(void) {}
void g3d_renderer_cloud_shadow_pass(void) {}
static void cloud_shadow_bind(G3DShaderProgram *sh) { (void)sh; }
void g3d_renderer_rt_refl_pass(void) {}
void g3d_renderer_ssr_pass(void) {}
void g3d_renderer_set_ssr(int on, float max_dist, float max_rough) { (void)on; (void)max_dist; (void)max_rough; }
int g3d_renderer_ssr_active(void) { return 0; }
static void rt_refl_composite_pending(void) {}
#endif

void g3d_renderer_set_hdr(int enabled) { g_renderer.hdr_active = enabled ? 1 : 0; }
void g3d_renderer_set_exposure(float e) { g_renderer.exposure = e > 0.0f ? e : 0.0f; }
void g3d_renderer_set_bloom(int enabled, float amount, float threshold) {
    g_renderer.bloom_enabled = enabled ? 1 : 0;
    if (amount >= 0.0f) g_renderer.bloom_amount = amount;
    if (threshold >= 0.0f) g_renderer.bloom_threshold = threshold;
}
void g3d_renderer_set_tonemap(int mode) { g_renderer.tonemap_mode = mode; }
void g3d_renderer_set_ssao(int enabled, float radius, float strength) {
    g_renderer.ssao_enabled = enabled ? 1 : 0;
    if (radius > 0.0f) g_renderer.ssao_radius = radius;
    if (strength > 0.0f) g_renderer.ssao_power = strength;
}

uint32_t g3d_renderer_shadow_texture(void) { return g_renderer.shadow_texture; }
Mat4 g3d_renderer_light_space(void) { return g_renderer.light_space_matrix; }
Mat4 g3d_renderer_light_space2(void) { return g_renderer.light_space_matrix2; }
int g3d_renderer_shadows_on(void) { return g_renderer.shadow_enabled; }

/* Render the scene mirrored across the plane (P, N) into the reflection
   texture, clipping away geometry behind the plane, for water/mirrors. */
void g3d_renderer_reflection_pass_plane(float px, float py, float pz,
                                        float nx, float ny, float nz,
                                        unsigned int fbo, int w, int h) {
    if (!g_renderer.initialized || !g_renderer.active_camera)
        return;
#ifndef VITA
    G3DCamera *camera = g_renderer.active_camera;
    g3d_camera_update(camera);

    /* Normalize the plane normal and compute d = -N.P */
    float nl = sqrtf(nx*nx + ny*ny + nz*nz);
    if (nl < 1e-6f) nl = 1.0f;
    nx /= nl; ny /= nl; nz /= nl;
    float d = -(nx*px + ny*py + nz*pz);

    /* Reflection matrix R = I - 2 N Nt (linear) + (-2 d N) (translation),
       column-major. */
    Mat4 Rm = mat4_identity();
    Rm.m[0]  = 1.0f - 2.0f*nx*nx; Rm.m[1]  = -2.0f*nx*ny;     Rm.m[2]  = -2.0f*nx*nz;
    Rm.m[4]  = -2.0f*nx*ny;       Rm.m[5]  = 1.0f - 2.0f*ny*ny;Rm.m[6]  = -2.0f*ny*nz;
    Rm.m[8]  = -2.0f*nx*nz;       Rm.m[9]  = -2.0f*ny*nz;      Rm.m[10] = 1.0f - 2.0f*nz*nz;
    Rm.m[12] = -2.0f*d*nx;        Rm.m[13] = -2.0f*d*ny;       Rm.m[14] = -2.0f*d*nz;

    Mat4 V = g3d_camera_get_view(camera);
    g_renderer.reflection_view = mat4_multiply(V, Rm);

    g_renderer.clip_plane[0] = nx; g_renderer.clip_plane[1] = ny;
    g_renderer.clip_plane[2] = nz; g_renderer.clip_plane[3] = d;

    rhi_gl_target_bind_raw((uint32_t)(fbo));
    rhi_viewport(0, 0, w, h);
    rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_set_color_write(1);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);
    rhi_clear(RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0.62f, 0.74f, 0.90f, 1.0f);
    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);

    g_renderer.use_reflection_view = 1;
    g_renderer.clip_enabled = 1;

    int entity_count = 0;
    int *entities = g3d_scene_impl_get_entities(&entity_count);
    for (int i = 0; i < entity_count; i++) {
        G3DEntity *e = g3d_entity_impl_get(entities[i]);
        if (!e || !e->active || !e->mesh)
            continue;
        G3DMaterial *material =
            (e->material_id >= 0) ? g3d_material_impl_get(e->material_id) : NULL;
        Mat4 world = g3d_entity_impl_get_world_matrix(entities[i]);
        g3d_renderer_render_mesh(e->mesh, material, world, mat4_identity());
    }

    g_renderer.use_reflection_view = 0;
    g_renderer.clip_enabled = 0;
#endif
}

/* Draw the scene's entities, filtered by transparency (want_transparent: 0 =
   opaque only, 1 = transparent only). Shared by the opaque forward pass and the
   later transparent pass (which runs AFTER the sky so blended objects aren't
   overwritten by the sky where there's no opaque geometry behind them). */
static float g_detail_cull_px = 0.0f;
void g3d_renderer_set_detail_cull(float px) { g_detail_cull_px = px > 0.0f ? px : 0.0f; }

/* ---- camera culling on the job threads (see g3d_renderer_render): frustum and size on screen of every prepared box,
   for the camera of the frame. draw_scene_entities reads the answer while that camera and its planes are the same. ---- */
static struct { G3DCamera *cam; float planes[6][4]; Vec3 pos; float fov, detail; int *ids; } g_pc;
static int detail_culled(G3DCamera *camera, Vec3 wmin, Vec3 wmax) {
    if (!(g_detail_cull_px > 0.0f && camera->fov > 1.0f)) return 0;
    float ex = wmax.x - wmin.x, ey = wmax.y - wmin.y, ez = wmax.z - wmin.z;
    float r = 0.5f * sqrtf(ex*ex + ey*ey + ez*ez);
    float cx = 0.5f * (wmin.x + wmax.x) - camera->position.x, cy = 0.5f * (wmin.y + wmax.y) - camera->position.y,
          cz = 0.5f * (wmin.z + wmax.z) - camera->position.z;
    float d = sqrtf(cx*cx + cy*cy + cz*cz) - r;
    return d > 1.0f && r * 540.0f < g_detail_cull_px * d * tanf(camera->fov * 0.5f * 0.01745329f);
}
static void prep_cull(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) {
        G3DEntity *en = g3d_entity_impl_get(g_pc.ids[i]);
        if (!en || !en->mesh || en->box_stamp != g3d_entity_world_stamp) continue;
        Vec3 lo = vec3_make(en->wbox[0], en->wbox[1], en->wbox[2]), hi = vec3_make(en->wbox[3], en->wbox[4], en->wbox[5]);
        en->cull_out = !g3d_camera_frustum_contains_aabb(g_pc.cam, lo, hi) || detail_culled(g_pc.cam, lo, hi);
        en->cull_stamp = g3d_entity_world_stamp;
    }
}
static void renderer_prepare_cull(void) {
    G3DCamera *cam = g_renderer.active_camera;
    g_pc.cam = NULL;
    if (!cam || !g_renderer.frustum_culling_enabled) return;
    g3d_camera_update_frustum(cam);   /* here: the threads only read the planes */
    int n = 0;
    g_pc.ids = g3d_scene_impl_get_entities(&n);
    if (!g_pc.ids || n <= 0) return;
    g_pc.cam = cam; memcpy(g_pc.planes, cam->frustum_planes, sizeof g_pc.planes);
    g_pc.pos = cam->position; g_pc.fov = cam->fov; g_pc.detail = g_detail_cull_px;
    g3d_jobs_parallel_for(n, 256, prep_cull, NULL);
}
static int prepared_cull_valid(G3DCamera *camera) {
    return camera && camera == g_pc.cam && camera->frustum_valid && !memcmp(camera->frustum_planes, g_pc.planes, sizeof g_pc.planes)
        && camera->position.x == g_pc.pos.x && camera->position.y == g_pc.pos.y && camera->position.z == g_pc.pos.z
        && camera->fov == g_pc.fov && g_detail_cull_px == g_pc.detail;
}

/* 1 while the opaque entities of the main camera are drawn with this frame's software occlusion (libmod_3d_softocc.c) */
static int g_soft_now;
static void draw_scene_entities(G3DCamera *camera, int *entities, int entity_count,
                                int want_transparent) {
    int pc_ok = g3d_entity_world_stamp && prepared_cull_valid(camera);
    for (int i = 0; i < entity_count; i++) {
        int entity_id = entities[i];
        G3DEntity *entity = g3d_entity_impl_get(entity_id);

        if (!entity || !entity->active)
            continue;

        /* Route to the matching pass and carry the opacity/tint to the shader.
           Special blend modes (add/multiply/subtract) always need the blend pass. */
        float mesh_alpha = (entity->mesh && ((G3DMesh *)entity->mesh)->blend_alpha > 0.0f) ? ((G3DMesh *)entity->mesh)->blend_alpha : 1.0f;
        int is_transparent = (entity->opacity * mesh_alpha < 0.996f) || blend_is_special(entity->blend_mode);
        if (is_transparent != want_transparent) continue;
        g_draw_opacity = entity->opacity * mesh_alpha;
        g_draw_snow = entity->snow_set ? entity->snow_mul : 1.0f;
        g_draw_tint[0] = entity->tint[0];
        g_draw_tint[1] = entity->tint[1];
        g_draw_tint[2] = entity->tint[2];
#ifndef VITA
        if (want_transparent) apply_entity_blend(entity);
#endif

        /* Get entity's world matrix */
        Mat4 world_matrix = g3d_entity_impl_get_world_matrix(entity_id);
        float lodd = g3d_instances_get_lod_distance();

        /* Model far-LOD root: when the whole model is far, draw ONE merged +
           decimated mesh instead of all its submesh children. */
        if (entity->lod_mesh && lodd > 0.0f) {
            float ex = world_matrix.m[12] - camera->position.x;
            float ey = world_matrix.m[13] - camera->position.y;
            float ez = world_matrix.m[14] - camera->position.z;
            entity->lod_far = (ex*ex + ey*ey + ez*ez > lodd * lodd) ? 1 : 0;
            if (entity->lod_far) {
                G3DMaterial *lmat = (entity->lod_material >= 0) ? g3d_material_impl_get(entity->lod_material) : NULL;
                g3d_renderer_render_mesh(entity->lod_mesh, lmat, world_matrix, mat4_identity());
                continue;
            }
        }

        /* Skip entities without a mesh assigned (e.g. a near model root) */
        if (!entity->mesh)
            continue;

        /* Child of a model root that is drawing its merged far-LOD -> skip. */
        if (entity->parent_id >= 0) {
            G3DEntity *par = g3d_entity_impl_get(entity->parent_id);
            if (par && par->lod_far)
                continue;
        }

#ifdef __vita__
        if (((G3DMesh *)entity->mesh)->sector) {       /* map chunk (no rotation): the distance first, which also decides whether it is loaded */
            G3DMesh *sm = (G3DMesh *)entity->mesh;
            const float *w = world_matrix.m;
            float c[3] = { camera->position.x - w[12], camera->position.y - w[13], camera->position.z - w[14] }, d2 = 0.0f;
            for (int k = 0; k < 3; k++) {
                float f = c[k] < sm->aabb_min[k] ? sm->aabb_min[k] - c[k] : (c[k] > sm->aabb_max[k] ? c[k] - sm->aabb_max[k] : 0.0f);
                d2 += f * f;
            }
            float lejos = (g_renderer.fog_enabled ? g_renderer.fog_end : 300.0f) + 30.0f;
            if (d2 > lejos * lejos) continue;
            extern int g3d_vita_sector_pedir(G3DMesh *m, int al_lado);
            if (!g3d_vita_sector_pedir(sm, d2 < 60.0f * 60.0f)) continue;
        }
#endif

        /* Frustum culling: transform the mesh AABB's 8 corners to world space,
           build a world AABB and test it against the camera frustum. */
        if (g_renderer.frustum_culling_enabled && pc_ok && entity->cull_stamp == g3d_entity_world_stamp
            && entity->box_stamp == g3d_entity_world_stamp) {   /* already answered on the job threads */
            if (entity->cull_out) { g_renderer.entities_culled++; continue; }
        } else if (g_renderer.frustum_culling_enabled) {
            G3DMesh *cm = (G3DMesh *)entity->mesh;
            Vec3 wmin, wmax;
            int first = 1, esquinas = 8;
#ifdef __vita__
            {   /* without rotation or scale (the map tiles: thousands) the box is the mesh's, translated */
                const float *w = world_matrix.m;
                if (w[0] == 1.0f && w[5] == 1.0f && w[10] == 1.0f && w[1] == 0.0f && w[2] == 0.0f && w[4] == 0.0f && w[6] == 0.0f && w[8] == 0.0f && w[9] == 0.0f) {
                    wmin = vec3_make(cm->aabb_min[0] + w[12], cm->aabb_min[1] + w[13], cm->aabb_min[2] + w[14]);
                    wmax = vec3_make(cm->aabb_max[0] + w[12], cm->aabb_max[1] + w[13], cm->aabb_max[2] + w[14]);
                    esquinas = 0;
                }
            }
#endif
            if (esquinas && entity->box_stamp && entity->box_stamp == g3d_entity_world_stamp) {   /* prepared this frame */
                wmin = vec3_make(entity->wbox[0], entity->wbox[1], entity->wbox[2]);
                wmax = vec3_make(entity->wbox[3], entity->wbox[4], entity->wbox[5]);
                esquinas = 0;
            }
            for (int c = 0; c < esquinas; c++) {
                Vec3 corner = vec3_make(
                    (c & 1) ? cm->aabb_max[0] : cm->aabb_min[0],
                    (c & 2) ? cm->aabb_max[1] : cm->aabb_min[1],
                    (c & 4) ? cm->aabb_max[2] : cm->aabb_min[2]);
                Vec3 w = mat4_transform_point(world_matrix, corner);
                if (first) { wmin = w; wmax = w; first = 0; }
                else {
                    if (w.x < wmin.x) wmin.x = w.x; if (w.x > wmax.x) wmax.x = w.x;
                    if (w.y < wmin.y) wmin.y = w.y; if (w.y > wmax.y) wmax.y = w.y;
                    if (w.z < wmin.z) wmin.z = w.z; if (w.z > wmax.z) wmax.z = w.z;
                }
            }
            if (!g3d_camera_frustum_contains_aabb(camera, wmin, wmax)) {
                g_renderer.entities_culled++;
                continue;
            }
            /* Culling by size on screen (g3d_set_detail_cull): what covers less than N pixels from afar (measured on a
               1080-line screen) is not submitted. Removes thousands of draws of distant details on modest GPUs. */
            if (detail_culled(camera, wmin, wmax)) {
                g_renderer.entities_culled++;
                continue;
            }
#ifdef __vita__
            /* Draw distance: if the closest point of the box is already beyond the end of the fog, the mesh would come out
               entirely in the fog color: not submitted. Whoever wants to see less far brings the fog closer. */
            if (g_renderer.fog_enabled) {
                Vec3 p = camera->position;
                float dx = p.x < wmin.x ? wmin.x - p.x : (p.x > wmax.x ? p.x - wmax.x : 0.0f);
                float dy = p.y < wmin.y ? wmin.y - p.y : (p.y > wmax.y ? p.y - wmax.y : 0.0f);
                float dz = p.z < wmin.z ? wmin.z - p.z : (p.z > wmax.z ? p.z - wmax.z : 0.0f);
                /* and small objects disappear earlier (some "popping" is noticeable, in exchange for far fewer draws):
                   up to 1.5 m radius at 45 m, up to 4 m at 80 m, up to 9 m at 130 m; big ones, up to the end of the fog */
                float ex = wmax.x - wmin.x, ey = wmax.y - wmin.y, ez = wmax.z - wmin.z;
                float r2 = 0.25f * (ex*ex + ey*ey + ez*ez), tope = g_renderer.fog_end;
                if (r2 < 1.5f * 1.5f)      { if (tope > 45.0f)  tope = 45.0f; }
                else if (r2 < 4.0f * 4.0f) { if (tope > 80.0f)  tope = 80.0f; }
                else if (r2 < 9.0f * 9.0f) { if (tope > 130.0f) tope = 130.0f; }
                if (dx*dx + dy*dy + dz*dz > tope * tope) {
                    g_renderer.entities_culled++;
                    continue;
                }
            }
#endif
        }

        /* Hidden behind other geometry last frame (see libmod_3d_occlusion.c). Not for screens: they sit just in front of
           the model's own panel, which would show through for the frames the answer lags behind. */
        G3DMaterial *occ_m = entity->material_id >= 0 ? g3d_material_impl_get(entity->material_id) : NULL;
        if (!(occ_m && occ_m->screen) && (g_soft_now ? !entity->occ_visible : !g3d_occlusion_visible(entity))) {
            g_renderer.entities_culled++;
            continue;
        }

        /* Get material (if any) */
        G3DMaterial *material = NULL;
        if (entity->material_id >= 0) {
            material = g3d_material_impl_get(entity->material_id);
        }

        /* Node-animated submesh: its vertices are in the glTF node's LOCAL space,
           so fold the node's animated world transform (+ the model's recenter
           offset) into the model matrix. Keep the full mesh (no LOD swap) so the
           moving part stays crisp. */
        G3DMesh *emesh = (G3DMesh *)entity->mesh;
        Mat4 draw_matrix = world_matrix;
        int node_animated = 0;
        if (emesh && emesh->anim_node >= 0 && entity->anim_model) {
            G3DModel *am = (G3DModel *)entity->anim_model;
            if (am->node_global && emesh->anim_node < am->node_count) {
                Mat4 offm = mat4_translate(am->skin_offset[0], am->skin_offset[1],
                                           am->skin_offset[2]);
                Mat4 nodem = mat4_multiply(offm, am->node_global[emesh->anim_node]);
                draw_matrix = mat4_multiply(world_matrix, nodem);
                node_animated = 1;
            }
        }

        /* Automatic LOD: far entities render their auto-generated low-poly mesh.
           Same global g3d_set_lod distance as instanced objects; no game code. */
        void *drawmesh = entity->mesh;
        if (!node_animated && lodd > 0.0f && !entity->lod_exempt) {
            /* The distance is to the BOX of the mesh, not to the entity origin: a big chunk (a track, a map) has its origin far
               from almost all of its geometry, and measuring to the origin gave it the simplified version (hulls of huge
               triangles) even with the camera right next to it. The distance to the center minus the radius is used. */
            const G3DMesh *em = (const G3DMesh *)entity->mesh;
            float lcx = 0.0f, lcy = 0.0f, lcz = 0.0f, rad = 0.0f;
            if (em) {
                lcx = (em->aabb_min[0] + em->aabb_max[0]) * 0.5f; lcy = (em->aabb_min[1] + em->aabb_max[1]) * 0.5f; lcz = (em->aabb_min[2] + em->aabb_max[2]) * 0.5f;
                float hx = (em->aabb_max[0] - em->aabb_min[0]) * 0.5f, hy = (em->aabb_max[1] - em->aabb_min[1]) * 0.5f, hz = (em->aabb_max[2] - em->aabb_min[2]) * 0.5f;
                float sx = sqrtf(world_matrix.m[0]*world_matrix.m[0] + world_matrix.m[1]*world_matrix.m[1] + world_matrix.m[2]*world_matrix.m[2]);
                float sy = sqrtf(world_matrix.m[4]*world_matrix.m[4] + world_matrix.m[5]*world_matrix.m[5] + world_matrix.m[6]*world_matrix.m[6]);
                float sz = sqrtf(world_matrix.m[8]*world_matrix.m[8] + world_matrix.m[9]*world_matrix.m[9] + world_matrix.m[10]*world_matrix.m[10]);
                float sm = sx > sy ? sx : sy; if (sz > sm) sm = sz;
                rad = sqrtf(hx*hx + hy*hy + hz*hz) * sm;
            }
            float wcx = world_matrix.m[0]*lcx + world_matrix.m[4]*lcy + world_matrix.m[8]*lcz  + world_matrix.m[12];
            float wcy = world_matrix.m[1]*lcx + world_matrix.m[5]*lcy + world_matrix.m[9]*lcz  + world_matrix.m[13];
            float wcz = world_matrix.m[2]*lcx + world_matrix.m[6]*lcy + world_matrix.m[10]*lcz + world_matrix.m[14];
            float ex = wcx - camera->position.x;
            float ey = wcy - camera->position.y;
            float ez = wcz - camera->position.z;
            float dist = sqrtf(ex*ex + ey*ey + ez*ez) - rad;
            /* BIG meshes (a track or map chunk) are never simplified: the low-poly version (12-cell grid) turns them into hulls
               of huge triangles and, for their size, the saving is small. */
            if (dist > lodd && rad <= lodd * 0.25f && !em->sector && !em->skin_gpu && !em->lm_uv)
                drawmesh = g3d_mesh_lod((G3DMesh *)entity->mesh);
        }

        /* TAA: records the matrix (and the bones) of opaque things, for the motion vector of whatever moves */
        if (!want_transparent && g3d_taa_motion_on())
            g3d_taa_motion_note(entity_id, drawmesh, draw_matrix, skin_motion_model((G3DMesh *)drawmesh));
        /* Render the entity's mesh (render_mesh recomputes the normal matrix
           from the model matrix internally) */
        g3d_renderer_render_mesh(drawmesh, material, draw_matrix,
                                 mat4_identity());
    }
}

static void g3d_renderer_bind_scene_target(void) {
#ifndef VITA
    rhi_gl_target_bind_raw((uint32_t)(g_renderer.framebuffer));
    if (g_renderer.framebuffer == g_renderer.target_fbo)
        rhi_viewport(g_renderer.vp_x, g_renderer.vp_y, g_renderer.vp_w, g_renderer.vp_h);
    else
        /* The internal buffer is at RENDER size, not display size. Using the
           display size here draws the scene as if the screen were bigger and
           only the corner that fits gets kept - the frame comes out cropped and
           looks zoomed in, off-centre. */
        rhi_viewport(0, 0, g_renderer.render_width, g_renderer.render_height);
    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
#endif
}

void g3d_renderer_forward_pass(void) {
    if (!g_renderer.initialized || !g_renderer.active_camera)
        return;

    G3DCamera *camera = g_renderer.active_camera;
    g3d_camera_update(camera);
    {   static int nof = -1; if (nof < 0) nof = getenv("G3D_NOFRUSTUM") != NULL;   /* tests: no view frustum culling */
        if (nof) g_renderer.frustum_culling_enabled = 0; }
    if (g_renderer.frustum_culling_enabled)
        g3d_camera_update_frustum(camera);

    g3d_renderer_bind_scene_target();

    int entity_count = 0;
    int *entities = g3d_scene_impl_get_entities(&entity_count);
    if (!entities || entity_count == 0)
        return;

    /* Where there are no occlusion queries (Vulkan), the entities hidden behind the big occluders of this very frame
       (terrain, buildings, rocks) are found on the CPU. G3D_SOFTOCC=1 forces it (GL too), 0 turns it off. */
    {   static int so_env = -2;
        if (so_env == -2) { const char *e = getenv("G3D_SOFTOCC"); so_env = e ? atoi(e) : -1; }
        int want = so_env >= 0 ? so_env : (rhi_backend_current() == RHI_BACKEND_VULKAN);
        g_soft_now = want && g3d_occlusion_enabled() && g3d_softocc_frame(camera, entities, entity_count);
    }
    /* Opaque only. Transparent entities are drawn later (after the sky) so the
       sky doesn't repaint them where there's no opaque geometry behind. */
    draw_scene_entities(camera, entities, entity_count, 0);
    g_soft_now = 0;
    g_draw_opacity = 1.0f; g_draw_snow = 1.0f;
    g_draw_tint[0] = g_draw_tint[1] = g_draw_tint[2] = 1.0f;
}

void g3d_renderer_transparent_pass(void) {
    if (!g_renderer.initialized || !g_renderer.active_camera)
        return;
    G3DCamera *camera = g_renderer.active_camera;

    int entity_count = 0;
    int *entities = g3d_scene_impl_get_entities(&entity_count);
    if (!entities || entity_count == 0)
        return;

    g3d_renderer_bind_scene_target();
#ifndef VITA
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_write(0);   /* blended: test depth, don't write it */
#endif

    draw_scene_entities(camera, entities, entity_count, 1);

#ifndef VITA
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
#endif
    g_draw_opacity = 1.0f; g_draw_snow = 1.0f;
    g_draw_tint[0] = g_draw_tint[1] = g_draw_tint[2] = 1.0f;
}

void g3d_renderer_end_frame(void) {
    if (!g_renderer.initialized)
        return;

#ifndef VITA
    /* Stats: one printf PER FRAME costs time and also floods the editor log.
       The counters are now read from the script (g3d_draw_calls etc.), which is
       where they are useful. The trace can be brought back with G3D_DEBUG_STATS=1. */
    { static int trazar = -1;
      if (trazar < 0) trazar = getenv("G3D_DEBUG_STATS") ? 1 : 0;
      if (trazar)
          printf("G3D: Draw calls: %u, Triangles: %u, Culled: %u\n",
                 g_renderer.draw_calls, g_renderer.triangles_rendered,
                 g_renderer.entities_culled); }

    /* Disable depth testing */
    rhi_set_depth_test(0);
#endif
}

/* Is any of the live height-field water inside the camera's view? The water pass, the scene/depth
   capture it needs (a 1080p copy the PS5 driver does on the CPU) and the surface draw cost ~7-10 ms a
   frame even when the lake is behind the camera. The wet cells are grouped in 16x16-cell blocks, each with
   its own box (one box for a whole lake + river is nearly always partly in view); the blocks are rebuilt a
   few times a second (the field moves slowly). A sea reaches the horizon and is always "in view". */
#define WV_BLOCK 16
#define WV_MAX   256
static int g_wv_in = 0, g_wv_out = 0, g_wv_n = 0; static float g_wv_boxes[WV_MAX][6];
static int g3d_waterfield_in_view(G3DCamera *cam) {
    static unsigned int last_ms = 0;
    if (!g3d_waterfield_active()) return 0;
    if (g3d_waterfield_get_sea_level() > G3D_NO_WATER_TEST) return 1;
    if (g3d_dev_cfg("nowatercull", 0)) return 1;
    unsigned int now = SDL_GetTicks();
    if (!last_ms || now - last_ms > 400) {
        last_ms = now;
        g_wv_n = 0;
        int S = g3d_waterfield_side(), grid = S - 1;
        float ws = g3d_waterfield_world_size(), cell = ws / (float)grid;
        const float *dep = g3d_waterfield_depth_array(), *ter = g3d_waterfield_terrain_array();
        int ci0, cj0, ci1, cj1;
        if (g3d_waterfield_wet_bounds(&ci0, &cj0, &ci1, &cj1)) {
            for (int bj = cj0 / WV_BLOCK; bj <= cj1 / WV_BLOCK; bj++)
                for (int bi = ci0 / WV_BLOCK; bi <= ci1 / WV_BLOCK; bi++) {
                    int i0 = bi * WV_BLOCK, j0 = bj * WV_BLOCK;
                    int i1 = i0 + WV_BLOCK - 1, j1 = j0 + WV_BLOCK - 1;
                    if (i1 > grid) i1 = grid;
                    if (j1 > grid) j1 = grid;
                    int wi0 = 1 << 30, wi1 = -1, wj0 = 1 << 30, wj1 = -1;
                    float y0 = 1e30f, y1 = -1e30f;
                    for (int j = j0; j <= j1; j++)
                        for (int i = i0; i <= i1; i++) {
                            int c = j * S + i;
                            if (dep[c] <= 0.004f) continue;
                            if (i < wi0) wi0 = i;  if (i > wi1) wi1 = i;
                            if (j < wj0) wj0 = j;  if (j > wj1) wj1 = j;
                            if (ter[c] < y0) y0 = ter[c];
                            if (ter[c] + dep[c] > y1) y1 = ter[c] + dep[c];
                        }
                    if (wi1 < 0 || g_wv_n >= WV_MAX) continue;
                    float *bx = g_wv_boxes[g_wv_n++];
                    bx[0] = ((float)wi0 / (float)grid - 0.5f) * ws - cell - 3;  bx[3] = ((float)wi1 / (float)grid - 0.5f) * ws + cell + 3;
                    bx[2] = ((float)wj0 / (float)grid - 0.5f) * ws - cell - 3;  bx[5] = ((float)wj1 / (float)grid - 0.5f) * ws + cell + 3;   /* +3: waves, foam */
                    bx[1] = y0 - 3; bx[4] = y1 + 3;
                }
        }
    }
    if (g_wv_n == 0) { g_wv_out++; return 0; }
    if (!cam) { g_wv_in++; return 1; }
    for (int k = 0; k < g_wv_n; k++) {
        const float *bx = g_wv_boxes[k];
        if (g3d_camera_frustum_contains_aabb(cam, vec3_make(bx[0], bx[1], bx[2]), vec3_make(bx[3], bx[4], bx[5]))) { g_wv_in++; return 1; }
    }
    g_wv_out++;
    return 0;
}

/* Cheap per-pass CPU timing: G3D_STG(name) charges the time since the previous
   mark to `name`; the table is printed once every 120 frames (one printf, no GL
   calls). Compile with -DG3D_STAGE_TRACE for the old glGetError-per-pass trace. */
#include <time.h>
static int g_stg_frame = 0;
#ifdef G3D_STAGE_TRACE
void g3d_prof_mark_pub(const char *name) { (void)name; }
#define G3D_STG(n) do { if (g_stg_frame < 3) { GLenum e_ = glGetError(); printf("G3D: STAGE f%d %s glerr=0x%x\n", g_stg_frame, n, (unsigned)e_); } } while (0)
#else
#define G3D_STG_MAX 40
#ifdef G3D_HAVE_VULKAN
#define G3D_STG_GPU(n) do { if (rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_gpu_mark(n); } while (0)
#else
#define G3D_STG_GPU(n) do { } while (0)
#endif
static const char *g_stg_name[G3D_STG_MAX]; static double g_stg_acc[G3D_STG_MAX]; static int g_stg_n = 0;
static double g_stg_fr[G3D_STG_MAX];   /* this frame's (G3D_HITCH) */
static double g_stg_last = 0, g_stg_t0 = 0;
static double g_stg_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6; }
static int g_stg_fin = -1;
#define G3D_STG(n) do { static int idx_ = -1; \
    if (g_stg_fin < 0) g_stg_fin = g3d_dev_cfg("gpufinish", 0); \
    if (g_stg_fin) glFinish(); \
    if (g_stg_frame < 4 && g3d_dev_cfg("glerr", 0)) { GLenum e_ = glGetError(); printf("G3D: STAGE f%d %s glerr=0x%x\n", g_stg_frame, n, (unsigned)e_); } \
    double t_ = g_stg_now(); \
    if (idx_ < 0 && g_stg_n < G3D_STG_MAX) { idx_ = g_stg_n++; g_stg_name[idx_] = n; } \
    if (idx_ >= 0) { g_stg_acc[idx_] += t_ - g_stg_last; g_stg_fr[idx_] += t_ - g_stg_last; } g_stg_last = t_; G3D_STG_GPU(n); } while (0)
void g3d_prof_mark_pub(const char *name) {
    int idx = -1;
    for (int i = 0; i < g_stg_n; i++) if (g_stg_name[i] == name) { idx = i; break; }
    double t = g_stg_now();
    if (idx < 0 && g_stg_n < G3D_STG_MAX) { idx = g_stg_n++; g_stg_name[idx] = name; }
    if (idx >= 0 && g_stg_last > 0) { g_stg_acc[idx] += t - g_stg_last; g_stg_fr[idx] += t - g_stg_last; }
    g_stg_last = t;
}
/* G3D_HITCH=<ms>: each frame over that time is reported on stderr with what each part cost (the hitches the
   G3D: PERF averages hide). */
static double g_hitch_gpu[4]; static int g_hitch_ngpu;   /* (G3D_HITCH, Vulkan) GPU time of the last frames read back (they arrive 2-3 frames late) */
#ifdef G3D_HAVE_VULKAN
static void hitch_gpu_cb(int n, const char *const *labels, const double *ms, double total) {
    (void)n; (void)labels; (void)ms;
    memmove(g_hitch_gpu, g_hitch_gpu + 1, sizeof(double) * 3); g_hitch_gpu[3] = total; g_hitch_ngpu++;
}
#endif
static void g_stg_hitch(void) {
    int cr_n = 0; double cr_ms = 0.0;           /* programs and pipelines created in the frame (Vulkan) */
#ifdef G3D_HAVE_VULKAN
    if (rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_creation_stats(&cr_n, &cr_ms);
#endif
    g3d_bench_frame(g_stg_n, g_stg_name, g_stg_fr, "OUTSIDE_3d(script+2d+present)", g3d_renderer_get_draw_calls(),
                    g3d_renderer_get_triangle_count(), (int)g_renderer.render_width, (int)g_renderer.render_height, cr_n, cr_ms);
    static double umbral = -1.0;
    if (umbral < 0.0) {
        const char *e = getenv("G3D_HITCH"); umbral = e ? atof(e) : 0.0;
#ifdef G3D_HAVE_VULKAN
        if (umbral > 0.0 && !g3d_bench_active() && rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_set_pass_callback(hitch_gpu_cb);
#endif
    }
    if (umbral > 0.0) {
        double tot = 0.0; for (int i = 0; i < g_stg_n; i++) tot += g_stg_fr[i];
        if (tot > umbral) {
            fprintf(stderr, "G3D-HITCH f%d %.1f ms:", g_stg_frame, tot);
            for (int i = 0; i < g_stg_n; i++) if (g_stg_fr[i] >= 1.0) fprintf(stderr, " %s=%.1f", g_stg_name[i], g_stg_fr[i]);
            if (cr_n) fprintf(stderr, " | created %d programs/pipelines in %.1f ms", cr_n, cr_ms);
            if (g_hitch_ngpu >= 4) fprintf(stderr, " | gpu of the last frames read: %.1f %.1f %.1f %.1f", g_hitch_gpu[0], g_hitch_gpu[1], g_hitch_gpu[2], g_hitch_gpu[3]);
            fprintf(stderr, "\n");
        }
    }
    for (int i = 0; i < g_stg_n; i++) g_stg_fr[i] = 0.0;
}
static void g_stg_report(void) {
    double now = g_stg_now(), el = now - g_stg_t0;
    if (!g3d_log_on(G3D_LOG_DEBUG)) {           /* the PERF line is a debug trace: G3D_LOG=debug */
        for (int i = 0; i < g_stg_n; i++) g_stg_acc[i] = 0;
        g_wv_in = g_wv_out = 0; g_stg_t0 = now;
        return;
    }
    printf("G3D: PERF %.1f fps (%.1f ms/frame) |", 120000.0 / el, el / 120.0);
    for (int i = 0; i < g_stg_n; i++) { if (g_stg_acc[i] / 120.0 >= 0.05) printf(" %s=%.2f", g_stg_name[i], g_stg_acc[i] / 120.0); g_stg_acc[i] = 0; }
    { static unsigned int last_ = 0;
      printf(" | glGetUniformLocation/frame=%.1f cache_full_misses=%u", (rhi_uloc_gl_calls - last_) / 120.0, rhi_uloc_full); last_ = rhi_uloc_gl_calls; }
    printf(" | water in_view=%d culled=%d blocks=%d", g_wv_in, g_wv_out, g_wv_n); g_wv_in = g_wv_out = 0;
    printf("\n"); g_stg_t0 = now;
}
#endif
static float g_wsim_dt;
/* Debug lines (G3D_DEBUG_LINE): the list stays until it is cleared and is drawn over the finished scene, full where
   the line is in sight and faint where something hides it. */
#define DBG_LINE_MAX 20000
static float *g_line_data;
static int g_line_verts, g_line_dirty, g_line_fail;
static G3DShaderProgram *g_line_sh[2];
static rhi_geometry *g_line_geo;
static rhi_buffer *g_line_vb;

int g3d_debug_line(float x0, float y0, float z0, float x1, float y1, float z1, int r, int g, int b) {
    if (!g_line_data) {
        g_line_data = (float *)calloc((size_t)DBG_LINE_MAX * 2 * 7, sizeof(float));
        if (!g_line_data) return 0;
    }
    if (g_line_verts >= DBG_LINE_MAX * 2) return 0;
    float *v = &g_line_data[g_line_verts * 7];
    v[0] = x0; v[1] = y0; v[2] = z0;
    v[7] = x1; v[8] = y1; v[9] = z1;
    v[3] = v[10] = r / 255.0f; v[4] = v[11] = g / 255.0f; v[5] = v[12] = b / 255.0f; v[6] = v[13] = 1.0f;
    g_line_verts += 2;
    g_line_dirty = 1;
    return 1;
}

void g3d_debug_clear(void) {
    g_line_verts = 0;
}

static void g3d_debug_lines_render(G3DCamera *camera, int flip_y) {
    static const char *vert =
        "#version 330 core\n"
        "layout(location=0) in vec3 aPos; layout(location=1) in vec4 aCol;\n"
        "uniform mat4 uVP; out vec4 vCol;\n"
        "void main(){ vCol = aCol; gl_Position = uVP * vec4(aPos, 1.0); }\n";
    static const char *frag[2] = {
        "#version 330 core\nin vec4 vCol; out vec4 F;\nvoid main(){ F = vCol; }\n",
        "#version 330 core\nin vec4 vCol; out vec4 F;\nvoid main(){ F = vec4(vCol.rgb, vCol.a * 0.3); }\n"
    };
    if (!g_line_verts || !camera || g_line_fail) return;
    if (!g_line_sh[0]) {
        g_line_sh[0] = g3d_shader_create(vert, frag[0]);
        g_line_sh[1] = g3d_shader_create(vert, frag[1]);
        if (!g_line_sh[0] || !g_line_sh[1]) { g_line_fail = 1; return; }
    }
    if (!g_line_geo) {
        int comps[2] = { 3, 4 };
        g_line_geo = rhi_geometry_create_floats(RHI_USAGE_DYNAMIC, g_line_data,
                                                (size_t)DBG_LINE_MAX * 2 * 7 * sizeof(float), 2, comps, &g_line_vb);
        if (!g_line_geo) { g_line_fail = 1; return; }
        g_line_dirty = 0;
    }
    if (g_line_dirty) {
        rhi_buffer_update(g_line_vb, 0, (size_t)g_line_verts * 7 * sizeof(float), g_line_data);
        g_line_dirty = 0;
    }
    Mat4 view = g3d_camera_get_view(camera), proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);
    rhi_state prev; rhi_get_state(&prev);
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_cull(RHI_CULL_NONE);
    rhi_set_depth_write(0);
    for (int pass = 0; pass < 2; pass++) {      /* 0: what is in sight; 1: everything, faintly */
        g3d_shader_use(g_line_sh[pass]);
        g3d_shader_set_mat4(g_line_sh[pass], "uVP", vp);
        rhi_set_depth_test(pass == 0);
        rhi_set_depth_func(RHI_DEPTH_LEQUAL);
        rhi_draw(g_line_geo, RHI_TOPO_LINES, 0, (uint32_t)g_line_verts);
    }
    rhi_geometry_unbind();
    rhi_set_depth_write(!prev.depth_write_off); rhi_set_depth_func((rhi_depth_func)prev.depth_func);
    rhi_set_depth_test(prev.depth_test);
    rhi_set_blend((rhi_blend)prev.blend); rhi_set_cull((rhi_cull)prev.cull);
}

void g3d_renderer_render(void) {
    if (g_fog_sky > 0.0f) fog_apply_sky();   /* the sky may have changed after G3D_SET_FOG */
    /* The live water steps on another thread: the step is launched right after the water is drawn (below) and runs
       through the rest of the frame, the game's logic and the next frame's shadows and scene; it is waited for before
       the water is drawn again. Launched here, at the start of the frame, it had less time than it takes on a big map,
       and the frame waited for it (~12 % of the main thread). Here only its time step is measured. */
    g_wsim_dt = 0.0f;
    if (g3d_watersim_active() && !g3d_voxterrain_active()) {
        static unsigned int wsim_last = 0;
        unsigned int now = g3d_ticks();
        float dt = wsim_last ? (now - wsim_last) / 1000.0f : 0.016f;
        wsim_last = now;
        if (dt > 0.1f) dt = 0.1f;
        g_wsim_dt = dt;
    }
    if (g3d_water_wake_active()) {           /* the wake of what moves through the water (with the effects clock) */
        static unsigned int wk_last = 0;
        unsigned int now = g3d_ticks();
        float dt = wk_last ? (now - wk_last) / 1000.0f : 0.016f;
        wk_last = now;
        if (g_renderer.active_camera)               /* what is marked with g3d_entity_set_wake pushes the water by itself */
            g3d_water_wake_auto(dt, g_renderer.active_camera->position.x, g_renderer.active_camera->position.z);
        g3d_water_wake_step(dt);
    }
#ifndef G3D_STAGE_TRACE
    if (g_stg_frame == 0) { g_stg_t0 = g_stg_now(); g_stg_last = g_stg_t0; }
    G3D_STG("OUTSIDE_3d(script+2d+present)");   /* time since the previous frame's render ended */
    g_stg_hitch();
#endif
#ifdef __vita__
    /* PS Vita (vitaGL): the sun shadow pass and the main one, with their own shaders (vita/gl_vita.c). No HDR nor bloom,
       SSAO, SMAA, IBL nor occlusion queries. Forced every frame because the game may turn them on again. */
    g_renderer.hdr_active = 0; g_renderer.bloom_enabled = 0; g_renderer.ssao_enabled = 0;
    g3d_smaa_set_enabled(0); g3d_ibl_set_enabled(0); g3d_occlusion_set_enabled(0);
    g_vita_gen++;
    {   extern void g3d_vita_sectores_fotograma(unsigned int f); g3d_vita_sectores_fotograma(g_vita_gen); }
#endif
    {   static unsigned int gen = 0; if (++gen == 0) gen = 1;   /* while drawing nobody moves anything: each world matrix is computed once */
        g3d_entity_world_stamp = gen; }
#ifndef __vita__
    g3d_entity_impl_prepare_frame();   /* world matrices, boxes and spheres of every entity, on the job threads */
    renderer_prepare_cull();           /* and what the camera does not see */
#endif
#ifdef __vita__
    /* PS Vita: the shadow BEFORE touching the screen. If the screen is cleared, then the shadow map is drawn and then the
       screen again, that is two scenes on the screen in one frame and the CPU waits ~20 ms for the GPU (measured on the
       console in sceGxmEndScene). This way the screen is opened only once and CPU and GPU work at the same time. */
    {   extern void g3d_skin_fotograma(void); g3d_skin_fotograma(); }   /* the characters: the previous frame's pose */
    G3D_STG("wait_skinning");
    g3d_weather_frame(g_renderer.active_camera);
    g3d_renderer_shadow_pass();
    G3D_STG("r_shadow_pass");
    g3d_renderer_begin_frame();
    G3D_STG("r_begin_frame");
#else
    g3d_renderer_begin_frame();
    G3D_STG("r_begin_frame");
    skin_shaders_try();
    {   /* FSR 3.1: renders at its scale and TAA only provides the offset (with more phases) and the vectors */
        int dl = g3d_dlss_enabled();
        int f3 = (dl || g3d_fsr3_enabled()) && g_renderer.hdr_active && g_renderer.active_camera;
        float usc = dl ? g3d_dlss_scale((int)g_renderer.display_width, (int)g_renderer.display_height) : g3d_fsr3_scale();
        if (f3 && fabsf(g_renderer.render_scale - usc) > 1e-4f) g3d_renderer_set_render_scale(usc);
        g3d_taa_set_external(f3, f3 ? g3d_fsr3_jitter_phases((int)g_renderer.render_width, (int)g_renderer.display_width) : 0);
        g3d_taa_set_need_motion(g3d_post_motion_blur_on());   /* motion blur needs the vectors even without TAA */
    }
    /* THIS frame's view before anything: otherwise TAA (and the shadows) took the previous frame's and, with the
       camera following a car, the car "shook" in the motion vectors: TAA and motion blur smeared it even though it
       did not move on screen. */
    if (g_renderer.active_camera) g3d_camera_update(g_renderer.active_camera);
    if (g_renderer.active_camera && g_renderer.hdr_active) {   /* TAA: this frame's offset (without it, the camera as is) */
        Mat4 tp = g3d_camera_get_projection(g_renderer.active_camera);
        if (g_renderer.flip_y) { tp.m[1] = -tp.m[1]; tp.m[5] = -tp.m[5]; tp.m[9] = -tp.m[9]; tp.m[13] = -tp.m[13]; }
        g3d_taa_frame_begin((int)g_renderer.render_width, (int)g_renderer.render_height, g3d_camera_get_view(g_renderer.active_camera), tp);
        Mat4 rp = g3d_camera_get_projection(g_renderer.active_camera);   /* already offset: the rasterization one */
        if (g_renderer.flip_y) { rp.m[1] = -rp.m[1]; rp.m[5] = -rp.m[5]; rp.m[9] = -rp.m[9]; rp.m[13] = -rp.m[13]; }
        g3d_taa_set_raster_proj(rp);
    }
    g3d_weather_frame(g_renderer.active_camera);   /* roof map for the rain and the wet ground */
    g3d_renderer_shadow_pass();
    G3D_STG("r_shadow_pass");
#endif
    g3d_renderer_spot_shadow_pass();
    G3D_STG("r_spot_shadow_pass");
    if (g_renderer.active_camera) g3d_frame_lights_build(g_renderer.active_camera->position);   /* faros + luces automaticas */
    if (g_renderer.active_camera) {   /* the ear of the sounds of a .wld map: the camera */
        G3DCamera *cm = g_renderer.active_camera;
        Mat4 vw = g3d_camera_get_view(cm);
        float lp[3] = { cm->position.x, cm->position.y, cm->position.z }, lr[3] = { vw.m[0], vw.m[4], vw.m[8] };
        g3d_wld_set_listener(lp, lr);
    }
    G3D_STG("r_frame_lights");
    g3d_renderer_cloud_shadow_pass();   /* are there clouds this frame + their shadow on the scene (before anything reads it) */
    G3D_STG("r_cloud_shadow");
#ifndef __vita__
    if (g_renderer.active_camera) {   /* clustered lights: the grid of the main camera (the rasterization view and projection) */
        g3d_camera_update(g_renderer.active_camera);   /* the view is recomputed here if the camera moved (otherwise, the previous frame's) */
        Mat4 cp = g3d_camera_get_projection(g_renderer.active_camera);
        if (g_renderer.flip_y) { cp.m[1] = -cp.m[1]; cp.m[5] = -cp.m[5]; cp.m[9] = -cp.m[9]; cp.m[13] = -cp.m[13]; }
        Mat4 cv = g3d_camera_get_view(g_renderer.active_camera);
        g3d_cluster_build(&cv, &cp);
        G3D_STG("r_clusters");
    }
#endif
    {   /* ray tracing (libmod_3d_rt.c): the PBR to use and this frame's TLAS, before any pass that uses it */
        extern int g3d_rt_enabled(void); extern int g3d_rt_reflections(void); extern void g3d_rt_frame(void); extern void g3d_rt_set(int on);
        int rt = g3d_rt_enabled() ? (g3d_rt_reflections() ? 2 : 1) : 0;   /* 1 = ray traced shadows, 2 = and reflections */
        if (rt != g_renderer_phong_rt) {
            G3DShaderProgram *np = rt ? g3d_shader_load_phong_rt(rt == 2) : g3d_shader_load_builtin(G3D_SHADER_PHONG);
            if (np) { g3d_shader_free((G3DShaderProgram *)g_renderer.phong_shader); g_renderer.phong_shader = np; g_renderer_phong_rt = rt; }
            else if (rt) { g3d_log(G3D_LOG_WARN, "no ray-traced PBR: ray tracing turned off\n"); g3d_rt_set(0); }
        }
#ifndef VITA
        if (g_renderer_phong_rt != g_skin_phong_rt_modo) {   /* and the one for meshes skinned on the GPU */
            if (g_skin_phong_rt) { g3d_shader_free(g_skin_phong_rt); g_skin_phong_rt = NULL; }
            g_skin_phong_rt_modo = g_renderer_phong_rt;
            if (g_renderer_phong_rt && g_skin_state == 1) {
                g_skin_phong_rt = g3d_shader_load_skinned_phong_rt(g_renderer_phong_rt == 2);
                if (!g_skin_phong_rt) g3d_log(G3D_LOG_WARN, "no ray-traced skinned PBR: skinned meshes are animated on the CPU\n");
            }
        }
#endif
        if (g_renderer_phong_rt) g3d_rt_frame();
        if (g_renderer_phong_rt) {   /* global illumination by probes, with this frame's TLAS (libmod_3d_gi.c) */
            int nl = 0; int *li = g3d_scene_impl_get_lights(&nl);
            Vec3 sd = vec3_make(0.0f, -1.0f, 0.0f), sc = vec3_make(0.0f, 0.0f, 0.0f);
            for (int i = 0; li && i < nl; i++) {
                G3DLight *l = g3d_light_impl_get(li[i]);
                if (l && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) { sd = l->direction; sc = vec3_scale(vec3_make(l->color[0], l->color[1], l->color[2]), l->intensity); break; }
            }
            g3d_gi_frame(g_renderer.active_camera, sd, sc,
                         vec3_scale(vec3_make(g_renderer.ambient_color[0], g_renderer.ambient_color[1], g_renderer.ambient_color[2]), g_renderer.ambient_intensity));
        }
        view_consts_forget();   /* (the programs may have changed just now) */
        G3D_STG("r_rt_tlas");
    }
    if (g3d_water_reflection_enabled()) {
        g3d_renderer_reflection_pass_plane(0.0f, g3d_water_get_level(), 0.0f,
                                           0.0f, 1.0f, 0.0f,
                                           g_renderer.refl_framebuffer,
                                           g_renderer.render_width,
                                           g_renderer.render_height);
    }
    /* Visible/near mirrors render the scene mirrored into their textures */
    g3d_mirror_render_reflections(g_renderer.active_camera);
    G3D_STG("g3d_mirror_render_reflections");
    g3d_instances_prepare();      /* impostors still to bake: their own target, before the scene pass */
    g3d_grass_prepare(g_renderer.active_camera);   /* the picture of the ground under the grass, when the camera has moved far */
    g3d_renderer_forward_pass();
    G3D_STG("r_forward_pass");
    /* Instanced vegetation/props (opaque, one draw call per group) */
    g3d_instances_render_all(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_instances_render_all");
    g3d_grass_render(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_grass_render");
    /* World 2D sprites (HD-2D style characters): they go in the OPAQUE pass, with
       alpha cutout, so they hide and are hidden by geometry without sorting. */
    g3d_sprites_render(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_sprites_render");
    {   /* decals (marks, footprints): they tint the already lit opaque things, in a single call */
        extern void g3d_decal_render(G3DCamera *camera, int flip_y);
        g3d_decal_render(g_renderer.active_camera, g_renderer.flip_y);
        G3D_STG("g3d_decal_render");
    }
    /* Depth now holds the opaque occluders: test every entity's box against it
       so the next frame can skip whatever is fully hidden. */
    {
        int occ_n = 0;
        int *occ_e = g3d_scene_impl_get_entities(&occ_n);
        g3d_occlusion_pass(g_renderer.active_camera, occ_e, occ_n, g_renderer.flip_y);
    G3D_STG("g3d_occlusion_pass");
    }
    /* Sky fills the background after opaque geometry (depth LEQUAL, far plane) */
    g3d_sky_render_pass(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_sky_render_pass");
    g3d_renderer_aerial_pass();   /* the air between the camera and the far things (G3D_SET_ATMOSPHERE) */
    G3D_STG("r_aerial_pass");
    /* Mirror surfaces (opaque) sample their reflection textures */
    g3d_mirror_render_surfaces(g_renderer.active_camera, g_renderer.flip_y);
    /* SSAO from the opaque depth (before transparent water) -> applied in the resolve */
    g3d_renderer_ssao_pass();
    G3D_STG("r_ssao_pass");
    /* World-space volumetric low clouds (fly-through), composited over opaque + sky */
    /* ray traced reflections of the wet ground: the ray goes after SSAO (the depth reads one after the other, without
       turning it back into a target in between) and the blend with the clouds', in the same pass over the HDR */
    g3d_renderer_ssr_pass();   /* reflections: screen space + rays */
    G3D_STG("r_ssr_pass");
    g3d_renderer_rt_refl_pass();
    G3D_STG("r_rt_refl_pass");
    g3d_renderer_cloud_pass();
    rt_refl_composite_pending();
    /* volumetric fog: in front of the clouds, before transparent things. With water, it goes after it (below):
       the water would paint over the light beams */
    /* (with any water -- the classic one or the simulated field -- it goes after it, below: the water would paint over
       the light beams and the mist that lies on it) */
    int vf_after_water = g3d_water_is_enabled() || g3d_watersim_active();
    if (!vf_after_water) g3d_renderer_volfog_pass();
    G3D_STG("r_volfog_pass");
    G3D_STG("r_cloud_pass");
    /* Semi-transparent entities (alpha blended) AFTER opaque + sky so they aren't
       repainted by the sky where there's no opaque geometry behind them. */
    g3d_renderer_transparent_pass();
    G3D_STG("r_transparent_pass");
    {   /* navigation in debug mode (G3D_NAV_DEBUG): the mesh and the agents over the scene */
        extern void g3d_nav_debug_render(G3DCamera *camera, int flip_y);
        g3d_nav_debug_render(g_renderer.active_camera, g_renderer.flip_y);
    }
    /* Transparent water + flows after the opaque pass (same Y-flip for GRAPH).
       Grab the opaque scene first so the water can refract it. */
    g3d_water_tick();   /* re-emit ripples at registered sources (river mouths) */
#ifndef __vita__
    g3d_water_update_underwater(g_renderer.active_camera); /* camera-submerged? */
#endif
    int field_in_view = g3d_watersim_active() ? g3d_waterfield_in_view(g_renderer.active_camera) : 0;
#ifdef __vita__
    if (0) {                    /* PS Vita: without copying the scene nor its depth (the light water does not refract) */
#else
    if (!g3d_dev_cfg("nocapture", 0) && (g3d_water_is_enabled() || g3d_fluid_count() > 0 || (g3d_watersim_active() && field_in_view) || g3d_voxwater_active())) {
#endif
        {   /* the depth copy is a CPU-side blit on the PS5 (~2.3 ms): refresh it every 2nd frame, the water only
               uses it for refraction/soft edges (default 2 on PS5, 1 elsewhere; cfg depth_every) */
            static unsigned int dn = 0;
#ifdef __PROSPERO__
            int de = g3d_dev_cfg("depth_every", 2);
#else
            int de = g3d_dev_cfg("depth_every", 1);
#endif
            if (de <= 1 || (dn++ % (unsigned)de) == 0 || !g3d_renderer_scene_depth_texture())
                g3d_renderer_capture_depth();   /* for screen-space reflections in the water */
        }
        G3D_STG("capture_depth");
        /* The waterfall curtains BEFORE copying the color: so the pool reflects them (SSR) and sees them through the
           water. After the depth, which they use to blend with the rock and do not write. */
        g3d_cascade_render_curtains(g_renderer.active_camera, g_renderer.flip_y);
        g3d_renderer_capture_scene();
        G3D_STG("capture_scene");
    }
    if (!g3d_dev_cfg("nowater", 0)) g3d_water_render_pass(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_water_render_pass");
    g3d_fluid_render_pass(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_fluid_render_pass");
    /* live height-field water sim (unified lakes+rivers): advance + draw.
       On voxel terrain the 3D voxel water owns everything -> don't draw the 2.5D. */
    if (g3d_watersim_active() && !g3d_voxterrain_active()) {
        float dt = g_wsim_dt;
        g3d_waterfield_join();            /* the step launched after the water of the previous frame, on another thread */
    G3D_STG("watersim_step");
        /* Droplets at the foot of the falls and off anything solid standing in
           moving water. Before the particle pass below, so they are drawn the
           same frame they are born. */
        g3d_water_splash_tick(dt);
        if (field_in_view) g3d_watersim_render(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("watersim_render");
        if (dt > 0.0f) g3d_waterfield_step_async(dt);   /* the next step, while everything else goes on */
    }
    /* 3D voxel water (fills caves, waterfalls): advance + draw */
    if (g3d_voxwater_active()) {
        static unsigned int vw_last = 0;
        unsigned int now = g3d_ticks();
        float dt = vw_last ? (now - vw_last) / 1000.0f : 0.016f;
        vw_last = now;
        if (dt > 0.1f) dt = 0.1f;
        if (dt > 0.0f) g3d_voxwater_step(dt);
        g3d_voxwater_render(g_renderer.active_camera, g_renderer.flip_y);
    }
    g3d_flow_render_pass(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_flow_render_pass");
    g3d_cascade_render(g_renderer.active_camera, g_renderer.flip_y);   /* decorative waterfalls */
    G3D_STG("g3d_cascade_render");
    if (vf_after_water) g3d_renderer_volfog_pass();
    g3d_particles_update_render(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("g3d_particles_update_render");
    g3d_fire_render(g_renderer.active_camera, g_renderer.flip_y);   /* torch/campfire flames */
    G3D_STG("fire");
    g3d_fx_render(g_renderer.active_camera, g_renderer.flip_y);     /* the game's smoke, flames and sparks */
    G3D_STG("fx");
    g3d_heat_render(g_renderer.active_camera, g_renderer.flip_y);   /* hot air shimmering above them */
    G3D_STG("heat");
    g3d_weather_render(g_renderer.active_camera, g_renderer.flip_y); /* snow and rain */
    g3d_debug_lines_render(g_renderer.active_camera, g_renderer.flip_y);
    G3D_STG("weather");
    g3d_renderer_underwater_pass();   /* fullscreen tint+wobble if camera is submerged */
    G3D_STG("underwater");
    g3d_renderer_resolve_hdr();       /* HDR + bloom -> host FBO (no-op if HDR off) */
    g3d_taa_jitter_off();
    G3D_STG("resolve_hdr");
    g3d_renderer_end_frame();
    g3d_entity_world_stamp = 0;
    G3D_STG("r_end_frame");
    g_stg_frame++;
#ifndef G3D_STAGE_TRACE
    if (g_stg_frame % 120 == 0) g_stg_report();
#endif
}

/* ============================================================================
   MESH RENDERING
   ============================================================================
 */

#ifdef __vita__
/* PS Vita: its own shaders (vita/gl_vita.c) use about twenty uniforms; the general path prepares more than a hundred
   per draw (eight lights with snprintf, clouds, IBL, wetness...) and with ~350 draws per frame a good part of the CPU
   went there. Here what the frame shares (camera, sun, fog, shadow) is set once per program and per draw only its own. */
typedef struct {
    G3DShaderProgram *p; unsigned int gen;
    int model, view, proj, normal, lsm, albedo, tinte, amb, ambi, ldir, lcol, lint, fog, fogc, fog0, fog1, cam, screen, expo,
        tex, sombra, cast, opac, mojado, fpos, fdir, fcol, halo, halocol;
} VitaProg;
static VitaProg g_vita_prog[4];


static void vita_prog_frame(VitaProg *v, G3DShaderProgram *s) {
    if (v->p != s) {
        v->p = s; v->gen = 0;
#define U(c, n) v->c = g3d_shader_get_uniform(s, n)
        U(model, "uModel"); U(view, "uView"); U(proj, "uProjection"); U(normal, "uNormalMatrix"); U(lsm, "uLightSpaceMatrix");
        U(albedo, "uAlbedoColor"); U(tinte, "uEntityColor"); U(amb, "uAmbientLight"); U(ambi, "uAmbientIntensity");
        U(ldir, "uLightDirection"); U(lcol, "uLightColor"); U(lint, "uLightIntensity"); U(fog, "uFogEnabled");
        U(fogc, "uFogColor"); U(fog0, "uFogStart"); U(fog1, "uFogEnd"); U(cam, "uCameraPosition"); U(screen, "uScreen");
        U(expo, "uExposure"); U(tex, "uAlbedoTexture"); U(sombra, "uShadowMap"); U(cast, "uCastShadow"); U(opac, "uOpacity");
        U(mojado, "uMojado"); U(fpos, "uFaroPos"); U(fdir, "uFaroDir"); U(fcol, "uFaroCol"); U(halo, "uHalo"); U(halocol, "uHaloCol");
#undef U
    }
    if (v->gen == g_vita_gen) return;
    v->gen = g_vita_gen;
    Mat4 view = g3d_camera_get_view(g_renderer.active_camera);
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);
    if (g_renderer.flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    glUniformMatrix4fv(v->view, 1, GL_FALSE, view.m);
    glUniformMatrix4fv(v->proj, 1, GL_FALSE, proj.m);
    glUniformMatrix4fv(v->lsm, 1, GL_FALSE, g_renderer.light_space_matrix.m);
    glUniform3f(v->amb, g_renderer.ambient_color[0], g_renderer.ambient_color[1], g_renderer.ambient_color[2]);
    vita_luces();
    {   /* at night the game raises the ambient a lot (on PC linear light compensates): here it stays lower, or it does not look like night */
        float ai = g_renderer.ambient_intensity;
        if (g_vita_luz.sin_sombra && ai > 0.22f) ai = 0.22f + (ai - 0.22f) * 0.35f;
        glUniform1f(v->ambi, ai); }
    glUniform3f(v->ldir, 0.0f, -1.0f, 0.0f); glUniform3f(v->lcol, 1.0f, 1.0f, 1.0f); glUniform1f(v->lint, 0.0f);
    int n = 0; int *ids = g3d_scene_impl_get_lights(&n);
    for (int i = 0; i < n; i++) {
        G3DLight *l = g3d_light_impl_get(ids[i]);
        if (!l || l->type != G3D_LIGHT_TYPE_DIRECTIONAL) continue;
        glUniform3f(v->ldir, l->direction.x, l->direction.y, l->direction.z);
        glUniform3f(v->lcol, l->color[0], l->color[1], l->color[2]);
        glUniform1f(v->lint, l->intensity);
        break;
    }
    glUniform1i(v->fog, g_renderer.fog_enabled);
    glUniform3f(v->fogc, g_renderer.fog_color[0], g_renderer.fog_color[1], g_renderer.fog_color[2]);
    glUniform1f(v->fog0, g_renderer.fog_start); glUniform1f(v->fog1, g_renderer.fog_end);
    Vec3 c = g_renderer.active_camera->position;
    glUniform3f(v->cam, c.x, c.y, c.z);
    glUniform1f(v->expo, g_renderer.exposure);
    glUniform1i(v->tex, 0); glUniform1i(v->sombra, 1);
    vita_luces();
    {   float w[4]; g3d_weather_get_wetness(w); glUniform1f(v->mojado, w[0] * (1.0f - g3d_weather_shelter())); }
    if (g_vita_luz.faro) {
        glUniform3fv(v->fpos, 1, g_vita_luz.pos); glUniform3fv(v->fdir, 1, g_vita_luz.dir); glUniform3fv(v->fcol, 1, g_vita_luz.col);
        glUniform4fv(v->halo, 1, g_vita_luz.halo); glUniform3fv(v->halocol, 1, g_vita_luz.halocol);
    }
    int con_sombra = g_renderer.shadow_enabled && !g_vita_luz.sin_sombra;
    glUniform1i(v->cast, con_sombra);
    if (con_sombra) { glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, g_renderer.shadow_texture); glActiveTexture(GL_TEXTURE0); }
}

static void vita_dibuja_malla(G3DShaderProgram *s, G3DMesh *m, G3DMaterial *mat, const Mat4 *model) {
    int hueco = s == g_vita_recorte;
    vita_luces();
    if (g_vita_luz.faro) s = g_vita_faro[hueco];
    VitaProg *v = &g_vita_prog[hueco + 2 * g_vita_luz.faro];
    g3d_shader_use(s);
    vita_prog_frame(v, s);
    const float *a = model->m;
    glUniformMatrix4fv(v->model, 1, GL_FALSE, a);
    /* normal matrix: with the same scale on the three axes the matrix itself works (the shader normalizes) */
    float sx = a[0]*a[0] + a[1]*a[1] + a[2]*a[2], sy = a[4]*a[4] + a[5]*a[5] + a[6]*a[6], sz = a[8]*a[8] + a[9]*a[9] + a[10]*a[10];
    if (fabsf(sx - sy) < 0.02f * sx && fabsf(sx - sz) < 0.02f * sx) {
        float n3[9] = { a[0], a[1], a[2], a[4], a[5], a[6], a[8], a[9], a[10] };
        glUniformMatrix3fv(v->normal, 1, GL_FALSE, n3);
    } else {
        g3d_shader_set_mat3(s, "uNormalMatrix", mat4_inverse(mat4_transpose(*model)));
    }
    uint32_t tex = g_renderer.default_white_tex;
    if (mat) {
        glUniform3f(v->albedo, mat->color[0], mat->color[1], mat->color[2]);
        G3DTexture *t = (G3DTexture *)mat->albedo_texture;
        if (t && t->gl_handle) tex = t->gl_handle;
    } else {
        glUniform3f(v->albedo, 1.0f, 1.0f, 1.0f);
    }
    glUniform1i(v->screen, mat ? mat->screen : 0);
    glUniform3f(v->tinte, g_draw_tint[0], g_draw_tint[1], g_draw_tint[2]);
    glUniform1f(v->opac, g_draw_opacity);
    glBindTexture(GL_TEXTURE_2D, tex);
    int outline = mat && mat->outline, screen = mat && mat->screen;
    if (outline) { rhi_set_cull(RHI_CULL_FRONT); }
    if (screen) { rhi_set_depth_bias(-1.0f, -8.0f); }
    rhi_draw_indexed(m->rhi_geo, RHI_TOPO_TRIANGLES, m->index_count, 0);
    if (screen) { rhi_set_depth_bias(0.0f, 0.0f); }
    rhi_geometry_unbind();
    if (outline) { rhi_set_cull(g_backface_cull ? RHI_CULL_BACK : RHI_CULL_NONE); }
}
#endif

/* ---- the uniforms that are the same for every draw of a view (camera, sun, sky, fog, shadows) are sent only when they
   changed for that program: a mesh sent ~110 uniforms by name, most of them these, and looking the names up was a quarter
   of the frame's CPU. The program keeps them (in GL and in Vulkan). What they depend on is hashed; the epoch changes
   when a PBR program is made or freed (a new one may get the address of an old one) or someone else writes them. ---- */
#define G3D_VSIG_MAX (16 * 3 + 3 + 4 + 3 + 4 + 10 + 5 + 16 + 36 + 33 + 1 + G3D_MAX_SC * 18 + 5 + 6 + 4 + 5 + 8)
static uint32_t g_vsig_epoch = 1;
/* the values themselves, compared with memcmp: a hash of ~300 floats one after the other was ~900 cycles per draw */
static struct { const void *prog; int n; float v[G3D_VSIG_MAX]; } g_vsig[16];
static int g_vsig_next;
static void view_consts_forget(void) { g_vsig_epoch++; }
static int view_consts_fresh(const void *prog, const float *v, int n) {
    if (n > G3D_VSIG_MAX) n = G3D_VSIG_MAX;
    for (int i = 0; i < 16; i++)
        if (g_vsig[i].prog == prog) {
            if (g_vsig[i].n == n && !memcmp(g_vsig[i].v, v, (size_t)n * sizeof(float))) return 1;
            g_vsig[i].n = n; memcpy(g_vsig[i].v, v, (size_t)n * sizeof(float)); return 0;
        }
    g_vsig[g_vsig_next].prog = prog; g_vsig[g_vsig_next].n = n; memcpy(g_vsig[g_vsig_next].v, v, (size_t)n * sizeof(float));
    g_vsig_next = (g_vsig_next + 1) % 16;
    return 0;
}

/* ---- the material's uniforms (and the mesh's lightmap/turbulence ones) are written down first and sent only when they
   differ from what the same program got last: consecutive draws of one material cost ~35 lookups less each. Texture
   binds are not part of this (units are shared by every program): they are made at every draw. ---- */
typedef struct { const char *n; int t, c; float v[4]; } MRec;   /* t: 0 float x c, 1 int */
typedef struct { int n; uint32_t epoch; G3DShaderProgram *sh; MRec r[64]; } MRecList;
static struct { const void *prog; MRecList l; } g_msig[8];
static int g_msig_next;
static void mrec_apply(G3DShaderProgram *shader, const MRec *r) {
    if (r->t == 1) { int v; memcpy(&v, &r->v[0], sizeof v); g3d_shader_set_int(shader, r->n, v); }
    else if (r->c == 1) g3d_shader_set_float(shader, r->n, r->v[0]);
    else if (r->c == 3) g3d_shader_set_vec3(shader, r->n, vec3_make(r->v[0], r->v[1], r->v[2]));
    else g3d_shader_set_vec4(shader, r->n, vec4_make(r->v[0], r->v[1], r->v[2], r->v[3]));
}
static void mrec_add(MRecList *l, const char *name, int t, int c, const float *v) {
    MRec r; memset(&r, 0, sizeof r);
    r.n = name; r.t = t; r.c = c; memcpy(r.v, v, (size_t)c * sizeof(float));
    if (l->n >= (int)(sizeof l->r / sizeof l->r[0])) { mrec_apply(l->sh, &r); return; }   /* full (should not happen): right away */
    l->r[l->n++] = r;
}
static void mrec_i(MRecList *l, const char *name, int v) { float f; memcpy(&f, &v, sizeof f); mrec_add(l, name, 1, 1, &f); }
static void mrec_f(MRecList *l, const char *name, float v) { mrec_add(l, name, 0, 1, &v); }
static void mrec_v3(MRecList *l, const char *name, Vec3 v) { float f[3] = { v.x, v.y, v.z }; mrec_add(l, name, 0, 3, f); }
static void mrec_v4(MRecList *l, const char *name, Vec4 v) { float f[4] = { v.x, v.y, v.z, v.w }; mrec_add(l, name, 0, 4, f); }
static void mrec_send(G3DShaderProgram *shader, MRecList *l) {
    l->epoch = g_vsig_epoch;
    int slot = -1;
    for (int i = 0; i < 8; i++) if (g_msig[i].prog == shader) { slot = i; break; }
    if (slot >= 0 && g_msig[slot].l.n == l->n && g_msig[slot].l.epoch == l->epoch
        && !memcmp(g_msig[slot].l.r, l->r, (size_t)l->n * sizeof(MRec))) return;   /* the program already has them */
    for (int i = 0; i < l->n; i++) mrec_apply(shader, &l->r[i]);
    if (slot < 0) { slot = g_msig_next; g_msig_next = (g_msig_next + 1) % 8; g_msig[slot].prog = shader; }
    g_msig[slot].l.n = l->n; g_msig[slot].l.epoch = l->epoch; memcpy(g_msig[slot].l.r, l->r, (size_t)l->n * sizeof(MRec));
}

/* the material needs none of the branches the lite PBR leaves out (relief, lava, terrain, screens, leaves), nor does the
   scene (snow, spotlights with shadow). G3D_LITE_OFF=1: never, to compare */
static int phong_lite_ok(const G3DMaterial *m) {
    static int off = -1;
    if (off < 0) { const char *e = getenv("G3D_LITE_OFF"); off = e && *e == '1'; }
    if (off) return 0;
    if (m->lava > 0.0f || m->triplanar || m->biome || m->screen || m->translucency > 0.0f) return 0;   /* (translucency < 0 = automatic:
                                                                           only on cut out textures, never solid ones) */
    if (m->splat && ((G3DSplatSet *)m->splat)->map) return 0;
    if (m->height_texture && m->parallax > 0.0f) return 0;
    if (g3d_weather_get_snow() * g_draw_snow > 0.0f) return 0;
    if (g_renderer.shadow_enabled && g_renderer.num_shadow_casters > 0) return 0;
    return 1;
}

void g3d_renderer_render_mesh(void *mesh, void *material, Mat4 model_matrix,
                              Mat4 normal_matrix) {
    if (!mesh || !g_renderer.initialized || !g_renderer.active_camera)
        return;

    G3DMesh *g3d_mesh = (G3DMesh *)mesh;
    G3DMaterial *g3d_material = (G3DMaterial *)material;
    G3DShaderProgram *shader = (G3DShaderProgram *)g_renderer.phong_shader;
#ifdef __vita__
    if (g_vita_recorte && g3d_material) {
        extern int g3d_vita_textura_con_huecos(unsigned int handle);
        G3DTexture *t = (G3DTexture *)g3d_material->albedo_texture;
        if (t && t->gl_handle && g3d_vita_textura_con_huecos(t->gl_handle)) shader = g_vita_recorte;
    }
#endif

#ifndef VITA
    /* solid texture (or none) outside the mirror pass: the PBR without discard, so hidden fragments are rejected before
       being shaded (G3D_ALPHA_TEST_ALWAYS=1 turns it off, to compare) */
    if (g3d_material && !g_renderer_phong_rt && !g_renderer.clip_enabled && !g_phong_opaque_fail) {
        static int off = -1;
        if (off < 0) { const char *e = getenv("G3D_ALPHA_TEST_ALWAYS"); off = e && *e == '1'; }
        G3DTexture *t = (G3DTexture *)g3d_material->albedo_texture;
        if (!off && (!t || (intptr_t)t == -1 || t->solid)) {
            if (!g_phong_opaque) {
                g_phong_opaque = g3d_shader_load_phong_opaque(); view_consts_forget();
                if (!g_phong_opaque) { g_phong_opaque_fail = 1; g3d_log(G3D_LOG_WARN, "no PBR without alpha test: every draw keeps it\n"); }
            }
            if (g_phong_opaque) shader = g_phong_opaque;
            if (!g_phong_lite_fail && phong_lite_ok(g3d_material)) {
                if (!g_phong_lite) { g_phong_lite = g3d_shader_load_phong_lite(); view_consts_forget(); if (!g_phong_lite) g_phong_lite_fail = 1; }
                if (g_phong_lite) shader = g_phong_lite;
            }
        }
    }
#endif

    G3DModel *skin_mo = skin_gpu_model(g3d_mesh);
    rhi_geometry *draw_geo = g3d_mesh->rhi_geo;
    G3DTexture *lightmap = NULL;
#ifndef VITA
    if (skin_mo) {
        rhi_geometry *sg = g3d_mesh_skin_geometry(g3d_mesh, 0);
        if (sg) { shader = g_renderer_phong_rt ? g_skin_phong_rt : g_skin_phong; draw_geo = sg; }
        else skin_mo = NULL;
    }
    if (!skin_mo && g3d_mesh->lm_uv && g3d_mesh->lightmap && !g_lm_fail[g_renderer_phong_rt]) {   /* baked light */
        int k = g_renderer_phong_rt;
        if (!g_lm_phong[k]) {
            g_lm_phong[k] = g3d_shader_load_phong_lm(k); view_consts_forget();
            if (!g_lm_phong[k]) { g_lm_fail[k] = 1; g3d_log(G3D_LOG_WARN, "no PBR with lightmaps: baked light is not drawn\n"); }
        }
        rhi_geometry *lg = g_lm_phong[k] ? g3d_mesh_lm_geometry(g3d_mesh) : NULL;
        if (lg) { shader = g_lm_phong[k]; draw_geo = lg; lightmap = (G3DTexture *)g3d_mesh->lightmap; }
    }
#endif

    if (!shader)
        return;

#ifdef __vita__
    vita_dibuja_malla(shader, g3d_mesh, g3d_material, &model_matrix);
    g_renderer.draw_calls++;
    g_renderer.triangles_rendered += g3d_mesh->index_count / 3;
    return;
#endif

#ifndef VITA
    /* Bind shader program */
    g3d_shader_use(shader);

    /* Camera matrices */
    Mat4 view = g_renderer.use_reflection_view
                    ? g_renderer.reflection_view
                    : g3d_camera_get_view(g_renderer.active_camera);
    Mat4 proj = g3d_camera_get_projection(g_renderer.active_camera);

    /* When rendering into a GRAPH-backed FBO, flip Y in the projection: GL FBO
       textures have a bottom-left origin while SDL_gpu composites the GRAPH with
       a top-left origin, so the image would otherwise appear upside-down. */
    if (g_renderer.flip_y) {
        proj.m[1] = -proj.m[1];
        proj.m[5] = -proj.m[5];
        proj.m[9] = -proj.m[9];
        proj.m[13] = -proj.m[13];
    }

    /* what the view's uniforms depend on (see view_consts_fresh) */
    int light_count = 0;
    int *light_ids = g3d_scene_impl_get_lights(&light_count);
    G3DLight *sun = NULL;
    for (int i = 0; light_ids && i < light_count && !sun; i++) {
        G3DLight *light = g3d_light_impl_get(light_ids[i]);
        if (light && light->type == G3D_LIGHT_TYPE_DIRECTIONAL) sun = light;
    }
    Vec3 sun_toward = sun ? vec3_scale(vec3_normalize(sun->direction), -1.0f) : vec3_make(0.0f, 1.0f, 0.0f);   /* for cloud shadows */
    float cl_cover = 0.0f, cl_base = 0.0f, cl_thick = 1.0f, cl_speed = 1.0f;
    g3d_sky_low_clouds(&cl_cover, &cl_base, &cl_thick, &cl_speed);
    float wet[4];
    g3d_weather_get_wetness(wet);
    int ibl_on = g3d_ibl_bind(15, 16, 17);   /* (its textures are bound at every draw) */
    int clustered = g3d_cluster_matches(&view, &proj);
    int nsc = (g_renderer.shadow_enabled && g_renderer.num_shadow_casters > 0) ? g_renderer.num_shadow_casters : 0;
    int fresh;
    {
        float vs[G3D_VSIG_MAX];
        int n = 0;
        memcpy(vs + n, view.m, 64); n += 16;
        memcpy(vs + n, proj.m, 64); n += 16;
        Vec3 cp = g_renderer.active_camera->position;
        vs[n++] = cp.x; vs[n++] = cp.y; vs[n++] = cp.z;
        for (int i = 0; i < 3; i++) vs[n++] = g_renderer.ambient_color[i];
        vs[n++] = g_renderer.ambient_intensity;
        vs[n++] = (float)ibl_on; vs[n++] = ibl_on ? g3d_ibl_intensity() : 0.0f; vs[n++] = ibl_on ? g3d_ibl_prefilter_mips() : 0.0f;
        for (int i = 0; i < 4; i++) vs[n++] = wet[i];
        if (sun) {
            vs[n++] = sun->direction.x; vs[n++] = sun->direction.y; vs[n++] = sun->direction.z;
            for (int i = 0; i < 3; i++) vs[n++] = sun->color[i];
            vs[n++] = sun->intensity;
        } else { for (int i = 0; i < 7; i++) vs[n++] = -9.0f; }
        vs[n++] = sun_toward.x; vs[n++] = sun_toward.y; vs[n++] = sun_toward.z;
        vs[n++] = cl_cover; vs[n++] = cl_base; vs[n++] = cl_thick; vs[n++] = cl_speed; vs[n++] = (float)g3d_ticks() / 1000.0f;
        memcpy(vs + n, g3d_cloud_holes(), 16 * sizeof(float)); n += 16;
        vs[n++] = (float)g_cl.on; for (int i = 0; i < 4; i++) vs[n++] = g_cl.area[i];
        vs[n++] = (float)clustered;
        g3d_cluster_values(vs + n); n += 36;
        vs[n++] = (float)g_renderer.shadow_enabled;
        memcpy(vs + n, g_renderer.light_space_matrix.m, 64); n += 16;
        memcpy(vs + n, g_renderer.light_space_matrix2.m, 64); n += 16;
        vs[n++] = (float)nsc;
        for (int k = 0; k < nsc && k < G3D_MAX_SC; k++) {
            vs[n++] = (float)g_renderer.shadow_caster_id[k];
            vs[n++] = clustered ? (float)g3d_cluster_light_slot(g_renderer.shadow_caster_id[k]) : -2.0f;
            memcpy(vs + n, g_renderer.spot_light_space_matrix[k].m, 64); n += 16;
        }
        vs[n++] = (float)g_renderer.clip_enabled;
        for (int i = 0; i < 4; i++) vs[n++] = g_renderer.clip_plane[i];
        vs[n++] = (float)g_renderer.fog_enabled;
        for (int i = 0; i < 3; i++) vs[n++] = g_renderer.fog_color[i];
        vs[n++] = g_renderer.fog_start; vs[n++] = g_renderer.fog_end;
        vs[n++] = (float)g_renderer.flip_y; vs[n++] = (float)g_renderer_phong_rt; vs[n++] = (float)g_vsig_epoch;
        g3d_gi_values(vs + n); n += 8;
        fresh = view_consts_fresh(shader, vs, n);
    }

    g3d_shader_set_mat4(shader, "uModel", model_matrix);
    if (!fresh) {
        g3d_shader_set_mat4(shader, "uView", view);
        g3d_shader_set_mat4(shader, "uProjection", proj);
        g3d_shader_set_sampler2d(shader, "uLightmap", G3D_LM_UNIT);
        g3d_shader_set_sampler2d(shader, "uAlbedoTexture", 0);
    }
    if (skin_mo) skin_set_bones(shader, skin_mo);
    /* baked light: its lightmap, or white (an unset sampler would point to another unit's texture) */
    MRecList mr; mr.n = 0; mr.sh = shader;
    mrec_i(&mr, "uHasLightmap", lightmap != NULL);
    mrec_i(&mr, "uTurb", g3d_mesh->turb);
    if (lightmap) {
        g3d_texture_bind(lightmap, G3D_LM_UNIT);
        mrec_f(&mr, "uLightmapScale", g3d_mesh->lm_scale > 0.0f ? g3d_mesh->lm_scale : 1.0f);
    } else rhi_texture_bind(g_renderer.white_rhi, G3D_LM_UNIT);
    glActiveTexture(GL_TEXTURE0);

    /* Normal matrix (inverse transpose of model matrix) */
    Mat4 normal_mat = mat4_inverse(mat4_transpose(model_matrix));
    g3d_shader_set_mat3(shader, "uNormalMatrix", normal_mat);

    /* Material properties */
    G3DTexture *albedo_sel = NULL;
    if (g3d_material) {
        Vec3 albedo = vec3_make(g3d_material->color[0], g3d_material->color[1],
                                g3d_material->color[2]);
        mrec_v3(&mr, "uAlbedoColor", albedo);
        mrec_f(&mr, "uMetallic", g3d_material->metallic);
        mrec_f(&mr, "uRoughness", g3d_material->roughness);

        /* Use the material's albedo map if assigned */
        G3DTexture *albedo_tex = (G3DTexture *)g3d_material->albedo_texture;
        if (albedo_tex && albedo_tex->gl_handle)
            albedo_sel = albedo_tex;
        mrec_i(&mr, "uTriplanar", g3d_material->triplanar);
        mrec_f(&mr, "uWorldUV", g3d_material->world_uv);
        mrec_f(&mr, "uNoTile", g3d_material->notile);
        mrec_i(&mr, "uScreen", g3d_material->screen);
        if (g3d_material->screen) {
            mrec_f(&mr, "uScreenGain", g_renderer.exposure > 0.01f ? 1.0f / g_renderer.exposure : 1.0f);
            mrec_i(&mr, "uScreenAces", g_renderer.tonemap_mode == 1);
        }
        mrec_i(&mr, "uBiome", g3d_material->biome);
        mrec_f(&mr, "uBiomeAmp", g3d_material->biome_amp);
        mrec_f(&mr, "uBiomeSea", g3d_material->biome_sea);
        /* Optional per-biome textures on units 11..14 (sand/grass/rock/snow). Each
           band is independent: bands without a texture keep the flat colour, and
           their unit gets the default white texture so the sampler stays valid. */
        const char *bn[4] = { "uBiomeSand", "uBiomeGrass", "uBiomeRock", "uBiomeSnow" };
        float bmask[4] = { 0, 0, 0, 0 };
        int any_biome_tex = 0;
        G3DSplatSet *spl = (G3DSplatSet *)g3d_material->splat;
        G3DTexture *splmap = spl ? (G3DTexture *)spl->map : NULL;
        int splat_on = (!g3d_material->biome && splmap && splmap->gl_handle);
        mrec_i(&mr, "uSplat", splat_on);
        mrec_v4(&mr, "uTerrainRules", splat_on ? (Vec4){ spl->rock_cos, spl->snow_y, spl->snow_fade, spl->variation } : (Vec4){ 0, 0, 0, 0 });
        mrec_v4(&mr, "uTerrainDetail", splat_on ? (Vec4){ g_tdetail[0], g_tdetail[1], g_tdetail[2], 0 } : (Vec4){ 0, 40, 0, 0 });
        {   /* leaves: the sun through them seen against the light. Automatic on a cut out albedo that is not metal */
            float tl = g3d_material->translucency;
            if (tl < 0.0f) { G3DTexture *at = (G3DTexture *)g3d_material->albedo_texture; tl = (at && at->cutout && g3d_material->metallic < 0.5f) ? 0.6f : 0.0f; }
            mrec_f(&mr, "uTranslucency", tl); }
        if (splat_on) { g3d_texture_bind(splmap, 22); mrec_i(&mr, "uSplatMap", 22); }
        if (g3d_material->biome || splat_on) {
            for (int b = 0; b < 4; b++) {
                G3DTexture *bt = (G3DTexture *)(splat_on ? spl->layer[b] : g3d_material->biome_tex[b]);
                if (bt && bt->gl_handle) { bmask[b] = 1.0f; any_biome_tex = 1; g3d_texture_bind(bt, 11 + b); }
                else rhi_texture_bind(g_renderer.white_rhi, 11 + b);
                mrec_i(&mr, bn[b], 11 + b);
            }
            glActiveTexture(GL_TEXTURE0);
        }
        mrec_i(&mr, "uHasBiomeTex", any_biome_tex);
        if (any_biome_tex) {
            mrec_f(&mr, "uBiomeTexScale", splat_on ? spl->scale : g3d_material->biome_tex_scale);
            mrec_v4(&mr, "uBiomeTexMask",
                                vec4_make(bmask[0], bmask[1], bmask[2], bmask[3]));
        }
        G3DTexture *wall_tex = (G3DTexture *)g3d_material->wall_texture;
        if (g3d_material->triplanar && wall_tex && wall_tex->gl_handle) {
            g3d_texture_bind(wall_tex, 3);
            mrec_i(&mr, "uWallTexture", 3);
            mrec_i(&mr, "uHasWallTex", 1);
            glActiveTexture(GL_TEXTURE0);
        } else {
            mrec_i(&mr, "uHasWallTex", 0);
        }
        /* PBR maps: normal (unit 8) / metallic (9) / roughness (10) */
        G3DTexture *ntex = (G3DTexture *)g3d_material->normal_texture;
        G3DTexture *mtex = (G3DTexture *)g3d_material->metallic_texture;
        G3DTexture *rtex = (G3DTexture *)g3d_material->roughness_texture;
        if (ntex && ntex->gl_handle) { g3d_texture_bind(ntex, 8); mrec_i(&mr, "uNormalMap", 8); mrec_i(&mr, "uHasNormalMap", 1); }
        else mrec_i(&mr, "uHasNormalMap", 0);
        if (mtex && mtex->gl_handle) { g3d_texture_bind(mtex, 9); mrec_i(&mr, "uMetalMap", 9); mrec_i(&mr, "uHasMetalMap", 1); }
        else mrec_i(&mr, "uHasMetalMap", 0);
        if (rtex && rtex->gl_handle) { g3d_texture_bind(rtex, 10); mrec_i(&mr, "uRoughMap", 10); mrec_i(&mr, "uHasRoughMap", 1); }
        else mrec_i(&mr, "uHasRoughMap", 0);
        G3DTexture *htex = (G3DTexture *)g3d_material->height_texture;   /* parallax occlusion mapping (unit 21) */
        if (htex && htex->gl_handle && g3d_material->parallax > 0.0f) {
            g3d_texture_bind(htex, 21); mrec_i(&mr, "uHeightMap", 21);
            mrec_i(&mr, "uHasHeightMap", 1); mrec_f(&mr, "uParallax", g3d_material->parallax);
        } else mrec_i(&mr, "uHasHeightMap", 0);
        glActiveTexture(GL_TEXTURE0);
    } else {
        /* No material: render with white albedo so geometry stays visible */
        mrec_v3(&mr, "uAlbedoColor", vec3_make(1, 1, 1));
        mrec_f(&mr, "uMetallic", 0.0f);
        mrec_f(&mr, "uRoughness", 0.5f);
        mrec_i(&mr, "uTriplanar", 0);
        mrec_f(&mr, "uWorldUV", 0.0f);
        mrec_f(&mr, "uNoTile", 0.0f);
        mrec_i(&mr, "uScreen", 0);
        mrec_i(&mr, "uBiome", 0);
        mrec_i(&mr, "uSplat", 0);
        mrec_v4(&mr, "uTerrainRules", (Vec4){ 0, 0, 0, 0 });
        mrec_f(&mr, "uTranslucency", 0.0f);
        mrec_v4(&mr, "uTerrainDetail", (Vec4){ 0, 40, 0, 0 });
        mrec_i(&mr, "uHasBiomeTex", 0);
        mrec_i(&mr, "uHasWallTex", 0);
        mrec_i(&mr, "uHasNormalMap", 0);
        mrec_i(&mr, "uHasMetalMap", 0);
        mrec_i(&mr, "uHasRoughMap", 0);
        mrec_i(&mr, "uHasHeightMap", 0);
    }

    if (!fresh) {
        /* Ambient light (applied every frame so it never gets lost) */
        g3d_shader_set_vec3(shader, "uAmbientLight",
                            vec3_make(g_renderer.ambient_color[0],
                                      g_renderer.ambient_color[1],
                                      g_renderer.ambient_color[2]));
        g3d_shader_set_float(shader, "uAmbientIntensity", g_renderer.ambient_intensity);

        /* Image based lighting from the sky: irradiance (diffuse) + prefiltered
           chain and BRDF LUT (specular). Units 15..17 — 0..14 are taken by albedo,
           shadow, wall, spot shadows, normal/metal/rough and the biome maps (bound above). */
        g3d_gi_set_uniforms(shader);   /* probe GI (only the ray traced PBR has these uniforms) */
        if (ibl_on) {
            g3d_shader_set_int(shader, "uHasIBL", 1);
            g3d_shader_set_int(shader, "uIrradiance", 15);
            g3d_shader_set_int(shader, "uPrefilter", 16);
            g3d_shader_set_sampler2d(shader, "uBRDFLUT", 17);
            g3d_shader_set_float(shader, "uIBLIntensity", g3d_ibl_intensity());
            g3d_shader_set_float(shader, "uPrefilterMips", g3d_ibl_prefilter_mips());
        } else {
            g3d_shader_set_int(shader, "uHasIBL", 0);
        }
    }
    glActiveTexture(GL_TEXTURE0);

    /* Bind albedo texture (real or 1x1 white fallback) to unit 0 */
    glActiveTexture(GL_TEXTURE0);
#ifdef __vita__
    glBindTexture(GL_TEXTURE_2D, albedo_sel ? albedo_sel->gl_handle : g_renderer.default_white_tex);
#else
    if (albedo_sel) g3d_texture_bind(albedo_sel, 0); else rhi_texture_bind(g_renderer.white_rhi, 0);
    g3d_gi_bind_texture();
#endif

    if (!fresh) {
        /* Camera position for specular */
        Vec3 cam_pos = g_renderer.active_camera->position;
        g3d_shader_set_vec3(shader, "uCameraPosition", cam_pos);
        /* GRAPH render (flip_y) inverts triangle winding -> tell the shader so its
           gl_FrontFacing two-sided normal flip stays correct. */
        g3d_shader_set_int(shader, "uFlipWinding", g_renderer.flip_y);
    }
    mrec_f(&mr, "uOpacity", g_draw_opacity);
    {   /* wetness and puddles (weather): puddles only appear on big meshes (ground, track), not on karts or objects */
        int ground = 0;
        if (wet[1] > 0.001f) {
            float ex = g3d_mesh->aabb_max[0] - g3d_mesh->aabb_min[0], ez = g3d_mesh->aabb_max[2] - g3d_mesh->aabb_min[2];
            float sx = sqrtf(model_matrix.m[0] * model_matrix.m[0] + model_matrix.m[1] * model_matrix.m[1] + model_matrix.m[2] * model_matrix.m[2]);
            float sz = sqrtf(model_matrix.m[8] * model_matrix.m[8] + model_matrix.m[9] * model_matrix.m[9] + model_matrix.m[10] * model_matrix.m[10]);
            ground = (ex * sx > 5.0f && ez * sz > 5.0f);
        }
        if (!fresh) g3d_shader_set_vec4(shader, "uWet", vec4_make(wet[0], wet[1], wet[2], wet[3]));
        mrec_i(&mr, "uWetGround", ground);
        {   float sn = g3d_weather_get_snow() * g_draw_snow; mrec_f(&mr, "uSnow", sn > 1.0f ? 1.0f : sn); }
        {   const float *me = g3d_material ? g3d_material->emissive : NULL;   /* malla (glTF) + material (G3D_MATERIAL_SET_EMISSIVE) */
            mrec_v3(&mr, "uEmissive", vec3_make(g3d_mesh->emissive[0] + (me ? me[0] : 0.0f), g3d_mesh->emissive[1] + (me ? me[1] : 0.0f), g3d_mesh->emissive[2] + (me ? me[2] : 0.0f))); }
        mrec_f(&mr, "uLava", g3d_material ? g3d_material->lava : 0.0f);   /* live lava (G3D_MATERIAL_SET_LAVA) */
        if (g_renderer_phong_rt == 2) {   /* ray traced reflections (PBR variant); G3D_RT_VERREFL=1: the wet ground shows only the reflection */
            static int ver = -1; if (ver < 0) ver = getenv("G3D_RT_VERREFL") != NULL;
            /* with the reflection pass, opaque things leave theirs to it (only transparent ones, glass, trace here) */
            mrec_i(&mr, "uRTRefl", (g3d_renderer_ssr_active() && g_draw_opacity > 0.996f) ? 0 : (ver ? 2 : 1));
        }
        {   extern float g3d_weather_sky_occlusion(void);   /* under a roof: dry and without the sky's light */
            if (wet[0] > 0.001f || wet[1] > 0.001f || g3d_weather_get_snow() > 0.001f || g3d_weather_sky_occlusion() > 0.001f) g3d_weather_roof_bind(shader, 18);
            else g3d_shader_set_float(shader, "uRoofOn", 0.0f); }
    }
    mrec_v3(&mr, "uEntityColor",
                        vec3_make(g_draw_tint[0], g_draw_tint[1], g_draw_tint[2]));

    if (!fresh) {
        /* Main directional light (carries the shadow). "Off" when there is none, so a scene
           with only point/spot lights doesn't get lit by stale uniforms. */
        if (sun) {
            g3d_shader_set_vec3(shader, "uLightDirection", sun->direction);
            g3d_shader_set_vec3(shader, "uLightColor", vec3_make(sun->color[0], sun->color[1], sun->color[2]));
            g3d_shader_set_float(shader, "uLightIntensity", sun->intensity);
        } else {
            g3d_shader_set_vec3(shader, "uLightDirection", vec3_make(0.0f, -1.0f, 0.0f));
            g3d_shader_set_vec3(shader, "uLightColor", vec3_make(1.0f, 1.0f, 1.0f));
            g3d_shader_set_float(shader, "uLightIntensity", 0.0f);
        }
        /* cloud-shadow field on the sun (identical params to the volumetric cloud pass) */
        g3d_shader_set_float(shader, "uTime", (float)g3d_ticks() / 1000.0f);
        g3d_shader_set_vec3(shader, "uSunDir", sun_toward);
        g3d_shader_set_float(shader, "uCloudCover", cl_cover);
        g3d_shader_set_float(shader, "uCloudBase", cl_base);
        g3d_shader_set_float(shader, "uCloudThick", cl_thick);
        g3d_shader_set_float(shader, "uCloudSpeed", cl_speed);
        set_cloud_holes(shader);
        cloud_shadow_bind(shader);
    } else if (g_cl.shadow_rt) rhi_texture_bind(rhi_target_color(g_cl.shadow_rt), G3D_CLOUD_SHADOW_UNIT);

    /* Extra point / spot lights: with the cluster grid (the view of this draw is the main camera's), each pixel walks
       only those of its cell; otherwise (mirrors, reflections, another camera), the 16 that reach the mesh most (MAX_PL). */
    int pl_lightid[G3D_FRAME_PL];
    int npl_total = 0;
    if (clustered) {
        g3d_cluster_bind_textures();
        if (!fresh) {
            g3d_shader_set_int(shader, "uClustered", 1);
            g3d_cluster_bind_uniforms(shader);
            g3d_shader_set_int(shader, "uNumPL", 0);
        }
        glActiveTexture(GL_TEXTURE0);
    } else {
        g3d_shader_set_int(shader, "uClustered", 0);
        int npl = 0;
        int pick[G3D_FRAME_PL];   /* those reaching this mesh, the closest to the camera first */
        int npick = g3d_frame_lights_pick(g3d_mesh->aabb_min, g3d_mesh->aabb_max, model_matrix.m, pick, G3D_FRAME_PL);
        for (int i = 0; i < npick; i++) {
            const G3DFrameLight *l = g3d_frame_light(pick[i]);
            if (!l) continue;

            pl_lightid[npl] = l->lid;   /* remember which light is in this slot (-1 = automatic, no shadow) */

            char name[32];
            snprintf(name, sizeof(name), "uPLType[%d]", npl);
            g3d_shader_set_int(shader, name, l->type);
            snprintf(name, sizeof(name), "uPLPos[%d]", npl);
            g3d_shader_set_vec3(shader, name, l->pos);
            snprintf(name, sizeof(name), "uPLDir[%d]", npl);
            g3d_shader_set_vec3(shader, name, l->dir);
            snprintf(name, sizeof(name), "uPLCol[%d]", npl);
            g3d_shader_set_vec3(shader, name,
                                vec3_make(l->col[0], l->col[1], l->col[2]));
            snprintf(name, sizeof(name), "uPLInt[%d]", npl);
            g3d_shader_set_float(shader, name, l->intensity);
            snprintf(name, sizeof(name), "uPLRange[%d]", npl);
            g3d_shader_set_float(shader, name, l->range);

            /* Cone: cone_angle is the full angle in degrees; inner = 0.85*outer */
            float outer = (l->cone > 0.5f) ? l->cone : 40.0f;
            float cos_out = cosf(outer * 0.5f * 3.14159265f / 180.0f);
            float cos_in = cosf(outer * 0.5f * 0.75f * 3.14159265f / 180.0f);
            snprintf(name, sizeof(name), "uPLCosOut[%d]", npl);
            g3d_shader_set_float(shader, name, cos_out);
            snprintf(name, sizeof(name), "uPLCosIn[%d]", npl);
            g3d_shader_set_float(shader, name, cos_in);
            npl++;
        }
        g3d_shader_set_int(shader, "uNumPL", npl);
        npl_total = npl;
        {   static int dbg = -1, n_ = 0; if (dbg < 0) dbg = getenv("G3D_LIGHTS_DEBUG") != NULL;
            if (dbg && (n_++ % 3000) == 0) {
                fprintf(stderr, "G3D-LIGHTS: total=%d npl=%d\n", light_count, npl);
                for (int i = 0; i < light_count; i++) { G3DLight *l = g3d_light_impl_get(light_ids[i]);
                    if (l) fprintf(stderr, "  light %d type=%d active=%d int=%.2f range=%.1f pos=%.1f,%.1f,%.1f\n", light_ids[i], (int)l->type, (int)l->active, l->intensity, l->range, l->position.x, l->position.y, l->position.z); }
            } }
    }

    /* Shadow mapping: bind the depth map (unit 1) and the light-space matrix */
#ifdef __vita__
    mrec_i(&mr, "uShadowMap", 1);       /* always: the sampler cannot stay on the color unit */
    mrec_f(&mr, "uExposure", g_renderer.exposure);
#endif
    if (g_renderer.shadow_enabled) {
#ifdef __vita__
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g_renderer.shadow_texture);
#else
        rhi_texture_bind(rhi_target_color(g_renderer.shadow_rt), 1);
#endif
        if (!fresh) {
            g3d_shader_set_sampler2d(shader, "uShadowMap", 1);
            g3d_shader_set_mat4(shader, "uLightSpaceMatrix",
                                g_renderer.light_space_matrix);
            g3d_shader_set_mat4(shader, "uLightSpaceMatrix2",
                                g_renderer.light_space_matrix2);
            g3d_shader_set_int(shader, "uCastShadow", 1);
            g3d_shader_set_int(shader, "uRTShadow", g_renderer_phong_rt != 0);
        }
        glActiveTexture(GL_TEXTURE0);
    } else if (!fresh) {
        g3d_shader_set_int(shader, "uCastShadow", 0);
    }

    /* Dynamic shadow maps (units 4..7): up to 4 torches/spotlights, each shadowing the
       point-light slot whose id matches. */
    /* (their uniforms with the view's, except without the grid: then each mesh has its own light slots) */
    int spot_u = !fresh || !clustered;
    if (nsc > 0) {
        if (spot_u) {
            g3d_shader_set_int(shader, "uSpotShadowEnabled", 1);
            g3d_shader_set_int(shader, "uNumShadowCasters", nsc);
        }
        for (int k = 0; k < nsc; k++) {
            char name[40];
#ifdef G3D_SPOT_ARRAY
            if (k == 0) {
                rhi_texture_bind(g_renderer.spot_rhi, 4);
                if (spot_u) g3d_shader_set_sampler2d(shader, "uSpotShadowMap", 4);
            }
#else
            rhi_texture_bind(rhi_target_color(g_renderer.spot_rt[k]), 4 + k);
            if (spot_u) { snprintf(name, sizeof(name), "uSpotShadowMap[%d]", k); g3d_shader_set_sampler2d(shader, name, 4 + k); }
#endif
            if (!spot_u) continue;
            /* find this caster's slot in the uPL arrays (with clusters, its index in the grid) */
            int slot = -1;
            if (clustered) slot = g3d_cluster_light_slot(g_renderer.shadow_caster_id[k]);
            else for (int p = 0; p < npl_total; p++)
                if (pl_lightid[p] == g_renderer.shadow_caster_id[k]) { slot = p; break; }
            snprintf(name, sizeof(name), "uSpotLightSpaceMatrix[%d]", k);
            g3d_shader_set_mat4(shader, name, g_renderer.spot_light_space_matrix[k]);
            snprintf(name, sizeof(name), "uCasterSlot[%d]", k);
            g3d_shader_set_int(shader, name, slot);
        }
        glActiveTexture(GL_TEXTURE0);
    } else {
        if (!fresh) {
            g3d_shader_set_int(shader, "uSpotShadowEnabled", 0);
            g3d_shader_set_int(shader, "uNumShadowCasters", 0);
        }
#ifdef G3D_SPOT_ARRAY
        /* an unassigned sampler2DArray points to unit 0, where there is a 2D texture: GL rejects it when drawing */
        rhi_texture_bind(g_renderer.spot_rhi, 4);
        if (!fresh) g3d_shader_set_sampler2d(shader, "uSpotShadowMap", 4);
        glActiveTexture(GL_TEXTURE0);
#endif
    }

#ifndef G3D_SPOT_ARRAY
    /* Every element of uSpotShadowMap[] needs a 2D map, also the ones the shader will not read: an unset sampler
       points to unit 0, which may hold a cube map, and Vulkan rejects that when drawing. */
    {
        int used = nsc;
        if (used < G3D_MAX_SC && g_renderer.spot_rt[0]) {
            rhi_texture_bind(rhi_target_color(g_renderer.spot_rt[0]), 4);
            for (int k = used; k < G3D_MAX_SC && !fresh; k++) {
                char name[40];
                snprintf(name, sizeof(name), "uSpotShadowMap[%d]", k);
                g3d_shader_set_sampler2d(shader, name, 4);
            }
            glActiveTexture(GL_TEXTURE0);
        }
    }
#endif

    if (!fresh) {
        /* Clip plane (used by the reflection pass to drop geometry behind a mirror) */
        g3d_shader_set_int(shader, "uClipEnable", g_renderer.clip_enabled);
        g3d_shader_set_vec4(shader, "uClipPlane",
                            vec4_make(g_renderer.clip_plane[0], g_renderer.clip_plane[1],
                                      g_renderer.clip_plane[2], g_renderer.clip_plane[3]));

        /* Linear fog */
        g3d_shader_set_int(shader, "uFogEnabled", g_renderer.fog_enabled);
        if (g_renderer.fog_enabled) {
            g3d_shader_set_vec3(shader, "uFogColor",
                                vec3_make(g_renderer.fog_color[0],
                                          g_renderer.fog_color[1],
                                          g_renderer.fog_color[2]));
            g3d_shader_set_float(shader, "uFogStart", g_renderer.fog_start);
            g3d_shader_set_float(shader, "uFogEnd", g_renderer.fog_end);
        }
    }

    /* TOON OUTLINE: the black shell is an enlarged copy of the model. Drawn
       normally, it hides it completely. Drawing it culling the FRONT faces only
       its back faces are seen, which the model itself hides except at the edge
       -> the black outline of the silhouette remains. */
    int outline_cull = (g3d_material && g3d_material->outline);
    if (outline_cull) {
        rhi_set_cull(RHI_CULL_FRONT);
    }

    /* Bind and render mesh */
    int screen = g3d_material && g3d_material->screen;
    if (screen) { rhi_set_depth_bias(-1.0f, -8.0f); }   /* wins over the panel behind at any distance */
    mrec_send(shader, &mr);   /* the material's and the draw's own uniforms, only if they changed (see mrec_send) */
    rhi_draw_indexed(draw_geo, RHI_TOPO_TRIANGLES, g3d_mesh->index_count, 0);
    if (screen) { rhi_set_depth_bias(0.0f, 0.0f); }
    rhi_geometry_unbind();

    if (outline_cull) {                 /* restore the culling state */
        rhi_set_cull(g_backface_cull ? RHI_CULL_BACK : RHI_CULL_NONE);
    }

#endif

    g_renderer.draw_calls++;
    g_renderer.triangles_rendered += g3d_mesh->index_count / 3;
}

/* ============================================================================
   LIGHTING
   ============================================================================
 */

/* G3D_SET_FOG_SKY: how much the fog color follows the sky color at the horizon (0 = the requested color, 1 = the sky's).
   With a big world far things end up in the fog color; if it is not the sky's, a band of another color remains. */
static float g_fog_user[3] = { 0.6f, 0.7f, 0.8f };
static float g_fog_sky = 0.0f;
static void fog_apply_sky(void) {
    float sc[3];
    extern int g3d_sky_horizon_color(float out[3]);
    for (int i = 0; i < 3; i++) g_renderer.fog_color[i] = g_fog_user[i];
    if (g_fog_sky > 0.0f && g3d_sky_horizon_color(sc))
        for (int i = 0; i < 3; i++) g_renderer.fog_color[i] = g_fog_user[i] + (sc[i] - g_fog_user[i]) * g_fog_sky;
}
void g3d_renderer_set_fog_sky(float amount) {
    g_fog_sky = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    fog_apply_sky();
}

void g3d_renderer_set_fog(int enabled, Vec3 color, float start, float end) {
    g_renderer.fog_enabled = enabled;
    g_fog_user[0] = color.x; g_fog_user[1] = color.y; g_fog_user[2] = color.z;
    fog_apply_sky();
    g_renderer.fog_start = start;
    g_renderer.fog_end = end;
}

void g3d_renderer_get_fog(int *enabled, Vec3 *color, float *start, float *end) {
    if (enabled) *enabled = g_renderer.fog_enabled;
    if (color)   *color   = vec3_make(g_renderer.fog_color[0], g_renderer.fog_color[1], g_renderer.fog_color[2]);
    if (start)   *start   = g_renderer.fog_start;
    if (end)     *end     = g_renderer.fog_end;
}

void g3d_renderer_set_ambient_light(Vec3 color, float intensity) {
    /* Store it; render_mesh applies it every frame (robust against the shader
       program state being changed between frames). */
    g_renderer.ambient_color[0] = color.x;
    g_renderer.ambient_color[1] = color.y;
    g_renderer.ambient_color[2] = color.z;
    g_renderer.ambient_intensity = intensity;
}

void g3d_renderer_set_directional_light(Vec3 direction, Vec3 color,
                                        float intensity) {
    if (!g_renderer.phong_shader)
        return;

    G3DShaderProgram *shader = (G3DShaderProgram *)g_renderer.phong_shader;
    view_consts_forget();   /* it writes one of the view's uniforms */
    g3d_shader_use(shader);
    g3d_shader_set_vec3(shader, "uLightDirection", direction);
    g3d_shader_set_vec3(shader, "uLightColor", color);
    g3d_shader_set_float(shader, "uLightIntensity", intensity);
}

/* ============================================================================
   STATISTICS
   ============================================================================
 */

/* Adding to the counter from other subsystems. Instancing drew thousands of
   copies without showing up in the statistics: the counter said "1 draw" in a
   forest of 3585 palm trees, which is worse than having no counter. */
void g3d_renderer_add_stats(uint32_t calls, uint32_t triangles) {
    g_renderer.draw_calls += calls;
    g_renderer.triangles_rendered += triangles;
}

uint32_t g3d_renderer_get_draw_calls(void) {
    return g_renderer.draw_calls;
}

uint32_t g3d_renderer_get_triangle_count(void) {
    return g_renderer.triangles_rendered;
}

uint32_t g3d_renderer_get_culled_entities(void) {
    return g_renderer.entities_culled;
}

/* ============================================================================
   DEBUG VISUALIZATION
   ============================================================================
 */

void g3d_renderer_draw_bounding_box(Vec3 min, Vec3 max, Vec3 color) {
    /* TODO: Debug visualization of bounding box */
}

void g3d_renderer_draw_frustum(G3DCamera *camera, Vec3 color) {
    /* TODO: Debug visualization of camera frustum */
}

/* ---- effects clock ---- */
static double g_clk_ms = 0.0; static Uint32 g_clk_real = 0; static float g_clk_scale = 1.0f;
unsigned int g3d_ticks(void) {
    Uint32 r = SDL_GetTicks();
    if (!g_clk_real) { g_clk_real = r; g_clk_ms = (double)r; }
    g_clk_ms += (double)(Uint32)(r - g_clk_real) * (double)g_clk_scale;
    g_clk_real = r;
    return (unsigned int)g_clk_ms;
}
void g3d_set_time_scale(float s) { g3d_ticks(); g_clk_scale = s < 0.0f ? 0.0f : (s > 8.0f ? 8.0f : s); }
float g3d_get_time_scale(void) { return g_clk_scale; }
