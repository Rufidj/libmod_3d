/* Android: the engine is written against desktop GL 3.3/4.x; Android has OpenGL ES 3.x. This header is force-included
 * before any other so that the sources that include <GLES2/gl2.h> also see the ES 3.2 entry points. */
#ifndef G3D_ANDROID_GL_H
#define G3D_ANDROID_GL_H
#ifdef __ANDROID__
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#endif
#endif
