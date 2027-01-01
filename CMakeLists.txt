cmake_minimum_required(VERSION 3.5)
project(mod_3d)

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "../../bin/")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "../../bin/")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "../../bin/")

set(CMAKE_MODULE_PATH ../../cmake/Modules)

# ============================================================================
# Platform detection
# ============================================================================

if(CMAKE_SYSTEM_NAME STREQUAL "VITA" OR VITA_BUILD)
    set(IS_VITA TRUE)
else()
    set(IS_VITA FALSE)
endif()

# PS5: no GLX/system OpenGL to find_package() against (cross-compiled, no
# pkg-config, no X11) - the driver is PS5_OPENGL_SDK_ROOT's own prebuilt
# Mesa/gallium archives, wired in directly in the linking section below.
if(PROSPERO)
    set(IS_PROSPERO TRUE)
else()
    set(IS_PROSPERO FALSE)
endif()

# ============================================================================
# Compiler flags
# ============================================================================

if(IS_VITA)
    add_definitions(-D__LIBMOD_3D -DVITA ${EXTRA_CFLAGS})
else()
    add_definitions(-D__LIBMOD_3D ${EXTRA_CFLAGS})
endif()

# ============================================================================
# SDL2 dependency
# ============================================================================

if(NOT EMSCRIPTEN AND NOT IS_VITA AND NOT IS_PROSPERO)
    find_package(SDL2 REQUIRED)
    find_package(SDL2_image REQUIRED)
    find_package(OpenGL REQUIRED)
    # On Windows (MSYS2/MinGW) opengl32 does not export the modern GL entry points
    # (glUniform, glCreateShader...); a loader is needed -> GLEW. Not on Linux (the
    # prototypes come from GL_GLEXT_PROTOTYPES), so it is only looked for on Windows.
    if(WIN32)
        find_package(GLEW REQUIRED)
    endif()
elseif(IS_PROSPERO)
    # SDL2/SDL2_image are already resolved from build.sh's -D...LIBRARY/_INCLUDE_DIR
    # cache variables (same pattern the VITA branch uses below); there is no
    # OpenGL to find_package() here at all.
    find_package(SDL2 REQUIRED)
    find_package(SDL2_image REQUIRED)
endif()

# Vulkan backend: the RHI and its Vulkan backend live in the libbggpu graphics layer (g_rhi.c, vulkan/), which also draws 2D. Here only
# G3D_HAVE_VULKAN is defined (with the same option) for code that has Vulkan-specific cases (fsr, ibl).
option(G3D_VULKAN "Vulkan backend of the RHI" OFF)
option(G3D_VK_PS5 "Vulkan backend for PS5" OFF)
if(G3D_VK_PS5 AND IS_PROSPERO)
    add_definitions(-DG3D_HAVE_VULKAN -DG3D_VK_PS5)
elseif(G3D_VULKAN AND NOT IS_VITA AND NOT IS_PROSPERO AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT APPLE)
    add_definitions(-DG3D_HAVE_VULKAN)
endif()

# ============================================================================
# Include directories
# ============================================================================

if(IS_VITA)
    include_directories(
        $ENV{VITASDK}/arm-vita-eabi/include
        ../../core/include
        ../../core/bgdrtm
        ../../modules/libbggfx
        ../../modules/libbggpu
        ../../modules/libsdlhandler
        ../../vendor/sdl-gpu/include
        ${INCLUDE_DIRECTORIES}
    )
else()
    include_directories(
        ${SDL2_INCLUDE_DIR}
        ${SDL2_INCLUDE_DIRS}
        ${SDL2_IMAGE_INCLUDE_DIR}
        ${SDL2_image_INCLUDE_DIRS}
        ../../core/include
        ../../core/bgdrtm
        ../../modules/libbggfx
        ../../modules/libbggpu
        ../../modules/libsdlhandler
        ../../vendor/sdl-gpu/include
        ${INCLUDE_DIRECTORIES}
    )
    if(IS_PROSPERO)
        include_directories(${PS5_OPENGL_SDK_ROOT}/include)
    endif()
endif()

# ============================================================================
# Source files
# ============================================================================

include(${CMAKE_CURRENT_LIST_DIR}/libmod_3d_sources.cmake)

# Platform-specific sources (will add renderers later)
if(IS_VITA)
    # TODO: libmod_3d_renderer_vita.c
else()
    # TODO: libmod_3d_renderer_gpu.c
endif()

