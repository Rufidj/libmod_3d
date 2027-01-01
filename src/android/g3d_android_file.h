/* Android: the game's files are assets inside the APK, which stdio cannot open. This header is force-included
 * (-include) in every source of the engine on Android: fopen() of a relative path that is not on disk is read from
 * the APK with SDL_RWops into memory and returned as a FILE* (funopen, no copy on disk). Other modes and absolute
 * paths go to the real fopen. */
#ifndef G3D_ANDROID_FILE_H
#define G3D_ANDROID_FILE_H
#ifdef __ANDROID__
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
FILE *g3d_android_fopen(const char *path, const char *mode);
#ifdef __cplusplus
}
#endif
#ifndef G3D_ANDROID_FILE_IMPL
#define fopen g3d_android_fopen
#endif
#endif
#endif
