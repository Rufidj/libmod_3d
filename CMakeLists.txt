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
    # En Windows (MSYS2/MinGW) las entradas GL modernas (glUniform, glCreateShader...)
    # no las exporta opengl32; hace falta un cargador -> GLEW. En Linux no (los
    # prototipos vienen de GL_GLEXT_PROTOTYPES), asi que solo se busca en Windows.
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

# Backend Vulkan (opcional, solo PC por ahora): cmake -DG3D_VULKAN=ON. Activarlo en ejecucion: G3D_BACKEND=vulkan (+ G3D_SPV_DIR)
option(G3D_VULKAN "Backend Vulkan del RHI" OFF)
# PS5: -DG3D_VK_PS5=ON compila el backend Vulkan para la consola (RADV enlazado en el titulo; funciones por volk; pantalla por VK_KHR_display)
option(G3D_VK_PS5 "Backend Vulkan para PS5" OFF)
if(G3D_VK_PS5 AND IS_PROSPERO)
    add_definitions(-DG3D_HAVE_VULKAN -DG3D_VK_PS5)
    include_directories(../../vendor/ps5-vulkan)
    set(G3D_VK_SOURCES libmod_3d_rhi_vk.c libmod_3d_gpu2d.c ../../vendor/ps5-vulkan/volk.c)
endif()
if(G3D_VULKAN AND NOT IS_VITA AND NOT IS_PROSPERO AND NOT EMSCRIPTEN)
    find_package(Vulkan REQUIRED)
    add_definitions(-DG3D_HAVE_VULKAN)
    set(G3D_VK_SOURCES libmod_3d_rhi_vk.c libmod_3d_gpu2d.c)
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

set(SOURCES_LIBMOD_3D
    libmod_3d.c
    libmod_3d_math.c
    libmod_3d_glcaps.c
    libmod_3d_shader.c
    libmod_3d_texture.c
    libmod_3d_rhi.c
    libmod_3d_rhi_gl.c
    ${G3D_VK_SOURCES}
    libmod_3d_mesh.c
    libmod_3d_gltf.c
    libmod_3d_trlevel.c
    libmod_3d_obj.c
    libmod_3d_fbx.c
    ufbx.c
    libmod_3d_camera.c
    libmod_3d_renderer.c
    libmod_3d_scene.c
    libmod_3d_entity.c
    libmod_3d_material.c
    libmod_3d_light.c
    libmod_3d_primitives.c
    libmod_3d_terrain.c
    libmod_3d_zone.c
    libmod_3d_lvl.c
    libmod_3d_paint.c
    libmod_3d_water.c
    libmod_3d_flow.c
    libmod_3d_particles.c
    libmod_3d_fire.c
    libmod_3d_fx.c
    libmod_3d_weather.c
    libmod_3d_sprite.c
    libmod_3d_sky.c
    libmod_3d_ibl.c
    libmod_3d_occlusion.c
    libmod_3d_smaa.c
    libmod_3d_fsr.c
    libmod_3d_anim.c
    libmod_3d_collide.c
    libmod_3d_physics.c
    libmod_3d_road.c
    libmod_3d_mirror.c
    libmod_3d_instance.c
    libmod_3d_stream.c
    libmod_3d_worldgen.c
    libmod_3d_prefab.c
    libmod_3d_scenefile.c
    libmod_3d_pick.c
    libmod_3d_cloth.c
    libmod_3d_rope.c
    libmod_3d_chunkterrain.c
    libmod_3d_fluidfill.c
    libmod_3d_watersim.c
    libmod_3d_water_field.c
    libmod_3d_water_render.c
    libmod_3d_water_spectrum.c
    libmod_3d_water_falls.c
    libmod_3d_water_splash.c
    libmod_3d_erosion.c
    libmod_3d_scatter.c
    libmod_3d_cave.c
    libmod_3d_voxterrain.c
)

# Platform-specific sources (will add renderers later)
if(IS_VITA)
    # TODO: libmod_3d_renderer_vita.c
else()
    # TODO: libmod_3d_renderer_gpu.c
endif()

# ============================================================================
# Jolt Physics backend for rigid bodies. ON by default and self-contained:
# Jolt's source is vendored in jolt/ (MIT, see jolt/LICENSE), so a plain clone
# of this repo builds it with no submodule, no external checkout and no network.
# Nothing outside this module is needed.
#
# -DUSE_JOLT=OFF falls back to the custom rigid bodies in libmod_3d_physics.c.
# VITA always uses the fallback (Jolt is excluded there).
# ============================================================================
option(USE_JOLT "Use Jolt Physics for rigid bodies" ON)
if(USE_JOLT AND NOT IS_VITA AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/jolt/Build/CMakeLists.txt")
    message(WARNING "USE_JOLT is ON but jolt/ is missing - falling back to the built-in rigid bodies")
    set(USE_JOLT OFF)
endif()
if(USE_JOLT AND NOT IS_VITA)
    list(APPEND SOURCES_LIBMOD_3D libmod_3d_jolt.cpp)
endif()

# libmod_3d_shader.c, and libmod_3d_fsr.c/libmod_3d_smaa.c (via the
# fsr_shader.h/smaa_shader.h they #include) embed GLSL/HLSL sources as
# C++11 raw string literals (R"glsl(...)"), and ufbx.c (vendored) uses some
# too - none of that is valid C, so all four need the C++ front end
# regardless of their .c extension. Harmless everywhere: CMake passes -x c++
# for them and otherwise compiles identically.
set_source_files_properties(libmod_3d_shader.c libmod_3d_fsr.c libmod_3d_smaa.c ufbx.c PROPERTIES LANGUAGE CXX)

add_library(mod_3d ${LIBRARY_BUILD_TYPE} ${SOURCES_LIBMOD_3D})

if(USE_JOLT AND NOT IS_VITA)
    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
    if(IS_PROSPERO)
        # el perfilador de Jolt usa un thread_local con wrapper de init (_ZTH...), que el enlazador de PS5 no resuelve
        set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
        set(USE_AVX512 OFF CACHE BOOL "" FORCE)
    endif()
    set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)   # Windows: el compute de DX12 de Jolt pide dxcapi.h (no se usa)
    # Jolt is a static lib linked into our .so -> must be position-independent.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    add_subdirectory(jolt/Build ${CMAKE_BINARY_DIR}/jolt EXCLUDE_FROM_ALL)
    set_target_properties(Jolt PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/jolt)   # cada plataforma en su carpeta: antes todas escribian en build/bin/libJolt.a y se pisaban
    target_compile_definitions(mod_3d PRIVATE USE_JOLT)
    target_link_libraries(mod_3d Jolt)
    set_target_properties(mod_3d PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
endif()

# ============================================================================
# Linking
# ============================================================================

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
        sdlhandler
        ${STDLIBSFLAGS}
    )
else()
    if(G3D_VK_SOURCES)
        target_link_libraries(mod_3d Vulkan::Vulkan)
    endif()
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
        sdlhandler
        ${STDLIBSFLAGS}
        -lm
    )
    if(WIN32)
        target_link_libraries(mod_3d GLEW::GLEW)   # cargador GL en Windows (MSYS2)
        # glew.h tiene que ir ANTES que gl.h en cada fuente (mesh, texture...: usan glGenBuffers & co sin incluirlo): se fuerza la inclusion
        target_compile_options(mod_3d PRIVATE -include GL/glew.h)
    endif()
endif()
