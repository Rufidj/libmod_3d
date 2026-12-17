# libmod_3d para BennuGD3: el MISMO modulo y el mismo motor que en BennuGD2, compilados contra la API
# publica de BennuGD3 (libbgd3core + libbgd3rtm). No se toca nada de BennuGD3: este modulo es de
# terceros, como examples/24-user-module, y se compila aparte como libmod3_3d (import "libmod_3d").
#
#   cmake -S bgd3 -B build-bgd3 -DBGD3_ROOT=/ruta/a/BennuGD3
#   cmake --build build-bgd3 -j
#
# BennuGD3 tiene que estar compilado antes (./build.sh linux). Deja build-bgd3/libmod3_3d.so:
# copialo junto a bgd3i (o ponlo en LD_LIBRARY_PATH).
cmake_minimum_required(VERSION 3.16)
project(mod3_3d C CXX)

set(BGD3_ROOT "" CACHE PATH "Carpeta de BennuGD3 (ya compilado)")
set(BGD3_TARGET "linux-gnu" CACHE STRING "Plataforma de BennuGD3 (carpeta de build/ y dependencies/)")
if(NOT BGD3_ROOT OR NOT EXISTS "${BGD3_ROOT}/bgdcore/include/bgdcore/bgdcore.h")
    message(FATAL_ERROR "Indica BennuGD3 con -DBGD3_ROOT=/ruta/a/BennuGD3")
endif()
set(BGD3_BIN "${BGD3_ROOT}/build/${BGD3_TARGET}/bin")
if(NOT EXISTS "${BGD3_BIN}/libbgd3core.so" AND NOT EXISTS "${BGD3_BIN}/libbgd3core.dll")
    message(FATAL_ERROR "No encuentro BennuGD3 compilado en ${BGD3_BIN}: compila antes BennuGD3 (./build.sh linux)")
endif()

set(G3D_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
# El RHI (g_rhi.c) esta hoy en libbggpu de BennuGD2; se compila aqui dentro (solo el backend OpenGL).
set(G3D_RHI_DIR "${G3D_DIR}/../libbggpu" CACHE PATH "Carpeta con g_rhi.c / g_rhi.h")

include(${G3D_DIR}/libmod_3d_sources.cmake)
list(TRANSFORM SOURCES_LIBMOD_3D PREPEND "${G3D_DIR}/")
list(APPEND SOURCES_LIBMOD_3D "${G3D_RHI_DIR}/g_rhi.c")

find_package(OpenGL REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(G3D_IMAGE REQUIRED SDL2_image)
endif()

# Jolt (fisica), igual que en BennuGD2: vendido en jolt/
option(USE_JOLT "Fisica con Jolt" ON)
if(USE_JOLT AND EXISTS "${G3D_DIR}/jolt/Build/CMakeLists.txt")
    list(APPEND SOURCES_LIBMOD_3D "${G3D_DIR}/libmod_3d_jolt.cpp")
    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
    set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_subdirectory(${G3D_DIR}/jolt/Build ${CMAKE_BINARY_DIR}/jolt EXCLUDE_FROM_ALL)
    set_target_properties(Jolt PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
else()
    set(USE_JOLT OFF)
endif()

set_source_files_properties(${G3D_DIR}/libmod_3d_shader.c ${G3D_DIR}/libmod_3d_fsr.c ${G3D_DIR}/libmod_3d_smaa.c ${G3D_DIR}/ufbx.c
                            PROPERTIES LANGUAGE CXX)

add_library(mod3_3d SHARED ${SOURCES_LIBMOD_3D})
set_target_properties(mod3_3d PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(mod3_3d PRIVATE __BGD3__ __LIBMOD_3D USE_SDL2_GPU=1)
target_include_directories(mod3_3d PRIVATE
    ${G3D_DIR}
    ${G3D_RHI_DIR}
    ${BGD3_ROOT}/bgdapps/include
    ${BGD3_ROOT}/bgdapps/bgdrtm
    ${BGD3_ROOT}/bgdcore/include
    ${BGD3_ROOT}/build/${BGD3_TARGET}/bgdcore/include      # bgdcore/config.h (generado)
    ${BGD3_ROOT}/vendor/sdl-gpu/include
    ${BGD3_ROOT}/vendor/sdl2/${BGD3_TARGET}/include/SDL2
    ${G3D_IMAGE_INCLUDE_DIRS})
target_link_libraries(mod3_3d PRIVATE
    -L${BGD3_BIN} bgd3rtm bgd3core
    ${BGD3_ROOT}/dependencies/${BGD3_TARGET}/libSDL2_gpu.so
    ${BGD3_ROOT}/vendor/sdl2/${BGD3_TARGET}/lib/libSDL2.so
    ${G3D_IMAGE_LINK_LIBRARIES}
    ${OPENGL_LIBRARIES} m)
if(USE_JOLT)
    target_compile_definitions(mod3_3d PRIVATE USE_JOLT)
    target_link_libraries(mod3_3d PRIVATE Jolt)
endif()

# --- C nativo (bgd3c -t c): libg3dnative = el motor + los mismos envoltorios de libmod_3d.c, enlazado SOLO contra
#     libbgd3core (sin interprete). gen_native.py deja tambien libmod_3d.bgdn en esta carpeta: con BGDN_PATH apuntando
#     aqui (y a <bin de BennuGD3>/bgdn), `bgd3c -t c --project` lo usa para traducir las llamadas al 3D.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(G3D_NATIVE_WRAP ${CMAKE_BINARY_DIR}/g3d_native_wrap.c)
add_custom_command(OUTPUT ${G3D_NATIVE_WRAP} ${CMAKE_BINARY_DIR}/libmod_3d.bgdn
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/gen_native.py ${CMAKE_BINARY_DIR} ${CMAKE_BINARY_DIR}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/gen_native.py ${G3D_DIR}/libmod_3d_exports.h ${G3D_DIR}/libmod_3d.c)
set(G3D_NATIVE_SOURCES ${SOURCES_LIBMOD_3D})
list(FILTER G3D_NATIVE_SOURCES EXCLUDE REGEX "/libmod_3d\\.c$")
add_library(g3dnative SHARED ${G3D_NATIVE_SOURCES} ${G3D_NATIVE_WRAP})
set_target_properties(g3dnative PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(g3dnative PRIVATE __BGD3__ G3D_NATIVE __LIBMOD_3D USE_SDL2_GPU=1)
target_include_directories(g3dnative PRIVATE
    ${G3D_DIR}
    ${G3D_RHI_DIR}
    ${BGD3_ROOT}/bgdcore/include
    ${BGD3_ROOT}/build/${BGD3_TARGET}/bgdcore/include
    ${BGD3_ROOT}/vendor/sdl-gpu/include
    ${BGD3_ROOT}/vendor/sdl2/${BGD3_TARGET}/include/SDL2
    ${G3D_IMAGE_INCLUDE_DIRS})
target_link_libraries(g3dnative PRIVATE
    -L${BGD3_BIN} bgd3core
    ${BGD3_ROOT}/dependencies/${BGD3_TARGET}/libSDL2_gpu.so
    ${BGD3_ROOT}/vendor/sdl2/${BGD3_TARGET}/lib/libSDL2.so
    ${G3D_IMAGE_LINK_LIBRARIES}
    ${OPENGL_LIBRARIES} m)
if(USE_JOLT)
    target_compile_definitions(g3dnative PRIVATE USE_JOLT)
    target_link_libraries(g3dnative PRIVATE Jolt)
endif()
