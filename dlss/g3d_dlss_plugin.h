/*
 * g3d_dlss_plugin.h - Interface between libmod_3d and the optional DLSS plugin (libg3d_dlss.so / g3d_dlss.dll).
 *
 * The plugin is the only piece that uses NVIDIA's DLSS SDK (its own license, not free): it is built separately only if
 * the SDK is in vendor/dlss_sdk and libmod_3d loads it at run time. Without it, the engine uses FSR 3.1.
 * This header is C only and includes nothing from NVIDIA. Resources are Vulkan objects (VkImage/VkImageView/VkFormat).
 */
#ifndef G3D_DLSS_PLUGIN_H
#define G3D_DLSS_PLUGIN_H

#include <stdint.h>

#define G3D_DLSS_PLUGIN_VERSION 1

/* quality: like G3D_SET_DLSS */
enum { G3D_DLSS_DLAA = 0, G3D_DLSS_QUALITY = 1, G3D_DLSS_BALANCED = 2, G3D_DLSS_PERFORMANCE = 3, G3D_DLSS_ULTRA_PERFORMANCE = 4 };

typedef struct { uint64_t image, view; uint32_t vk_format, w, h; } g3d_dlssp_res;

typedef struct {
    void *instance, *physical, *device;              /* VkInstance, VkPhysicalDevice, VkDevice */
    void *get_instance_proc_addr, *get_device_proc_addr;
    const char *search_dir;                          /* folder with libnvidia-ngx-dlss.so (the plugin's) */
    const char *data_dir;                            /* folder for NGX logs */
} g3d_dlssp_init_info;

typedef struct {
    void *cmdbuf;                                    /* VkCommandBuffer recording, outside passes */
    g3d_dlssp_res color, depth, motion, output;      /* HDR color, depth, RG16F vectors in UV (previous - current), storage output */
    int render_w, render_h, out_w, out_h, quality;
    float jitter_x, jitter_y;                        /* jitter in render pixels */
    float mv_scale_x, mv_scale_y;                    /* from vector units to render pixels */
    float dt_ms;
    int reset, depth_inverted;
    int model;                                       /* 0 = NVIDIA's choice, 1 = light (CNN), 2 = transformer */
} g3d_dlssp_eval;

typedef int  (*g3d_dlssp_version_fn)(void);
typedef int  (*g3d_dlssp_init_fn)(const g3d_dlssp_init_info *info);           /* 0 = DLSS disponible */
typedef int  (*g3d_dlssp_render_size_fn)(int out_w, int out_h, int quality, int *render_w, int *render_h);
typedef int  (*g3d_dlssp_evaluate_fn)(const g3d_dlssp_eval *e);               /* 0 = ok */
typedef void (*g3d_dlssp_shutdown_fn)(void);

#endif
