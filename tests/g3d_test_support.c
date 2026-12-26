/* Linked into every test of tests/ (CMakeLists.txt, G3D_TESTS).
 *
 * The OpenGL backend of the RHI is registered by the BennuGD module when it is
 * loaded (libmod_3d.c, module_initialize). The tests link the engine without
 * the module (target g3d), so they register it here, before main(), as the C
 * demo does (tools/g3d_demo/cubos.c). Registering only stores the table: the
 * GL context can be created later. */
#include "g_rhi.h"

extern const rhi_backend_ops rhi_gl_ops;

__attribute__((constructor)) static void g3d_test_register_gl(void) {
    rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops);
}
