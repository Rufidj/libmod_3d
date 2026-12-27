# libmod_3d: plan of the RHI layer and the Vulkan backend

> This is the development log of the RHI (December 2026), kept as a record: each section is the state on its date.
> The current state is the code: [`../rhi/`](../rhi/) (dispatcher and Vulkan backend, identical to
> `modules/libbggpu` of BennuGD2) and [`../src/libmod_3d_rhi_gl.c`](../src/libmod_3d_rhi_gl.c) (OpenGL backend).
> File names below are the ones of that time (before the sources moved to `src/` and the RHI to libbggpu).
> Paths under `~/Escritorio/` are the author's local prototypes.

Status (2026-12-06): Vulkan prototype done (see below) and phase 1 STARTED. `libmod_3d_rhi.h/.c` exists (dispatch through an operations table) and `libmod_3d_rhi_gl.c` (GL backend). Migrated: buffers, geometries and 2D textures (RGBA8 and BC1-BC7, sampling state in the descriptor). `libmod_3d_texture.c` (direct upload, prepared chain, bind, free) and the DDS of `libmod_3d_gltf.c` go through the RHI; `G3DTexture` stores `rhi` and keeps `gl_handle` as a mirror (other modules fill it by hand: cloth, rope). `libmod_3d_mesh.c` complete (G3DMesh stores `rhi_vb/rhi_ib/rhi_geo` and keeps `vao/vbo/ebo` as a TEMPORARY mirror for the callers that still use GL directly: renderer 4 places, instance, etc.). Verified on PC with `tools/rhi_check` (Karts menu: mean difference 0.013–0.016 = noise). Not verified yet: builds for PS5/Vita/Web (rhi_gl.c uses the same includes as mesh.c; on Vita `libmod_ray_vita_gl.h` must have glGenVertexArrays/glDrawElements). GL is still the default.

## Vulkan prototype (done 2026-12-06)
`~/Escritorio/ps5-vulkan/PS5_KartsVk` (PPSA99140): the menu world with 2-cascade shadows + HDR + bloom + tonemap = 2.21 ms of GPU at 4K, 1.30 ms at 1080p (the GL Karts did not run at 4K: compare with 1080p). Lower bound: SSAO, SMAA, water, weather and IBL are missing.

## Next in phase 1 (proposed order)
1. (DONE) 2D textures. Left: 3D/array/cube textures and render textures (FBO) inside sky, ibl, water, smaa, fsr, mirror, fx, renderer.
2. (DONE the libmod_3d_shader.c part) `rhi_program`: compile/link (vertex, tess, fragment, compute), use, destroy, LOOSE uniforms by name with the location cache inside the backend, dispatch and image barrier. Decision: the ~1,900 uses do not change shape; the Vulkan backend will resolve loose uniforms through SPIR-V reflection into a block uploaded before each draw. Pending: the programs other modules create by hand with glCreateProgram (sky, water*, smaa, fsr, ibl, mirror, particles, fx...) and the ~35 direct `glUniform*` (renderer 28, fsr 6, water 1) that use `g3d_shader_get_uniform`.
3. (Mostly DONE) Callers of `G3DMesh`: renderer (4 draws), water (4, with `RHI_TOPO_PATCH3` patches), terrain (update) and the whole `instance.c` (geometries with several vertex buffers, one per instance, `rhi_draw_indexed_instanced`, `rhi_buffer_respecify`; it now frees everything in destroy, before vao_shadow/all_vbo/skin_vbo/lod_* leaked). Draws do NOT unbind the VAO after each call: the batch is closed with `rhi_geometry_unbind()` (like the glBindVertexArray(0) that was there). The `G3DMesh.vao/vbo/ebo` mirror remains: no known uses outside mesh.c any more; remove it after checking sprite/flow/particles.
4. sprite, particles; then renderer, instance, ibl, smaa, fsr, water*.

## Why
The native GL driver of the PS5 (ps5-opengl) gives ~40 fps in Karts with storm and night; the PC with GL runs at 60+. The GL-on-Vulkan attempt (zink + RADV) never drew Karts. PS5_Vulkan had already shown stable Vulkan 1.4 at 60 fps (PS5_VulkanTemplate, Red2Vk).

