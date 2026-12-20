/*
 * g3d_dlss_plugin.h - Interfaz entre libmod_3d y el complemento opcional de DLSS (libg3d_dlss.so / g3d_dlss.dll).
 *
 * El complemento es la unica pieza que usa el SDK de DLSS de NVIDIA (licencia propia, no libre): se compila aparte solo si
 * el SDK esta en vendor/dlss_sdk y libmod_3d lo carga en tiempo de ejecucion. Sin el, el motor usa FSR 3.1.
 * Esta cabecera es solo C y no incluye nada de NVIDIA. Los recursos son objetos de Vulkan (VkImage/VkImageView/VkFormat).
 */
#ifndef G3D_DLSS_PLUGIN_H
#define G3D_DLSS_PLUGIN_H

#include <stdint.h>

#define G3D_DLSS_PLUGIN_VERSION 1

/* calidad: como G3D_SET_DLSS */
enum { G3D_DLSS_DLAA = 0, G3D_DLSS_QUALITY = 1, G3D_DLSS_BALANCED = 2, G3D_DLSS_PERFORMANCE = 3, G3D_DLSS_ULTRA_PERFORMANCE = 4 };

typedef struct { uint64_t image, view; uint32_t vk_format, w, h; } g3d_dlssp_res;

typedef struct {
    void *instance, *physical, *device;              /* VkInstance, VkPhysicalDevice, VkDevice */
    void *get_instance_proc_addr, *get_device_proc_addr;
    const char *search_dir;                          /* carpeta con libnvidia-ngx-dlss.so (la del complemento) */
    const char *data_dir;                            /* carpeta para los registros de NGX */
} g3d_dlssp_init_info;

typedef struct {
    void *cmdbuf;                                    /* VkCommandBuffer grabando, fuera de pasadas */
    g3d_dlssp_res color, depth, motion, output;      /* color HDR, profundidad, vectores RG16F en UV (anterior - actual), salida de almacenamiento */
    int render_w, render_h, out_w, out_h, quality;
    float jitter_x, jitter_y;                        /* desplazamiento en pixeles del render */
    float mv_scale_x, mv_scale_y;                    /* de las unidades de los vectores a pixeles del render */
    float dt_ms;
    int reset, depth_inverted;
    int model;                                       /* 0 = el que elige NVIDIA, 1 = ligero (CNN), 2 = transformer */
} g3d_dlssp_eval;

typedef int  (*g3d_dlssp_version_fn)(void);
typedef int  (*g3d_dlssp_init_fn)(const g3d_dlssp_init_info *info);           /* 0 = DLSS disponible */
typedef int  (*g3d_dlssp_render_size_fn)(int out_w, int out_h, int quality, int *render_w, int *render_h);
typedef int  (*g3d_dlssp_evaluate_fn)(const g3d_dlssp_eval *e);               /* 0 = ok */
typedef void (*g3d_dlssp_shutdown_fn)(void);

#endif
