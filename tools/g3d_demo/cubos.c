/* cubos.c - el motor 3D usado desde C puro, sin BennuGD (ni bgdi, ni .prg, ni modulo).
 *
 * Es web/examples/cubos.prg traducido linea a linea a la API en C (g3d.h): 60 cubos
 * que caen con Jolt sobre un suelo, con cielo, sol y sombras. Sirve de prueba de que
 * el motor ya no depende del interprete y de ejemplo para la interfaz en C de BennuGD3.
 *
 * Compilar:  make g3d_cubos   (en la carpeta de build; destino opcional, no se compila por omision)
 * Ejecutar:  bin/g3d_cubos [fotogramas] [captura.ppm]
 *            sin argumentos abre la ventana hasta pulsar ESC; con ellos dibuja N
 *            fotogramas, guarda el ultimo en un PPM y sale (para verificarlo sin mirar).
 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include "g3d.h"
#include "libmod_3d_rhi.h"

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#endif

#define W 1280
#define H 720
#define NCAJAS 60

static void guardar_ppm(const char *ruta, int w, int h) {
    unsigned char *px = (unsigned char *)malloc((size_t)w * h * 3);
    if (!px) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(ruta, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--) fwrite(px + (size_t)y * w * 3, 1, (size_t)w * 3, f);   /* GL guarda de abajo arriba */
        fclose(f);
    }
    free(px);
}

int main(int argc, char **argv) {
    int fotogramas = argc > 1 ? atoi(argv[1]) : 0;
    const char *captura = argc > 2 ? argv[2] : NULL;

    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
    SDL_Window *win = SDL_CreateWindow("g3d desde C: cubos", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, SDL_WINDOW_OPENGL);
    if (!win) { fprintf(stderr, "ventana: %s\n", SDL_GetError()); return 1; }
    SDL_GLContext gl = SDL_GL_CreateContext(win);
    if (!gl) { fprintf(stderr, "contexto GL: %s\n", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    /* El motor dibuja a traves del RHI: aqui se elige el backend OpenGL (en BennuGD2 lo hace el modulo). */
    extern const rhi_backend_ops rhi_gl_ops;
    rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops);
    if (!g3d_engine_init(W, H)) { fprintf(stderr, "g3d_engine_init fallo\n"); return 1; }
    g3d_renderer_set_viewport_physical(0, 0, W, H);

    /* --- lo mismo que cubos.prg --- */
    int cam = (int)g3d_camera_create(); g3d_camera_set_active(cam);
    int escena = (int)g3d_scene_create("prueba"); g3d_scene_set_active(escena);
    g3d_camera_set_position(cam, 12.0f, 9.0f, 16.0f); g3d_camera_look_at(cam, 0.0f, 1.5f, 0.0f, 0.0f, 1.0f, 0.0f);
    g3d_sky_set_enabled(1);
    int sol = (int)g3d_light_create_type(0); g3d_light_set_direction(sol, -0.4f, -0.8f, -0.3f); g3d_light_set_intensity(sol, 1.6f);
    g3d_set_shadows(1);
#ifdef USE_JOLT
    g3d_jolt_set_ground(0);
#endif
    G3DMesh *cubo = (G3DMesh *)(intptr_t)g3d_primitive_cube();
    int msuelo = (int)g3d_material_create(); g3d_material_set_color(msuelo, 0.25f, 0.45f, 0.2f, 1.0f); g3d_material_set_roughness(msuelo, 0.9f);
    int suelo = (int)g3d_entity_spawn(escena, 0, 0.0f, -0.5f, 0.0f);
    g3d_entity_set_mesh(suelo, cubo); g3d_entity_set_material(suelo, msuelo); g3d_entity_set_scale(suelo, 40.0f, 1.0f, 40.0f);
    g3d_rigidbody_create(0.0f, -0.5f, 0.0f, 20.0f, 0.5f, 20.0f, 0.0f);

    int mat[3];
    for (int i = 0; i < 3; i++) { mat[i] = (int)g3d_material_create(); g3d_material_set_roughness(mat[i], 0.5f); }
    g3d_material_set_color(mat[0], 0.8f, 0.1f, 0.1f, 1.0f); g3d_material_set_color(mat[1], 0.1f, 0.3f, 0.8f, 1.0f); g3d_material_set_color(mat[2], 0.9f, 0.7f, 0.1f, 1.0f);

    /* en el .prg cada caja es un PROCESS; en C, un par entidad + cuerpo rigido que se sincroniza en el bucle */
    int ent[NCAJAS], cuerpo[NCAJAS];
    srand(1);
    for (int i = 0; i < NCAJAS; i++) {
        float px = (rand() % 61 - 30) / 10.0f, py = 2.0f + i * 0.7f, pz = (rand() % 61 - 30) / 10.0f;
        ent[i] = (int)g3d_entity_spawn(escena, 0, px, py, pz);
        g3d_entity_set_mesh(ent[i], cubo);
        g3d_entity_set_material(ent[i], mat[i % 3]);
        cuerpo[i] = g3d_rigidbody_create(px, py, pz, 0.5f, 0.5f, 0.5f, 1.0f);
    }

    int salir = 0;
    for (int n = 0; !salir; n++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev))
            if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE)) salir = 1;
        g3d_rigidbody_step(1.0f / 60.0f);
        for (int i = 0; i < NCAJAS; i++) {   /* en C los angulos van en radianes en las dos llamadas: no hay conversion */
            g3d_entity_set_position(ent[i], g3d_rigidbody_render_x(cuerpo[i]), g3d_rigidbody_render_y(cuerpo[i]), g3d_rigidbody_render_z(cuerpo[i]));
            g3d_entity_set_rotation(ent[i], g3d_rigidbody_angle_x(cuerpo[i]), g3d_rigidbody_angle_y(cuerpo[i]), g3d_rigidbody_angle_z(cuerpo[i]));
        }
        g3d_engine_render();
        if (fotogramas && n + 1 >= fotogramas) {
            if (captura) guardar_ppm(captura, W, H);
            salir = 1;
        }
        SDL_GL_SwapWindow(win);
    }

    g3d_engine_shutdown();
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
