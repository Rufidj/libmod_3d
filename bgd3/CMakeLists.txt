# libg3dnative against an INSTALLED BennuGD3 (no BennuGD3 source tree needed): the 3D engine for programs translated to C
# with `bgd3c -t c` / `bgd3c --project`. Linux desktop.
#
#   cmake -S bgd3 -B build-g3dnative -DCMAKE_PREFIX_PATH=<bgd3 prefix> -DSDL_GPU_INCLUDE_DIR=<dir with SDL_gpu.h>
#   cmake --build build-g3dnative && cmake --install build-g3dnative --prefix <bgd3 prefix>
#
# It installs <prefix>/lib/libg3dnative.so and <prefix>/lib/bgdn/libmod_3d.bgdn; bgd3c finds the .bgdn through
# BGDN_PATH=<prefix>/lib/bgdn (or -i). bgdcore is found with pkg-config (bgdcore.pc, installed by a standalone bgdcore build:
# cmake -S <BennuGD3>/bgdcore -DBGDCORE_SHARED=ON ... && cmake --install). bgdcore does not install SDL_gpu.h, so its folder
# is given with SDL_GPU_INCLUDE_DIR.
#
# The module for the bgd3i interpreter (libmod3_3d) is not built here: BennuGD3 does not install what interpreter modules
# compile against (bgdapps/include, bgdrtm). It is built inside the BennuGD3 tree, by bgdmodules/libmod_3d/CMakeLists.txt.
cmake_minimum_required(VERSION 3.16)
project(g3dnative C CXX)

get_filename_component(G3D_SRC ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)    # root of the libmod_3d repository
set(G3D_ENGINE ${G3D_SRC}/src)

find_package(PkgConfig REQUIRED)
pkg_check_modules(BGDCORE REQUIRED IMPORTED_TARGET bgdcore)
pkg_check_modules(G3D_SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(G3D_IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
find_package(OpenGL REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_path(SDL_GPU_INCLUDE_DIR SDL_gpu.h PATH_SUFFIXES SDL2 SDL_gpu DOC "Folder with SDL_gpu.h (the sdl-gpu BennuGD3 was built with)")
if(NOT SDL_GPU_INCLUDE_DIR)
    message(FATAL_ERROR "g3dnative: SDL_gpu.h not found; pass -DSDL_GPU_INCLUDE_DIR=<BennuGD3>/vendor/sdl-gpu/include")
endif()

include(${G3D_SRC}/libmod_3d_sources.cmake)
list(TRANSFORM SOURCES_LIBMOD_3D PREPEND "${G3D_SRC}/")
list(FILTER SOURCES_LIBMOD_3D EXCLUDE REGEX "/libmod_3d\\.c$")     # the interpreter wrappers come generated instead
list(APPEND SOURCES_LIBMOD_3D ${G3D_SRC}/rhi/g_rhi.c ${G3D_SRC}/rhi/vulkan/g_rhi_vk.c ${G3D_SRC}/third_party/vulkan/volk.c)
set_source_files_properties(${G3D_ENGINE}/libmod_3d_shader.c ${G3D_ENGINE}/libmod_3d_fsr.c ${G3D_ENGINE}/libmod_3d_smaa.c
                            ${G3D_SRC}/third_party/ufbx.c PROPERTIES LANGUAGE CXX)

# wrappers with C signatures (g3dn_*) and the .bgdn that tells bgd3c about them
set(WRAP ${CMAKE_CURRENT_BINARY_DIR}/g3d_native_wrap.c)
add_custom_command(OUTPUT ${WRAP} ${CMAKE_CURRENT_BINARY_DIR}/libmod_3d.bgdn
    COMMAND ${Python3_EXECUTABLE} ${G3D_SRC}/bgd3/gen_native.py ${CMAKE_CURRENT_BINARY_DIR} "\${DIR}/.."
    DEPENDS ${G3D_SRC}/bgd3/gen_native.py ${G3D_ENGINE}/libmod_3d_exports.h ${G3D_ENGINE}/libmod_3d.c
    VERBATIM)

option(G3D_USE_JOLT "libmod_3d: physics with Jolt" ON)
if(G3D_USE_JOLT)
    list(APPEND SOURCES_LIBMOD_3D ${G3D_ENGINE}/libmod_3d_jolt.cpp)
    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
    set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_subdirectory(${G3D_SRC}/third_party/jolt/Build ${CMAKE_CURRENT_BINARY_DIR}/jolt EXCLUDE_FROM_ALL)
    set_target_properties(Jolt PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
endif()

add_library(g3dnative SHARED ${SOURCES_LIBMOD_3D} ${WRAP})
set_target_properties(g3dnative PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(g3dnative PRIVATE __BGD3__ __LIBMOD_3D USE_SDL2_GPU=1 G3D_HAVE_VULKAN G3D_NATIVE)
target_include_directories(g3dnative PRIVATE ${G3D_ENGINE} ${G3D_SRC}/rhi ${G3D_SRC}/third_party/vulkan ${SDL_GPU_INCLUDE_DIR})
target_link_libraries(g3dnative PkgConfig::BGDCORE PkgConfig::G3D_SDL2 PkgConfig::G3D_IMAGE ${OPENGL_LIBRARIES} ${CMAKE_DL_LIBS} m)
if(G3D_USE_JOLT)
    target_compile_definitions(g3dnative PRIVATE USE_JOLT)
    target_link_libraries(g3dnative Jolt)
endif()

include(GNUInstallDirs)
install(TARGETS g3dnative LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libmod_3d.bgdn DESTINATION ${CMAKE_INSTALL_LIBDIR}/bgdn)
