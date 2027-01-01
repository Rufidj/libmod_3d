/* See g3d_android_file.h. */
#define G3D_ANDROID_FILE_IMPL
#include "g3d_android_file.h"
#ifdef __ANDROID__
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#undef fopen     /* the forced header turned fopen into this function: here it is the real one */
/* bionic declares it only in BSD mode */
FILE *funopen(const void *cookie, int (*readfn)(void *, char *, int), int (*writefn)(void *, const char *, int),
              fpos_t (*seekfn)(void *, fpos_t, int), int (*closefn)(void *));

typedef struct { char *buf; size_t n, pos; } memfile;

static int mf_read(void *c, char *out, int len) {
    memfile *m = (memfile *)c; size_t left = m->n - m->pos;
    size_t k = (size_t)len < left ? (size_t)len : left;
    memcpy(out, m->buf + m->pos, k); m->pos += k; return (int)k;
}
static fpos_t mf_seek(void *c, fpos_t off, int whence) {
    memfile *m = (memfile *)c; long long p;
    if (whence == SEEK_SET) p = off; else if (whence == SEEK_CUR) p = (long long)m->pos + off; else p = (long long)m->n + off;
    if (p < 0 || p > (long long)m->n) { errno = EINVAL; return -1; }
    m->pos = (size_t)p; return (fpos_t)p;
}
static int mf_close(void *c) { memfile *m = (memfile *)c; free(m->buf); free(m); return 0; }

FILE *g3d_android_fopen(const char *path, const char *mode) {
    FILE *f = fopen(path, mode);
    if (f || !path || !mode || mode[0] != 'r' || strchr(mode, '+') || path[0] == '/') return f;
    const char *p = path; while (p[0] == '.' && p[1] == '/') p += 2;   /* AAssetManager does not take "./" */
    SDL_RWops *rw = SDL_RWFromFile(p, "rb");
    if (!rw) { errno = ENOENT; return NULL; }
    Sint64 n = SDL_RWsize(rw);
    memfile *m = (memfile *)calloc(1, sizeof(memfile));
    if (!m || n < 0) { free(m); SDL_RWclose(rw); errno = EIO; return NULL; }
    m->n = (size_t)n; m->buf = (char *)malloc(m->n ? m->n : 1);
    if (!m->buf || (m->n && SDL_RWread(rw, m->buf, 1, m->n) != m->n)) { free(m->buf); free(m); SDL_RWclose(rw); errno = EIO; return NULL; }
    SDL_RWclose(rw);
    f = funopen(m, mf_read, NULL, mf_seek, mf_close);
    if (!f) mf_close(m);
    return f;
}
#endif

/* GLES 3.2 entry points: the engine is built for API 21, whose libGLESv3 stops at 3.1. They are looked up at run time
 * (the Adreno/Mali drivers of today have them); without them the call does nothing. */
#ifdef __ANDROID__
#include <GLES3/gl32.h>
#include <EGL/egl.h>
void glPatchParameteri(GLenum pname, GLint value) {
    static void (*f)(GLenum, GLint) = 0; static int tried = 0;
    if (!tried) { tried = 1; f = (void (*)(GLenum, GLint))eglGetProcAddress("glPatchParameteri");
                  if (!f) f = (void (*)(GLenum, GLint))eglGetProcAddress("glPatchParameteriEXT"); }
    if (f) f(pname, value);
}
#endif