# ============================================================================
# Jolt Physics backend for rigid bodies. ON by default and self-contained:
# Jolt's source is vendored in third_party/jolt/ (MIT, see third_party/jolt/LICENSE), so a plain clone
# of this repo builds it with no submodule, no external checkout and no network.
# Nothing outside this module is needed.
#
# -DUSE_JOLT=OFF falls back to the custom rigid bodies in libmod_3d_physics.c.
# VITA always uses the fallback (Jolt is excluded there).
# ============================================================================
option(USE_JOLT "Use Jolt Physics for rigid bodies" ON)
if(USE_JOLT AND NOT IS_VITA AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/jolt/Build/CMakeLists.txt")
    message(WARNING "USE_JOLT is ON but third_party/jolt/ is missing - falling back to the built-in rigid bodies")
    set(USE_JOLT OFF)
endif()
if(USE_JOLT AND NOT IS_VITA)
    list(APPEND SOURCES_LIBMOD_3D src/libmod_3d_jolt.cpp)
endif()

# libmod_3d_shader.c, and libmod_3d_fsr.c/libmod_3d_smaa.c (via the
# fsr_shader.h/smaa_shader.h they #include) embed GLSL/HLSL sources as
# C++11 raw string literals (R"glsl(...)"), and ufbx.c (vendored) uses some
# too - none of that is valid C, so all four need the C++ front end
# regardless of their .c extension. Harmless everywhere: CMake passes -x c++
# for them and otherwise compiles identically.
set_source_files_properties(src/libmod_3d_shader.c src/libmod_3d_fsr.c src/libmod_3d_smaa.c third_party/ufbx.c PROPERTIES LANGUAGE CXX)

add_library(mod_3d ${LIBRARY_BUILD_TYPE} ${SOURCES_LIBMOD_3D})
include(${CMAKE_CURRENT_LIST_DIR}/dlss/dlss.cmake)   # optional DLSS (separate plugin, only with NVIDIA's SDK)
if(TARGET g3d_dlss)
    add_dependencies(mod_3d g3d_dlss)
endif()

if(USE_JOLT AND NOT IS_VITA)
    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
    if(IS_PROSPERO)
        # Jolt's profiler uses a thread_local with an init wrapper (_ZTH...), which the PS5 linker does not resolve
        set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
        set(USE_AVX512 OFF CACHE BOOL "" FORCE)
    endif()
    set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)   # Windows: Jolt's DX12 compute needs dxcapi.h (not used)
    # Jolt is a static lib linked into our .so -> must be position-independent.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/jolt/Build ${CMAKE_BINARY_DIR}/jolt EXCLUDE_FROM_ALL)
    set_target_properties(Jolt PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/jolt)   # each platform in its own folder: before, all of them wrote build/bin/libJolt.a and overwrote each other
    target_compile_definitions(mod_3d PRIVATE USE_JOLT)
    target_link_libraries(mod_3d Jolt)
    set_target_properties(mod_3d PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
endif()

# ============================================================================
# Linking
# ============================================================================

# ----------------------------------------------------------------------------
# g3d: the engine WITHOUT the BennuGD module (everything but libmod_3d.c), to use it
# from C directly (and from BennuGD3's C interface).
# Optional: not built by default. 'make g3d_cubos' builds the C demo.
# ----------------------------------------------------------------------------
if(NOT IS_VITA AND NOT IS_PROSPERO AND NOT EMSCRIPTEN AND NOT ANDROID)
    set(SOURCES_G3D ${SOURCES_LIBMOD_3D})
    list(REMOVE_ITEM SOURCES_G3D src/libmod_3d.c)
    add_library(g3d STATIC EXCLUDE_FROM_ALL ${SOURCES_G3D})
    target_include_directories(g3d PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    set_target_properties(g3d PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/g3d)
    if(USE_JOLT)
        target_compile_definitions(g3d PUBLIC USE_JOLT)
        target_link_libraries(g3d PUBLIC Jolt)
    endif()
    target_link_libraries(g3d PUBLIC bggpu ${SDL2_LIBRARY} ${SDL2_LIBRARIES} ${SDL2_IMAGE_LIBRARY} ${SDL2_image_LIBRARIES}
        ${SDL_GPU_LIBRARY} ${OPENGL_LIBRARIES} -lm)
    if(WIN32)
        target_link_libraries(g3d PUBLIC GLEW::GLEW)
        target_compile_options(g3d PRIVATE -include GL/glew.h)
    endif()
    add_executable(g3d_cubos EXCLUDE_FROM_ALL tools/g3d_demo/cubos.c)
    target_link_libraries(g3d_cubos g3d)

    # ------------------------------------------------------------------------
    # Tests (ctest). Off by default:
    #   cmake -DG3D_TESTS=ON <build dir> && cmake --build <build dir> --target g3d_tests
    #   ctest --test-dir <build dir>/modules/libmod_3d -L cpu      (no window needed)
    #   ctest --test-dir <build dir>/modules/libmod_3d -L gpu      (open a window: needs a display)
    # ------------------------------------------------------------------------
    option(G3D_TESTS "libmod_3d: build the tests in tests/ and register them in ctest" OFF)
    if(G3D_TESTS)
        enable_testing()
        set(G3D_TESTS_CPU
            test_ids test_wld_format test_wld_layers test_wld_edit test_wad test_build test_bsp test_math test_erosion test_water_field test_water_manual test_water_no_flood
            test_water_obstacle test_water_placed_persists test_animator_ik test_water_swe test_softocc test_dent test_rope test_ledge)
        set(G3D_TESTS_GPU
            test_scatter test_water_beach test_water_caustics test_water_falls_mesh
            test_water_falls_scale test_water_fft test_water_foam_excess
            test_water_foam_persist test_water_gl test_water_legacy_off test_water_no_wall
            test_water_plain_foam test_water_shore_visible test_water_splash test_water_underwater
            test_water_wave_dir test_water_falls_rock test_water_falls_spray test_rhi_texture
            test_flat_uv)
        add_custom_target(g3d_tests)
        foreach(t ${G3D_TESTS_CPU} ${G3D_TESTS_GPU})
            add_executable(${t} EXCLUDE_FROM_ALL tests/${t}.c tests/g3d_test_support.c)
            target_link_libraries(${t} g3d)
            set_target_properties(${t} PROPERTIES LINKER_LANGUAGE CXX RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tests)
            add_dependencies(g3d_tests ${t})
            add_test(NAME ${t} COMMAND ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tests)
        endforeach()
        # counts the drops by intercepting the particle system (see the test)
        target_link_options(test_water_falls_spray PRIVATE -Wl,--wrap=g3d_particles_burst)
        target_link_options(test_water_splash PRIVATE -Wl,--wrap=g3d_particles_burst)
        # RHI checks run by hand (they compare GL against Vulkan): tests/run_rhi_vk.sh and tests/run_vk_scene.sh build them
        set(G3D_TESTS_RHI test_rhi_vk test_vk_scene test_gpu2d bench_instances demo_gi demo_river)
        add_custom_target(g3d_tests_rhi)
        foreach(t ${G3D_TESTS_RHI})
            add_executable(${t} EXCLUDE_FROM_ALL tests/${t}.c tests/g3d_test_support.c)
            target_link_libraries(${t} g3d)
            set_target_properties(${t} PROPERTIES LINKER_LANGUAGE CXX RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tests)
            add_dependencies(g3d_tests_rhi ${t})
        endforeach()
        set_tests_properties(${G3D_TESTS_CPU} PROPERTIES LABELS cpu TIMEOUT 120)
        set_tests_properties(${G3D_TESTS_GPU} PROPERTIES LABELS gpu TIMEOUT 300)
    endif()
endif()

if(IS_VITA)
    target_link_libraries(mod_3d
        ${SDL_GPU_LIBRARY}
        vitaGL
        vitashark
        SceShaccCg_stub
        SDL2
        SDL2_image
        SceGxm_stub
        SceDisplay_stub
        -L../../bin
        bgdrtm
        bggfx
        bggpu
        sdlhandler
        ${STDLIBSFLAGS}
        -lm
    )
elseif(IS_PROSPERO)
    # The actual GL driver archives (Mesa/gallium) and the libc++ runtime
    # (needed now for this module's raw-string/ufbx.c C++ TUs) are resolved
    # at eboot-packaging time, not here - this .a is a compile-only artifact
    # on PS5; see this module's platform-detection comment above.
    target_link_libraries(mod_3d
        ${SDL2_LIBRARY}
        ${SDL2_IMAGE_LIBRARY}
        ${SDL_GPU_LIBRARY}
        -L../../bin
        bgdrtm
        bggfx
        bggpu
        sdlhandler
        ${STDLIBSFLAGS}
    )
else()
    target_link_libraries(mod_3d
        ${SDL2_LIBRARY}
        ${SDL2_LIBRARIES}
        ${SDL2_IMAGE_LIBRARY}
        ${SDL2_image_LIBRARIES}
        ${SDL_GPU_LIBRARY}
        ${OPENGL_LIBRARIES}
        -L../../bin
        bgdrtm
        bggfx
        bggpu
        sdlhandler
        ${STDLIBSFLAGS}
        -lm
    )
    if(WIN32)
        target_link_libraries(mod_3d GLEW::GLEW)   # GL loader on Windows (MSYS2)
        # glew.h must come BEFORE gl.h in every source (mesh, texture...: they use glGenBuffers & co without including it): the include is forced
        target_compile_options(mod_3d PRIVATE -include GL/glew.h)
    endif()
endif()
