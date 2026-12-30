/* Dumps everything g3d_wld_load produces (geometry, lights, heights, flags) so two versions of the loader can be
   compared. The engine functions it needs are stubs. Usage: dump map.wld scale > out.txt */
#include "libmod_3d_wld.h"
#include "libmod_3d_light.h"
#include "libmod_3d_handle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

void g3d_log(int level, const char *fmt, ...) { (void)level; va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); }
void g3d_out_of_memory(unsigned long bytes, const char *file, int line) { fprintf(stderr, "out of memory (%lu) %s:%d\n", bytes, file, line); abort(); }
void g3d_handle_add(int type, const void *p) { (void)type; (void)p; }
void g3d_handle_del(const void *p) { (void)p; }
int g3d_mesh_upload_gpu(G3DMesh *m) { (void)m; return 1; }
void g3d_mesh_calculate_bounds(G3DMesh *m) { (void)m; }
void g3d_model_calculate_bounds(G3DModel *m) { (void)m; }

G3DMesh *g3d_mesh_create(const char *name, G3DVertex *v, uint32_t nv, uint32_t *idx, uint32_t ni) {
    printf("mesh %s %u %u\n", name, nv, ni);
    for (uint32_t i = 0; i < nv; i++)
        printf("v %.9g %.9g %.9g  %.9g %.9g %.9g  %.9g %.9g\n", v[i].position[0], v[i].position[1], v[i].position[2],
               v[i].normal[0], v[i].normal[1], v[i].normal[2], v[i].texcoord[0], v[i].texcoord[1]);
    for (uint32_t i = 0; i < ni; i++) if (idx[i] != i) printf("idx %u %u\n", i, idx[i]);
    return (G3DMesh *)calloc(1, sizeof(G3DMesh));
}

static G3DFrameLight g_fl[1 << 16];
static int g_nfl;
G3DFrameLight *g3d_frame_light_add(void) { return g_nfl < (1 << 16) ? &g_fl[g_nfl++] : NULL; }

static void *tex(void *user, int code, int *w, int *h) {
    (void)user;
    *w = 32 + (code % 5) * 32; *h = 64 + (code % 3) * 64;
    return (void *)(intptr_t)(code + 1000);
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    float scale = (float)atof(argv[2]);
    G3DModel *m = g3d_wld_load(argv[1], scale, tex, NULL);
    if (!m) { printf("load failed\n"); return 1; }
    printf("model meshes %u\n", m->mesh_count);
    for (uint32_t i = 0; i < m->mesh_count; i++) printf("tex %d %ld\n", i, (long)(intptr_t)m->mesh_textures[i]);
    printf("flags %d sky %d lights %d\n", g3d_wld_flag_count(), g3d_wld_sky_code(), g3d_wld_light_count());
    for (int n = -2; n < 300; n++) {
        float x, y, z;
        if (g3d_wld_flag(n, &x, &y, &z)) printf("flag %d %.9g %.9g %.9g\n", n, x, y, z);
    }
    /* bounds from the geometry printed above is not at hand: sample a wide grid */
    float lo = -50.0f, hi = 820.0f;
    for (float z = lo; z <= hi; z += 1.37f)
        for (float x = lo; x <= hi; x += 1.37f) {
            float f, c;
            if (g3d_wld_heights(x, z, &f, &c)) printf("h %.3f %.3f %.9g %.9g\n", x, z, f, c);
        }
    g3d_wld_set_lights(1.0f, 0, 0, 0);
    for (float z = lo; z <= hi; z += 100.0f)
        for (float x = lo; x <= hi; x += 100.0f) {
            g_nfl = 0;
            Vec3 cam = { x, 10.0f, z };
            g3d_wld_frame_lights(cam);
            for (int i = 0; i < g_nfl; i++)
                printf("L %.9g %.9g %.9g %.9g %.9g\n", g_fl[i].pos.x, g_fl[i].pos.y, g_fl[i].pos.z, g_fl[i].range, g_fl[i].intensity);
        }
    return 0;
}