## Measured size
- ~1,900 `gl*` calls in libmod_3d, 106 distinct functions (`test_water_*.c` tests aside).
- Concentration: renderer 480, instance 116, water_render 113, ibl 87, smaa 76, water 59, shader 54, water_spectrum 50, sprite 50, fsr 48, weather 45, particles 42, mirror 41, fx 40.
- Most used functions: glTexParameteri, glBindTexture, glBindVertexArray, glActiveTexture, glDisable/Enable, glBindBuffer, glVertexAttribPointer, glBindFramebuffer, glDepthMask. Compute: glBindImageTexture (13), glDispatchCompute (1). Tessellation: glPatchParameteri (3).

## Design principle
An RHI that maps 1:1 onto GL's state machine is no good for Vulkan (pipelines, descriptor sets, render passes). The RHI is designed at the Vulkan/Metal level and GL is implemented underneath:
- Resources: `rhi_buffer`, `rhi_texture` (2D, 3D, array, cube; explicit formats), `rhi_sampler`, `rhi_shader` (module per stage), `rhi_pipeline` (shaders + vertex layout + blend + depth + cull + output formats, immutable), `rhi_target` (set of attachments).
- Commands: `begin_pass(target, load/store/clear)`, `bind_pipeline`, `bind_vertex/index`, `set_uniforms(block)`, `bind_textures`, `draw/draw_indexed/draw_instanced`, `dispatch`, `end_pass`.
- Uniforms in blocks (UBO) with a table per shader instead of `glGetUniformLocation` by name; the current location cache (`g3d_shader_get_uniform`) goes away.
- Shaders: a single GLSL 330/430 source, compiled to SPIR-V with glslang at build time for Vulkan; the GL backend keeps consuming the text.

## Phases
1. **GL backend of the RHI with no visible change.** Migrate file by file: shader, mesh, texture, sprite, particles; then renderer, instance, ibl, smaa, fsr, water*. Criterion: identical screenshots on PC (BGD_SHOT) and same fps.
2. **Vulkan backend on PS5_Vulkan** (`~/Escritorio/ps5-vulkan`): swapchain through VK_KHR_display already solved in the template; start with the main pass + tonemap, then shadows, SSAO, SMAA, water. First measurable milestone: Karts menu at 60 fps on the console.
3. **Backend selector per title** (`g3d.cfg` or a build constant), GL by default.

## Risks
- The passes with FBOs, compute and tessellation (water, IBL, SMAA) are the longest to port.
- There is no guarantee of 60 fps until the first real frame is seen; a minimal Vulkan prototype with the menu scene is worth doing before migrating everything.

## Verification on PC
- `tools/rhi_check/shots.sh NAME` + `cmp.py` (global mean) + `mask.py` (static pixels only). The menu noise between screenshots of the SAME build varies from 0.014 to 0.025: it is a coarse check, good to catch visible breakage, not subtle differences.
- The sky (clouds) changes with the clock and dominates the noise: `SKIP_TOP=170` in cmp.py ignores it; outside the sky the noise is ≈0.001.
- `tests/test_rhi_texture.c`: direct GL test of the backend (reads back levels and parameters). Build it with the line in the file header.


## Status 2026-12-06 (targets)
mirror/smaa/fsr migrated to rhi_target (rhi_gl_target_fbo/current/bind_raw as bridges). Menu screenshots within the noise (SKIP_TOP=170). Next: renderer FBO passes, ibl, fx, paint, water, sky, particles; Vulkan afterwards.

Update: directional shadow (RHI_FMT_D32F + RHI_WRAP_BORDER_WHITE) and the renderer's planar reflection migrated to rhi_target; menu and hub OK. Missing: spot shadows (array, needs a layered target), hdr/bloom/ssao/cloud, ibl, fx, paint, water, sky, particles.

Update 2: the renderer's HDR+bloom, SSAO, clouds, scene capture (rhi_capture) and full-screen triangle (rhi_draw) migrated; menu and hub OK. rhi_target_desc.depth_sampled + rhi_target_depth. Missing: spot shadows (array), noise/white texture, ibl, fx, paint, water*, sky, particles, weather, fire, flow, sprite, occlusion, direct uniforms.
Update 3: sky/sprite quad -> rhi_geometry_create_floats; rhi_uniform_vec4_array/uvec4 (fsr, water ripples).
Update 4: fire, occlusion, mirror, particles, flow, fx migrated to rhi_geometry. Missing weather, water*, ibl, paint, spot array, SSAO noise (RGB16F), sprite samplers.
Update 5: weather + water caustics -> rhi_geometry_create_empty/draw. Missing: water_render (vao/vbo/ibo, field/foam tex R32F/R16F/RGBA32F), water_spectrum (RGBA32F/array textures + compute), water_falls, ibl (cubemap, FBO), paint, spot array, SSAO noise.
Update 6: data textures in the RHI (R16F/R32F/RG16F/RGB16F/RGBA32F, array, cube, storage; rhi_texture_update, rhi_texture_bind_image); water_spectrum and water_render (field/foam) migrated; water_falls migrated. Missing: ibl (cubemap + FBO per face), paint, weather roof R32F, ssao noise RGB16F, spot array (layered target), sprite samplers, remaining direct uniforms.
Update 7: paint, ssao noise (RGB16F), weather roof (R32F) migrated.

