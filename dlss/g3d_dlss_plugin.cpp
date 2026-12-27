/*
 * g3d_dlss_plugin.cpp - Complemento de DLSS (Super Resolution / DLAA) para libmod_3d, sobre el SDK de NVIDIA para Vulkan.
 * Se compila solo con el SDK presente (vendor/dlss_sdk) y se distribuye como binario aparte, con libnvidia-ngx-dlss.so al lado.
 * La interfaz con el motor esta en g3d_dlss_plugin.h.
 */
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <string>
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
extern "C" {
#include "g3d_dlss_plugin.h"
}

#if defined(_WIN32)
#define G3D_EXPORT extern "C" __declspec(dllexport)
#else
#define G3D_EXPORT extern "C" __attribute__((visibility("default")))
#endif

static const char *PROJECT_ID = "c79cbf8b-e1f7-4ae4-a788-c94e4e997d13";   /* identificador de proyecto de libmod_3d (motor propio) */

static struct {
    int ready;
    VkDevice dev;
    PFN_vkDeviceWaitIdle wait_idle;
    NVSDK_NGX_Parameter *params;
    NVSDK_NGX_Handle *feature;
    int rw, rh, ow, oh, quality, inverted, model;   /* con lo que se creo la funcion */
} D;

static std::wstring widen(const char *s) {
    std::wstring w; if (!s) return w;
    size_t n = mbstowcs(NULL, s, 0); if (n == (size_t)-1) { for (; *s; s++) w.push_back((wchar_t)(unsigned char)*s); return w; }
    w.resize(n); mbstowcs(&w[0], s, n + 1); return w;
}
static NVSDK_NGX_PerfQuality_Value perf_value(int q) {
    switch (q) {
        case G3D_DLSS_DLAA: return NVSDK_NGX_PerfQuality_Value_DLAA;
        case G3D_DLSS_QUALITY: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case G3D_DLSS_BALANCED: return NVSDK_NGX_PerfQuality_Value_Balanced;
        case G3D_DLSS_PERFORMANCE: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
        default: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    }
}

G3D_EXPORT int g3d_dlssp_version(void) { return G3D_DLSS_PLUGIN_VERSION; }

G3D_EXPORT int g3d_dlssp_init(const g3d_dlssp_init_info *in) {
    if (D.ready) return 0;
    if (!in || !in->instance || !in->physical || !in->device) return -1;
    std::wstring sdir = widen(in->search_dir ? in->search_dir : "."), ddir = widen(in->data_dir ? in->data_dir : ".");
    const wchar_t *paths[1] = { sdir.c_str() };
    NVSDK_NGX_FeatureCommonInfo ci; memset(&ci, 0, sizeof(ci));
    ci.PathListInfo.Path = paths; ci.PathListInfo.Length = 1;
    ci.LoggingInfo.MinimumLoggingLevel = getenv("G3D_DLSS_LOG") ? NVSDK_NGX_LOGGING_LEVEL_ON : NVSDK_NGX_LOGGING_LEVEL_OFF;
    VkInstance inst = (VkInstance)in->instance; VkPhysicalDevice pd = (VkPhysicalDevice)in->physical; VkDevice dev = (VkDevice)in->device;
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)in->get_instance_proc_addr;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)in->get_device_proc_addr;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", ddir.c_str(), inst, pd, dev, gipa, gdpa, &ci);
    if (NVSDK_NGX_FAILED(r)) { fprintf(stderr, "G3D: DLSS: NGX no arranco (0x%x)\n", (unsigned)r); return -1; }
    NVSDK_NGX_Parameter *p = NULL;
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&p);
    if (NVSDK_NGX_FAILED(r) || !p) { fprintf(stderr, "G3D: DLSS: sin parametros (0x%x)\n", (unsigned)r); NVSDK_NGX_VULKAN_Shutdown1(dev); return -1; }
    int avail = 0, upd = 0;
    p->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &avail);
    p->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &upd);
    if (!avail) {
        fprintf(stderr, "G3D: DLSS is not available on this GPU%s\n", upd ? " (a newer driver is needed)" : "");
        NVSDK_NGX_VULKAN_DestroyParameters(p); NVSDK_NGX_VULKAN_Shutdown1(dev); return -1;
    }
    D.dev = dev; D.params = p; D.wait_idle = (PFN_vkDeviceWaitIdle)gdpa(dev, "vkDeviceWaitIdle");
    D.ready = 1;
    return 0;
}

G3D_EXPORT int g3d_dlssp_render_size(int ow, int oh, int quality, int *rw, int *rh) {
    if (!D.ready || ow <= 0 || oh <= 0) return -1;
    if (quality == G3D_DLSS_DLAA) { *rw = ow; *rh = oh; return 0; }
    unsigned w = 0, h = 0, xw, xh, nw, nh; float sh = 0.0f;
    NVSDK_NGX_Result r = NGX_DLSS_GET_OPTIMAL_SETTINGS(D.params, (unsigned)ow, (unsigned)oh, perf_value(quality), &w, &h, &xw, &xh, &nw, &nh, &sh);
    if (NVSDK_NGX_FAILED(r) || !w || !h) return -1;
    *rw = (int)w; *rh = (int)h;
    return 0;
}

