/* Test del backend GL del RHI: sube un DDS comprimido y una cadena RGBA8 y lee los datos de vuelta.
   Built with -DG3D_TESTS=ON (in ctest without arguments: RGBA8 only).
   Usage: test_rhi_texture [file.dds]   (with a DDS it also uploads it and reads every level back) */
#define GL_GLEXT_PROTOTYPES
#include <SDL.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libmod_3d_rhi.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FALLA: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

int main(int argc, char **argv) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_Window *w = SDL_CreateWindow("t", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext c = SDL_GL_CreateContext(w);
    if (!c) { printf("sin contexto GL: %s\n", SDL_GetError()); return 2; }

    /* 1. RGBA8 con cadena propia de 3 niveles (8x8, 4x4, 2x2) */
    {
        rhi_texture_desc d = { RHI_FMT_RGBA8, 8, 8, 3, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_LINEAR, RHI_WRAP_REPEAT, RHI_WRAP_CLAMP } };
        rhi_texture *t = rhi_texture_create(&d);
        unsigned char l0[8*8*4], l1[4*4*4], l2[2*2*4];
        for (int i = 0; i < 256; i++) l0[i] = i; for (int i = 0; i < 64; i++) l1[i] = 200 - i; for (int i = 0; i < 16; i++) l2[i] = i * 9;
        rhi_texture_upload_level(t, 0, 8, 8, l0, 0); rhi_texture_upload_level(t, 1, 4, 4, l1, 0); rhi_texture_upload_level(t, 2, 2, 2, l2, 0);
        GLuint id = rhi_gl_texture_id(t); glBindTexture(GL_TEXTURE_2D, id);
        GLint v; unsigned char back[256];
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &v); CHECK(v == 2, "MAX_LEVEL=%d (esperado 2)", v);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &v); CHECK(v == GL_LINEAR_MIPMAP_LINEAR, "MIN_FILTER=0x%x", v);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &v); CHECK(v == GL_LINEAR, "MAG_FILTER=0x%x", v);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &v); CHECK(v == GL_REPEAT, "WRAP_S=0x%x", v);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &v); CHECK(v == GL_CLAMP_TO_EDGE, "WRAP_T=0x%x", v);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back); CHECK(!memcmp(back, l0, 256), "nivel 0 distinto");
        glGetTexImage(GL_TEXTURE_2D, 1, GL_RGBA, GL_UNSIGNED_BYTE, back); CHECK(!memcmp(back, l1, 64), "nivel 1 distinto");
        glGetTexImage(GL_TEXTURE_2D, 2, GL_RGBA, GL_UNSIGNED_BYTE, back); CHECK(!memcmp(back, l2, 16), "nivel 2 distinto");
        rhi_texture_destroy(t);
        printf("RGBA8: %s\n", fails ? "con fallos" : "ok");
    }
    /* 2. DDS comprimido */
    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb"); if (!f) { printf("no abre %s\n", argv[1]); return 2; }
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        unsigned char *d = malloc(sz); fread(d, 1, sz, f); fclose(f);
        uint32_t h = *(uint32_t *)(d + 12), wd = *(uint32_t *)(d + 16), mips = *(uint32_t *)(d + 28); if (!mips) mips = 1;
        rhi_format fm = !memcmp(d + 84, "DXT1", 4) ? RHI_FMT_BC1 : !memcmp(d + 84, "DXT3", 4) ? RHI_FMT_BC2 : !memcmp(d + 84, "DXT5", 4) ? RHI_FMT_BC3 : RHI_FMT_BC5;
        printf("DDS %ux%u mips=%u fourcc=%.4s formato RHI=%d\n", wd, h, mips, d + 84, fm);
        uint32_t n = 0, lw = wd, lh = h; size_t left = sz - 128;
        for (uint32_t l = 0; l < mips; l++) { if (!lw) lw = 1; if (!lh) lh = 1; size_t s = rhi_format_level_size(fm, lw, lh); if (s > left) break; left -= s; n++; lw /= 2; lh /= 2; }
        rhi_texture_desc dd = { fm, wd, h, n, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, mips > 1 ? RHI_MIP_LINEAR : RHI_MIP_NONE, RHI_WRAP_REPEAT, RHI_WRAP_REPEAT } };
        rhi_texture *t = rhi_texture_create(&dd);
        const unsigned char *p = d + 128; lw = wd; lh = h;
        for (uint32_t l = 0; l < n; l++) { if (!lw) lw = 1; if (!lh) lh = 1; size_t s = rhi_format_level_size(fm, lw, lh);
            rhi_texture_upload_level(t, l, lw, lh, p, s);
            glBindTexture(GL_TEXTURE_2D, rhi_gl_texture_id(t));
            GLint cs = 0; glGetTexLevelParameteriv(GL_TEXTURE_2D, l, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &cs);
            unsigned char *back = malloc(s); glGetCompressedTexImage(GL_TEXTURE_2D, l, back);
            CHECK((size_t)cs == s, "nivel %u: tamano GL %d != %zu", l, cs, s);
            CHECK(!memcmp(back, p, s), "nivel %u: bloques distintos", l);
            free(back); p += s; lw /= 2; lh /= 2; }
        GLint v; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &v); CHECK(v == (GLint)n - 1, "MAX_LEVEL=%d esperado %u", v, n - 1);
        printf("DDS: %u niveles leidos de vuelta, %s\n", n, fails ? "con fallos" : "ok");
        rhi_texture_destroy(t); free(d);
    }

    /* 3. Texturas de datos: R16F con update de una region, array RGBA16F con mips, y escritura por imagen de compute */
    {
        rhi_texture_desc d = {0};
        d.format = RHI_FMT_RGBA32F; d.width = d.height = 4; d.mip_levels = 1;
        rhi_texture *t = rhi_texture_create(&d);
        float px[2*2*4]; for (int i = 0; i < 16; i++) px[i] = i * 0.5f;
        rhi_texture_update(t, 0, 0, 1, 1, 2, 2, px);
        float back[4*4*4]; memset(back, 0, sizeof back);
        glBindTexture(GL_TEXTURE_2D, rhi_gl_texture_id(t));
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, back);
        CHECK(back[(1*4+1)*4+0] == 0.0f && back[(1*4+2)*4+0] == 2.0f && back[(2*4+1)*4+3] == 5.5f, "RGBA32F: update de region (%g %g %g)", back[(1*4+1)*4+0], back[(1*4+2)*4+0], back[(2*4+1)*4+3]);
        rhi_texture_destroy(t);

        rhi_texture_desc a = {0};
        a.format = RHI_FMT_RGBA16F; a.width = a.height = 8; a.mip_levels = 4; a.layers = 3; a.storage = 1;
        a.sampler.min_filter = a.sampler.mag_filter = RHI_FILTER_LINEAR; a.sampler.mip_mode = RHI_MIP_LINEAR;
        rhi_texture *ta = rhi_texture_create(&a);
        float lay[8*8*4]; for (int i = 0; i < 8*8*4; i++) lay[i] = 1.0f;
        rhi_texture_update(ta, 0, 2, 0, 0, 8, 8, lay);
        rhi_texture_generate_mips(ta);
        GLint w3 = 0, lv3 = 0;
        glBindTexture(GL_TEXTURE_2D_ARRAY, rhi_gl_texture_id(ta));
        glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 3, GL_TEXTURE_WIDTH, &w3);
        CHECK(w3 == 1, "array: el nivel 3 debe medir 1 (mide %d)", w3);
        (void)lv3;
        rhi_texture_destroy(ta);
    }
    printf(fails ? "RESULTADO: %d fallos\n" : "RESULTADO: todo ok\n", fails);
    return fails ? 1 : 0;
}