## Status 2026-12-06 (end of session, phase 1 almost complete)
Migrated to the RHI (GL underneath, menu screenshots = reference within the noise; hub without errors): buffers, geometry (incl. empty and float), 2D/array/cube/float/storage textures, targets (color, D32F, sampled depth, views with level/layer), scene captures, programs, uniforms (mat/vec/int/vec4[]/uvec4), dispatch/barriers.
Files already without GL resources: mesh, texture, gltf, shader, instance, terrain, smaa, fsr, mirror, sky, sprite, fire, occlusion, particles, flow, fx, weather, paint, ibl, water, water_render, water_spectrum, water_falls and the resource parts of the renderer.
NOT verified: Vita/PS5/Web/Windows; the G3D_SPOT_ARRAY path (PS5 only) tested on PC with -DG3D_FORCE_SPOT_ARRAY (no spot lights in the scene); sprites and fire do not appear in the test scenes.
PENDING in phase 1: PIPELINE STATE. Still direct GL: glEnable/Disable (133), glDepthMask (41), glBlendFunc (25), glViewport (29), glClear (22), glBindFramebuffer (36, almost all in the renderer), glActiveTexture+glBindTexture (180, rhi_texture_bind already exists), glBindVertexArray (23). Plan: `rhi_state` (depth test/write/func, blend, cull, scissor) + `rhi_set_state`, and explicit passes (`rhi_begin_pass(target, clear)`), replacing the renderer's per-pass state blocks. Afterwards: glUniform* remain (36, most of them in the Vita path), sprite samplers (glGenSamplers), 3D textures.
Then phase 2: Vulkan backend (see the ps5-vulkan/PS5_KartsVk prototype), phase 3: selector.

## Decision 2026-12-06 night: go for the Vulkan backend (GL with the RHI performs the same: race 27-42 fps on PS5; g3d.cfg with renderscale 75/spot_casters 2/shadow_every 2 changed nothing)
Path and risks, in order:
1. Finish pipeline state in the RHI (rhi_state + rhi_begin_pass): without it Vulkan cannot create pipelines or passes.
2. 2D (libbggfx over SDL_gpu/GL) is the big obstacle: on PS5 GL and Vulkan cannot share the same screen. 2D (sprites, text, HUD) has to be drawn through the RHI -> an own quad batch in libbggfx for Vulkan mode.
3. Backend rhi_vk.c: RADV instance/device following PS5_VulkanTemplate (ps5vkctl, two-pass link), swapchain, pipelines cached by (program, state, formats), descriptor sets, GLSL->SPIR-V at build time (glslang) with reflection for the loose uniforms.
4. Runtime title with Vulkan (SDL2 without GL) + backend selector.
Reference prototype: ~/Escritorio/ps5-vulkan/PS5_KartsVk (2.2 ms/frame at 4K).
Update 8: pipeline state: rhi_state + 1:1 setters (rhi_set_depth_test/write/func, cull, front_cw, blend(+custom), color_write, wireframe, depth_bias, scissor), rhi_state_sync, rhi_begin_pass; all fixed state migrated except PROGRAM_POINT_SIZE. Screenshots OK. Missing viewport/clear/bindFramebuffer, texture binds, VAO.
Update 9: viewport/clear/bind raw -> rhi_viewport/rhi_clear/rhi_gl_target_bind_raw, rhi_get_viewport; note: the IBL depended on the ambient glClearColor (now an explicit g3d_renderer_get_clear_color).

