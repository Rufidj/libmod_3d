/*
 * libmod_3d_dlss.c - Carga el complemento de DLSS (dlss/g3d_dlss_plugin.h) y le pasa los recursos del RHI de Vulkan.
 * Aqui no hay nada del SDK de NVIDIA: si el complemento no esta, o no hay Vulkan, o la GPU no tiene DLSS, no se activa.
 *   G3D_DLSS=0/1        fuerza apagado / encendido
 *   G3D_DLSS_PLUGIN=... ruta del complemento (por omision, junto a este modulo)
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   /* dladdr */
#endif
#include "libmod_3d_dlss.h"
#include "libmod_3d_log.h"
#include "libmod_3d_rhi.h"
#include "../dlss/g3d_dlss_plugin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(G3D_HAVE_VULKAN) && !defined(__vita__) && !defined(__PROSPERO__)
#define G3D_DLSS_LOADER 1
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define G3D_DLSS_LIBNAME "g3d_dlss.dll"
static void *dl_open(const char *p) { return (void *)LoadLibraryA(p); }
static void *dl_sym(void *l, const char *n) { return (void *)GetProcAddress((HMODULE)l, n); }
static void dl_close(void *l) { FreeLibrary((HMODULE)l); }
static const char *dl_error(void) { static char b[48]; snprintf(b, sizeof(b), "LoadLibrary: error %lu", (unsigned long)GetLastError()); return b; }
/* ruta de este modulo (libg3dnative.dll / libmod3_3d.dll), para buscar el complemento a su lado */
static int dl_self_path(char *out, size_t n) {
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(void *)&dl_self_path, &m)) return 0;
    DWORD k = GetModuleFileNameA(m, out, (DWORD)n);
    return k > 0 && k < n;
}
#else
#include <dlfcn.h>
#define G3D_DLSS_LIBNAME "libg3d_dlss.so"
static void *dl_open(const char *p) { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
static void *dl_sym(void *l, const char *n) { return dlsym(l, n); }
static void dl_close(void *l) { dlclose(l); }
static const char *dl_error(void) { return dlerror(); }
static int dl_self_path(char *out, size_t n) {
    Dl_info di;
    if (!dladdr((void *)&dl_self_path, &di) || !di.dli_fname) return 0;
    snprintf(out, n, "%s", di.dli_fname);
    return 1;
}
#endif
/* deja en p solo la carpeta (acepta / y \\) */
static void dl_dirname(char *p) {
    char *a = strrchr(p, '/'), *b = strrchr(p, '\\');
    if (b && (!a || b > a)) a = b;
    if (a) *a = 0; else snprintf(p, 2, ".");
}
#endif

static struct {
    int on, quality, reset_req, model;
    int state;                 /* 0 = sin probar, 1 = listo, -1 = no disponible */
    void *lib;
    g3d_dlssp_render_size_fn render_size;
    g3d_dlssp_evaluate_fn evaluate;
    g3d_dlssp_shutdown_fn shutdown;
    rhi_texture *out;
    int ow, oh;
} S = { 0, 1, 1 };

void g3d_dlss_set(int on, int quality) {
    int o = on ? 1 : 0;
    if (o != S.on || quality != S.quality) S.reset_req = 1;
    S.on = o;
    S.quality = quality < 0 ? 0 : (quality > 4 ? 4 : quality);
}
void g3d_dlss_reset(void) { S.reset_req = 1; }
void g3d_dlss_set_model(int m) { S.model = m < 0 ? 0 : (m > 2 ? 2 : m); }

float g3d_dlss_quality_scale(int q) {
    static const float k[5] = { 1.0f, 0.667f, 0.58f, 0.5f, 0.333f };
    return k[q < 0 ? 0 : (q > 4 ? 4 : q)];
}

#ifdef G3D_DLSS_LOADER
static int try_load(void) {
    rhi_vk_native_info ni;
    if (rhi_vk_native(&ni) != 0) return 0;                       /* no es Vulkan */
    if (!ni.upscaler_exts) { g3d_log(G3D_LOG_WARN, "DLSS: the Vulkan device lacks the extensions it needs (not NVIDIA?)\n"); return 0; }
    char path[1024] = "", dir[1024] = ".";
    const char *e = getenv("G3D_DLSS_PLUGIN");
    if (e && *e) snprintf(path, sizeof(path), "%s", e);
    else {
        if (dl_self_path(dir, sizeof(dir))) dl_dirname(dir);
        snprintf(path, sizeof(path), "%s/" G3D_DLSS_LIBNAME, dir);
    }
    snprintf(dir, sizeof(dir), "%s", path); dl_dirname(dir);
    S.lib = dl_open(path);
    if (!S.lib) { g3d_log(G3D_LOG_WARN, "DLSS: the plugin is missing (%s)\n", dl_error()); return 0; }
    g3d_dlssp_version_fn ver = (g3d_dlssp_version_fn)dl_sym(S.lib, "g3d_dlssp_version");
    g3d_dlssp_init_fn init = (g3d_dlssp_init_fn)dl_sym(S.lib, "g3d_dlssp_init");
    S.render_size = (g3d_dlssp_render_size_fn)dl_sym(S.lib, "g3d_dlssp_render_size");
    S.evaluate = (g3d_dlssp_evaluate_fn)dl_sym(S.lib, "g3d_dlssp_evaluate");
    S.shutdown = (g3d_dlssp_shutdown_fn)dl_sym(S.lib, "g3d_dlssp_shutdown");
    if (!ver || !init || !S.render_size || !S.evaluate || !S.shutdown || ver() != G3D_DLSS_PLUGIN_VERSION) {
        g3d_log(G3D_LOG_WARN, "DLSS: the plugin is from another version\n"); dl_close(S.lib); S.lib = NULL; return 0;
    }
    g3d_dlssp_init_info ii = { ni.instance, ni.physical, ni.device, ni.get_instance_proc_addr, ni.get_device_proc_addr, dir, dir };
    if (init(&ii) != 0) { dl_close(S.lib); S.lib = NULL; return 0; }
    g3d_log(G3D_LOG_INFO, "DLSS ready (%s)\n", path);
    return 1;
}
#endif

int g3d_dlss_available(void) {
    if (S.state == 0) {
        S.state = -1;
#ifdef G3D_DLSS_LOADER
        const char *e = getenv("G3D_DLSS");
        if (!(e && atoi(e) == 0) && try_load()) S.state = 1;
#endif
    }
    return S.state == 1;
}
int g3d_dlss_enabled(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("G3D_DLSS"); env = e ? (atoi(e) ? 1 : 0) : -2; if (env == 1) S.on = 1; }
    if (env == 0 || !S.on) return 0;
    return g3d_dlss_available();
}
float g3d_dlss_scale(int dw, int dh) {
    int rw = 0, rh = 0;
    if (g3d_dlss_available() && dw > 0 && dh > 0 && S.render_size(dw, dh, S.quality, &rw, &rh) == 0 && rw > 0) return (float)rw / (float)dw;
    return g3d_dlss_quality_scale(S.quality);
}

