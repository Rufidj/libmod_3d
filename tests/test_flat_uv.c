/* A face whose corners all use the SAME texture point (palette atlases do this) has no tangent frame: the zero
   derivatives of its texcoord used to turn the normal into NaN and the face was drawn as a black checkerboard, with
   any normal map, the automatic relief included. With a flat normal map it must look exactly as without one. */
#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include "libmod_3d_shader.h"
#define VW 64
#define VH 64

static void draw(G3DShaderProgram *sh, int normal_map, unsigned char *px) {
    g3d_shader_set_int(sh, "uHasNormalMap", normal_map);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glReadPixels(0, 0, VW, VH, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

int main(void) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_Window *w = SDL_CreateWindow("s", 0, 0, VW, VH, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext c = SDL_GL_CreateContext(w);
    if (!c) { printf("no GL context\n"); return 1; }

    GLuint fbo, col, tex[2], vao, vbo;
    glGenTextures(1, &col); glBindTexture(GL_TEXTURE_2D, col);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VW, VH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
    glViewport(0, 0, VW, VH);

    G3DShaderProgram *sh = g3d_shader_create(g3d_shader_phong_vert_gl33, g3d_shader_phong_frag_gl33);
    if (!sh) { printf("the shader does not compile\n"); return 1; }
    g3d_shader_use(sh);

    /* white albedo and a flat normal map */
    static const unsigned char texel[2][4] = { { 255, 255, 255, 255 }, { 128, 128, 255, 255 } };
    glGenTextures(2, tex);
    for (int i = 0; i < 2; i++) {
        glActiveTexture(GL_TEXTURE0 + i * 8);
        glBindTexture(GL_TEXTURE_2D, tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    g3d_shader_set_sampler2d(sh, "uAlbedoTexture", 0);
    g3d_shader_set_sampler2d(sh, "uNormalMap", 8);

    Mat4 id = mat4_identity();
    g3d_shader_set_mat4(sh, "uModel", id);
    g3d_shader_set_mat4(sh, "uView", id);
    g3d_shader_set_mat4(sh, "uProjection", id);
    float nm[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    glUniformMatrix3fv(glGetUniformLocation(sh->id, "uNormalMatrix"), 1, GL_FALSE, nm);
    g3d_shader_set_vec3(sh, "uAlbedoColor", vec3_make(1, 1, 1));
    g3d_shader_set_vec3(sh, "uEntityColor", vec3_make(1, 1, 1));
    g3d_shader_set_float(sh, "uOpacity", 1.0f);
    g3d_shader_set_float(sh, "uRoughness", 0.6f);
    g3d_shader_set_vec3(sh, "uCameraPosition", vec3_make(0, 0, 3));
    g3d_shader_set_vec3(sh, "uAmbientLight", vec3_make(1, 1, 1));
    g3d_shader_set_float(sh, "uAmbientIntensity", 0.4f);
    g3d_shader_set_vec3(sh, "uLightDirection", vec3_make(0, 0, -1));
    g3d_shader_set_vec3(sh, "uLightColor", vec3_make(1, 1, 1));
    g3d_shader_set_float(sh, "uLightIntensity", 0.6f);

    /* a quad facing the camera, every corner on the same texture point */
    static const float corner[6][2] = { {-1,-1}, {1,-1}, {1,1}, {1,1}, {-1,1}, {-1,-1} };
    float v[6][8];
    for (int i = 0; i < 6; i++) {
        float row[8] = { corner[i][0], corner[i][1], 0, 0, 0, 1, 0.2998f, 0.3238f };
        for (int k = 0; k < 8; k++) v[i][k] = row[k];
    }
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    for (int a = 0, off = 0; a < 3; a++) {
        int n = a == 2 ? 2 : 3;
        glEnableVertexAttribArray(a);
        glVertexAttribPointer(a, n, GL_FLOAT, GL_FALSE, sizeof v[0], (void *)(off * sizeof(float)));
        off += n;
    }

    static unsigned char plain[VW * VH * 4], mapped[VW * VH * 4];
    draw(sh, 0, plain);
    draw(sh, 1, mapped);
    int lit = 0, diff = 0;
    for (int i = 0; i < VW * VH; i++) {
        if (plain[i * 4] > 40) lit++;
        for (int k = 0; k < 3; k++)
            if (abs(plain[i * 4 + k] - mapped[i * 4 + k]) > 3) { diff++; break; }
    }
    printf("lit %d of %d, different with the normal map %d, GL error 0x%x\n", lit, VW * VH, diff, glGetError());
    int ok = lit == VW * VH && diff == 0;
    printf("%s\n", ok ? "ALL OK" : "FAILURES");
    return ok ? 0 : 1;
}