## Phase 2, step 1 (2026-12-06): GLSL -> SPIR-V at build time, DONE for the programs seen
- `G3D_DUMP_SHADERS=<dir>` (rhi.c) dumps each program created: `<fnv64>.{vert,tesc,tese,frag,comp}` + `programs.txt` (5 hashes per line). `rhi_shader_hash()` is the key.
- `tools/rhi_vk/glsl2spv.py <dump> <output>`: preprocesses with glslang, puts all loose uniforms (union of stages) in an std140 block at set 0/binding 0, samplers in set 1 (binding by order), assigns locations to varyings/outputs/interface blocks by name, gl_VertexID->gl_VertexIndex, gl_FragColor->output 0; compiles to SPIR-V with glslangValidator and writes `<key>.json` (offsets, array strides, bindings). Offsets verified against glslang's reflection (0 differences in the main PBR, 2112 B). Program key = the 5 hashes joined with `_`.
- Result: 20/20 programs of the Karts menu+hub compile. Still to cover: scenes with water, fire, particles, weather, sprites, compute, real tessellation (G3D_DUMP_SHADERS in those) and checking the ES/Vita ones (not applicable to Vulkan).
- Next: backend rhi_vk.c (instance/device/swapchain on PC with SDL_Vulkan to iterate, then PS5), loading SPIR-V+json by key; first test: a textured triangle through the rhi API on PC.

## Phase 2, step 2 (2026-12-06): Vulkan backend `libmod_3d_rhi_vk.c` WORKING on PC
- Build with `-DG3D_HAVE_VULKAN` (+ `-lvulkan`); `rhi_vk_init(SDL_Window*)` (SDL_WINDOW_VULKAN window), `rhi_select_backend(RHI_BACKEND_VULKAN)`, and per frame `rhi_vk_begin_frame()` ... `rhi_vk_present()`. SPIR-V from `$G3D_SPV_DIR` (output of glsl2spv.py; key = 5 hashes). `G3D_VK_SHOT=file.ppm` dumps the frame.
- Implemented: buffers, geometries (multi-VB, instances), 2D/cube/array textures (RGBA8, BC1-7, float; mips by blit), targets (color+D32, depth only, level/layer views), lazy passes (dynamic rendering, clearing as loadOp or vkCmdClearAttachments), automatic layout transitions, cached pipelines (program+state+vertex layout+formats), loose uniforms -> std140 UBO in a ring with a dynamic offset, samplers through a descriptor set per draw, dynamic state (viewport, scissor, bias), capture (blit/copy), z remapped in the shader.
- Orientation convention: screen = negative height viewport (like GL); off-screen targets = normal viewport (row 0 at the bottom, GL uv) with mirrored frontFace.
- Verified: `tests/run_rhi_vk.sh` renders the same scene (sampled off-screen pass, texture with mips, alpha blend, programs with uniforms and samplers) with GL and with Vulkan: DIFFERENCE 0 (pixel identical). No validation layer errors.
- Missing: compute/storage images (spectral water, etc.), window resize, device-local memory with staging (now everything is host-visible; uploads with an idle queue: do not update a texture several times per frame), rhi_begin_pass/ibl with cube faces (to test), tessellation, the rest of the ops (read_state), integration in the renderer (the host must call begin_frame/present and 2D must go through the RHI), covering all shaders (G3D_DUMP_SHADERS), PS5 (VK_KHR_display surface instead of SDL_Vulkan).

## Phase 2, step 3 (2026-12-06): the WHOLE RENDERER runs on Vulkan on PC
- `tests/run_vk_scene.sh`: builds all of libmod_3d (without the BennuGD wrapper) with -DG3D_HAVE_VULKAN and `tests/test_vk_scene.c` draws a scene (sky, plane, 2 cubes, sun, shadows, IBL, HDR, SSAO, bloom, SMAA, tonemap) with GL and with Vulkan: mean difference 0.03/255 (without bloom 0.09 vs GL without bloom: identical). Test variables: NOHDR NOSSAO NOBLOOM NOSMAA NOSHADOW. `G3D_VK_TRACE=1` lists passes/draws; `G3D_VK_DEBUG=1` uniforms that do not exist.
- Design changes that were needed: (1) the frame's command buffer is opened on demand (IBL and maps are drawn before the first begin_frame) and texture uploads/copies/mips are RECORDED into that same buffer (an idle queue moved them ahead of the passes already recorded); (2) binding a target does not change the viewport (like GL) and `rhi_target_attach` closes the pass; (3) the "GL" ids (textures, targets, buffers, VAO) and the bridges `rhi_gl_target_bind_raw/current`, `rhi_texture_bind_gl` now go through the backend vtable: in Vulkan they are registry ids, so the renderer (smaa/fsr/hdr with "raw" FBOs) does not change; (4) `g3d_glcaps_set_vulkan` sets the capabilities without a GL context (MID tier: no compute or tessellation yet); (5) SMAA area/search as rhi_texture.
- Missing to play on Vulkan: integration with libbggfx (2D through the RHI) and startup (SDL_WINDOW_VULKAN window, begin_frame/present), compute (spectral water) and tessellation, shaders not dumped yet, raw GL uniforms of Vita, device-local memory, resize, performance (today: one descriptor set and one UBO copy per draw), PS5 (VK_KHR_display).

