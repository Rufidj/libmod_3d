# libmod_3d

A 3D engine for BennuGD, as a module: BennuGD programs drive it with `G3D_*` functions and with their own
processes (a process can be a 3D entity, light, camera or sprite and follows its `x`, `y`, `z`, angles,
`size`, `alpha`...). The same engine has a plain C API (`src/g3d.h`) with no BennuGD dependency.

It is used with **BennuGD2** (branch `vulkan`, in `modules/libmod_3d`) and with **BennuGD3**
(cloned into `bgdmodules/libmod_3d/engine` of its tree: BennuGD3 does not carry it). The sources are
the same in both.

## What it does

- **Rendering:** an RHI with OpenGL 3.3+ and Vulkan backends. PBR materials, image based lighting,
  cascaded shadows, HDR with tone mapping, SMAA, TAA, AMD FSR 1 and FSR 3.1, NVIDIA DLSS (as a separate
  plugin, see `THIRD_PARTY.md`), clustered lights, volumetric fog, parallax occlusion, depth of field,
  motion blur. With Vulkan, ray traced shadows and reflections where the GPU supports them.
- **Assets:** glTF/GLB, FBX, OBJ and Tomb Raider levels; skeletal animation with blending, masks and IK.
- **World:** sculpted and painted terrain, voxel caves, simulated water (lakes, rivers, waterfalls, wakes
  and waves), weather, vegetation scattering, instancing with LOD, occlusion culling and streaming.
- **Gameplay:** Jolt physics (rigid bodies, mesh colliders, vehicles, ropes, cloth, fracture), a character
  controller, navigation meshes and agents (Recast/Detour), replays, 2D sprites in the 3D world
  ([HD-2D](docs/SPRITES_HD2D.md)).

Platforms: Linux and Windows in both BennuGD versions; with BennuGD2 also the web (Emscripten), PS5 and
PS Vita.

## Quick start

[`examples/quickstart.prg`](examples/quickstart.prg) is a lit, rotating cube:

```
import "libmod_gfx";
import "libmod_input";
import "libmod_misc";
import "libmod_3d";

PROCESS main()
PRIVATE
    int scene; int camera; int light; int mesh; int material; int cube;
    float spin;
END
BEGIN
    set_mode(1280, 720, MODE_WINDOW);

    scene = g3d_scene_create("quickstart");
    g3d_scene_set_active(scene);

    camera = g3d_camera_create();
    g3d_camera_set_active(camera);
    g3d_camera_set_position(camera, 0.0, 2.0, 6.0);
    g3d_camera_look_at(camera, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0);

    g3d_sky_set_gradient(0.35, 0.55, 0.85, 0.85, 0.90, 0.97);   // a sky is required: it lights the scene
    g3d_sky_enable(1);
    g3d_set_ambient_light(0.3, 0.3, 0.35, 1.0);

    light = g3d_light_create(G3D_LIGHT_DIRECTIONAL, 1.0, 0.97, 0.9);
    g3d_light_set_direction(light, -0.5, -1.0, -0.4);
    g3d_light_set_intensity(light, 1.5);

    mesh = g3d_primitive_cube();
    material = g3d_material_create();
    g3d_material_set_color(material, 0.9, 0.3, 0.2, 1.0);
    g3d_material_set_roughness(material, 0.5);

    cube = g3d_entity_spawn(scene, 0, 0.0, 0.0, 0.0);        // scene, model id (0 = none), x, y, z
    g3d_entity_set_mesh(cube, mesh);
    g3d_entity_set_material(cube, material);
    g3d_entity_set_scale(cube, 1.5, 1.5, 1.5);

    WHILE (NOT key(_ESC))
        spin += 1.0;                                          // degrees
        g3d_entity_set_rotation(cube, spin * 300.0, spin * 1000.0, 0.0);   // millidegrees, like BennuGD angles
        FRAME;
    END
    exit();
END
```

```
bgdc quickstart.prg && bgdi quickstart.dcb            # BennuGD2
bgd3c quickstart.prg && bgd3i quickstart.dcb3         # BennuGD3 (bgd3c -t c ... for native C)
```

`TEST/` has larger examples (characters, vehicles, water, terrain, physics...).

## Errors

Object identifiers (models, meshes, textures, cameras, levels, paint canvases) are checked. An identifier that was
freed, is of another type or was never returned by the module is an error: in BennuGD3 it goes to
`ON ERROR` (and is fatal without a handler, like a process id that does not exist); in BennuGD2 it is
printed on stderr and the call does nothing. `0` and `-1` mean "none". Scenes, entities, materials and
lights are slot numbers instead: a wrong one is not an error, the call does nothing and returns `0`.

Loads (`G3D_LOAD_GLTF`, `G3D_LOAD_TEXTURE`...) return `-1` when they fail (`G3D_LVL_LOAD` returns `0`; the table
is in `docs/API.md`); `G3D_ERROR()` gives the reason
and `G3D_SET_STRICT(1)` makes load failures errors too.
`G3D_SET_CHECK(0)` turns the identifier check off (it is on by default): only for a finished program, because a bad
identifier then crashes it.

## Console messages