void *g3d_dlss_dispatch(void *color, void *depth, void *motion, int rw, int rh, int ow, int oh, float jx, float jy, float dt, int reset) {
#ifdef G3D_DLSS_LOADER
    if (!g3d_dlss_enabled() || !color || !depth || !motion || rw <= 0 || rh <= 0 || ow <= 0 || oh <= 0) return NULL;
    if (!S.out || S.ow != ow || S.oh != oh) {
        if (S.out) rhi_texture_destroy(S.out);
        rhi_texture_desc d = { 0 };
        d.format = RHI_FMT_RGBA16F; d.width = (uint32_t)ow; d.height = (uint32_t)oh; d.mip_levels = 1;
        d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.mip_mode = RHI_MIP_NONE;
        d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP; d.storage = 1;
        S.out = rhi_texture_create(&d); S.ow = ow; S.oh = oh;
        if (!S.out) return NULL;
        S.reset_req = 1;
    }
    g3d_dlssp_eval ev; memset(&ev, 0, sizeof(ev));
    rhi_texture *rd[3] = { (rhi_texture *)color, (rhi_texture *)depth, (rhi_texture *)motion }, *wr[1] = { S.out };
    g3d_dlssp_res *rs[4] = { &ev.color, &ev.depth, &ev.motion, &ev.output };
    rhi_texture *ts[4] = { rd[0], rd[1], rd[2], S.out };
    for (int i = 0; i < 4; i++) if (rhi_vk_texture_native(ts[i], &rs[i]->image, &rs[i]->view, &rs[i]->vk_format, &rs[i]->w, &rs[i]->h) != 0) return NULL;
    ev.cmdbuf = rhi_vk_external_begin(rd, 3, wr, 1);
    if (!ev.cmdbuf) return NULL;
    ev.render_w = rw; ev.render_h = rh; ev.out_w = ow; ev.out_h = oh; ev.quality = S.quality; ev.model = S.model;
    ev.jitter_x = jx; ev.jitter_y = jy;
    ev.mv_scale_x = (float)rw; ev.mv_scale_y = (float)rh;      /* los vectores vienen en UV */
    ev.dt_ms = dt * 1000.0f;
    ev.reset = reset || S.reset_req;
    S.reset_req = 0;
    int r = S.evaluate(&ev);
    rhi_vk_external_end();
    if (r != 0) { g3d_log(G3D_LOG_WARN, "DLSS: disabled\n"); S.state = -1; return NULL; }
    return S.out;
#else
    (void)color; (void)depth; (void)motion; (void)rw; (void)rh; (void)ow; (void)oh; (void)jx; (void)jy; (void)dt; (void)reset;
    return NULL;
#endif
}

void g3d_dlss_shutdown(void) {
    if (S.out) { rhi_texture_destroy(S.out); S.out = NULL; }
#ifdef G3D_DLSS_LOADER
    if (S.lib) { S.shutdown(); dl_close(S.lib); S.lib = NULL; }
#endif
    if (S.state == 1) S.state = 0;
}