## Phase 2, step 4: 2D through the RHI (renderer done, wiring missing)
- `modules/libbggfx/g_gpu_rhi.c` (only with -DBGD_RHI_VULKAN): an sdl-gpu renderer on top of the RHI. Quad batches with one program (texture*color), vertex ring
  in 2 halves, off-screen targets (GetTarget), blend/clip through state, shapes as triangles, Flip = present + begin_frame.
  NOT: user shaders (GPU_CompileShader -> 0), GetPixel/CopySurfaceFrom*/SaveImage/CopyImage, PrimitiveBatchV, resizing, rounded corners.
- Test: `libbggfx/tests/test_gpu_rhi.c` (GPU_Init -> image, rotation, target, alpha, line, circle, clip; capture with G3D_VK_SHOT). Works on PC.
- Wired in g_video.c under BGD_RHI_VULKAN + env G3D_BACKEND=vulkan (without SDL_WINDOW_OPENGL). Pending: CMake (-DBGD_RHI_VULKAN, link libmod_3d_rhi*),
  libmod_3d using the same rhi_vk (today GL is started from the sdl-gpu context), BennuGD's 2D shaders (g_shaders.c) and pixel reads.

## Phase 2, step 5: the real game (Karts menu) runs on Vulkan on PC
- g_gpu_rhi.c becomes `libmod_3d_gpu2d.c` (shares the RHI with 3D: a single rhi_vk per process). libmod_3d's `module_initialize` registers the renderer
  if `G3D_BACKEND=vulkan`; g_video.c drops SDL_WINDOW_OPENGL in that case. CMake: `-DG3D_VULKAN=ON` (build/linux-gnu already configured like that).
- Usage: `G3D_BACKEND=vulkan G3D_SPV_DIR=<dir with .spv> bgdi main.dcb`. The .spv files come from `G3D_DUMP_SHADERS=<dir>` (on GL) + tools/rhi_vk/glsl2spv.py;
  NOTE: the 2D program (VS/FS of libmod_3d_gpu2d.c) is only dumped by starting vulkan mode without .spv; it has to be converted too.
- Bug fixed: pending clear per target (it used to be global and was lost when binding another target -> 3D came out black with 2D in front).
- Debugging: G3D_OFF=hdr,smaa,ssao,bloom,shadow ; G3D_VK_FPS=1 ; G3D_VK_SHOT=f.ppm (atomic write, blocks every frame). Menu: ~48 fps on the 2070S.
- Pending: hub/race (water, particles, weather, fire: their .spv and compute/tessellation are missing), BennuGD's 2D shaders, GetPixel, PS5 (VK_KHR_display),
  packaging the .spv, CPU cost per draw (48 fps vs a 60 cap).

## Phase 2, step 6: PS5 (in progress)
Done (builds, not tested on the console):
- `libmod_3d_rhi_vk.c` with `-DG3D_VK_PS5`: functions through volk (`volkInitializeCustom(vk_icdGetInstanceProcAddr)`), instance with VK_KHR_display,
  surface through `create_display_surface` (display/plane/mode w x h; `G3D_PS5_RES=WxH`, default 1920x1080), SPIR-V from `/app0/spv`.
  `libmod_3d_gpu2d.c`: without SDL_Vulkan; target size = `rhi_vk_screen_size`. In that build the backend is always Vulkan (g_video.c/libmod_3d.c).