static void release_feature(void) {
    if (!D.feature) return;
    if (D.wait_idle) D.wait_idle(D.dev);
    NVSDK_NGX_VULKAN_ReleaseFeature(D.feature); D.feature = NULL;
}

static NVSDK_NGX_Resource_VK res(const g3d_dlssp_res *r, int depth, bool rw) {
    VkImageSubresourceRange sr = { (VkImageAspectFlags)(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
    return NVSDK_NGX_Create_ImageView_Resource_VK((VkImageView)r->view, (VkImage)r->image, sr, (VkFormat)r->vk_format, r->w, r->h, rw);
}

G3D_EXPORT int g3d_dlssp_evaluate(const g3d_dlssp_eval *e) {
    if (!D.ready || !e || !e->cmdbuf) return -1;
    VkCommandBuffer cb = (VkCommandBuffer)e->cmdbuf;
    int reset = e->reset;
    if (!D.feature || D.rw != e->render_w || D.rh != e->render_h || D.ow != e->out_w || D.oh != e->out_h || D.quality != e->quality || D.inverted != e->depth_inverted || D.model != e->model) {
        release_feature();
        NVSDK_NGX_DLSS_Create_Params cp; memset(&cp, 0, sizeof(cp));
        cp.Feature.InWidth = (unsigned)e->render_w; cp.Feature.InHeight = (unsigned)e->render_h;
        cp.Feature.InTargetWidth = (unsigned)e->out_w; cp.Feature.InTargetHeight = (unsigned)e->out_h;
        cp.Feature.InPerfQualityValue = perf_value(e->quality);
        cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure
                                | (e->depth_inverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0);
        {   /* G3D_DLSS_PRESET=E/F/J/K/L/M: modelo de red (por omision el que elige NVIDIA para cada calidad) */
            const char *ps = getenv("G3D_DLSS_PRESET");
            unsigned pv = e->model == 1 ? NVSDK_NGX_DLSS_Hint_Render_Preset_E : e->model == 2 ? NVSDK_NGX_DLSS_Hint_Render_Preset_K : NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
            if (ps && *ps >= 'A' && *ps <= 'O') pv = (unsigned)(*ps - 'A' + 1);
            const char *names[] = { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality };
            for (int i = 0; i < 6; i++) D.params->Set(names[i], pv);
        }
        NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT(cb, 1, 1, &D.feature, D.params, &cp);
        if (NVSDK_NGX_FAILED(r) || !D.feature) { fprintf(stderr, "G3D: DLSS: cannot create the feature (0x%x)\n", (unsigned)r); D.feature = NULL; return -1; }
        D.rw = e->render_w; D.rh = e->render_h; D.ow = e->out_w; D.oh = e->out_h; D.quality = e->quality; D.inverted = e->depth_inverted; D.model = e->model;
        fprintf(stderr, "G3D: DLSS %dx%d -> %dx%d (calidad %d, modelo %d)\n", D.rw, D.rh, D.ow, D.oh, D.quality, D.model);
        reset = 1;
    }
    NVSDK_NGX_Resource_VK c = res(&e->color, 0, false), d = res(&e->depth, 1, false), m = res(&e->motion, 0, false), o = res(&e->output, 0, true);
    NVSDK_NGX_VK_DLSS_Eval_Params ep; memset(&ep, 0, sizeof(ep));
    ep.Feature.pInColor = &c; ep.Feature.pInOutput = &o;
    ep.pInDepth = &d; ep.pInMotionVectors = &m;
    ep.InJitterOffsetX = e->jitter_x; ep.InJitterOffsetY = e->jitter_y;
    ep.InRenderSubrectDimensions.Width = (unsigned)e->render_w; ep.InRenderSubrectDimensions.Height = (unsigned)e->render_h;
    ep.InReset = reset;
    ep.InMVScaleX = e->mv_scale_x; ep.InMVScaleY = e->mv_scale_y;
    ep.InPreExposure = 1.0f; ep.InExposureScale = 1.0f;
    ep.InFrameTimeDeltaInMsec = e->dt_ms;
    NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cb, D.feature, D.params, &ep);
    if (NVSDK_NGX_FAILED(r)) { fprintf(stderr, "G3D: DLSS: evaluate failed (0x%x)\n", (unsigned)r); return -1; }
    return 0;
}

G3D_EXPORT void g3d_dlssp_shutdown(void) {
    if (!D.ready) return;
    release_feature();
    if (D.params) NVSDK_NGX_VULKAN_DestroyParameters(D.params);
    NVSDK_NGX_VULKAN_Shutdown1(D.dev);
    memset(&D, 0, sizeof(D));
}
