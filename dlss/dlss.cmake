# DLSS (optional): separate plugin, libg3d_dlss.so, that libmod_3d loads at run time. Only built if
# NVIDIA's DLSS SDK is present (github.com/NVIDIA/DLSS, its own license: it is not in this repository). Without it, the engine uses FSR 3.1.
#   -DG3D_DLSS_SDK=/path/to/sdk   (by default looks for vendor/dlss_sdk next to the project)
# Usage: include(.../dlss/dlss.cmake) with CMAKE_LIBRARY_OUTPUT_DIRECTORY already set (it goes next to the module).
set(G3D_DLSS_SDK "" CACHE PATH "Folder of NVIDIA's DLSS SDK")
set(_g3d_dlss_sdk "${G3D_DLSS_SDK}")
if(NOT _g3d_dlss_sdk)
    foreach(c "${CMAKE_SOURCE_DIR}/vendor/dlss_sdk" "${CMAKE_SOURCE_DIR}/../vendor/dlss_sdk")
        if(EXISTS "${c}/include/nvsdk_ngx.h")
            set(_g3d_dlss_sdk "${c}")
            break()
        endif()
    endforeach()
endif()
if(_g3d_dlss_sdk AND EXISTS "${_g3d_dlss_sdk}/include/nvsdk_ngx.h" AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT G3D_DLSS_DONE)
    set(G3D_DLSS_DONE ON)
    find_package(Vulkan QUIET)
    file(GLOB _g3d_ngx_dlss "${_g3d_dlss_sdk}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.*")
    add_library(g3d_dlss SHARED ${CMAKE_CURRENT_LIST_DIR}/g3d_dlss_plugin.cpp)
    set_target_properties(g3d_dlss PROPERTIES CXX_STANDARD 17 CXX_VISIBILITY_PRESET hidden)
    target_include_directories(g3d_dlss PRIVATE "${_g3d_dlss_sdk}/include" ${CMAKE_CURRENT_LIST_DIR})
    if(Vulkan_FOUND)
        target_include_directories(g3d_dlss PRIVATE ${Vulkan_INCLUDE_DIRS})
    else()
        target_include_directories(g3d_dlss PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../third_party/vulkan)
    endif()
    target_link_libraries(g3d_dlss PRIVATE "${_g3d_dlss_sdk}/lib/Linux_x86_64/libnvsdk_ngx.a" ${CMAKE_DL_LIBS})
    if(_g3d_ngx_dlss)
        list(GET _g3d_ngx_dlss 0 _g3d_ngx_dlss0)
        add_custom_command(TARGET g3d_dlss POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_g3d_ngx_dlss0}" "$<TARGET_FILE_DIR:g3d_dlss>/")
    endif()
    message(STATUS "libmod_3d: DLSS plugin with the SDK at ${_g3d_dlss_sdk}")
endif()

# Windows: NVIDIA's SDK only ships Visual C++ libraries (nvsdk_ngx_s.lib), which mingw cannot link. The plugin
# (g3d_dlss.dll, C interface) is built separately with clang-cl + lld-link against the CRT and Windows SDK downloaded by xwin
# (github.com/Jake-Shadle/xwin: `xwin --accept-license splat --output <dir>`); static CRT (/MT): it does not need the Visual C++
# redistributable. The rest of the engine is still built with mingw. nvngx_dlss.dll goes next to it.
#   -DG3D_DLSS_XWIN=<xwin splat dir>   (by default ~/.local/share/xwin/sdk)
if(_g3d_dlss_sdk AND EXISTS "${_g3d_dlss_sdk}/include/nvsdk_ngx.h" AND WIN32 AND NOT G3D_DLSS_DONE
   AND EXISTS "${_g3d_dlss_sdk}/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib")
    set(G3D_DLSS_XWIN "$ENV{HOME}/.local/share/xwin/sdk" CACHE PATH "Output of 'xwin splat' (CRT and Windows SDK) for the DLSS plugin")
    find_program(G3D_CLANG_CL NAMES clang-cl clang-cl-20 clang-cl-19 clang-cl-18)
    find_program(G3D_LLD_LINK NAMES lld-link lld-link-20 lld-link-19 lld-link-18)
    if(G3D_CLANG_CL AND G3D_LLD_LINK AND EXISTS "${G3D_DLSS_XWIN}/crt/include")
        set(G3D_DLSS_DONE ON)
        set(_x "${G3D_DLSS_XWIN}")
        if(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
            set(_o "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        elseif(CMAKE_LIBRARY_OUTPUT_DIRECTORY)
            set(_o "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
        else()
            set(_o "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
        set(_obj "${CMAKE_CURRENT_BINARY_DIR}/g3d_dlss_plugin.obj")
        add_custom_command(OUTPUT "${_o}/g3d_dlss.dll"
            COMMAND ${G3D_CLANG_CL} /nologo /std:c++17 /O2 /MT /EHsc -Wno-everything -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH
                    /imsvc "${_x}/crt/include" /imsvc "${_x}/sdk/include/ucrt" /imsvc "${_x}/sdk/include/um" /imsvc "${_x}/sdk/include/shared"
                    "/I${_g3d_dlss_sdk}/include" "/I${CMAKE_CURRENT_LIST_DIR}" "/I${CMAKE_CURRENT_LIST_DIR}/../third_party/vulkan"
                    /c "${CMAKE_CURRENT_LIST_DIR}/g3d_dlss_plugin.cpp" "/Fo${_obj}"
            COMMAND ${G3D_LLD_LINK} /nologo /dll "/out:${_o}/g3d_dlss.dll" "${_obj}" "${_g3d_dlss_sdk}/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib"
                    advapi32.lib user32.lib shell32.lib ole32.lib version.lib
                    "/libpath:${_x}/crt/lib/x86_64" "/libpath:${_x}/sdk/lib/um/x86_64" "/libpath:${_x}/sdk/lib/ucrt/x86_64"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_g3d_dlss_sdk}/lib/Windows_x86_64/rel/nvngx_dlss.dll" "${_o}/"
            DEPENDS "${CMAKE_CURRENT_LIST_DIR}/g3d_dlss_plugin.cpp" "${CMAKE_CURRENT_LIST_DIR}/g3d_dlss_plugin.h"
            COMMENT "DLSS plugin for Windows (clang-cl)" VERBATIM)
        add_custom_target(g3d_dlss ALL DEPENDS "${_o}/g3d_dlss.dll")
        message(STATUS "libmod_3d: DLSS plugin for Windows with the SDK at ${_g3d_dlss_sdk} (clang-cl + ${_x})")
    else()
        message(STATUS "libmod_3d: DLSS on Windows needs clang-cl, lld-link and the output of 'xwin splat' in G3D_DLSS_XWIN")
    endif()
endif()
