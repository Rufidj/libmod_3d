/*
 * libmod_3d_handle.h - Validation of the object identifiers the program holds.
 *
 * Models, meshes, textures, cameras, .lvl files and paint canvases reach the
 * program as the address of the object (an int). Before this registry, an old
 * identifier (object already freed), an identifier of another type or any
 * other number was used as a pointer and the program crashed.
 *
 * Every object is registered when it is allocated and removed when it is
 * freed. G3D_AS(type, value) turns a value from the program into a pointer:
 *   - 0 or -1 gives NULL without error (the program's "none"; loads return -1
 *     when they fail, and that failure is reported there). Other negative
 *     values are checked like any other: on Android arm64 heap pointers carry a
 *     tag in the top byte and are negative as an int64;
 *   - an object of that type that is alive gives its pointer;
 *   - anything else gives NULL and raises an error (g3d_raise): in BennuGD3 it
 *     goes to ONERROR (fatal without a handler, as a wrong process id); in
 *     BennuGD2 it is printed once per function and the call does nothing.
 * A mesh is also valid when it lies inside the mesh array of a live model.
 *
 * Limitation: identifiers are addresses. If an object is freed and a new one of the same type is allocated at the same
 * address, the old identifier is accepted and names the new object (it no longer crashes, but it is not detected).
 */
#ifndef LIBMOD_3D_HANDLE_H
#define LIBMOD_3D_HANDLE_H

#include <stdint.h>

enum {
    G3D_HT_NONE = 0,
    G3D_HT_G3DModel,
    G3D_HT_G3DMesh,
    G3D_HT_G3DTexture,
    G3D_HT_G3DCamera,
    G3D_HT_G3DLvl,
    G3D_HT_G3DPaintCanvas,
    G3D_HT_COUNT
};

/* Error codes for ERROR_CODE() (BennuGD3): BGC_ERR_OTHER of bgdcore (rterror.h). */
#ifdef __BGD3__
#include <bgdcore/rterror.h>
#define G3D_ERR_INVALID_HANDLE BGC_ERR_OTHER
#define G3D_ERR_LOAD           BGC_ERR_OTHER
#else
#define G3D_ERR_INVALID_HANDLE 5
#define G3D_ERR_LOAD           5
#endif

void  g3d_handle_add(int type, const void *p);
void  g3d_handle_del(const void *p);
int   g3d_handle_valid(int type, const void *p);
void *g3d_handle_get(int type, int64_t value, const char *fn);

/* Value from the program -> pointer of that type (NULL if 0 or not valid). */
#define G3D_AS(T, v) ((T *)g3d_handle_get(G3D_HT_##T, (int64_t)(v), __func__))

/* Error for the program. Also kept as the last error (G3D_ERROR()). */
void  g3d_raise(int code, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
const char *g3d_last_error(void);

/* Strict mode (G3D_SET_STRICT): load failures are errors too, not only a 0. */
void  g3d_set_strict(int on);
int   g3d_strict(void);
/* A loader returned NULL: remember why and, in strict mode, raise it. */
void  g3d_load_failed(const char *fn, const char *path);

#endif