- CMake: `-DG3D_VK_PS5=ON` (PROSPERO only); `PS5_VK=1 ./build.sh ps5 static one-job` -> build/x86_64-sie-ps5-vk/bin/*.a (16 files, OK).
  Vendor: vendor/vulkan (volk + Vulkan headers + vk_video), used on PC and PS5 from libbggfx.
Missing:
- LINK: the Vulkan title is linked with the PS5_Vulkan recipe (RADV .a + radv-link.sh + own SDK/libc.prx, `ps5-native-tool`), not with native-app-boilerplate/libPS5OpenGL.
  BennuGD2's main.c/app_heap/ps5_paths, the BennuGD2 runtime (.a), the PS5 SDL2 (input/audio/window without GL), ffmpeg, Jolt, freetype, theora... have to go in there, and symbols resolved.
  Model to copy: ~/Escritorio/ps5-vulkan/PS5_KartsVk/ps5/tools/link-title.sh (two-pass link with weak=0).
- package the SPIR-V in /app0/spv (spv_cache), game.dcb and assets; a NEW title (do not touch PPSA00120).

## Phase 3 (2026-12-07): all of BennuGD2 with Vulkan (branch `vulkan`)
- The RHI moves to **libbggfx**, so 2D uses Vulkan without libmod_3d:
  - UPDATED (2026-12-10): all of this now lives in the **libbggpu** graphics layer, outside libbggfx. BennuGD only talks to
    SDL_gpu and to `bggpu.h` (`bggpu_register_renderers`, `bggpu_max_texture_size`, `bggpu_set_vsync`): neither `if vulkan` nor `gl*`.
  - `libbggpu/g_rhi.h` / `g_rhi.c`: the dispatcher. Always built. `libmod_3d_rhi.h` stays as a forwarder.
  - `libbggpu/vulkan/g_rhi_vk.c`: the backend (formerly `libmod_3d_rhi_vk.c`).
  - `libbggpu/vulkan/g_gpu_vk.c`: the SDL_gpu renderer (formerly `libmod_3d_gpu2d.c`).
  - `libmod_3d_rhi_gl.c` stays in libmod_3d and is registered with `rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops)` in
    `module_initialize`. The capabilities (`g3d_glcaps`) come from `rhi_backend_current()`.
- Backend choice: `BGD_BACKEND=vulkan|opengl`; `G3D_BACKEND` is the old name. By default, OpenGL on PC
  (`BGD_BACKEND_DEFECTO_VULKAN` in libbggpu/bggpu.c). PS5 Vulkan: always Vulkan.
- SDL_gpu order: [Vulkan, GL renderers]. If Vulkan does not start (no loader, GPU without 1.3, device failure), its
  window is closed and OpenGL is used. `init_fail` undoes what was created.
- PC: Vulkan is loaded at run time with volk (`volkInitializeCustom(SDL_Vulkan_GetVkGetInstanceProcAddr())`). Neither libbggpu nor
  libmod_3d link libvulkan / vulkan-1.dll. The headers are in `vendor/vulkan`, formerly `vendor/ps5-vulkan`.
- CMake: `-DG3D_VULKAN=ON`. `build.sh` sets it on Linux and Windows; `BGD_VULKAN=0` removes it.
- Swapchain: rebuilt when the window size changes (`SetWindowResolution`, `SetFullscreen`, `OUT_OF_DATE`/`SUBOPTIMAL`).
- Reading from the GPU: `rhi_vk_read_pixels`. Submits what was recorded, waits and continues the frame; the acquire semaphore is
  waited on only once per frame (`avail_used`). Provides `GetPixel`, `CopySurfaceFromTarget` and `CopySurfaceFromImage`.
  `BGD_SHOT=N` captures the same way on GL and on Vulkan.
- The 2D SPIR-V is inside libbggfx (`vulkan/g_spv_builtin.h`, generated with `vulkan/spv_embed.py`): a 2D game does not
  need `G3D_SPV_DIR`.
- Tested on PC (Linux):
  - Karts with GL and Vulkan;
  - eight 2D games with Vulkan without libmod_3d: bennushooter, galaxian, pacman, Goody, Joselkiller, MrBike, puzsion, Zverealm;
  - the fallback to OpenGL without a Vulkan driver;
  - Zverealm compared GL against Vulkan with BGD_SHOT.
- Windows: Pac-Man under Wine with Vulkan and with GL.
- Builds: PS5 Vulkan (not tested on the console), Vita and web.
- Pending:
  - user shaders (`g_shaders.c`, `GPU_CompileShader`) and libmod_video's YUV shader on Vulkan;
  - `SaveImage`;
  - making Vulkan the default on PC once the above is done.