By default the engine only prints errors and warnings, on stderr (a failed shader, a missing file, an effect the
GPU cannot do and that is turned off). `G3D_SET_LOG_LEVEL(n)` or the `G3D_LOG` environment variable chooses more or
less: `0`/`off`, `1`/`error`, `2`/`warn` (default), `3`/`info` (what is loaded and set up) and `4`/`debug` (load
timings and the `G3D: PERF` line every 120 frames, with the cost of each render stage). The last error is also
what `G3D_ERROR()` returns.

## Building

- **BennuGD2:** part of the normal build (`./build.sh` at the root of BennuGD2); the module is
  `libmod_3d.so` / `.dll`. Jolt is on by default (`-DUSE_JOLT=OFF` uses the simple built-in physics).
- **BennuGD3:** clone this repository into `bgdmodules/libmod_3d/engine` and copy the two files of `bgd3/module/` to
  `bgdmodules/libmod_3d/`; it is then built with BennuGD3 when its dependencies are found. It produces
  the module for the interpreter and `libg3dnative` for `bgd3c -t c`; `libmod_3d.bgdn` is generated by
  `bgd3/gen_native.py` (`'${DIR}/..'` keeps the paths relative).
- **Against an installed BennuGD3:** `bgd3/CMakeLists.txt` builds `libg3dnative` (for `bgd3c -t c`) with only an
  installed `libbgd3core` (found with pkg-config) and the folder of `SDL_gpu.h`; see [docs/GUIDE.md](docs/GUIDE.md#3b5-against-an-installed-bennugd3).
  The interpreter module needs the BennuGD3 tree: BennuGD3 does not install what interpreter modules build against.
- **C only:** the `g3d` target (BennuGD2 build, `make g3d`) is the engine without the BennuGD module;
  `tools/g3d_demo/cubos.c` shows how to use it.

## Tests

```
cmake -DG3D_TESTS=ON <build dir> && cmake --build <build dir> --target g3d_tests
ctest --test-dir <build dir>/modules/libmod_3d -L cpu       # no window needed
ctest --test-dir <build dir>/modules/libmod_3d -L gpu       # open windows: needs a display
```

The sources are in `tests/`. `tools/validate_water_glsl.py` checks the water shaders with glslangValidator.

## Documentation

- [docs/API.md](docs/API.md): every function and constant with its parameter types (generated by
  `tools/gen_api_doc.py`; run it after changing `src/libmod_3d_exports.h`).
- [docs/GUIDE.md](docs/GUIDE.md): the guide: architecture, building with BennuGD2 and BennuGD3, source
  map and the API by subsystem. The original Spanish version is [DOCUMENTACION_MOTOR_3D.md](DOCUMENTACION_MOTOR_3D.md).
- [docs/MAPS.md](docs/MAPS.md) / [docs/MAPAS.md](docs/MAPAS.md) (español): maps — your own `.wld`, DIV2, Doom,
  Duke Nukem 3D, Quake, Half-Life and `.map` sources (TrenchBroom): how to load them, what moves, changing map,
  the sizes of each game and making your own.
- [docs/RHI_PLAN.md](docs/RHI_PLAN.md): the rendering abstraction. [docs/history/](docs/history/): early
  plans, kept as a record.

## Layout

| Where | What |
|---|---|
| `src/` | the engine and its C API (`libmod_3d_*.c/h`, `g3d_api.c`, `g3d.h`), and the BennuGD module: `libmod_3d.c` (wrappers) and `libmod_3d_exports.h` (the exported names) |
| `libmod_3d_sources.cmake` | the source list, shared by every build (BennuGD2 desktop, web and Vita, BennuGD3, PS5) |
| `bgd3/` | BennuGD3 integration: the `.bgdn` generator and a standalone build of `libg3dnative` against an installed BennuGD3 (the in-tree build is `bgdmodules/libmod_3d/CMakeLists.txt` of the BennuGD3 fork) |
| `rhi/` | the rendering abstraction (GL and Vulkan backends) for hosts without one. BennuGD2 builds use the identical copy in its `libbggpu`; `tools/sync_rhi.sh` checks and syncs the two |
| `third_party/` | bundled third-party code, see `THIRD_PARTY.md` |
| `dlss/` | optional NVIDIA DLSS plugin (the SDK is not included) |
| `tests/`, `TEST/`, `examples/` | C tests (run by ctest), BennuGD test programs, examples. `TEST/` keeps only the `.PRG` sources (about 1 MB): they show each subsystem and are the quickest way to try a change by hand. Their models and textures are not in the repository (`TEST/assets/` is ignored), so most of them need assets of your own |
| `tools/` | generators and checkers |
| `spv_cache/` | precompiled SPIR-V for targets without a GLSL compiler at run time (the BennuGD2 PS5 Vulkan packaging, `ps5/tools/link-title-vk.sh`, copies it). It is a snapshot of the programs of one test game and goes stale whenever a shader's text changes (the key is a hash of the GLSL). On PC nothing reads it: missing SPIR-V is generated into the game's `spv/` folder, and that folder is what a game should ship |

## License

MIT, see [LICENSE](LICENSE). Third-party code keeps its own license: [THIRD_PARTY.md](THIRD_PARTY.md).
