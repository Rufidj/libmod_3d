# libmod_3d — Complete guide to the 3D engine for BennuGD2 and BennuGD3

> A modern 3D rendering engine (OpenGL 3.3+/4.x and Vulkan) integrated as a **native module**
> of BennuGD2 and of BennuGD3 (the same sources and the same `.PRG` API in both). It is imported from a `.PRG` with `import "libmod_3d";` and exposes ~350
> `G3D_*` functions for scenes, models (glTF/OBJ/FBX/MD3/Tomb Raider), PBR,
> shadows, IBL, water, physics (Jolt), particles, terrain, large worlds, etc.
>
> This document describes **what each source file contains**, **what each exported
> function does**, and **how to build it together with BennuGD2 or BennuGD3**.
>
> The original Spanish version is [`../DOCUMENTACION_MOTOR_3D.md`](../DOCUMENTACION_MOTOR_3D.md).
> The complete, generated list of functions is [`API.md`](API.md).

---

## Contents

1. [General architecture](#1-general-architecture)
2. [How a module plugs into BennuGD2 and BennuGD3](#2-how-a-module-plugs-into-bennugd2-and-bennugd3)
3. [Building together with BennuGD2](#3-building-together-with-bennugd2)
   - 3b. [Building together with BennuGD3](#3b-building-together-with-bennugd3)
4. [Source file map](#4-source-file-map)
5. [Main data structures](#5-main-data-structures)
6. [API reference by subsystem](#6-api-reference-by-subsystem)

How to use maps (your own `.wld`, DIV2, Doom, Duke Nukem 3D, Quake, Half-Life, `.map` sources): [MAPS.md](MAPS.md)
(en español: [MAPAS.md](MAPAS.md)).

---

## 1. General architecture

The engine is a **forward rendering pipeline** with:

- **Forward+ with shadows**: shadow mapping (CSM), Cook‑Torrance GGX PBR, clustered lights.
- **Real IBL** generated from the sky itself (irradiance cubemap + prefiltered chain + BRDF LUT).
- **Post-processing**: HDR, tonemapping, bloom, SSAO, SMAA, TAA, FSR 1 and FSR 3.1 (upscaling), optional DLSS.
- **Culling**: frustum + hardware occlusion queries + distance LOD.
- **Physics**: **Jolt Physics** backend (default) or a custom kinematic fallback.
- **Content**: glTF/GLB, OBJ, FBX (ufbx), MD3 and native Tomb Raider levels (TR1–TR5).
- **Large worlds**: GPU instancing, tile streaming, procedural generation, *world rebase* (precision).
- **World tools**: sculptable terrain, texture painting, prefabs, `.scene` files.

All drawing goes through a rendering hardware interface (RHI, [`../rhi/`](../rhi/)) with an OpenGL backend and a
Vulkan backend. Main platform: **PC (Linux/Windows/macOS)**; it also builds for the web (WebGL 2), PS Vita and PS5.

Global state lives in `g_3d_engine` (see [`../src/libmod_3d.h`](../src/libmod_3d.h)): fixed limits of
4096 entities, 16 scenes, 16 cameras, 1024 lights, 256 materials, 512 models, 1024 textures.

---

## 2. How a module plugs into BennuGD2 and BennuGD3

Both interpreters load native functions from a dynamic library (BennuGD2: `libmod_3d.so` /
`.dll` / `.dylib`; BennuGD3: `libmod3_3d.so` / `.dll`). The `.PRG` side is the same: `import "libmod_3d";`
and the same `G3D_*` functions. The bridge is [`../src/libmod_3d_exports.h`](../src/libmod_3d_exports.h):

- **`constants_def[]`** — constants visible in the `.PRG`: `C_3D`,
  `G3D_LIGHT_DIRECTIONAL/POINT/SPOT`, `C3D_ENTITY/LIGHT/CAMERA`.
- **`locals_def`** — local variables injected into **every process** when
  the module is imported: `angle_x/y/z`, `size_z`, `entity`, `target_x/y/z`, `fov`,
  `intensity`, `range`, `cone_angle`.
- **`functions_exports[]`** — the `FUNC(name, signature, return_type, wrapper)` table.
- **`module_initialize` / `module_finalize`** — load/unload hooks.

In BennuGD3 the same table and the same wrappers are used: [`../src/libmod_3d_host.h`](../src/libmod_3d_host.h)
translates the few BennuGD2 names the module uses to the public API of `libbgd3core` (`bgc_*`); the engine itself
knows neither interpreter. When a program is translated to C (`bgd3c -t c`), the generated code calls the
`g3dn_*()` functions directly, with C signatures, from `libg3dnative` (see [§3b](#3b-building-together-with-bennugd3)).

### How to read the signatures (important for this document)

Each function is declared with `FUNC("NAME", "signature", RETURN_TYPE, wrapper_bgd)`.
The **signature** string encodes the parameters, one character per parameter:

| Letter | Type in the `.PRG` | Meaning |
|:---:|---|---|
| `I` | `INT` | integer (64 bit) |
| `F` | `FLOAT`/`DOUBLE` | real (in BennuGD2 `FLOAT`s are `double`) |
| `S` | `STRING` | string (file path, name…) |
| `P` | pointer / variable by reference | **output parameter**: you pass a variable and the function fills it |
| `""` | (empty) | no parameters |

The return type is `TYPE_INT` or `TYPE_FLOAT`. In this document each function
is shown with its signature exactly as it appears in the table.

> **Angle convention:** many demos multiply degrees by `1000`
> (e.g. `sin(yaw * 1000)`) because BennuGD2's trigonometric functions
> work in **thousandths of a degree**. Engine functions that take rotations
> expect **degrees** (internally `g3d_model_spawn` converts with `MD2RAD`).

---

## 3. Building together with BennuGD2

The module lives inside the BennuGD2 tree in `modules/libmod_3d/` and is built
as part of the global build. It relies on BennuGD2's own libraries:
`bgdrtm` (runtime), `bggfx` (2D graphics/window) and `sdlhandler`.

### 3.1 Dependencies

- **CMake ≥ 3.5** and a C/C++ compiler (C++17 for Jolt).
- **SDL2**, **SDL2_image**, **OpenGL** (dev packages).
- **Jolt Physics**: *vendored* in `third_party/jolt/` (MIT). No submodule or network
  needed; a clone of the repo already builds with physics. With `-DUSE_JOLT=OFF` the
  fallback in `src/libmod_3d_physics.c` is used.
- **cgltf.h**, **ufbx.c/.h**, Recast/Detour, SMAA and FSR sources: included in `third_party/` (see [`../THIRD_PARTY.md`](../THIRD_PARTY.md)).

### 3.2 Full build (recommended)

From the root of the BennuGD2 repo, the `build.sh` script configures CMake and builds
everything (the `bgdc` compiler, the `bgdi` interpreter and all modules including this one):

```bash
cd BennuGD2
./build.sh linux            # linux-gnu target -> output in build/linux-gnu/bin/
# useful options:  debug   clean   verbose   one-job   static
# other targets:   windows  windows32  linux32  macosx  switch  android
```

Result in `build/linux-gnu/bin/`: `bgdc`, `bgdi`, `libmod_3d.so` and the rest of the modules.

### 3.3 Rebuilding ONLY the 3D module (fast iteration)

When the build directory already exists and you only touch the engine's C:

```bash
cd BennuGD2/build/linux-gnu
make mod_3d                 # rebuilds and links libmod_3d.so into ../../bin/
```

> The CMake *target* is called **`mod_3d`** (not `libmod_3d`). The `.so` is left in
> `build/linux-gnu/bin/`, which is where `bgdi` looks for modules.

### 3.4 Compiling and running a `.PRG`

```bash
cd BennuGD2/modules/libmod_3d/TEST
bgdc TEST_TR.PRG            # compile  -> TEST_TR.dcb
bgdi TEST_TR.dcb            # run
```

A minimal `.PRG` imports the module like this:

```c
import "libmod_gfx";
import "libmod_misc";
import "libmod_input";
import "libmod_3d";
```

### 3.5 Platform notes (from `CMakeLists.txt`)

- `-D__LIBMOD_3D` defines the module; on VITA `-DVITA` is added and Jolt is excluded.
- Jolt is built as a static library with **PIC** (position independent code) because it
  is linked into the `.so`; its tests/samples/viewer are disabled.
- `mod_3d` is built as **C++17** when Jolt is enabled (because of the `.cpp`).
- `-DG3D_TESTS=ON` builds the tests in `tests/` and registers them in ctest (see the [README](../README.md)).

---

## 3b. Building together with BennuGD3

BennuGD3 **does not carry the module**: it is added to a BennuGD3 tree as `bgdmodules/libmod_3d/`, with this repository
in `engine/` and [`../bgd3/module/CMakeLists.txt`](../bgd3/module/CMakeLists.txt), a thin wrapper, next to it. It only uses the public API of `libbgd3core`/`libbgd3rtm`, like `bgdmodules/libmod_example`.

### 3b.1 Requirements

- A desktop build (Linux or Windows) with OpenGL and the **SDL_gpu backend** of bgdcore. Static builds (consoles, web)
  and Android are skipped: CMake prints why and builds the rest of BennuGD3. In a static build an empty `mod_3d` library is
  left so the interpreter still links; a program that imports `libmod_3d` does not compile there.
- Android is not supported yet. The engine draws with desktop OpenGL 3.3+/4.x or Vulkan; on Android it would need the
  GLES 3 paths (used today by the BennuGD2 web and Vita builds) or BennuGD3's Vulkan renderer, and none of it has been
  built or tested there. The PS5 uses the native C library instead (`bgd3c -t c`), not the static interpreter.
- The same dependencies as in BennuGD2 (SDL2, SDL2_image, OpenGL); Jolt, Recast, etc. come from `third_party/`.
- This repository cloned into `bgdmodules/libmod_3d/engine`, and `bgd3/module/CMakeLists.txt` copied (below).

### 3b.2 Building

With the module in place, the normal build of BennuGD3 also builds it:

```bash
cd BennuGD3
git clone https://github.com/SplinterGU/libmod_3d.git bgdmodules/libmod_3d/engine
cp bgdmodules/libmod_3d/engine/bgd3/module/CMakeLists.txt bgdmodules/libmod_3d/
./build.sh linux                 # output: build/linux-gnu/bin/
```

Result in `build/linux-gnu/bin/`:

| File | What it is |
|---|---|
| `libmod3_3d.so` | the module for the `bgd3i` interpreter (`import "libmod_3d"`) |
| `libg3dnative.so` | the same engine and wrappers, linked only against `libbgd3core`, for `bgd3c -t c` |
| `libg3d_dlss.so` | the optional DLSS plugin (only if NVIDIA's SDK is present, see `dlss/dlss.cmake`) |

CMake options of the wrapper: `G3D_VULKAN` (default ON, draws with BennuGD3's Vulkan device) and `G3D_USE_JOLT`
(default ON).

### 3b.3 Running a `.PRG`

```bash
bgd3c game.prg && bgd3i game.dcb3            # interpreter
bgd3c -t c game.prg                          # translate to C (native code)
bgd3c --project out/ game.prg                # buildable C project that links libg3dnative
```

`libmod_3d.bgdn` tells `bgd3c` which C function implements each `G3D_*` when translating to C. It is not kept in
the repository: every build generates it with [`../bgd3/gen_native.py`](../bgd3/gen_native.py) and puts it next to
`bgd3c`, in `bgdn/`.

### 3b.4 Rendering and differences with BennuGD2

- The engine draws with the renderer that BennuGD3's SDL_gpu uses: with **OpenGL**, inside its context; with
  **Vulkan**, with its same device (it asks for Vulkan 1.3 when loaded) into its own image, which is then drawn as a
  graphic. `G3D_BGD3_VULKAN=0` in the environment asks for OpenGL again.
- With Vulkan, shaders are SPIR-V. They are looked up in the game's `spv/` folder (or in `G3D_SPV_DIR`); a program
  that is missing is generated on the spot with [`../tools/rhi_vk/glsl2spv.py`](../tools/rhi_vk/glsl2spv.py)
  (python3 + glslangValidator; `G3D_GLSL2SPV` gives its path, `G3D_SPV_AUTO=0` turns it off) and stays in that
  folder, ready to be packaged with the game. A shipped game without the converter needs its `spv/` folder
  complete.
- **Errors**: an invalid object identifier goes to `ON ERROR` in BennuGD3 (fatal without a handler); in BennuGD2 it
  is printed on stderr and the call does nothing (see the [README](../README.md#errors)).
- Everything else (functions, constants, local variables, angle and signature conventions) is the same.

### 3b.5 Against an installed BennuGD3

A standalone `libbgd3core` can be installed on its own (`cmake -S <BennuGD3>/bgdcore -DBGDCORE_SHARED=ON ...` and
`cmake --install`), which leaves the headers, the library and `bgdcore.pc`. Against that, [`../bgd3/CMakeLists.txt`](../bgd3/CMakeLists.txt)
builds the native engine without the BennuGD3 sources:

```bash
export PKG_CONFIG_PATH=<prefix>/lib/pkgconfig
cmake -S bgd3 -B build-g3dnative -DSDL_GPU_INCLUDE_DIR=<BennuGD3>/vendor/sdl-gpu/include
cmake --build build-g3dnative && cmake --install build-g3dnative --prefix <prefix>
# -> <prefix>/lib/libg3dnative.so and <prefix>/lib/bgdn/libmod_3d.bgdn
BGDN_PATH=<prefix>/lib/bgdn:<bgd3c dir>/bgdn bgd3c --project out/ --bgdcore <prefix> game.prg
```

Notes:

- `SDL_gpu.h` is not installed by bgdcore, so its folder is given by hand.
- The installed `libbgd3core.so` has no rpath to the sdl-gpu it was built with: linking the game needs
  `-Wl,-rpath-link,<sdl-gpu lib dir>` (or sdl-gpu installed in a system folder), and running it needs that folder in the
  library path. This is a detail of BennuGD3's install, not of the module.
- Only the native library can be built this way. The module for `bgd3i` (`libmod3_3d`) needs `bgdapps/include` and
  `bgdrtm`, which BennuGD3 does not install, so it is built inside the BennuGD3 tree (§3b.2).

---

## 4. Source file map

All engine sources are in [`../src/`](../src/) and listed in [`../libmod_3d_sources.cmake`](../libmod_3d_sources.cmake);
third party code is in [`../third_party/`](../third_party/). Each `.c` has its `.h` except where noted.

### 4.1 Core and infrastructure

| File | Contents |
|---|---|
| [`libmod_3d.c`](../src/libmod_3d.c) / `.h` | **The module's heart.** Global state `g_3d_engine`, `module_initialize/finalize` hooks, and **most `*_bgd` wrappers** that convert BennuGD2 parameters into C calls. `g3d_model_spawn` lives here (instantiates a whole model with automatic PBR materials). Defines the `G3D_Material/Texture/Mesh/Model/Entity/Light/Camera/Scene/Engine` types. |
| [`libmod_3d_exports.h`](../src/libmod_3d_exports.h) | Export table to BennuGD2 (constants, locals and `FUNC(...)`). It is the **index of the whole public API**. |
| [`g3d.h`](../src/g3d.h) / [`g3d_api.c`](../src/g3d_api.c) | The engine's C API, usable without the interpreter (BennuGD3 native C, the `g3d_cubos` demo). |
| [`libmod_3d_math.c`](../src/libmod_3d_math.c) / `.h` | Dependency-free 3D math: `Vec2/3/4`, `Quat`, `Mat4` (4x4 *column-major*), transforms, projections, look-at. The base of everything else. |
| [`libmod_3d_shader.c`](../src/libmod_3d_shader.c) / `.h` | GLSL shader compilation/linking and *uniform* management (through the RHI). PC (GL 3.3+) and GLES variants. Contains the GLSL code of PBR/shadows/post. |
| [`libmod_3d_texture.c`](../src/libmod_3d_texture.c) / `.h` | Image loading (PNG/JPG/TGA… via SDL2_image), GPU upload and texture cache. Exports `G3D_LOAD_TEXTURE`. |
| [`libmod_3d_mesh.c`](../src/libmod_3d_mesh.c) / `.h` | Mesh structures and GPU *buffers*. AABB computation (`g3d_mesh_calculate_bounds`, `g3d_model_calculate_bounds`), submeshes, vertex upload. |
| [`libmod_3d_renderer.c`](../src/libmod_3d_renderer.c) / `.h` | **Forward pipeline.** Orchestrates: frustum culling → shadow pass (depth) → forward pass with PBR lighting → post (fog, HDR, bloom, SSAO, SMAA, TAA, FSR). Holds almost all render configuration (`g3d_set_*`). The largest file together with `libmod_3d.c`. |
| [`libmod_3d_rhi.h`](../src/libmod_3d_rhi.h) / [`libmod_3d_rhi_gl.c`](../src/libmod_3d_rhi_gl.c) | The RHI as seen by the engine, and its OpenGL backend. The Vulkan backend is in [`../rhi/vulkan/`](../rhi/vulkan/). |
| [`libmod_3d_camera.c`](../src/libmod_3d_camera.c) / `.h` | Cameras: view/projection matrices, FPS/third person/orthographic, FOV, look-at. |
| [`libmod_3d_scene.c`](../src/libmod_3d_scene.c) / `.h` | Scene management: collections of entities, lights and cameras. |
| [`libmod_3d_entity.c`](../src/libmod_3d_entity.c) / `.h` | Entities (objects with transform + mesh + material). `g3d_model_spawn` and submesh instancing helpers; dents (§6.31). |
| [`libmod_3d_material.c`](../src/libmod_3d_material.c) / `.h` | Materials: base color, metallic, roughness, textures and PBR maps (normal/metal/rough/height). |
| [`libmod_3d_light.c`](../src/libmod_3d_light.c) / `.h` | Directional/point/spot lights, with shadows and shadow quality. |

### 4.2 Model loaders

| File | Contents |
|---|---|
| [`libmod_3d_gltf.c`](../src/libmod_3d_gltf.c) / `.h` | **glTF 2.0** loader (`.gltf`/`.glb`) via cgltf. Converts to `G3DModel` with meshes, PBR materials, skeleton and animations. *Recenter* and spatial *chunking* options. The most robust path for characters. |
| [`libmod_3d_obj.c`](../src/libmod_3d_obj.c) / `.h` | **Wavefront .obj** loader (static meshes + base color textures from `.mtl`). |
| [`libmod_3d_fbx.c`](../src/libmod_3d_fbx.c) / `.h` | **FBX** loader via `ufbx` (static + *skinned* + animations, Mixamo style). Tolerant texture lookup by name/path (including a *fallback* by material name when the FBX has no links). |
| `third_party/ufbx.c` / `ufbx.h` | Single-file FBX parsing library (third party). |
| [`libmod_3d_trlevel.c`](../src/libmod_3d_trlevel.c) / `.h` | **Native Tomb Raider level loader** (`.PHD`/`.TR2`/`.tr4`/`.TRC`, TR1–TR5). Reads rooms, geometry and textures from the level itself; detects the version by *magic*/extension. `G3D_LOAD_TR`, `G3D_TR_PROBE`. |
| [`libmod_3d_anim.c`](../src/libmod_3d_anim.c) / `.h` | **Skeletal animation** playback (glTF/FBX), skinning on the CPU or the GPU. Pose sampling, *blending*, root lock (`lock_root`). |

### 4.3 Physics and collision

| File | Contents |
|---|---|
| [`libmod_3d_collide.c`](../src/libmod_3d_collide.c) / `.h` | **Simple** collision against the AABBs of entities marked as solid: *move-and-slide* of a vertical cylinder and ray-vs-boxes *raycast*. Enough for walls/props and *picking*. |
| [`libmod_3d_physics.c`](../src/libmod_3d_physics.c) / `.h` | Own **light kinematic** physics layer: capsule *character controllers* (walking/jumping on the heightmap or voxel surface, sliding on slopes, climbing steps) and AABB boxes. Also holds the *fallback* implementation of *rigid bodies* (when `USE_JOLT` is off). |
| [`libmod_3d_jolt.cpp`](../src/libmod_3d_jolt.cpp) | **Jolt Physics** backend (optional, ON by default). Implements the same `g3d_rigidbody_*`/mesh collision API as `physics.c`, feeding the terrain heightmap as a *HeightFieldShape*. `.PRG`s do not change with the backend. |
| [`libmod_3d_nav.cpp`](../src/libmod_3d_nav.cpp) / `.h` | AI navigation with Recast/Detour (§6.30). |
| [`libmod_3d_ledge.c`](../src/libmod_3d_ledge.c) / `.h` | Ledges of a wall for hands to take hold of, found on the level collision geometry (needs Jolt). |

### 4.4 Environment, sky and water

| File | Contents |
|---|---|
| [`libmod_3d_sky.c`](../src/libmod_3d_sky.c) / `.h` | Sky: procedural vertical gradient (zenith→horizon with sun *glow*) or equirectangular panorama. Clouds and low clouds. |
| [`libmod_3d_ibl.c`](../src/libmod_3d_ibl.c) / `.h` | **Real Image Based Lighting** generated from the sky being rendered: environment cubemap → irradiance (diffuse) + prefiltered chain (specular by *roughness*) + BRDF LUT. Lazy capture (only when the sky changes). |
| [`libmod_3d_water.c`](../src/libmod_3d_water.c) / `.h` | **Animated water surface**: plane with its own shader (FFT and sum-of-sines waves, analytic normals, Fresnel, sun specular, transparency, planar reflection/SSR, ocean, ripples/splashes). Rendering in `libmod_3d_water_render.c` and `libmod_3d_water_shaders.h`. |
| [`libmod_3d_water_field.c`](../src/libmod_3d_water_field.c) / `.h` | **Unified water simulation** (*shallow water* height field): water is a DEPTH field per cell over the terrain; it flows downhill, and lakes/rivers/waterfalls/deltas emerge from a single surface. Authoring = sources + gravity. |
| [`libmod_3d_water_wake.c`](../src/libmod_3d_water_wake.c) / `.h` | Water deformed by whatever moves through it: wakes, hits (§6.32). |
| [`libmod_3d_flow.c`](../src/libmod_3d_flow.c) / `.h` | **Moving water** (waterfalls/rivers): ribbons whose texture *scrolls* along them; vertical = waterfall, sloped = river. |
| [`libmod_3d_fluidfill.c`](../src/libmod_3d_fluidfill.c) | **Flooding of depressions** (*flood-fill*): given a terrain and a seed, finds the overflow level and builds a flat lake mesh that fits the basin. (No `.h`.) |
| [`libmod_3d_fire.c`](../src/libmod_3d_fire.c) / `.h` | **Procedural fire** (torches/bonfires): *billboard* with a noise flame shader (HDR so it *blooms*) + a warm, flickering point light. |
| [`libmod_3d_particles.c`](../src/libmod_3d_particles.c) / `.h` | **GPU particles** (*point sprites*): waterfall spray, splashes, mist, fountains. Emitter with a particle pool updated on the CPU. |
| [`libmod_3d_weather.c`](../src/libmod_3d_weather.c) / `.h` | Snow, rain, wet surfaces and the roof map (§6.8). |
| [`libmod_3d_mirror.c`](../src/libmod_3d_mirror.c) / `.h` | **Planar mirrors** (several, each with its own reflection): renders the reflected scene into the mirror's texture; no texture asset needed. |

### 4.5 Post-processing and culling

| File | Contents |
|---|---|
| [`libmod_3d_occlusion.c`](../src/libmod_3d_occlusion.c) / `.h` | **Hardware occlusion culling** (*GL occlusion queries*): after the opaque pass, each entity's AABB is tested against *depth*; if no sample passes, it is skipped on the next frame. Visibility with 1 frame of delay (no *stalls*). |
| [`libmod_3d_smaa.c`](../src/libmod_3d_smaa.c) / `.h` | **SMAA 1x** (antialiasing, Jimenez et al.): 3 passes over the LDR image (edge detection → blend weights with LUTs → *blending*). Sources vendored in `third_party/smaa/` and `src/smaa_shader.h`. |
| [`libmod_3d_taa.c`](../src/libmod_3d_taa.c) / `.h` | Temporal antialiasing with per-object motion vectors. |
| [`libmod_3d_fsr.c`](../src/libmod_3d_fsr.c) / `.h` | **AMD FSR 1** (spatial upscaling): EASU (edge-adaptive upsample) + RCAS (sharpen). Renders at a lower resolution and scales to the screen's. Sources in `third_party/fsr/` and `src/fsr_shader.h`. |
| [`libmod_3d_fsr3.c`](../src/libmod_3d_fsr3.c) / `.h` | **AMD FSR 3.1** (temporal upscaling); its passes are generated into `libmod_3d_fsr3_shaders.h` by `tools/gen_fsr3.py`. |
| [`libmod_3d_dlss.c`](../src/libmod_3d_dlss.c) / `.h` | Loader for the optional DLSS plugin (`dlss/`). |
| [`libmod_3d_post.c`](../src/libmod_3d_post.c) / `.h` | Camera post-processing: auto exposure, grading, lens, LUT, depth of field, motion blur, volumetric fog. |

### 4.6 Terrain and world tools

| File | Contents |
|---|---|
| [`libmod_3d_primitives.c`](../src/libmod_3d_primitives.c) / `.h` | Generation of **primitives**: cube, sphere, plane, terrain (heightmap), cliffs, mountains. |
| [`libmod_3d_terrain.c`](../src/libmod_3d_terrain.c) / `.h` | **Runtime terrain editing** (for the editor): raise/lower, smooth and flatten brushes; recomputes normals and re-uploads the mesh. |
| [`libmod_3d_paint.c`](../src/libmod_3d_paint.c) / `.h` | **Texture painting on terrain**: an RGBA 0..1 canvas stretched over the terrain; it is filled with a base and other textures are painted with a brush, baking a single albedo. |
| [`libmod_3d_chunkterrain.c`](../src/libmod_3d_chunkterrain.c) / `.h` | **Chunked terrain** (kilometre-sized worlds): a single shared height array, rendered as a grid of meshes for per-chunk *frustum culling*; seamless edges (geometry and light). The caller (editor) owns the state. |
| [`libmod_3d_cave.c`](../src/libmod_3d_cave.c) / `.h` | **Voxel caves** (hybrid with the heightmap): underground density volumes sculpted with a spherical 3D brush, meshed with *marching cubes* (tables in `libmod_3d_mctables.h`). |
| [`libmod_3d_voxterrain.c`](../src/libmod_3d_voxterrain.c) / `.h` | **Full voxel terrain** (marching cubes): the whole terrain is a chunked 3D density field; supports caves/overhangs/arches and a single dig/add brush. Derived surface for water/collision. |
| [`libmod_3d_worldgen.c`](../src/libmod_3d_worldgen.c) / `.h` | **Procedural terrain** for *streamed* worlds: deterministic height function (fBm *value noise*); same coordinates → same terrain, adjacent tiles match at the seams. Biomes and textures by height. |
| [`libmod_3d_erosion.c`](../src/libmod_3d_erosion.c) / `.h` | Hydraulic and thermal erosion of a heightmap. |
| [`libmod_3d_pick.c`](../src/libmod_3d_pick.c) / `.h` | **Screen→world picking**: unprojects a pixel and marches the ray against the *heightfield*, giving the point under the cursor (placing things with the mouse). |
| [`libmod_3d_prefab.c`](../src/libmod_3d_prefab.c) / `.h` | **Prefabs**: named groups of pieces (boxes) with transform/color/texture/collider; saved/loaded as text and instantiated in the scene with position + yaw. |
| [`libmod_3d_scenefile.c`](../src/libmod_3d_scenefile.c) / `.h` | **`.scene` files** (declarative text map): terrain, sky, fog, lights, scattered vegetation, models, prefabs and roads. The external editor writes them, the runtime loads them with one call. Includes the player's spawn point. |
| [`libmod_3d_road.c`](../src/libmod_3d_road.c) / `.h` | Roads: center line from nodes and queries (where one can drive). |
| [`libmod_3d_scatter.c`](../src/libmod_3d_scatter.c) / `.h` | Painted vegetation (species, per-species wind, draw distance and solidity), saved with the scene. |

### 4.7 Large worlds: instancing and streaming

| File | Contents |
|---|---|
| [`libmod_3d_instance.c`](../src/libmod_3d_instance.c) / `.h` | **GPU instancing** for vegetation/props: one mesh drawn many times in one *draw call*, with a per-instance transform, distance+frustum *culling*, cheap LOD and optional *wind sway*. Also *scatter* and GPU skinning. |
| [`libmod_3d_stream.c`](../src/libmod_3d_stream.c) / `.h` | **Tile streaming** (open world): splits the world into a grid; each `update` reports tiles that ENTER (populate) and LEAVE (free) the load radius. The game decides what lives in each tile (no C→script callbacks). Synchronous in this version. |

### 4.8 Vendored resources

| Path | Contents |
|---|---|
| `third_party/jolt/` | Jolt Physics (full source, MIT). |
| `third_party/recast/` | Recast, Detour and DetourCrowd 1.6.0 (zlib): navigation mesh, paths and crowds. |
| `third_party/smaa/`, `src/smaa_shader.h` | Official SMAA shaders/LUTs. |
| `third_party/fsr/`, `src/fsr_shader.h` | AMD FidelityFX Super Resolution 1 shaders. |
| `third_party/fsr3/` | AMD FidelityFX Super Resolution 3.1 (MIT). |
| `third_party/cgltf.h` | Single-file glTF parser. |
| `third_party/ufbx.c/.h` | Single-file FBX parser. |
| `src/libmod_3d_mctables.h` | *Marching cubes* tables (caves/voxels). |
| `src/libmod_3d_cloud_glsl.h` | Cloud GLSL for the sky. |

### 4.9 Cloth and ropes

| File | Contents |
|---|---|
| [`libmod_3d_cloth.c`](../src/libmod_3d_cloth.c) / `.h` | **Verlet cloth** (flags, hanging cloth): a particle grid with distance constraints; one edge is pinned, wind blows and a sphere (the character) pushes it. The result is a normal `G3DMesh` (textured/lit/shadowed). |
| [`libmod_3d_rope.c`](../src/libmod_3d_rope.c) / `.h` | Ropes and chains: the same simulation in one dimension, drawn as a tube or as a repeated model; they can be hung from, climbed and swung on (§6.34). |

---

## 5. Main data structures

Defined in [`../src/libmod_3d.h`](../src/libmod_3d.h). Summary of the most relevant ones:

- **`G3D_Material`** — albedo, specular, shininess, *metallic*, *roughness*,
  alpha; texture IDs (albedo/normal/rough/metal, −1 if none); `blend_mode`
  (0 opaque, 1 alpha, 2 additive); `cull_face` (0 back, 1 front, 2 none).
- **`G3D_Texture`** — dimensions, channels, raw data and GPU *handle*.
- **`G3D_Mesh`** — positions/normals/texcoords/indices, `material_id`, GPU buffers.
- **`G3D_Model`** — array of meshes + animations + AABB.
- **`G3D_Transform`** — position, rotation (quaternion), scale, cached *euler*,
  `model_matrix`, `parent_id`.
- **`G3D_Entity`** — transform + `model_id` + `material_override` + animation
  state + `physics_body_id` + visibility/shadow.
- **`G3D_Light`** — type, color, intensity, position/direction, range, cone,
  *shadow map* and light space matrix.
- **`G3D_Camera`** — position/target/up, *euler*, projection (persp/ortho), FOV,
  near/far planes, view/projection matrices.
- **`G3D_Scene`** — arrays of entities/lights/cameras/bodies, ambient light,
  fog, background color.
- **`G3D_Engine`** — global state: dimensions, active scene, pools of
  models/textures/materials, GPU context, debug flags, delta time.

`C_3D` processes in BennuGD2: the injected locals (`CSUBTYPE`, `COORDX/Y/Z`,
`ANGLE_X/Y/Z`, `SIZE*`, `ENTITY`) let you handle entities/lights/cameras as
processes with `CSUBTYPE` = `C3D_ENTITY/LIGHT/CAMERA`.

---

## 6. API reference by subsystem

> Format: **`BGD_NAME`** `(signature)` → return — description.
> Remember the signature legend in [§2](#how-to-read-the-signatures-important-for-this-document).
>
> **Parameter order verified** against the real C signatures and the `*_bgd`
> *wrappers*. Where a function takes several `float`/`int`, its
> parameters are listed in the exact order they must be passed.

### 6.1 Scene

| Function | Signature | Description |
|---|---|---|
| `G3D_SCENE_CREATE` | `S`→I | Creates a named scene; returns its id. |
| `G3D_SCENE_DESTROY` | `I`→I | Destroys the scene. |
| `G3D_SCENE_SET_ACTIVE` | `I`→I | Sets the active scene (the one that is rendered). |

### 6.2 Entities

| Function | Signature | Description |
|---|---|---|
| `G3D_ENTITY_SPAWN` | `IIFFF`→I | Creates an entity at `(scene, model, x, y, z)`; returns its id. |
| `G3D_ENTITY_DESTROY` | `I`→I | Destroys an entity. |
| `G3D_MODEL_DESPAWN` | `I`→I | Removes a model instantiated with `G3D_MODEL_SPAWN` (root + submeshes). |
| `G3D_ENTITY_SET_POSITION` | `IFFF`→I | World position of the entity. |
| `G3D_ENTITY_SET_ROTATION` | `IFFF`→I | Rotation `(pitch, yaw, roll)`. |
| `G3D_ENTITY_SET_SCALE` | `IFFF`→I | Scale `(sx, sy, sz)`. |
| `G3D_ENTITY_GET_POSITION` | `IPPP`→I | Reads the position into 3 variables by reference. |
| `G3D_ENTITY_SET_PARENT` | `II`→I | Parents the entity to another one (transform hierarchy). |
| `G3D_ENTITY_SET_MESH` | `II`→I | Assigns a specific mesh to the entity. |
| `G3D_ENTITY_SET_MATERIAL` | `II`→I | Assigns a material (override) to the entity. |
| `G3D_ENTITY_SET_ALPHA` | `II`→I | Global transparency of the entity. |
| `G3D_ENTITY_SET_COLOR` | `IIII`→I | Color tint (RGBA as integers). |
| `G3D_ENTITY_SET_BLEND` | `II`→I | Blend mode (opaque/alpha/additive). |

### 6.3 Cameras

| Function | Signature | Description |
|---|---|---|
| `G3D_CAMERA_CREATE` | (—)→I | Creates a camera; returns its id. |
| `G3D_CAMERA_SET_ACTIVE` | `I`→I | Active camera. |
| `G3D_CAMERA_SET_POSITION` | `IFFF`→I | Camera position. |
| `G3D_CAMERA_LOOK_AT` | `IFFFFFF`→I | Looks at `(tx,ty,tz)` with *up* `(ux,uy,uz)`. |
| `G3D_CAMERA_SET_PROJECTION` | `II`→I | Projection: 0 perspective, 1 orthographic. |
| `G3D_CAMERA_SET_FOV` | `IF`→I | Vertical field of view (degrees). |
| `G3D_CAMERA_DESTROY` | `I`→I | Frees a camera; 0 (`ALL_CAMERA`) = all of them. |

### 6.4 Loading and querying models

| Function | Signature | Description |
|---|---|---|
| `G3D_LOAD_GLTF` | `S`→I | Loads `.gltf`/`.glb` (mesh+PBR+skeleton+animations). The recommended path for characters. |
| `G3D_LOAD_OBJ` | `S`→I | Loads Wavefront `.obj` (static). |
| `G3D_LOAD_WLD` | `SIF`→I | Loads a DIV Games Studio 2 mode 8 map (`.wld`) as a static model: `(file, fpg, scale)`. The textures are the graphics of a BennuGD FPG (loaded with `fpg_load`) by code; `scale` = world units per map unit (0 = 1/40: a 64-unit DIV character is 1.6 m). Walls are raised on both sides, floors and ceilings from the wall graph. It also loads the new `.wld` with layers (several floors, ramps: a sector's floor and/or ceiling as a plane from `floor_h`/`ceil_h` at its back end to `floor_to`/`ceil_to` at its front end along `slope_dir`); `scale` only applies to DIV maps, the new ones are in metres. |
| `G3D_WLD_CONVERT` | `SSF`→I | Saves any `.wld` in the new format with layers: `(source, destination, scale)`, `scale` as in `G3D_LOAD_WLD`. A DIV map becomes one layer and builds exactly the same; DIV can no longer open the result. Returns 1 if done. |
| `G3D_LOAD_WAD` | `SSS`→I | Loads a Doom map as a `.wld` with layers: `(iwad, pwad, map)`, e.g. `("doom2.wad", "", "MAP01")` or `("doom.wad", "addon.wad", "E1M1")` (the add-on's lumps win). Everything that works on `G3D_LOAD_WLD` maps works on it. 1 unit = 1/32 m (the player, 56 units, is 1.75 m; its steps 24 units = 0.75 m: `G3D_CHAR_SET_TUNING`). The graphics are read from the WAD (textures with their holes, flats, the sky). Sectors keep their light (`bright`); doors used by hand, doors/lifts/floors by tag (switches = `G3D_WLD_USABLE_SWITCH` walls, lines walked over = START zones), teleporters (zones to flags 1000+), exits (zones named `salida`), nukage/slime/water/lava floors (liquids). Things: player starts = flags 1-4 (and 0), deathmatch = 11+, lamps and torches = lights and fires; monsters and items are left out. Hexen and UDMF maps are refused. |
| `G3D_WAD_MAP_COUNT` | `SS`→I | How many maps `(iwad, pwad)` have. |
| `G3D_WAD_MAP_NAME` | `SSI`→S | The name of map `i` of `(iwad, pwad, i)`, in the order they come ("" = none). |
| `G3D_WAD_CONVERT` | `SSSS`→I | Saves a Doom map as a `.wld` to open in the editor: `(iwad, pwad, map, destination)`; its graphics are written as PNG files in the folder `<destination without .wld>_tex` beside it. Returns 1 if done. Do not share the result of a commercial WAD: its graphics are not yours. |
| `G3D_LOAD_BUILD` | `SS`→I | Loads a map of the Build engine (Duke Nukem 3D, MAP versions 7-9) as a `.wld` with layers: `(data, map)`, where `data` is the game's GRP (`"DUKE3D.GRP"`, `map` = `"E1L1"`), a folder with its files loose (`TILES*.ART`, `PALETTE.DAT`, and maybe a GRP), or a `.MAP` file whose folder holds them (`map` = the same path). Everything that works on `G3D_LOAD_WLD` maps works on it. 1 unit = 1/320 m across (heights 16 times finer: a 16384-high room is 3.2 m; eyes at about 1.6 m). Each wall keeps its own stretch (xrepeat/yrepeat), panning and Build's anchors; slopes become ramps, parallax ceilings are open to the sky (the most used one is the map's sky), the shade of each sector its light (`bright`). Sector lotags: 20/22 doors (used by hand), 9/25/26 sliding doors, 16-19 platforms and elevators (lifts that start when walked onto), 1 shallow water, 2 under water, 32767 a secret (a zone `secreto`), 65535 the end (a zone `salida`). Switches (walls, or sprites on walls, with a switch tile and a lotag) start the sectors holding an activator with that lotag (their tag); touchplates are START zones; the nuke button is a zone `salida`. Sectors that overlap on the plan go to layers of their own. Starts: flag 0 and 1 the map's, 11+ the multiplayer ones. Decoration sprites, actors and sector effectors are left out. |
| `G3D_BUILD_MAP_COUNT` | `S`→I | How many maps `data` has (those of the GRP and the loose ones of the folder). |
| `G3D_BUILD_MAP_NAME` | `SI`→S | The name of map `i` of `data` (`"E1L1"`...; "" = none). |
| `G3D_BUILD_CONVERT` | `SSS`→I | Saves a Build map as a `.wld` to open in the editor: `(data, map, destination)`; its graphics are written as PNG files (`tileNNNN.png`) in the folder `<destination without .wld>_tex` beside it. Returns 1 if done. Do not share the result of a commercial game's map: its graphics are not yours. |
| `G3D_LOAD_BSP` | `SS`→I | Loads a Quake map (BSP version 29) or a Half-Life one (30) as a model: `(data, map)`, where `data` is a `.pak` (`"pak0.pak"`, `map` = `"e1m1"`), a folder with its paks, its `.wad` files and its loose `maps/*.bsp` (Half-Life's `valve` folder, `map` = `"c1a0"`), or a `.bsp` file (`map` = `""`). It is a true 3D map, not a `.wld`: spawn it with `G3D_MODEL_SPAWN` and make it solid with `G3D_COLLIDER_ADD_MODEL`. Quake: 1 unit = 1/32 m (the player, 56 units, is 1.75 m; eyes at about 1.4 m); Half-Life: 1/40 m (72 units: 1.8 m; eyes at 1.6 m). Quake's colours come from `gfx/palette.lmp` (pak0.pak) or a `palette.lmp` beside it (grey without it); Half-Life's textures that the map does not carry come from the `.wad` files of the folder (`halflife.wad`...). Sky faces are not drawn (the engine's sky is seen through them), liquids go to a model of their own, triggers, clip brushes and Half-Life's invisible brushes are left out. Monsters, weapons and items are not made: they are only entities. |
| `G3D_LOAD_MAP` | `SS`→I | Loads a `.map` (the source of a map, as J.A.C.K., Hammer or TrenchBroom save it: Valve's 220 format of Half-Life or Quake's) as a model: `(file, wads)`, the textures from the `.wad` files of `wads` (folders or `.wad` files separated by `;`; `""` = the folder of the map); a texture not found gets a check of a colour of its own. Its brushes are cut into faces and those hidden inside others go (water and clip brushes hide nothing). Valve's format: 1 unit = 1/40 m, Quake's: 1/32. Its brush entities as in `G3D_LOAD_BSP` (doors, platforms, buttons, triggers; the axis of a turning door is its `ORIGIN` brush), and everything of `G3D_BSP_*` works on it. Make your own maps with TrenchBroom and load them like this. |
| `G3D_BSP_FEET` | →F | From a player's start (`info_player_start`) down to its feet, in metres: 0.75 in Quake, 0.9 in Half-Life. |
| `G3D_BSP_LIQUIDS` | →I | The model of the liquids of the last Quake map (water, slime, lava: not solid; 0 if none). |
| `G3D_BSP_SKY_TEXTURE` | →I | Its sky as a texture for the sky of the scene (0 if none): Quake's, or the six pictures of Half-Life's `skyname` (`gfx/env`) as one panorama. |
| `G3D_BSP_MAP_COUNT` / `G3D_BSP_MAP_NAME` | `S`→I / `SI`→S | How many maps `data` has, the name of map `i` ("" = none; the item boxes `b_*` are not maps). |
| `G3D_BSP_ENTITY_COUNT` / `G3D_BSP_ENTITY_FIND` | →I / `SI`→I | Its entities: how many, the next with a class from index `from` (`("info_player_start", 0)`; -1 = none). |
| `G3D_BSP_ENTITY_VALUE` | `IS`→S | A key of entity `i` (`"classname"`, `"targetname"`, `"message"`...; "" if it has none). |
| `G3D_BSP_ENTITY_X` / `_Y` / `_Z` / `_YAW` | `I`→F | Its position in metres (its `origin`; the player starts 24 units, 0.75 m, over the floor) and its direction in degrees of the engine. |
| `G3D_BSP_LIGHTS` | `F`→I | Its `light` entities as lights of the engine, `strength` times (0 = off): how many there are. Only for maps loaded without their baked light (`G3D_BSP_LIGHTMAPS(0.0)`). |
| `G3D_BSP_LIGHTMAPS` | `F`→I | The baked light (lightmaps) of the BSP maps loaded from now on: its brightness, 1.0 as in the game (the default), 0.0 none. It takes the place of the sky's ambient and the sun on the map; the game's lights still add. |
| `G3D_BSP_RIDE_TURN` | `I`→F | The degrees a map's train turned character `id` since it was last asked (0 if none): add it to the yaw of your camera each frame. |
| `G3D_BSP_MOVERS` | `I`→I | Its doors, platforms and buttons in scene `scene`, moving as in Quake by themselves each frame: how many. `func_door` opens to whoever comes near (doors that touch open together; `START_OPEN` and `TOGGLE` too), `func_door_secret` moves in and aside, `func_plat` rises when stepped on and carries whoever is on it, `func_button` is pressed by touching it, `func_door_rotating` (Half-Life) turns away from whoever comes within a metre, `func_train` goes from `path_corner` to `path_corner`, `func_tracktrain` (Half-Life) follows its `path_track` turning; trains carry whoever rides them (`G3D_BSP_RIDE_TURN`). `target` / `targetname` link them with `trigger_once`, `trigger_multiple`, `trigger_relay`, `trigger_counter`, `trigger_teleport` (to its `info_teleport_destination`), Half-Life's `trigger_auto` (as the map starts) and `multi_manager` (several names, each after its seconds), and the `delay` of any of them. Nothing closes on a character. What Quake opens by shooting opens here by touching. Call it after loading the map. |
| `G3D_BSP_MOVERS_CLEAR` | →I | Takes them out of the scene. |
| `G3D_BSP_FIRE` | `S`→I | Uses what has that `targetname`, as a button would (a door opens, a platform goes, a relay fires...): how many movers have it. |
| `G3D_BSP_NEXT_MAP` | →S | The map a character went into by a `trigger_changelevel` (`""` none). Free the old one (`G3D_BSP_UNLOAD`), load it with `G3D_LOAD_BSP` (and its movers), then call `G3D_BSP_ARRIVE`. Triggers do not fire in the first second of a map (you arrive inside the one that takes you back). |
| `G3D_BSP_ARRIVE` | `I`→I | Puts character `id` where it comes into the new map: Half-Life's at the same place from the `info_landmark` of both maps (1); 0 if there is none (Quake's: put it at `info_player_start`). |
| `G3D_BSP_UNLOAD` | →I | The last BSP or `.map` out of memory: its models (the world, its liquids, its doors), textures, sky and movers. Destroy your entities of its models first; call it before loading the next map. |
| `G3D_BSP_LIQUID_AT` | `FFF`→I | The liquid the point `(x, y, z)` is in, in the last BSP or `.map`: `G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID` (slime), 0 none: its water, and that of its `func_water` (Half-Life). Characters swim by themselves in water and slime that covers them to the chest. |
| `G3D_BSP_LIQUID_SURFACE` | `FFF`→F | The height of the surface of that liquid over the point (-1000000000 if none). |
| `G3D_WLD_FLAG_X` / `_Y` / `_Z` | `I`→F | Position of flag `n` of the last `.wld` (where the map's author placed things). |
| `G3D_WLD_FLOOR` / `G3D_WLD_CEIL` | `FF`→F | Floor / ceiling height of the last `.wld` at `(x, z)`, in its first layer. |
| `G3D_WLD_FLOOR_AT` / `G3D_WLD_CEIL_AT` | `FFF`→F | For maps with several floors: at `(x, y, z)`, the floor the point stands on (the highest one not above it; -1000000 if none) and the ceiling over it (a ceiling, or the underside of a floor above; 1000000 if open). |
| `G3D_WLD_TAG_AT` | `FFF`→I | Tag of the sector the point `(x, y, z)` stands in (-1 if none). |
| `G3D_WLD_CHECK` | `SF`→I | Checks a `.wld`: `(file, scale)`. Each problem goes to the log (walls that cross, a ceiling that goes into the slab of the floor above, gaps between floors, flags out of the rooms...). Returns how many are errors, -1 if it does not load. |
| `G3D_WLD_SKY_TEXTURE` | `I`→I | The background graphic of the last `.wld` from that FPG, as a texture for `G3D_SKY_SET_TEXTURE` (0 if none). |
| `G3D_WLD_LIGHTS` | `FFFF`→I | Automatic lights in the covered rooms of the last `.wld`: `(strength, r, g, b)`; 0 = off, r,g,b 0 = warm white. Returns how many. |
| `G3D_WLD_LIGHT_COUNT` | →I | How many of those lights there are. |
| `G3D_WLD_USE` | `FFFF`→I | Uses what moves nearest to `(x, y, z)` within `reach` metres in the last `.wld` (the "use" key): a door opens or closes (a hinged one of the objects too), a platform goes up or comes back, a switch (a wall with `G3D_WLD_WALL_SWITCH`: Doom's) starts its tag; next to a landing door it calls the lift cabin, and inside a cabin it goes to the next floor. Returns 1 if something was used. |
| `G3D_WLD_MOVER_START` | `I`→I | Starts everything that moves with that tag (hinged doors too), as `G3D_WLD_USE` would (a switch, a trigger made in the game); the landing doors of a lift are left to their cabin. Returns how many. |
| `G3D_WLD_LIFT_CALL` | `II`→I | Sends the cabin with tag `tag` to floor `n` (0 = its lowest stop): a panel of buttons made in the game. Returns 1 if that floor exists. |
| `G3D_WLD_LIFT_STOP` | `I`→I | The floor (stop) where the cabin with that tag stands; -1 while it is moving or if there is none. |
| `G3D_WLD_LIFT_STOPS` | `I`→I | How many floors the cabin with that tag stops at (0 if there is none). |
| `G3D_WLD_LIFT_FLOOR` | `I`→I | The floor to show on its display: the stop nearest to where the cabin is, also on its way. |
| `G3D_WLD_LIFT_DIR` | `I`→I | Where it is going: 1 up, -1 down, 0 still. |
| `G3D_WLD_LIFT_CALLS` | `I`→I | The floors it has been called to, bit `n` = floor `n` (the lit buttons). It serves them as a real lift: the ones on its way first, then it turns round. |
| `G3D_WLD_LIFT_AT` | `FFF`→I | The tag of the lift cabin the point `(x, y, z)` is in (a character's feet), -1 if none: when to show its panel of buttons. |
| `G3D_WLD_USABLE` | `FFFF`→I | What `G3D_WLD_USE` would do there, without doing it, for a hint on the screen: `G3D_WLD_USABLE_OPEN` / `_CLOSE` (a door), `_LIFT` (a platform), `_CALL` (a landing door: it calls the lift), `_CABIN` (inside a lift), `_SWITCH` (a switch), `_LOCKED` (a shut door whose key the player lacks: `G3D_MAP_LOCKED` says which); 0 nothing. |
| `G3D_WLD_OBJECTS` | `I`→I | Puts the objects of the last `.wld` into a scene: its models (`.glb`/`.gltf`/`.obj`/`.fbx` next to the map, each file loaded once; a *solid* one gets a box nothing goes through), doors (a model turning on a hinge at its left or right edge: `G3D_WLD_USE` opens and closes them, an *automatic* one opens by itself when a character comes near and closes again, and none closes on a character), lights (point or spot, with shadows if the map says so), fires (`G3D_FIRE_ADD`'s flames, light, smoke and embers) and columns of smoke. Fires and smoke go away with the scene; zones and sounds are only asked (`G3D_WLD_ZONE_AT`, `G3D_WLD_SOUND_GAIN`). Calling it again first takes away what it put before. Returns how many it put. |
| `G3D_WLD_OBJECTS_CLEAR` | →I | Takes away what `G3D_WLD_OBJECTS` put. |
| `G3D_WLD_OBJECT_COUNT` | →I | How many objects the last `.wld` has (zones included), in layer order: indices 0 .. count-1. |
| `G3D_WLD_OBJECT_FIND` | `S`→I | The index of the first object with that name, -1 if none. |
| `G3D_WLD_OBJECT_KIND` / `_TAG` / `_NAME` | `I`→I/I/S | Of object `i`: its kind (`G3D_WLD_OBJ_MODEL`, `_LIGHT`, `_FIRE`, `_SMOKE`, `_ZONE`, `_DOOR`, `_SOUND`; 0 if there is none), its tag and its name (both for the game). |
| `G3D_WLD_OBJECT_X` / `_Y` / `_Z` | `I`→F | Where object `i` stands (`Y`: its height over the floor under it, on that floor). |
| `G3D_WLD_OBJECT_HANDLE` | `I`→I | What `G3D_WLD_OBJECTS` made of object `i`: the root entity of a model (to move, hide or animate it), the light, the entity that carries a fire or smoke; -1 if nothing. |
| `G3D_WLD_OBJECT_TEXT` | `I`→S | The text of object `i` (a zone's message). |
| `G3D_WLD_OBJECT_ACTION` | `I`→I | What zone `i` does when a character goes in, by itself in `G3D_WLD_OBJECTS`' scene: `G3D_WLD_ZONE_START` (starts what moves with its target tag, as `G3D_WLD_MOVER_START`), `G3D_WLD_ZONE_TELEPORT` (takes the character to the flag with its target number), `G3D_WLD_ZONE_MESSAGE` (nothing: the game shows `G3D_WLD_OBJECT_TEXT`), `G3D_WLD_ZONE_EXIT` (another map: `G3D_WLD_NEXT_MAP`); 0 nothing. A zone marked *once* does it only the first time. |
| `G3D_WLD_OBJECT_PATH` | `I`→S | The file of object `i` (a model, a sound) as the game opens it: next to the map (`""` if none). |
| `G3D_WLD_LIQUID_AT` | `FFF`→I | The liquid the point `(x, y, z)` is in (feet: its floor under it, its surface over it): `G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID`, 0 none. A sector of the map can have a liquid over its floor up to a height; the engine draws it (water, acid: see-through, with waves; lava: glowing, with orange light around) and characters swim by themselves in water and acid that covers them to the chest (`G3D_CHAR_JUMP` then strokes up). To hurt in lava or acid, ask this. |
| `G3D_WLD_LIQUID_SURFACE` | `FFF`→F | The height of the surface of that liquid (-1000000 if none). |
| `G3D_WLD_LEAVING` | →I | 1 when a character went into an exit (a zone `G3D_WLD_ZONE_EXIT`: Doom's and Duke's exits, those of your maps). |
| `G3D_WLD_NEXT_MAP` | →S | The map of that exit (`""` none: the zone names none, or the episode ended; the game decides). Doom's: the next map, or the secret one; Duke's: the next level; your own: a `.wld` of the folder of the map (`G3D_WLD_DIR`). Free the old map (`G3D_WLD_UNLOAD`), load it, then `G3D_WLD_ARRIVE`. |
| `G3D_WLD_ARRIVE` | `I`→I | Puts character `id` on the flag of that exit in the new map (or the start: flag 0, or the first one): 1 if the flag was there. With 0 it only forgets the exit. |
| `G3D_WLD_DIR` | →S | The folder of the last map (`""` = the current one), to load the maps beside it. |
| `G3D_WLD_UNLOAD` | `I`→I | The last map out of memory: its model, the textures and liquids the engine made for it and its objects. Destroy your entities of the model first; call it before loading the next map. |
| `G3D_MAP_KEYS` | `I`→I | The keys the player holds: `G3D_KEY_BLUE` (1), `G3D_KEY_YELLOW` (2), `G3D_KEY_RED` (4), added. A door of a `.wld` (Doom's of a colour, Duke's of an access switch, yours with a *Key*) or of Quake (gold: yellow, silver: blue) that needs another does not open. |
| `G3D_MAP_LOCKED` | →I | The key the last door that did not open wanted (once; 0 none): to say "you need the red key". |
| `G3D_WLD_SOUND_GAIN` | `I`→F | How loud sound `i` (a `G3D_WLD_OBJ_SOUND` of the map: a `.wav` or `.ogg` next to it) is heard from the camera, 0..1: its volume, the distance (nothing beyond its range), the walls and shut doors between (each takes more than half; glass less) and other floors. The engine places sounds; the game plays them (`SOUND_LOAD(G3D_WLD_OBJECT_PATH(i))`, then `CHANNEL_SET_VOLUME(ch, gain * 128)`). |
| `G3D_WLD_SOUND_PAN` | `I`→F | Where sound `i` is: -1 to the left .. 1 to the right of the camera (for `SET_PANNING`). |
| `G3D_WLD_SOUND_ACTIVE` | `I`→I | 1 if sound `i` is a loop that should be sounding now: always (tag 0) or while something with its tag moves (the motor of a lift). |
| `G3D_WLD_SOUND_NEXT` | →I | A sound to play once now, -1 when there are no more (call it until -1 each frame): a sound that is no loop sounds each time something with its tag starts to move (a door, a lift) or a zone starts its tag. |
| `G3D_WLD_SOUND_PLAY` | `I`→I | Asks for sound `i` once (it comes out of `G3D_WLD_SOUND_NEXT`). |
| `G3D_WLD_ZONE_AT` | `FFF`→I | The zone (an invisible box of the map, turned with its yaw) the point `(x, y, z)` is in (a character's feet): its object index, -1 if none. Its name and tag say which: a trigger, a room name on the screen. |
| `G3D_LOAD_FBX` | `S`→I | Loads FBX (static/skinned/animated, via ufbx). |
| `G3D_LOAD_MD3` | `S`→I | Loads MD3 models (Quake III). |
| `G3D_LOAD_TR` | `S`→I | Loads a native Tomb Raider level (TR1–TR5); returns the level model. |
| `G3D_TR_PROBE` | `S`→I | Detects the TR version of the file (1–5) without fully loading it. |
| `G3D_LOAD_GLTF_FRACTURED` | `S`→I | Loads a glTF meant for fracture/destruction. |
| `G3D_GLTF_SET_RECENTER` | `I`→I | Enables/disables recentering the glTF model at the origin. |
| `G3D_GLTF_SET_CHUNKING` | `F`→I | Spatial *chunk* size to split large glTF meshes. |
| `G3D_MODEL_MESH` | `I`→I | Returns the model's main mesh. |
| `G3D_MODEL_TEXTURE` | `I`→I | Returns the model's main texture. |
| `G3D_MODEL_SUBMESH_COUNT` | `I`→I | Number of submeshes of the model (e.g. rooms of a TR level). |
| `G3D_MODEL_SUBMESH` | `II`→I | Returns submesh `i`. |
| `G3D_MODEL_SUBMESH_TEXTURE` | `II`→I | Texture of submesh `i` (−1 if none). |
| `G3D_MODEL_SUBMESH_MAP` | `III`→I | PBR map of submesh `i` by type (1 normal, 2 metallic, 3 roughness). |
| `G3D_MODEL_SET_MATERIAL_MAP` | (model I, material S, type I, texture I)→I | Assigns a map to the submeshes of a loaded model whose material (glTF name) starts with `material` (case insensitive; "" = all): type 1 normal, 2 metallic, 3 roughness, 4 height (parallax occlusion mapping; with `texture` 0 it is derived from the brightness of its color). Call before `G3D_MODEL_SPAWN`. Returns how many submeshes it changed. |
| `G3D_MODEL_SET_MATERIAL_PARALLAX` | (model I, material S, depth F)→I | Relief depth of those submeshes (0 = no relief). Before `G3D_MODEL_SPAWN`. |
| `G3D_MODEL_SET_MATERIAL_WORLD_UV` | (model I, material S, per_meter F)→I | Those submeshes in triplanar (like `G3D_MATERIAL_SET_WORLD_UV`). Before `G3D_MODEL_SPAWN`. Returns how many it changed. |
| `G3D_MODEL_SET_MATERIAL_NOTILE` | (model I, material S, amount F)→I | Anti-tiling on those submeshes (like `G3D_MATERIAL_SET_NOTILE`). Before `G3D_MODEL_SPAWN`. |
| `G3D_MODEL_SET_TERRAIN_RULES` | (model I, material S, rock° F, snow y F, snow border F, variation F)→I | Rules over the blend map of those submeshes (after `G3D_MODEL_SET_MATERIAL_SPLAT`): **rock** where steeper than `rock°` by the real normal, so a cliff is rock even if the painted map is coarse (0 = off); **snow** above `snow y` with a ragged border of `snow border` m, not on cliffs (0 = off); large scale **variation** of tint 0..1 so a valley is not one repeated texture. The grass follows the same rules. |
| `G3D_MODEL_SUBMESH_MATERIAL` | (model I, submesh I)→S | Material name of that submesh. |
| `G3D_MODEL_SUBMESH_LOD` | `III`→I | Sets/queries the LOD of a submesh. |
| `G3D_MODEL_SUBMESH_CX/CY/CZ` | `II`→F | Center (x/y/z) of the AABB of submesh `i`. |
| `G3D_MODEL_SUBMESH_HX/HY/HZ` | `II`→F | Half extents (x/y/z) of the AABB of submesh `i`. |
| `G3D_MODEL_HEIGHT` | `I`→F | Model height (Y extent of the bind pose). |
| `G3D_MODEL_SIZE` | `I`→F | Size (diagonal/extent) of the model. |
| `G3D_MODEL_ORIENT` | `IFFF`→I | Reorients the model (fixes axes on import). |
| `G3D_MODEL_SPAWN` | `IIFFFFF`→I | **Instantiates a whole model** at `(scene, model, x, y, z, height, roty)`: creates a root + one entity per submesh with automatic PBR materials. `height>0` scales to that height; `roty` in degrees. Returns the root entity. |
| `G3D_MODEL_SET_GPU_SKIN` | `II`→I | Enables GPU *skinning* for the model. |
| `G3D_LOAD_TEXTURE` | `S`→I | Loads a standalone texture from a file; returns its id. |

Maps (`G3D_LOAD_WLD`, `_WAD`, `_BUILD`, `_BSP`, `_MAP` and the `G3D_WLD_*` / `G3D_BSP_*` functions): how to use them together, the units and sizes of each game, changing map and making your own, in [MAPS.md](MAPS.md) (en español: [MAPAS.md](MAPAS.md)).

### 6.5 Skeletal animation

| Function | Signature | Description |
|---|---|---|
| `G3D_MODEL_ANIM_COUNT` | `I`→I | Number of animations of the model. |
| `G3D_MODEL_ANIM_DURATION` | `II`→F | Duration (s) of animation `a`. |
| `G3D_MODEL_ANIMATE` | `IIFI`→I | Plays animation `a` at time `t` (`loop` 0/1). |
| `G3D_MODEL_ANIMATE_BLEND` | `IIFIFFI`→I | Blends two animations: `(model, a0, t0, a1, t1, weight, loop)` with `weight` 0..1. |
| `G3D_MODEL_ANIMATE_ALL` | `IFI`→I | Applies a global animation to everything (`model, t, loop`). |
| `G3D_MODEL_REST_POSE` | `I`→I | Puts the model in its rest (bind) pose. |
| `G3D_MODEL_LOCK_ROOT` | `II`→I | Locks the root bone translation (animates "in place"; physics moves the character). |

With an animator (`G3D_ANIMATOR_*`), after its other IK settings:

| Function | Signature | Description |
|---|---|---|
| `G3D_ANIMATOR_AIM` | `IIIFFFF`→I | `(animator, slot, node, x, y, z, weight)`: turns `node` so that the line to its first child points at the target. For a bone that has to point somewhere (a hand along a rope, fingers over a ledge). `weight` 0..1. |
| `G3D_ANIMATOR_HAND` | `IIIFFFFFFFFFF`→I | `(animator, slot, hand, fx, fy, fz, px, py, pz, curl1, curl2, max_bend, weight)`: after the IK that puts the wrist in place, sets the whole arm for a hand with its fingers along `f` and its palm towards `p` (world directions): the elbow folds as an elbow, the turn of the palm is shared between shoulder, elbow and wrist, the wrist bends `max_bend` at most and the two finger joints close `curl1` and `curl2` (angles in millidegrees). For humanoids whose rest pose faces +Z with the arms down. |
| `G3D_ANIMATOR_NODE_X/Y/Z` | `II`→F | `(animator, node)`: where the node is in the current pose, in the world if the animator draws an entity (in model space if not). |

### 6.6 Materials

| Function | Signature | Description |
|---|---|---|
| `G3D_MATERIAL_CREATE` | (—)→I | Creates a material; returns its id. |
| `G3D_MATERIAL_DESTROY` | `I`→I | Frees a material; 0 (`ALL_MATERIAL`) = all of them. |
| `G3D_MATERIAL_SET_COLOR` | `IFFFF`→I | Base color RGBA. |
| `G3D_MATERIAL_SET_METALLIC` | `IF`→I | Metallic factor 0..1. |
| `G3D_MATERIAL_SET_ROUGHNESS` | `IF`→I | Roughness 0..1. |
| `G3D_MATERIAL_SET_TEXTURE` | `III`→I | Assigns a texture to a *slot* `(material, slot, texture)`. |
| `G3D_MATERIAL_SET_MAP` | `III`→I | Assigns a PBR map `(material, type, texture)` — 1 normal, 2 metallic, 3 roughness, 4 height (white = high; enables the relief with depth 0.04 if none was set). |
| `G3D_MATERIAL_SET_PARALLAX` | `IF`→I | *Parallax occlusion mapping* relief `(material, depth)`: depth in UV units (0.02–0.08 typical, 0 = off). Needs a height map (type 4). With sun self-shadowing inside the relief; if the material has no normal map, the normal is derived from the height. It fades out with distance (mip). Cost: ~2 ms at 720p if it covers the whole screen. |
| `G3D_MATERIAL_SET_WORLD_UV` | `IF`→I | **Triplanar** projection `(material, repeats per meter)`: the maps (color, normal, roughness, metallic) are read in world space on the three axis planes, blended by the normal; nothing stretches on slopes or walls and no UVs are needed. 0 = the mesh UVs. Turns off parallax relief. Splat ground layers (`G3D_MODEL_SET_MATERIAL_SPLAT`) already project this way on their own on slopes. |
| `G3D_MATERIAL_SET_NOTILE` | `IF`→I | **Anti-tiling** `(material, 0..1)`: each zone reads the texture at another offset and they blend with noise, so large surfaces show no visible grid. Cost: two reads per map. Combines with triplanar. |
| `G3D_MATERIAL_SET_TRANSLUCENCY` | `IF`→I | **Foliage translucency** `(material, 0..1)`: the sun comes through it seen against the light, warmer and more saturated than the lit face, shaded by the leaves in front. Automatic (0.6) on non-metal materials whose albedo has cut out alpha (leaves, ferns, cards); < 0 = back to automatic, 0 = off. |

### 6.7 Lights

| Function | Signature | Description |
|---|---|---|
| `G3D_LIGHT_CREATE` | `IFFF`→I | Creates a light `(type, r, g, b)`; type 0 directional, 1 point, 2 spot (`G3D_LIGHT_DIRECTIONAL`, `G3D_LIGHT_POINT`, `G3D_LIGHT_SPOT`). |
| `G3D_LIGHT_DESTROY` | `I`→I | Frees a light; 0 (`ALL_LIGHT`) = all of them. |
| `G3D_LIGHT_SET_POSITION` | `IFFF`→I | Position (point/spot). |
| `G3D_LIGHT_SET_DIRECTION` | `IFFF`→I | Direction (directional/spot). |
| `G3D_LIGHT_SET_INTENSITY` | `IF`→I | Intensity. |
| `G3D_LIGHT_SET_COLOR` | `IFFF`→I | RGB color. |
| `G3D_LIGHT_SET_RANGE` | `IF`→I | Range (point/spot). |
| `G3D_LIGHT_SET_CONE` | `IF`→I | Cone angle (spot). |
| `G3D_LIGHT_ENABLE_SHADOW` | `II`→I | Enables shadows for that light. |
| `G3D_LIGHT_SET_SHADOW_QUALITY` | `II`→I | Shadow map resolution (1024/2048/4096). |
| `G3D_SET_SUN` | `F`→I | Adjusts the sun (elevation/global sunlight parameter). |

Up to 1024 lights per game. Point and spot lights are distributed every frame into a grid of cells (16×9 on screen × 24 depth slices, *clustered lighting*): each pixel only evaluates the lights that reach it, without the old limit of 16 lights per object. Measured at 1080p with 1000 small lights: GL 409→750 fps. `G3D_CLUSTERS=0` (environment variable) goes back to the old method; `G3D_CLUSTERS_DEBUG=1` prints statistics.

### 6.8 Environment and render configuration

| Function | Signature | Description |
|---|---|---|
| `G3D_SET_CLEAR_COLOR` | `FFFF`→I | Background clear color. |
| `G3D_SET_AMBIENT_LIGHT` | `FFFF`→I | Ambient light `(r,g,b,intensity)`. |
| `G3D_SET_FOG` | `IFFFFF`→I | Fog `(on, r, g, b, start, end)`. |
| `G3D_WEATHER_SET` | `IF`→I | **Weather**: `(type, intensity)`. type 0 = none, 1 = snow, 2 = rain; intensity 0..1 (how many particles are visible: raise and lower it gradually to enter and leave an area). The GPU computes the particles around the camera (no need to emit them) and walls hide them. |
| `G3D_WEATHER_WIND` | `FF`→I | Horizontal wind `(x, z)` in m/s: flakes drift; rain, a little. It is also the wind of the trees and the grass: its direction, and its strength (5 m/s = 1; without wind, a breeze of 1). |
| `G3D_WEATHER_STYLE` | `FFFFFF`→I | `(size, fall_speed, r, g, b, box_side)`: multipliers (1 = normal), color and side in m of the box that follows the camera (50 by default). Without calling it: white snow and bluish rain. |
| `G3D_WEATHER_COVER` | `FFF`→F | `(x, y, z)`: 0..1, how sheltered that point is (tunnel, roof, bridge, cave). Under a roof the engine no longer draws drops or wets the ground; this lets the game skip splashes there too. Only known near the camera (about 90 m) and while it rains, snows or the ground is wet (otherwise 0). Needs the level in Jolt. |
| `G3D_WEATHER_SHELTER` | `""`→F | 0..1: how sheltered the camera is (average over about 6 m around, changes gradually when entering a tunnel): to lower the rain sound. |
| `G3D_SET_WIREFRAME_MODE` | `I`→I | Wireframe mode on/off. |
| `G3D_SET_SHADOWS` | `I`→I | Global shadows on/off. |
| `G3D_SET_HDR` | `I`→I | HDR rendering on/off. |
| `G3D_SET_TONEMAP` | `I`→I | Tone curve: 0 = clip (default), 1 = ACES, 2 = AgX (highlights desaturate naturally, like Blender), 3 = Khronos PBR Neutral (respects texture colors and only compresses highlights). |
| `G3D_SET_AUTO_EXPOSURE` | (on I, compensation F, speed F)→I | Automatic exposure, like the eye or a camera: measures the light (center weighted) and adapts gradually; it adapts to light twice as fast as to darkness. `compensation` in stops (+1 = twice as bright); `speed` in 1/s (0 = 1.5). With it on, `G3D_SET_EXPOSURE` is compensated: use `compensation` to brighten or darken. |
| `G3D_SET_EXPOSURE_RANGE` | (min F, max F)→I | How much automatic exposure may correct, in stops (default −4..+4). |
| `G3D_SET_GRADING` | (temperature F, tint F, contrast F, saturation F)→I | Color grading: temperature −1..1 (+ = warm), tint −1..1 (+ = magenta), contrast and saturation (1 = unchanged, saturation 0 = black and white). |
| `G3D_SET_LENS` | (vignette F, grain F, aberration F)→I | Lens effects, 0..1 each (0 = off). Chromatic aberration is the most expensive (~0.4 ms at 1440p). |
| `G3D_SET_LOCAL_EXPOSURE` | (on I, shadows F, highlights F)→I | **Local exposure** (as UE5): the brightness of each zone of the picture is pulled towards the average while the detail inside it stays, so the shade of a forest against the light reads and the sky does not burn. `shadows` / `highlights` = how much of the difference stays in the dark / bright zones (1 = all, 0.7 = a good start). Edge aware: no halos around silhouettes. Works with or without `G3D_SET_AUTO_EXPOSURE`. |
| `G3D_SET_COLOR_BALANCE` | (shadows r,g,b F, highlights r,g,b F, vibrance F)→I | **Color by tones**: tints the shadows towards one color and the highlights towards another without changing the brightness (1,1,1 = none; e.g. cool shadows 0.95,0.98,1.04 and warm highlights 1.08,1.0,0.88 for golden hour). `vibrance` −1..1 saturates the dull colors more than the vivid ones. |
| `G3D_SET_LUT` | (path S, strength F)→I | 3D color table: strip PNG (N·N × N, the Unity/Unreal format; vertical too) or `.cube` (DaVinci Resolve, Photoshop, Premiere...). `strength` 0..1 blends with the original image. Path `""` removes it. Returns 1 if it was loaded. |
| `G3D_SET_DOF` | (on I, focus F, aperture F, max blur F)→I | Depth of field with bokeh: `focus` in meters (≤ 0 = automatic: focuses on the nearest thing at the center of the image and adapts in ~¼ s), `aperture` = how much what is not at that distance blurs (1 = soft, 2 = strong), `max blur` in pixels at 1080p (default 12). Foreground and background are blurred separately, without hard edges. ~0.2 ms at 1440p. |
| `G3D_SET_MOTION_BLUR` | (on I, strength F)→I | Motion blur of the camera and of each object (animated characters included, with their own vector). `strength` = fraction of one frame's motion at 60 fps (0.5 = 180° shutter, the cinema one); it does not depend on the real fps. Works with or without TAA/FSR3. ~0.3 ms at 1440p. |
| `G3D_SET_VOLUMETRIC_FOG` | (on I, density F, height F, falloff F, anisotropy F)→I | Volumetric fog with light shafts: the sun (with its shadows), point/spot lights and the ambient light the fog. `density` per meter (0.005–0.03), the fog thins above `height` according to `falloff` (0 = uniform), `anisotropy` −1..1 (0.6 = glows when looking towards the light). Half resolution with temporal accumulation. ~1 ms at 1080p. |
| `G3D_SET_VOLUMETRIC_FOG_DISTANCE` | `F`→I | Maximum distance the fog covers (default 120 m). |
| `G3D_SET_VOLUMETRIC_FOG_LIGHT` | (sun F, lights F, ambient F)→I | Multipliers of how much each source contributes to the fog (default 1, 1, 1). |
| `G3D_SET_VOLUMETRIC_FOG_NOISE` | (amount F, size F, wind_x F, wind_z F)→I | Breaks the fog into drifting patches: `amount` 0..1 (0 = smooth, default), `size` in meters of each patch, `wind_x`/`wind_z` in m/s. The shadows of the sky clouds (`G3D_SKY_SET_CLOUDS`) also darken the shafts. |
| `G3D_SET_VOLUMETRIC_QUALITY` | (fog_steps I, cloud_steps I)→I | **Quality / cost** of the volumes: steps along each ray of the volumetric fog (8..64, default 24) and most steps of the volumetric clouds (16..160, default 64); 0 = default. Both accumulate over time, so the defaults look as 32 / 112 did (about 0.3 ms less each at 720p on an RTX 2070 SUPER). Lower them for weak GPUs. |
| `G3D_SET_GRASS` | (on I, density F, height F, radius F)→I | Dense grass drawn entirely by the GPU around the camera: `density` blades per m² near the camera (default 60), `height` m (0.45), `radius` m (50). It grows where the ground's blend map has grass (the G layer of `G3D_MODEL_SET_MATERIAL_SPLAT`), not on the engine's roads; rings of detail, wind, the sun through the blades. Nothing per blade is stored on the CPU. |
| `G3D_GRASS_COLOR` | (root r,g,b F, tip r,g,b F)→I | Color at the root and at the tip (linear 0..1). |
| `G3D_GRASS_PARAMS` | (max slope° F, min y F, max y F, wind F)→I | Steepest slope with grass (35°), world height range where it grows (e.g. above the water), wind 0..2 (1). |
| `G3D_GRASS_GROUND` | (entity I, weight F)→I | Marks an entity as ground: weight > 0 = grass all over it, 0 = bare ground that hides what is below, < 0 = back to the default (its blend map). |
| `G3D_GRASS_REFRESH` | →I | The ground changed (new level, roads): take the picture of the ground again. |
| `G3D_GRASS_PUSHER` | (entity I, radius F)→I | That entity tramples the grass within `radius` m (a car, a character): it lies down and stays so for a while (up to 16; radius 0 = no longer). Only near the ground. Costs a 256×256 pass per frame while there is one. |
| `G3D_GRASS_TRAIL` | `F`→I | Seconds the trampled grass takes to stand up again (default 6; 0 = it only bends while pushed). |
| `G3D_SET_EXPOSURE` | `F`→I | HDR exposure. |
| `G3D_SET_BLOOM` | `IFF`→I | Bloom `(on, threshold, intensity)`. |
| `G3D_SET_SSAO` | `IFF`→I | Ambient occlusion `(on, radius, intensity)`: GTAO (horizons in the depth, integrated exactly against the PBR normal) and, with ray tracing, RTAO (short rays: it also sees what is off screen; `G3D_RTAO=0` forces GTAO). It darkens only the light that does not come straight from the sun (the sun has its shadows). It fades out far away, where depth precision can no longer resolve the radius. `G3D_AO_DEBUG=1..4`: final multiplier, occlusion, contact shadow, sun share. |
| `G3D_SET_CONTACT_SHADOWS` | `IF`→I | Contact shadows `(on, length in m)`: a short march towards the sun in the depth catches the small shadows the shadow map misses (wheels, feet, the foot of walls). Only with shadow maps (ray traced shadows already have them). On by default, 0.6 m. |
| `G3D_SET_TERRAIN_DETAIL` | `FFF`→I | **Near ground** with a blend map (G3D_MODEL_SET_MATERIAL_SPLAT) `(relief, distance, blend)`: relief in m per unit of brightness of its textures (0 = off; 1 is a good start), lit from the screen derivatives without reading any texture again, fading out at `distance` m; blend = height blend between the layers (0 = off, 2 = stones and tufts show through the next layer instead of a soft fade). Both off by default; nearly free on the GPU. |
| `G3D_SET_SSR` | `IFF`→I | **Reflections** `(on, max distance in meters, max roughness)` (on by default, 60 m, 0.6). Every opaque PBR pixel leaves its normal, roughness and specular weight in a second target; a pass marches the reflected ray over the depth buffer (screen space reflections) and, with ray tracing, casts a real ray where the screen does not know (off screen or hidden). Glossy surfaces (paint, metal, opaque glass), wet asphalt and puddles; rough ones are spread with GGX samples that TAA averages. Replaces the old per-fragment rays (only transparent things still trace in their shader). Vulkan only; half resolution on PS5. Returns 0 if not available. `G3D_SSR=0` turns it off, `G3D_SSR_SCALE=2` half resolution, `G3D_SSR_DEBUG=1/2/3` weight and roughness / screen hit / what it adds. |
| `G3D_SET_IBL` | `IF`→I | Image Based Lighting `(on, intensity)`. |
| `G3D_IBL_REFRESH` | (—)→I | Forces the IBL to be recomputed from the current sky. |
| `G3D_SET_OCCLUSION` | `I`→I | Hardware occlusion culling on/off. |
| `G3D_SET_SMAA` | `I`→I | SMAA antialiasing on/off. |
| `G3D_SET_TAA` | `I`→I | Temporal antialiasing on/off (requires HDR). Jitters the camera by a fraction of a pixel per frame and accumulates; removes jaggies and the flicker of fine details. Whatever moves on its own (entities, animated parts, GPU skinned characters) carries its own motion vector. The environment variable `G3D_TAA=0/1` forces it; `G3D_TAA_VEL=0` removes the per-object vectors (for comparison). |
| `G3D_TAA_BLEND` | `F`→I | Weight of the new frame (0.02–1, default 0.1): lower = more stable, higher = reacts faster. |
| `G3D_TAA_RESET` | (—)→I | Forgets the TAA history: call it on camera cuts or scene changes. |
| `G3D_SET_FSR3` | (on I, scale F, sharpness F)→I | AMD FSR 3.1 temporal upscaling (MIT, every GPU): draws at `scale` of the resolution (0.5 performance, 0.59 balanced, 0.67 quality, 1.0 antialiasing only) and reconstructs at full resolution with per-object motion vectors. Replaces TAA, SMAA and FSR1 while active. `sharpness` 0..1 = RCAS sharpening (0 = none). Needs HDR and compute (GL 4.3 / Vulkan). `G3D_TAA_RESET` also resets its history. Environment variables: `G3D_FSR3=1`, `G3D_FSR3_SCALE`. |
| `G3D_SET_DLSS` | (on I, quality I)→I | NVIDIA DLSS (AI temporal upscaling): `quality` 0 = DLAA (native resolution, antialiasing only), 1 = quality (67 %), 2 = balanced (58 %), 3 = performance (50 %), 4 = ultra performance (33 %). Replaces TAA and FSR. Needs Vulkan, an NVIDIA RTX GPU and the `libg3d_dlss.so` plugin next to the module (built separately only if NVIDIA's SDK is in `vendor/dlss_sdk`, see `dlss/dlss.cmake`; the SDK has its own license and is not in the repository). Without it, it enables FSR 3.1 with a similar scale. Returns 1 = DLSS, 2 = FSR 3.1 instead, 0 = off. RTX 2070 SUPER, 1080p: ~2.5 ms (transformer model) or ~1.4 ms (light). |
| `G3D_SET_DLSS_MODEL` | `I`→I | DLSS network: 0 = NVIDIA's choice (transformer in quality/DLAA), 1 = light (CNN, ~half the cost on RTX 20/30), 2 = transformer (sharper). |
| `G3D_SET_FSR` | `IFF`→I | FSR 1 `(on, render_scale, sharpness)` — spatial upscaling (scale < 1 = renders at less and upscales). |
| `G3D_SET_FSR_HEIGHT` | `IIF`→I | Configures FSR by render height. |
| `G3D_SET_LOD` | `F`→I | Base LOD distance. |
| `G3D_SET_CULLING` | `I`→I | Frustum culling on/off. |
| `G3D_SET_BACKFACE_CULL` | `I`→I | Backface culling on/off. |
| `G3D_SET_UNDERWATER` | `IFFFF`→I | Underwater effect `(on, r, g, b, density)`. |
| `G3D_RENDER_WIDTH` | (—)→I | Current render width. |
| `G3D_RENDER_HEIGHT` | (—)→I | Current render height. |

### 6.9 Sky

| Function | Signature | Description |
|---|---|---|
| `G3D_SKY_SET_GRADIENT` | `FFFFFF`→I | Gradient `(zenith rgb, horizon rgb)`. |
| `G3D_SET_ATMOSPHERE` | `I`→I | **Physically based sky** `(on)`: Rayleigh + Mie + ozone over a curved Earth with multiple scattering (Hillaire 2020, the model of the big engines). The color of the sky follows the sun (the scene's directional light): blue at noon, gold and violet at sunset, dark at night. It replaces the gradient and also feeds the IBL, `G3D_SET_FOG_SKY` and the clouds' light. And the **aerial perspective**: the far things take the color of the air between them and the camera, so that distant mountains turn bluish and lose contrast; the sea, lakes and simulated water take it too, in their own shader (6 steps per pixel, only while it is on). GL and Vulkan; needs HDR for the aerial perspective. |
| `G3D_ATMOSPHERE_PARAMS` | `FFF`→I | `(haze, distance, brightness)`: haze = aerosols x (1 clear day, 3-6 hazy summer, 10+ smog); distance = x of the distances for the air (1 = a unit is a meter; raise it for worlds smaller than the real thing, so the haze comes closer); brightness = x of the sky (1 = the usual range for a sun of intensity ~2). |
| `G3D_SKY_SET_CLOUDS` | `FF`→I | Clouds `(coverage 0..1, wind speed)`: a layer of real volumetric clouds between 1.5 and 4 km over a curved Earth, which shades the ground. Without HDR (or with a panoramic sky) they are the cheap clouds painted on the dome. |
| `G3D_SKY_SET_LOW_CLOUDS` | `FFFF`→I | The volumetric layer at your height `(coverage 0..1, base height, thickness, wind speed)`: you can fly through it; it replaces the layer of `G3D_SKY_SET_CLOUDS`. Need HDR. |
| `G3D_SKY_SET_CLOUD_TYPE` | `FF`→I | Shape of the volumetric clouds `(type, density)`: type 0 = flat layers (stratus), 0.5 = cumulus (default), 1 = storm towers (cumulonimbus); density 1 = normal, more = darker and more solid. |
| `G3D_CLOUD_HOLE` | `IFFFFFFFF`→I | `(slot, x0, y0, z0, x1, y1, z1, radius, heat)`: punches a tube through the low clouds from one point to the other (a comet, a plane, a missile going through), with a ragged edge; the sun shines through it onto the ground. `heat` > 0 makes its edges glow orange from inside. Two slots (0, 1); `radius` 0 closes it. Call it again every frame to make it grow or move. |
| `G3D_SKY_SET_TEXTURE` | `I`→I | Uses a panoramic texture as the sky. |
| `G3D_SKY_ENABLE` | `I`→I | Enables/disables the sky. |

### 6.10 Water (surface and ocean)

| Function | Signature | Description |
|---|---|---|
| `G3D_WATER_CREATE` | `FFI`→I | Creates a water surface `(level, size, resolution)`. |
| `G3D_WATER_DESTROY` | (—)→I | Removes all the water, the field built over the terrain included. Afterwards `G3D_WATER_CREATE` creates it from scratch over the current terrain. |
| `G3D_WATER_SET_WAVES` | `FFF`→I | Wave parameters `(amplitude, wavelength, speed)`, also for the sea over a terrain. |
| `G3D_WATER_SET_COLOR` | `FFFFFF`→I | Water color (shallow/deep). |
| `G3D_WATER_SET_ENABLED` | `I`→I | Enables/disables the water. |
| `G3D_WATER_SET_TEXTURE` | `I`→I | Water texture. |
| `G3D_WATER_SET_REFLECTION` | `IF`→I | Planar reflection `(on, intensity)`. |
| `G3D_WATER_SET_REFLECTION_FLIP` | `I`→I | Flips the reflection. |
| `G3D_WATER_SET_CURL` | `F`→I | Breaking waves that curl over and drop a mass of water where they fall (`amount` > 0 turns it on, 0 off). Needs the beach surf on (`G3D_WATER_SET_SURF` and `G3D_WATER_SET_SURF_WAVE`). |
| `G3D_WATER_SURF_HEIGHT` | `FF`→F | Height of the beach surf above sea level at `(x, z)` right now (the same wave that is drawn, without the lip). |
| `G3D_WATER_HULL` | `IFFFFF`→I | Keeps the sea out of a boat: `(index, x, z, heading, half_length, half_beam)`, index 0…3, heading in millidegrees. The water is not drawn inside that outline (an ellipse with blunt ends); call it again as the boat moves. A half length of 0 removes it. |
| `G3D_WATER_SET_SSR` | `IF`→I | Screen space reflections `(on, intensity)`. |
| `G3D_WATER_SET_OCEAN` | `FFF`→I | Ocean mode `(dir_x, dir_z, swell_amplitude)` — swell + breakers (0 = off). |
| `G3D_WATER_SET_TESSELLATION` | `I`→I | Tessellation of the water mesh. |
| `G3D_WATER_RIPPLE` | `FFF`→I | Creates a ripple at `(x, z, strength)`. |
| `G3D_WATER_SPLASH` | `FFFF`→I | Splash `(x, y, z, strength)`. |

### 6.11 Rivers and waterfalls (flow)

| Function | Signature | Description |
|---|---|---|
| `G3D_FLOW_ADD` | `FFFFFFFFF`→I | Water ribbon `(top x,y,z, bottom x,y,z, width, speed, tiling)` — vertical = waterfall, sloped = river. |
| `G3D_FLOW_ADD_RIVER` | `IFFFFFFFF`→I | River over terrain `(terrain_mesh, x0, z0, x1, z1, width, y_offset, speed, tiling)`. |
| `G3D_FLOW_SET_TEXTURE` | `I`→I | Flow texture. |
| `G3D_FLOW_SET_COLOR` | `FFF`→I | Flow color. |
| `G3D_FLOW_SET_CLIP` | `F`→I | Clip plane. |
| `G3D_FLOW_CLEAR` | (—)→I | Removes all flows. |

Cascades (`G3D_CASCADE_ADD`) also take:

| Function | Signature | Description |
|---|---|---|
| `G3D_CASCADE_SET_VOLUME` | `IF`→I | `(cascade, half_thickness)`: a fall with body instead of flat sheets; 0 = sheets (default), up to 4 m. |
| `G3D_CASCADE_SET_OBSTACLE` | `IFFFF`→I | `(cascade, x, y, z, radius)`: something standing in the fall, which the water parts round; call it as it moves, radius 0 = none. Only on a fall with volume. |

### 6.12 Fire and particles

| Function | Signature | Description |
|---|---|---|
| `G3D_FIRE_ADD` | `FFFF`→I | Adds a fire at `(x, y, z, size)`: volumetric flame tongues (raymarched; billboards on PS Vita or with `G3D_FIRE_FLAT=1`), a flickering warm light, grey smoke and embers. |
| `G3D_FIRE_CLEAR` | (—)→I | Removes all fires. |
| `G3D_PARTICLES_CREATE` | `FFFFFFFFFFFFFI`→I | Emitter: `(x, y, z, ext_x, ext_y, ext_z, vel_x, vel_y, vel_z, spread, gravity, size, life, count)`. |
| `G3D_PARTICLES_SET_COLOR` | `IFFF`→I | Particle color. |
| `G3D_PARTICLES_SET_FLOOR` | `IF`→I | Floor height (bounce/stop). |
| `G3D_PARTICLES_CLEAR` | (—)→I | Removes all emitters. |
| `G3D_FX_EMIT` | `IIFFFFFFFFFFFFFF`→I | Emits one effect particle: `(type, palette, x, y, z, vx, vy, vz, life, size0, size1, alpha, stretch, rvx, rvy, rvz)`. |
| `G3D_FX_CLEAR` | (—)→I | Removes all effect particles. |
| `G3D_FX_EXPLOSION` | `FFFF`→I | Explosion at `(x, y, z, size)`: flash of light, fireball, soot column, dust, sparks, embers and hot air. `size` 1 = a car, 0.3 = a grenade, 4 = a fuel depot. On PC the fireball is volumetric (raymarched: it burns white to orange and turns into lit black soot); on PS Vita, or with `G3D_FX_FLAT=1` in the environment, it is made of billboards. |
| `G3D_SET_HEAT_HAZE` | `I`→I | 0 turns off the shimmering of hot air over fires, big flames and explosions (on by default; off on Vita). |

**Effect particles** (`G3D_FX_EMIT`, `libmod_3d_fx.c`). The game emits them and the engine moves, grows, colours and
fades them, all in one draw call. `(rvx, rvy, rvz)` is the velocity of whatever carries them (a kart): they move
with `v + rv` but are oriented and stretched only by `v`.

| Type | Palette | What it is |
|---|---|---|
| 0 smoke | 0 white/dust, 1 black soot, 2 grey (wood) | Lit by the sun and the sky (it has relief, a bright side and a shadow side), breaks into wisps as it ages; young soot glows with the fire under it. |
| 1 flame | 0 orange, 1 blue, 2 purple | An upright tongue of fire anchored near its base, like the campfire's; blackbody colour in HDR (the hot core blooms). `stretch > 0` makes instead a jet along `v` (a burner, a kart's exhaust). |
| 2 spark | 0 yellow, 1 blue, 2 orange, 3 purple, 4 red, 5 green, 6 white | Bright point stretched along its velocity; falls with gravity. |
| 3 water | 0 spray, 1 mist | See 6.32. |
| 4 ember | as the spark | Carried up by hot air, swirling and flickering. |
| 5 fireball | as the flame | A billowing ball of fire (what explosions use). |

Smoke, flames and water fade where they meet the ground or a wall (soft particles, from the depth of the
scene) and go into the fog. The air above fires, big flames and explosions shimmers (heat haze: one copy of the
scene per frame while one of them is in view). [`examples/effects.prg`](../examples/effects.prg) shows all of it:
a campfire, a burning wreck, tyre smoke, sparks and explosions. On the PS5 the depth copy for this is off unless the water already made one (it costs ~2 ms there); a line
`fx_depth=1` in `/app0/data/g3d.cfg` turns it on (on the PC the same tuning file can be given with `G3D_CFG=file`, to compare variants with the benchmark).

### 6.13 Mirrors

| Function | Signature | Description |
|---|---|---|
| `G3D_MIRROR_CREATE` | `FFFFFFFF`→I | Planar mirror `(px, py, pz, normal_x, normal_y, normal_z, width, height)`. |
| `G3D_MIRROR_SET_FLIP` | `II`→I | Flips the mirror's reflection. |
| `G3D_MIRROR_SET_TINT` | `IFFF`→I | Mirror tint. |
| `G3D_MIRROR_SET_DISTANCE` | `F`→I | Maximum reflection distance. |
| `G3D_MIRROR_CLEAR` | (—)→I | Removes the mirrors. |

### 6.14 Simple collision and raycast (`libmod_3d_collide.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_ENTITY_SET_COLLIDER` | `II`→I | Marks the entity as solid (adds its AABB to collision). |
| `G3D_COLLIDE_MOVE` | `FFFFFFF`→I | Moves a cylinder with *collide-and-slide* against the boxes; result in `G3D_COLLIDE_X/Z`. |
| `G3D_COLLIDE_X` | (—)→F | Resulting X of the last `COLLIDE_MOVE`. |
| `G3D_COLLIDE_Z` | (—)→F | Resulting Z of the last `COLLIDE_MOVE`. |
| `G3D_COLLIDE_FLOOR` | `FFFF`→F | Floor height under a point (vs boxes). |
| `G3D_RAYCAST` | `FFFFFFPPP`→I | Casts a ray `(origin, dir, ...)`; hit by reference and in `G3D_RAY_*`. |
| `G3D_RAY_HIT_X/Y/Z` | (—)→F | Hit point of the last raycast. |
| `G3D_RAY_ENTITY` | (—)→I | Entity hit by the last raycast. |

### 6.15 Character controller and kinematic physics (`libmod_3d_physics.c` / Jolt)

| Function | Signature | Description |
|---|---|---|
| `G3D_CHAR_CREATE` | `FFFFF`→I | Creates a capsule *character controller* `(x, y, z, radius, height)`. |
| `G3D_CHAR_DESTROY` | `I`→I | Destroys the controller. |
| `G3D_CHAR_MOVE` | `IFF`→I | Sets the horizontal movement intent `(vx, vz)`. |
| `G3D_CHAR_JUMP` | `IF`→I | Jumps with the given impulse. |
| `G3D_CHAR_UPDATE` | `IF`→I | Integrates physics over `dt` (gravity, sliding, steps). |
| `G3D_CHAR_SET_POSITION` | `IFFF`→I | Teleports the controller. |
| `G3D_CHAR_SET_TUNING` | `IFF`→I | Tuning `(step height, max slope in degrees)`. |
| `G3D_CHAR_X/Y/Z` | `I`→F | Current position of the controller. |
| `G3D_CHAR_GROUNDED` | `I`→I | 1 if it is on the ground. |
| `G3D_PHYSICS_SET_GRAVITY` | `F`→I | Global gravity. |
| `G3D_COLLIDER_ADD_BOX` | `FFFFFF`→I | Adds a static AABB box `(min, max)`. |
| `G3D_COLLIDER_ADD_MESH` | `IIFFFF`→I | Adds a submesh as static mesh collision `(model, submesh, x, y, z, scale)`. |
| `G3D_COLLIDER_CLEAR` | (—)→I | Removes all colliders. |

### 6.16 Rigid bodies (Jolt)

| Function | Signature | Description |
|---|---|---|
| `G3D_RIGIDBODY_CREATE` | `FFFFFFF`→I | Creates a box rigid body `(pos, half extents, mass)`. |
| `G3D_RIGIDBODY_CREATE_SPHERE` | `FFFFF`→I | Sphere body `(pos, radius, mass)`. |
| `G3D_RIGIDBODY_CREATE_CAPSULE` | `FFFFFF`→I | Capsule body. |
| `G3D_RIGIDBODY_CREATE_CYLINDER` | `FFFFFF`→I | Cylinder body. |
| `G3D_RIGIDBODY_CREATE_CONVEX` | `FFFIIFF`→I | Convex body from geometry. |
| `G3D_RIGIDBODY_SET_CCD` | `II`→I | Enables *continuous collision detection*. |
| `G3D_RIGIDBODY_DESTROY` | `I`→I | Destroys the body. |
| `G3D_RIGIDBODY_CLEAR` | (—)→I | Removes all bodies. |
| `G3D_RIGIDBODY_STEP` | `F`→I | Advances the simulation by `dt`. |
| `G3D_RIGIDBODY_APPLY_IMPULSE` | `IFFF`→I | Applies an impulse. |
| `G3D_RIGIDBODY_SET_VELOCITY` | `IFFF`→I | Sets the linear velocity. |
| `G3D_RIGIDBODY_SET_ANGULAR_VELOCITY` | `IFFF`→I | Sets the angular velocity. |
| `G3D_RIGIDBODY_SET_BOUNCE` | `IFF`→I | Bounce/friction. |
| `G3D_RIGIDBODY_X/Y/Z` | `I`→F | Body position. |
| `G3D_RIGIDBODY_ANGLE_X/Y/Z` | `I`→F | Body angles. |
| `G3D_RIGIDBODY_RENDER_X/Y/Z` | `I`→F | Interpolated position for rendering. |
| `G3D_RIGIDBODY_GROUNDED` | `I`→I | 1 if it is resting on something. |
| `G3D_RIGIDBODY_SET_MODEL_OFFSET` | `IFFF`→I | Visual offset of the model relative to the body. |
| `G3D_ENTITY_FOLLOW_BODY` | `II`→I | `(entity, body)`: the entity takes the body's render position and its orientation as is (a quaternion). Call it every frame after `G3D_RIGIDBODY_STEP`. Better than `ANGLE_X/Y/Z` + `G3D_ENTITY_SET_ROTATION`: Euler angles wobble near 90° of pitch (a long thing lying on its side). |
| `G3D_PHYSICS_BODY_CREATE` | `IIFF`→I | (Old API) creates a body attached to an entity `(entity, shape, mass, radius)`. |
| `G3D_PHYSICS_BODY_SET_VELOCITY` | `IFFF`→I | (Old API) body velocity. |
| `G3D_PHYSICS_STEP` | `F`→I | (Old API) simulation step. |

### 6.17 Vehicles

| Function | Signature | Description |
|---|---|---|
| `G3D_VEHICLE_CREATE` | `FFFF`→I | Creates a vehicle `(x, y, z, heading)`. |
| `G3D_VEHICLE_DESTROY` | `I`→I | Destroys the vehicle. |
| `G3D_VEHICLE_UPDATE` | `IFFFF`→I | Updates `(vehicle, dt, throttle, steering, brake)`. |
| `G3D_VEHICLE_SET_GEOMETRY` | `IFFF`→I | Chassis dimensions. |
| `G3D_VEHICLE_SET_TUNING` | `IFFFFF`→I | Tuning `(vehicle, engine, max_speed, max_steer_degrees, brake, drag)`. |
| `G3D_VEHICLE_X/Y/Z` | `I`→F | Vehicle position. |
| `G3D_VEHICLE_YAW/PITCH/ROLL` | `I`→F | Vehicle orientation. |
| `G3D_VEHICLE_SPEED` | `I`→F | Current speed. |

### 6.18 Instancing and *scatter* (`libmod_3d_instance.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_INSTANCES_CREATE` | `II`→I | Creates an instance group `(scene, model)`. |
| `G3D_INSTANCES_CREATE_SKINNED` | `III`→I | Instance group with animation (skinned). |
| `G3D_INSTANCES_ADD` | `IFFFFF`→I | Adds an instance `(pos, rot, scale…)`. |
| `G3D_INSTANCES_SET` | `IIFFFFF`→I | Modifies instance `i`. |
| `G3D_INSTANCES_SET_WIND` | `IF`→I | How much the group moves in the wind (0 = a rock, 0.4 = a tree). By levels: the trunk bends with the height squared, gusts cross the forest, branches move more the farther from the trunk and the leaves (alpha-cut groups) flutter; the shadow moves with it. A few sines per vertex. |
| `G3D_INSTANCES_SET_ALPHA_CUT` | `II`→I | *Alpha cutoff* (foliage). |
| `G3D_INSTANCES_SET_DISTANCE` | `IF`→I | Culling/LOD distance of the group. |
| `G3D_INSTANCES_CLEAR` | `I`→I | Empties the group. |
| `G3D_INSTANCES_COUNT` | `I`→I | Number of instances. |
| `G3D_SCATTER_MODEL` | `IIIFFFFI`→I | Scatters a model `(model, terrain, count, area, target_height, scale_var, wind, seed)`. |
| `G3D_SCATTER_MESH` | `IIIIFFFFI`→I | Scatters a mesh `(mesh, texture, terrain, count, area, min_scale, max_scale, wind, seed)`. |

### 6.19 Large worlds: rebase and streaming

| Function | Signature | Description |
|---|---|---|
| `G3D_WORLD_REBASE` | `FFF`→I | Re-anchors the world origin (precision in huge worlds). |
| `G3D_STREAM_INIT` | `FI`→I | Initializes streaming `(tile size, radius)`. |
| `G3D_STREAM_UPDATE` | `FF`→I | Updates with the camera position `(x, z)`; computes the tiles that enter/leave. |
| `G3D_STREAM_LOAD_COUNT` | (—)→I | Number of tiles that just entered (to populate). |
| `G3D_STREAM_LOAD_X/Z` | `I`→I | Coordinate of the i-th tile to load. |
| `G3D_STREAM_UNLOAD_COUNT` | (—)→I | Number of tiles that left (to free). |
| `G3D_STREAM_UNLOAD_X/Z` | `I`→I | Coordinate of the i-th tile to unload. |
| `G3D_STREAM_LOADED_COUNT` | (—)→I | Number of tiles currently loaded. |

### 6.20 Procedural terrain generation (`libmod_3d_worldgen.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_WORLDGEN_SET` | `IFFF`→I | Configures the generator `(seed, amplitude, frequency, sea_level)`. |
| `G3D_WORLDGEN_HEIGHT` | `FF`→F | Procedural height at `(x, z)`. |
| `G3D_WORLDGEN_TILE` | `IIIFIFFI`→I | Mesh of a tile `(scene, tile_x, tile_z, size, resolution, origin_x, origin_z, texture)`. |
| `G3D_WORLDGEN_TILE_FREE` | `I`→I | Frees a tile mesh. |
| `G3D_WORLDGEN_SET_WATER_DEPTH` | `F`→I | How deep the ocean floor sinks (1 = default, >1 = deeper). |
| `G3D_WORLDGEN_SET_BIOME_TEXTURES` | `IIIIF`→I | Textures per biome `(sand, grass, rock, snow, scale)`. |

### 6.21 `.scene` files and world queries (`libmod_3d_scenefile.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_SCENE_LOAD` | `S`→I | Loads a declarative `.scene` map (terrain, sky, lights, vegetation, models, prefabs). |
| `G3D_SCENE_TERRAIN_HEIGHT` | `FF`→F | Scene terrain height at `(x, z)`. |
| `G3D_SCENE_WATER_LEVEL` | (—)→F | Scene water level. |
| `G3D_SCENE_HAS_SPAWN` | (—)→I | 1 if the scene defines a spawn point. |
| `G3D_SCENE_SPAWN_X/Y/Z` | (—)→F | Player spawn point. |
| `G3D_SCENE_PLAYER_RADIUS` | (—)→F | Suggested player radius. |
| `G3D_SCENE_PLAYER_HEIGHT` | (—)→F | Suggested player height. |
| `G3D_SCENE_PLAYER_CLIMB` | (—)→F | Suggested step height. |

### 6.22 Voxel terrain (`libmod_3d_voxterrain.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_VOXTERRAIN_FLOOR` | `FFF`→F | Height of the voxel surface under `(x, y, z)`. |
| `G3D_VOXTERRAIN_SOLID` | `FFF`→I | 1 if cell `(x,y,z)` is solid. |
| `G3D_VOXTERRAIN_BLOCKED` | `FFFFF`→I | 1 if a movement hits solid voxels. |
| `G3D_VOXTERRAIN_WORLDSIZE` | (—)→F | Size of the voxel world. |
| `G3D_VOXTERRAIN_WALK` | `FFFFFFFF`→I | *Move-and-slide* against the voxel surface; result in `WALKX/Y/Z`. |
| `G3D_VOXTERRAIN_WALKX/Y/Z` | (—)→F | Resulting position of the last `WALK`. |

### 6.23 Picking (`libmod_3d_pick.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_PICK_TERRAIN` | `IFFFFI`→I | Screen→terrain ray `(camera, pixel_x, pixel_y, width, height, terrain)`; hit in `PICK_X/Y/Z`. |
| `G3D_PICK_X/Y/Z` | (—)→F | Terrain point under the cursor. |

### 6.24 Primitives and terrain editing (`libmod_3d_primitives.c` / `terrain.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_PRIMITIVE_CUBE` | (—)→I | Creates a cube mesh. |
| `G3D_PRIMITIVE_SPHERE` | `I`→I | Creates a sphere (subdivisions). |
| `G3D_PRIMITIVE_PLANE` | (—)→I | Creates a plane. |
| `G3D_PRIMITIVE_TERRAIN` | `IFFFI`→I | Heightmap terrain `(grid, world_size, height, tiling, seed)`. |
| `G3D_PRIMITIVE_CLIFFS` | `IFFFIFF`→I | Cliffs `(grid, world_size, height, tiling, seed, slope, water_floor)`. |
| `G3D_PRIMITIVE_MOUNTAIN` | `IFFFIF`→I | Mountain `(grid, world_size, peak, tiling, seed, channel)`. |
| `G3D_TERRAIN_GET_HEIGHT` | `IFF`→F | Terrain height at `(x, z)`. |
| `G3D_TERRAIN_RAISE` | `IFFFF`→I | Raise/lower brush `(mesh, wx, wz, radius, strength)`. |
| `G3D_TERRAIN_SMOOTH` | `IFFFF`→I | Smooth brush `(mesh, wx, wz, radius, amount)`. |
| `G3D_TERRAIN_FLATTEN` | `IFFFFF`→I | Flatten brush `(mesh, wx, wz, radius, target_height, amount)`. |

### 6.25 Terrain painting (`libmod_3d_paint.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_PAINT_CREATE` | `II`→I | Creates a paint canvas for a terrain. |
| `G3D_PAINT_FILL` | `IIF`→I | Fills it with a base texture. |
| `G3D_TERRAIN_PAINT` | `IIIFFFFF`→I | Paints `(terrain, canvas, texture, texture_tiling, wx, wz, radius, opacity)`. |
| `G3D_PAINT_GET_TEXTURE` | `I`→I | Resulting baked texture. |
| `G3D_PAINT_SAVE` | `IS`→I | Saves the canvas to a file. |

### 6.26 Prefabs (`libmod_3d_prefab.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_PREFAB_CREATE` | `S`→I | Creates a named prefab. |
| `G3D_PREFAB_ADD_BOX` | `IFFFFFFFFFFFFI`→I | Box piece `(prefab, px,py,pz, sx,sy,sz, rx,ry,rz, r,g,b, collider)`. |
| `G3D_PREFAB_PIECE_TEXTURE` | `IS`→I | Texture of the last piece. |
| `G3D_PREFAB_SAVE` | `IS`→I | Saves the prefab to a text file. |
| `G3D_PREFAB_LOAD` | `S`→I | Loads a prefab from a file. |
| `G3D_PREFAB_INSTANTIATE` | `IIFFFF`→I | Instantiates the prefab at `(scene, x, y, z, yaw)`. |
| `G3D_PREFAB_COUNT` | `I`→I | Number of pieces of the prefab. |

### 6.27 Cloth (`libmod_3d_cloth.c`)

| Function | Signature | Description |
|---|---|---|
| `G3D_CLOTH_CREATE` | `FFIIFFF`→I | Creates a cloth `(width, height, nx, ny, px, py, pz)`. |
| `G3D_CLOTH_PIN` | `II`→I | Pins a grid point. |
| `G3D_CLOTH_SET_WIND` | `IFFFF`→I | Wind on the cloth. |
| `G3D_CLOTH_SET_COLLIDER` | `IFFFF`→I | Sphere that pushes the cloth `(x, y, z, radius)`. |
| `G3D_CLOTH_CLEAR_COLLIDER` | `I`→I | Removes the collider. |
| `G3D_CLOTH_SET_CAPSULE` | `IIFFFFFFF`→I | Capsule `(cloth, slot 0..11, a, b, radius)` that only this cloth collides with: the body of who wears it. Radius 0 removes it. |
| `G3D_CLOTH_SET_WAY_OUT` | `IFFF`→I | Where those capsules push the cloth to (the wearer's back); `(0,0,0)`: away from their axes. |
| `G3D_CLOTH_SET_PUSHES` | `II`→I | 0: the cloth ignores the pushes that every cloth feels (`G3D_CLOTH_PUSH`). |
| `G3D_CLOTH_SET_TEXTURE` | `II`→I | Cloth texture. |
| `G3D_CLOTH_UPDATE` | `IF`→I | Integrates the simulation over `dt`. |

### 6.28 Mouse (relative capture)

| Function | Signature | Description |
|---|---|---|
| `G3D_MOUSE_CAPTURE` | `I`→I | Captures/releases the mouse (relative mode for looking around). |
| `G3D_MOUSE_UPDATE` | (—)→I | Reads this frame's mouse delta. |
| `G3D_MOUSE_DX` | (—)→I | X delta since the last `UPDATE`. |
| `G3D_MOUSE_DY` | (—)→I | Y delta since the last `UPDATE`. |

### 6.29 Decals (`libmod_3d_decal.c`)

Marks over what is already drawn (tire tracks, footprints, stains): a ring of 4096 decals drawn in
**a single call**, with multiplicative blending (darkens or tints the ground), fading on the GPU and fog.

| Function | Signature | Description |
|---|---|---|
| `G3D_DECAL_ADD` | `FFFFFFFFFFFF`→I | `(x, y, z, pitch, yaw, width, length, r, g, b, alpha, life)`; angles in degrees, `life` in seconds (0 = forever). It fades out during the second half of its life. When the ring is full, the oldest one is overwritten. |
| `G3D_DECAL_ADD_ROUND` | `FFFFFFFFFFFF`→I | Same arguments, but round (an ellipse `width` × `length`) with a ragged edge and denser in the middle: burns, splashes, puddles, craters. Each one gets its own edge. |
| `G3D_DECAL_CLEAR` | (—)→I | Removes all of them. |
| `G3D_DECAL_COUNT` | (—)→I | Decals visible now. |

### 6.30 AI navigation (`libmod_3d_nav.cpp`, Recast/Detour)

A tiled navigation mesh built **automatically from the collision world**: the scene relief
(`G3D_SET_TERRAIN_COLLIDER` / `.scene`), static Jolt bodies (`G3D_COLLIDER_ADD_MESH/MODEL`,
roads) and the `G3D_COLLIDER_ADD_BOX` boxes. What is ground for physics is ground for the AI.
Building spreads the tiles across the CPU threads (the whole GTA3 map, 1.4 million
triangles: 0.7 s); it can be saved and loaded prebuilt (the same map: 13 ms).

| Function | Signature | Description |
|---|---|---|
| `G3D_NAV_BUILD` | `FFFFF`→I | `(radius, height, step, slope_degrees, cell)` of the reference agent; `cell` 0 = radius/2. Returns the polygons (‑1 if there is no geometry). Removes the agents. |
| `G3D_NAV_SET_SOURCES` | `I`→I | Which geometry it uses: sum of 1 relief, 2 static Jolt, 4 boxes (default 7). |
| `G3D_NAV_REBUILD_AREA` | `FFFF`→I | Rebuilds only the tiles of the rectangle `(minx, minz, maxx, maxz)` with the current geometry (a door, a collapsing bridge). |
| `G3D_NAV_SAVE` / `G3D_NAV_LOAD` | `S`→I | Saves/loads the mesh (so it is not built while playing, e.g. on consoles). |
| `G3D_NAV_CLEAR` / `G3D_NAV_READY` | (—)→I | Deletes the mesh / 1 if there is a mesh. |
| `G3D_NAV_PATH` | `FFFFFF`→I | Path from `(sx,sy,sz)` to `(ex,ey,ez)`: number of corner points (0 = none). |
| `G3D_NAV_PATH_X/Y/Z` | `I`→F | Point `i` of the last path. |
| `G3D_NAV_PATH_PARTIAL` | (—)→I | 1 if the target cannot be reached and the path ends at the closest point. |
| `G3D_NAV_NEAREST` | `FFF`→I | Nearest point on the mesh (result in `G3D_NAV_POINT_X/Y/Z`). |
| `G3D_NAV_RANDOM` / `G3D_NAV_RANDOM_NEAR` | (—) / `FFFF`→I | Random walkable point (on the whole mesh / within a radius). For patrols and wandering. |
| `G3D_NAV_RAYCAST` | `FFFFFF`→I | 1 if one can go in a straight line along the ground; otherwise the hit point is in `G3D_NAV_POINT_*`. |
| `G3D_NAV_POINT_X/Y/Z` | (—)→F | Result of `NEAREST`, `RANDOM*` and `RAYCAST`. |
| `G3D_NAV_AGENT_ADD` | `FFFFFF`→I | Agent `(x, y, z, radius, height, speed)`; placed on the mesh. Up to 256. |
| `G3D_NAV_AGENT_TARGET` | `IFFF`→I | Target: the agent goes there by itself, avoiding the others and anticipating corners. |
| `G3D_NAV_AGENT_STOP` / `_REMOVE` | `I`→I | Stop / remove. |
| `G3D_NAV_AGENT_TELEPORT` | `IFFF`→I | Move instantly (keeps the target). |
| `G3D_NAV_AGENT_SET_SPEED` | `IF`→I | Maximum speed. |
| `G3D_NAV_AGENT_X/Y/Z`, `_VX/VY/VZ` | `I`→F | Position (already on the ground) and velocity: to place the model and choose its animation. |
| `G3D_NAV_AGENT_STATE` | `I`→I | 0 stopped or no path, 1 moving, 2 arrived, ‑1 does not exist. |
| `G3D_NAV_UPDATE` | `F`→I | Advances all agents by `dt` seconds (once per frame). |
| `G3D_NAV_DEBUG` | `I`→I | Draws the mesh (dark edges = walls and drops), the agents and the last path. |

```
g3d_set_terrain_collider(ground);           // and/or g3d_collider_add_model(level, ...)
g3d_nav_build(0.5, 2.0, 0.4, 45.0, 0.0);    // once when loading (or g3d_nav_load)
enemy = g3d_nav_agent_add(x, y, z, 0.5, 2.0, 5.0);
LOOP
    g3d_nav_agent_target(enemy, player_x, player_y, player_z);
    g3d_nav_update(1.0 / 60.0);
    g3d_entity_set_position(model, g3d_nav_agent_x(enemy), g3d_nav_agent_y(enemy), g3d_nav_agent_z(enemy));
    FRAME;
END
```

### 6.31 Dents: real deformation of the bodywork (`libmod_3d_entity.c`)

Really pushes in the vertices of the parts of a model placed with `G3D_MODEL_SPAWN` (crashing cars, dented
sheet metal, a bent post). Each touched part gets **its own copy** of its mesh: other objects using the same
model do not change. Works on GL and Vulkan (PC, web, PS5); does not touch skinned meshes or meshes with node animation.

- **No cracks or seams**: the displacement depends only on the position, so the duplicated vertices of UV
  seams and hard edges move together.
- **Correct normals**: they are rotated with the inverse transpose of the deformation's Jacobian (faces are not
  averaged), so hard edges stay hard and the shading of the dent is exact.
- **Thin sheet metal**: large triangles in the area are subdivided (≈7 cm) before denting. Without this, a panel
  with few triangles does not bend and the finer upholstery behind it pokes through.
- The area is an ellipsoid somewhat elongated in the direction of the hit: whatever is behind the panel sinks almost
  as much and does not show. The folds (`wrinkles`) depend only on the position on the panel.
- Cost: about 5–12 ms per car and hit (≈100,000 vertices), all in the frame of the hit; only the changed ranges
  are uploaded to the GPU. With `G3D_ENTITY_DENT_PREPARE` at load time, the first hit does not have to create the copies.
- `G3D_DENT_LOG=1` in the environment prints the time of each hit by phase (`=2` also each part).

| Function | Signature | Description |
|---|---|---|
| `G3D_ENTITY_DENT` | `ISFFFFFFFFF`→I | `(root, parts, x, y, z, dx, dy, dz, radius, depth, wrinkles)`: a hit at world point `(x,y,z)`, pushing towards `(dx,dy,dz)`; `radius` and `depth` in meters (depth is limited to 0.6·radius); `wrinkles` 0 = smooth panel … 1 = very wrinkled. `parts` filters by material name like `G3D_ENTITY_SET_PART_EMISSIVE` (`""` all; `"!rueda"` all except those starting with *rueda*). Returns the dented parts. |
| `G3D_ENTITY_DENT_LOCAL` | `ISFFFFFFFFF`→I | The same with the point and direction in the model's own space (+Z the nose of a car, +Y up). Works even if it is upside down, and a replay can apply the hits again wherever the objects are. |
| `G3D_ENTITY_DENT_PREPARE` | `IS`→I | Creates the part copies right away (at load time): the first hit does not stutter. Returns how many. |
| `G3D_ENTITY_DENT_RESET` | `I`→I | Leaves the model as new (only what was touched is restored; the copies stay prepared). |
| `G3D_ENTITY_SET_PART_BURNT` | `ISF`→I | `(root, parts, amount)`: chars the pieces of a spawned model after a fire or an explosion, 0 = as they were … 1 = black soot, rough, no shine. It works from the original values (it can rise little by little or go back to 0). `parts` as above. With `G3D_ENTITY_SET_PART_EMISSIVE` on top, the wreck still glows hot. |

```
// traffic car i is hit from behind and the player's car on the nose
G3D_ENTITY_DENT_LOCAL(car[i],  "!rueda", 0.0, 0.6, -2.25,  0.0, 0.1, 1.0,  1.1, 0.25, 0.45);
G3D_ENTITY_DENT_LOCAL(player,  "!rueda", 0.0, 0.55, 2.2,   0.0, 0.1, -1.0, 1.1, 0.25, 0.45);
```

### 6.32 Deformable water: wakes, hits and splashes (`libmod_3d_water_wake.c`, `libmod_3d_fx.c`)

A high resolution wave field (by default 192 m with 0.6 m cells) that **follows a point** (the player's
speedboat) and solves the wave equation on the CPU, on the render thread, once per frame and with the effects
clock (the slow motion of `G3D_SET_TIME_SCALE` slows it down too). Everything that floats pushes the water: a hull sinks
an ellipse, moving forward it raises the bow wave and leaves the **V wake**; whatever falls hits it (a jump, a dolphin)
and the ripples spread, bounce, cross and die out. The engine's water reads it from a texture (unit 9):

- the surface **really rises and falls**: with the wake active the water is drawn without tessellation, with the usual fine
  grid and, on top, its own mesh for the area (up to 512 × 512) that fits the surrounding one without cracks;
- normals come from the wake's waves (reflections and highlights bend with it) and **foam** from where they break;
- `G3D_WATER_WAKE_HEIGHT` returns the height at a point: boats bounce on each other's wakes.

The edges of the square are a sponge (waves do not bounce off the edge) and the center moves by whole cells:
what leaves is lost and what enters is calm.

| Function | Signature | Description |
|---|---|---|
| `G3D_WATER_WAKE_ENABLE` | `FI`→I | `(side_m, cells)`: creates the area (16…1024 cells per side); `cells` 0 turns it off and frees it. Returns 1 if it is active. |
| `G3D_WATER_WAKE_CENTER` | `FF`→I | `(x, z)`: the center of the area (call it every frame; it helps to move it ahead or behind to see more of the wake). |
| `G3D_WATER_WAKE_PUSH` | `FFFFFFF`→I | `(x, z, dx, dz, length, beam, depth)`: a hull in the water **this frame** (call it every frame while it floats), moving towards `(dx, dz)`. A speedboat: length 9, beam 2.2, depth 0.25…0.7 depending on the speed. |
| `G3D_WATER_WAKE_IMPULSE` | `FFFF`→I | `(x, z, radius, force)`: a hit; force > 0 sinks the water (something falling in) and < 0 raises it (something leaving). |
| `G3D_WATER_WAKE_HEIGHT` | `FF`→F | Height of the wake waves at `(x, z)` (0 outside the area). |
| `G3D_WATER_WAKE_FOAM` | `FF`→F | Wake foam at `(x, z)` (0…1). |
| `G3D_WATER_WAKE_SET_STYLE` | `FFF`→I | `(speed, damping, foam)`: wave speed in m/s (7.5), how much they are damped per second (0.3) and how much foam they leave (1). |
| `G3D_ENTITY_SET_WAKE` | `IFFF`→I | `(entity, length, beam, height)`: **automatic wake**. Every frame the engine checks where the entity is and, if it touches the water, pushes by itself (bow, V wake according to its speed, a hit when falling in and when leaving). `height` is how much of the object can be underwater and still count. Length ≤ 0 removes it. Turns the area on by itself if it was off (160 m) and centers it on the camera unless the game calls `G3D_WATER_WAKE_CENTER`. Up to 128 entities. |

With `G3D_ENTITY_SET_WAKE` it is enough to flag each boat, buoy or animal once: there is no need to call
`G3D_WATER_WAKE_PUSH` or `G3D_WATER_WAKE_IMPULSE` every frame (they are still available for manual cases).

**Contact foam**: where deep water touches an object (a wall, a rock, a hull, a pillar) a band of foam of
about 2 m appears and breathes, like water lapping at a rock. It comes from the scene depth, so it
works with any mesh without configuring anything.

**Open sea crests**: the foam of the waves (fold of the FFT spectrum and crest height) is computed per
pixel and only with the short waves, not with the swell: this way there are no grid-sized diamonds nor whole
white areas when a long wave passes.

**Splashes**: `G3D_FX_EMIT` has type **3 = water** (see 6.12 for the other types). With palette 0
they are drops that fall with gravity and air drag; with palette 1, mist that floats and slows down. They are sorted
with the smoke (transparent). `(type, palette, x, y, z, vx, vy, vz, life, size0, size1, alpha, stretch, rvx, rvy, rvz)`.

```
// every frame: the area follows the speedboat and each hull pushes the water
G3D_WATER_WAKE_CENTER(x - sin(heading) * 35.0, z - cos(heading) * 35.0);
G3D_WATER_WAKE_PUSH(x, z, sin(heading), cos(heading), 9.0, 2.2, 0.25 + 0.45 * v / 52.0);
// (or, once when creating it: G3D_ENTITY_SET_WAKE(boat, 9.0, 2.2, 1.2); and the engine does the rest)
y = level + G3D_WATER_WAKE_HEIGHT(x, z);                   // floats on the others' wakes
// when landing from a jump: the hit on the water and the splash
G3D_WATER_WAKE_IMPULSE(x, z, 4.0, 1.2);
G3D_FX_EMIT(3, 0, x, y, z, vx, 8.0, vz, 1.2, 0.3, 0.8, 0.9, 0.3, 0.0, 0.0, 0.0);
```

### 6.33 Ledges for climbing (`libmod_3d_ledge.c`)

Finds where a hand can take hold on a wall. Nothing is marked by hand: any geometry added as a level collider works
(needs Jolt). A ledge is a height where the stone sticks out and, just above, goes back in.

| Function | Signature | Description |
|---|---|---|
| `G3D_LEDGE_FIND` | `FFFFFF`→I | `(x, y, z, nx, nz, span)`: feels around the point of a wall whose outward normal is `(nx, 0, nz)`, from `y - span` to `y + span`. Returns 1 with a ledge, 0 if the wall is bare there. |
| `G3D_LEDGE_X/Y/Z` | (—)→F | The ledge found by the last `G3D_LEDGE_FIND`; with none, the bare wall at that height. |
| `G3D_LEDGE_SET` | `FFF`→I | `(lip, side, reach)`: how deep a ledge has to be (0.055 m), how far to each side it also looks (0.14) and how far from the point a ledge can be (0.374). 0 = the default. |

```
IF (g3d_ledge_find(hand_x, hand_y, hand_z, nx, nz, 0.35))
    g3d_animator_ik(anim, 0, hand_node, g3d_ledge_x(), g3d_ledge_y(), g3d_ledge_z(), 1.0);
END
```

### 6.34 Ropes and chains (`libmod_3d_rope.c`)

A row of points joined by fixed distances that hangs between two ends, moves with the wind and is pushed aside by
bodies. One rope does it all: what it does is said with properties. Pinned only at the first end it is a **hanging**
rope (climbed and swung on); pinned at both it is a **level** one (travelled hand over hand, and swung round).

| Function | Signature | Description |
|---|---|---|
| `G3D_ROPE_CREATE` | `FFFFFFIFF`→I | `(ax, ay, az, bx, by, bz, segments, radius, slack)`: slack 0 = taut, 0.3 = sags a lot. Returns the id, or -1. |
| `G3D_ROPE_PIN` | `III`→I | `(rope, end, fixed)`: holds or lets go an end (0 first, 1 last). |
| `G3D_ROPE_PIN_MOVE` | `IIFFF`→I | `(rope, point, x, y, z)`: pins any point where told (a hook that moves). |
| `G3D_ROPE_SET_WIND` | `IFFFF`→I | `(rope, x, y, z, strength)`. |
| `G3D_ROPE_LOAD` | `IIF`→I | `(rope, point, weight)`: the rope bends there. Say it every frame while it lasts. |
| `G3D_ROPE_SET_TEXTURE` | `II`→I | Texture of the tube. |
| `G3D_ROPE_SET_MODEL` | `II`→I | `(rope, model)`: draws it repeating a model, one per segment (a chain, beads, a vine). The model runs from its origin along +Y. Model 0 = the tube again. |
| `G3D_ROPE_SET_PIECE_LENGTH` | `IF`→I | `(rope, length)`: how much of that model's height goes to each segment (all of it, unless told). The rest sticks out half at each end, over the neighbouring pieces: chain links that hook across the join. Call it after `G3D_ROPE_SET_MODEL`. |
| `G3D_ROPE_UPDATE` | `IF`→I | `(rope, dt)`: one step; call it every frame. |
| `G3D_ROPE_POINTS`, `G3D_ROPE_X/Y/Z` | `I`→I, `II`→F | Number of points, and where point n is (to hang things from it). |
| `G3D_ROPE_SET` | `IIF`→I | `(rope, property, value)`; rope 0 = all of them. Returns 0 if there is no such rope or property. |
| `G3D_ROPE_GET` | `II`→F | `(rope, property)`. |
| `G3D_ROPE_DESTROY` | `I`→I | 0 = all of them. |

Hanging from a rope (it has to have `G3D_ROPE_GRABBABLE`):

| Function | Signature | Description |
|---|---|---|
| `G3D_ROPE_GRAB` | `FFFFFFFF`→I | `(x, y, z, vx, vy, vz, reach, heading)`: takes hold of the rope within `reach` of the hands. The velocity is kept by the swing; `heading` is where the body faces, in millidegrees. Returns the rope, or 0. |
| `G3D_ROPE_HANG` | `IFFFF`→I | `(rope, push_x, push_z, move, dt)`: one step of who hangs, before `G3D_ROPE_UPDATE`. The push (length up to 1) is the way the body is thrown; `move` -1..1 climbs a hanging rope, or goes towards the second end of a level one. |
| `G3D_ROPE_HANG_PUSH` | `IFF`→I | `(rope, x, z)`: the body ran into something; `(x, z)` is the way out of it. |
| `G3D_ROPE_RELEASE` | `I`→I | Lets go (0 = every rope). Read the speed to fall with in `G3D_ROPE_VX/VY/VZ`. |

Properties that are set:

| Property | Meaning (default) |
|---|---|
| `G3D_ROPE_GRABBABLE` | Can be hung from (0). |
| `G3D_ROPE_SWING` | Answers to the push of who hangs (1). |
| `G3D_ROPE_FULL_TURN` | Level rope: can be swung all the way round (1). |
| `G3D_ROPE_CLIMBABLE` | Can be climbed, or travelled hand over hand (1). |
| `G3D_ROPE_SOLID` | Gives way to bodies, the pushes of cloth (1). |
| `G3D_ROPE_PUSH_FORCE` | How much that push does (1). |
| `G3D_ROPE_MAX_ANGLE` | Highest swing without a full turn, millidegrees (70000). |
| `G3D_ROPE_CLIMB_SPEED` | Metres per second on a hanging rope (1.1). |
| `G3D_ROPE_HANG_LENGTH` | From the hands to the feet of who hangs (1.9). |
| `G3D_ROPE_FLOOR` | Height the loose end lies on (none). |
| `G3D_ROPE_DAMPING` | Share of its speed the rope keeps each step (0.995). |
| `G3D_ROPE_HEADING` | Hanging rope held: which way to face, millidegrees; turns a hand at a time. |
| `G3D_ROPE_FEET` | Hanging rope held: how far under the hands the feet clamp it (0 = they do not). |
| `G3D_ROPE_ALONG` | How far from the first end the hands are; can also be set on a hanging rope. |

State of who hangs, read with `G3D_ROPE_GET` to pose the character:

| Property | Meaning |
|---|---|
| `G3D_ROPE_HELD`, `G3D_ROPE_LEVEL` | Someone hangs from it; it is a level one. |
| `G3D_ROPE_HAND_X/Y/Z` | Where the weight is held. |
| `G3D_ROPE_DOWN_X/Y/Z` | Direction from the hands to the feet. |
| `G3D_ROPE_ANGLE`, `G3D_ROPE_SPIN` | Level rope: swing angle in millidegrees, and per second. |
| `G3D_ROPE_FACE`, `G3D_ROPE_LEAN` | Level rope: the way the body faces; sway from hand to hand, -1..1. |
| `G3D_ROPE_HAND0_X/Y/Z`, `G3D_ROPE_HAND1_X/Y/Z` | Level rope: where each hand is on it. |
| `G3D_ROPE_HAND0_MOVE`, `G3D_ROPE_HAND1_MOVE` | Level rope: 0..1 through its move, 1 = arrived. |
| `G3D_ROPE_VX/VY/VZ` | The speed it was let go with. |

```
rope = g3d_rope_create(0, 10, 0,  0, 4, 0,  15, 0.05, 0);
g3d_rope_pin(rope, 1, 0);                       // loose end: a hanging rope
g3d_rope_set(rope, G3D_ROPE_GRABBABLE, 1.0);
LOOP
    IF (held == 0 AND grab) held = g3d_rope_grab(x, y + 1.9, z, vx, vy, vz, 0.8, heading); END
    IF (held > 0)
        g3d_rope_hang(held, push_x, push_z, up, dt);
        x = g3d_rope_get(held, G3D_ROPE_HAND_X);
        IF (NOT grab) g3d_rope_release(held); held = 0; END
    END
    g3d_rope_update(rope, dt);
    FRAME;
END
```

### 6.35 Debug drawing and identifier checks

| Function | Signature | Description |
|---|---|---|
| `G3D_DEBUG_LINE` | `FFFFFFIII`→I | `(x0, y0, z0, x1, y1, z1, r, g, b)`, colours 0..255: a line drawn over the scene, full where in sight and faint where hidden. It stays until cleared; up to 20000. |
| `G3D_DEBUG_CLEAR` | (—)→I | Removes all the lines. |
| `G3D_SET_CHECK` | `I`→I | 1 (default): every identifier passed to a function is checked, and a wrong one makes it return false (`G3D_ERROR()` says why). 0: no check. |

---

## Appendix A — Examples in `TEST/`

There are ~45 `.PRG` demos in [`TEST/`](../TEST/) that exercise each subsystem. Some reference ones:

- **`TEST_TR.PRG`** — native Tomb Raider level + playable Lara (animated FBX, room collision, third person).
- **`TEST_CHARACTER.PRG`** — playable third person character with idle/walk/run blending (glTF).
- **`TEST_WALK.PRG`** — first person character controller on terrain with box collision.
- **`TEST_ANIM.PRG`** — skeletal animation player (LEFT/RIGHT switch).
- **`TEST_WATER.PRG` / `TEST_WATERFALL.PRG`** — water, waves, waterfalls.
- **`TEST_PHYSICS.PRG` / `TEST_FRACTURE.PRG` / `TEST_DRIVE.PRG`** — Jolt: rigid bodies, destruction, vehicles.
- **`TEST_OPENWORLD.PRG` / `TEST_STREAM.PRG` / `TEST_GTA3_STREAM.PRG`** — large worlds (instancing + streaming).
- **`TEST_IBL.PRG` / `TEST_SHADOW.PRG` / `TEST_FSR.PRG`** — lighting, shadows, upscaling.

Build and run any of them with `bgdc X.PRG && bgdi X.dcb` from `TEST/`. Most demos are written in Spanish.

---

## Appendix B — Build cheat sheet

```bash
# 1) Full build of BennuGD2 + the 3D module (from the repo root)
cd BennuGD2
./build.sh linux                 # output: build/linux-gnu/bin/ (bgdc, bgdi, libmod_3d.so)

# 2) Rebuild ONLY the module after touching the engine's C
cd BennuGD2/build/linux-gnu
make mod_3d                      # CMake target = mod_3d  ->  ../../bin/libmod_3d.so

# 3) Build and run a demo
cd BennuGD2/modules/libmod_3d/TEST
bgdc TEST_TR.PRG && bgdi TEST_TR.dcb

# Physics: Jolt is ON by default (vendored in third_party/jolt/). For the built-in fallback:
#   cmake ... -DUSE_JOLT=OFF

# 4) BennuGD3 (this repo cloned into bgdmodules/libmod_3d/engine)
cd BennuGD3
git clone https://github.com/SplinterGU/libmod_3d.git bgdmodules/libmod_3d/engine
cp bgdmodules/libmod_3d/engine/bgd3/module/CMakeLists.txt bgdmodules/libmod_3d/
./build.sh linux                 # libmod3_3d.so + libg3dnative.so in build/linux-gnu/bin/
bgd3c game.prg && bgd3i game.dcb3            # interpreter
bgd3c --project out/ game.prg                # native C project
```
