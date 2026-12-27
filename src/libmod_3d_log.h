/*
 * libmod_3d_log.h - what the engine says on the console, by level.
 *
 *   G3D_LOG_ERROR  something failed (a shader, a file, a GPU resource). Also kept as the last error: G3D_ERROR()
 *   G3D_LOG_WARN   something is not available and the engine goes on without it (a fallback, a disabled effect)
 *   G3D_LOG_INFO   what was loaded or set up, once
 *   G3D_LOG_DEBUG  timings, the PERF line every 120 frames and other traces for engine work
 *
 * Only ERROR and WARN are shown by default, on stderr. The level is G3D_SET_LOG_LEVEL(n) from the program,
 * g3d_set_log_level(n) from C, or the G3D_LOG environment variable (0-4 or off, error, warn, info, debug).
 * INFO and DEBUG go to stdout.
 */
#ifndef LIBMOD_3D_LOG_H
#define LIBMOD_3D_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

enum { G3D_LOG_OFF = 0, G3D_LOG_ERROR = 1, G3D_LOG_WARN = 2, G3D_LOG_INFO = 3, G3D_LOG_DEBUG = 4 };

/* the current level (reads G3D_LOG the first time) */
int  g3d_log_level(void);
/* sets it; returns the previous one */
int  g3d_set_log_level(int level);
/* 1 if messages of this level are shown (to skip building expensive traces) */
#define g3d_log_on(lvl) (g3d_log_level() >= (lvl))
/* one line; the "G3D: " prefix and the newline are added */
void g3d_log(int level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

#ifdef __cplusplus
}
#endif

#endif
