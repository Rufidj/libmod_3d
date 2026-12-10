# libmod_3d: plan de la capa RHI y del backend Vulkan

Estado (2026-12-06): prototipo Vulkan hecho (ver abajo) y fase 1 EMPEZADA. Existe `libmod_3d_rhi.h/.c` (despacho por tabla de operaciones) y `libmod_3d_rhi_gl.c` (backend GL). Migrado: buffers, geometrías y texturas 2D (RGBA8 y BC1-BC7, estado de muestreo en el descriptor). `libmod_3d_texture.c` (subida directa, cadena preparada, bind, free) y el DDS de `libmod_3d_gltf.c` pasan por el RHI; `G3DTexture` guarda `rhi` y mantiene `gl_handle` como espejo (otros módulos lo rellenan a mano: cloth, rope). `libmod_3d_mesh.c` completo (G3DMesh guarda `rhi_vb/rhi_ib/rhi_geo` y mantiene `vao/vbo/ebo` como espejo TRANSITORIO para los llamantes que aún usan GL directo: renderer 4 sitios, instance, etc.). Verificado en PC con `tools/rhi_check` (menú de Karts: diferencia media 0,013–0,016 = ruido). No verificado aún: compilación en PS5/Vita/Web (rhi_gl.c usa los mismos includes que mesh.c; en Vita `libmod_ray_vita_gl.h` debe tener glGenVertexArrays/glDrawElements). GL sigue siendo el predeterminado.

## Prototipo Vulkan (hecho 2026-12-06)
`~/Escritorio/ps5-vulkan/PS5_KartsVk` (PPSA99140): mundo del menú con sombras 2 cascadas + HDR + bloom + tonemap = 2,21 ms de GPU a 4K, 1,30 ms a 1080p (el GL de Karts no corría a 4K: comparar con 1080p). Cota inferior: faltan SSAO, SMAA, agua, clima, IBL.

## Siguiente en la fase 1 (orden propuesto)
1. (HECHO) texturas 2D. Quedan las texturas 3D/array/cubo y las de render (FBO) dentro de sky, ibl, water, smaa, fsr, mirror, fx, renderer.
2. (HECHO la parte de libmod_3d_shader.c) `rhi_program`: compilar/enlazar (vertex, tess, fragment, compute), usar, destruir, uniformes SUELTOS por nombre con la cache de ubicaciones dentro del backend, dispatch y barrera de imagen. Decisión: los ~1.900 usos no cambian de forma; el backend Vulkan resolverá los uniformes sueltos por reflexión de SPIR-V a un bloque que sube antes de cada draw. Pendiente: los programas que otros módulos crean a mano con glCreateProgram (sky, water*, smaa, fsr, ibl, mirror, particles, fx...) y los ~35 `glUniform*` directos (renderer 28, fsr 6, water 1) que usan `g3d_shader_get_uniform`.
3. (HECHO en gran parte) Llamantes de `G3DMesh`: renderer (4 draws), water (4, con parches `RHI_TOPO_PATCH3`), terrain (update) e `instance.c` entero (geometrías con varios buffers de vértices, uno por instancia, `rhi_draw_indexed_instanced`, `rhi_buffer_respecify`; ahora libera todo en destroy, antes se filtraban vao_shadow/all_vbo/skin_vbo/lod_*). Los draws NO desenlazan el VAO tras cada llamada: se cierra la tanda con `rhi_geometry_unbind()` (como el glBindVertexArray(0) que había). Queda el espejo `G3DMesh.vao/vbo/ebo`: ya sin usos conocidos fuera de mesh.c; borrarlo tras revisar sprite/flow/particles.
4. sprite, particles; luego renderer, instance, ibl, smaa, fsr, water*.

## Por qué
El driver GL nativo de la PS5 (ps5-opengl) da ~40 fps en Karts con tormenta y noche; el PC con GL va a 60+. El intento de GL sobre Vulkan (zink + RADV) no llegó a pintar Karts (ver memoria `zink-ps5-resultado`). PS5_Vulkan ya demostró Vulkan 1.4 estable a 60 fps (PS5_VulkanTemplate, Red2Vk).

## Tamaño medido
- ~1.900 llamadas `gl*` en libmod_3d, 106 funciones distintas (tests `test_water_*.c` aparte).
- Concentración: renderer 480, instance 116, water_render 113, ibl 87, smaa 76, water 59, shader 54, water_spectrum 50, sprite 50, fsr 48, weather 45, particles 42, mirror 41, fx 40.
- Funciones más usadas: glTexParameteri, glBindTexture, glBindVertexArray, glActiveTexture, glDisable/Enable, glBindBuffer, glVertexAttribPointer, glBindFramebuffer, glDepthMask. Compute: glBindImageTexture (13), glDispatchCompute (1). Teselación: glPatchParameteri (3).

## Principio de diseño
Un RHI 1:1 sobre la máquina de estados de GL no sirve para Vulkan (pipelines, descriptor sets, render passes). El RHI se diseña a nivel de Vulkan/Metal y GL se implementa por debajo:
- Recursos: `rhi_buffer`, `rhi_texture` (2D, 3D, array, cubo; formatos explícitos), `rhi_sampler`, `rhi_shader` (módulo por etapa), `rhi_pipeline` (shaders + vertex layout + blend + depth + cull + formatos de salida, inmutable), `rhi_target` (conjunto de adjuntos).
- Comandos: `begin_pass(target, load/store/clear)`, `bind_pipeline`, `bind_vertex/index`, `set_uniforms(bloque)`, `bind_textures`, `draw/draw_indexed/draw_instanced`, `dispatch`, `end_pass`.
- Uniformes por bloques (UBO) con una tabla por shader en lugar de `glGetUniformLocation` por nombre; la caché actual de ubicaciones (`g3d_shader_get_uniform`) desaparece.
- Shaders: fuente GLSL 330/430 única, compilada a SPIR-V con glslang en tiempo de compilación para Vulkan; el backend GL sigue consumiendo el texto.

## Fases
1. **Backend GL del RHI sin cambio visible.** Migrar archivo a archivo: shader, mesh, texture, sprite, particles; luego renderer, instance, ibl, smaa, fsr, water*. Criterio: capturas idénticas en PC (BGD_SHOT) y mismos fps.
2. **Backend Vulkan sobre PS5_Vulkan** (`~/Escritorio/ps5-vulkan`): swapchain por VK_KHR_display ya resuelto en la plantilla; empezar por el pase principal + tonemap, luego sombras, SSAO, SMAA, agua. Primer hito medible: Karts menú a 60 fps en consola.
3. **Selector de backend por título** (`g3d.cfg` o constante de compilación), GL por defecto.

## Riesgos
- Los pasos con FBO, compute y teselación (agua, IBL, SMAA) son los más largos de portar.
- No hay garantía de 60 fps hasta ver el primer fotograma real; conviene un prototipo Vulkan mínimo con la escena del menú antes de migrar todo.

## Verificación en PC
- `tools/rhi_check/shots.sh NOMBRE` + `cmp.py` (media global) + `mask.py` (solo píxeles estáticos). El ruido del menú entre capturas de la MISMA build varía de 0,014 a 0,025: es un control grueso, sirve para detectar roturas visibles, no diferencias sutiles.
- El cielo (nubes) cambia con el reloj y domina el ruido: `SKIP_TOP=170` en cmp.py lo ignora; fuera del cielo el ruido es ≈0,001.
- `tests/test_rhi_texture.c`: test GL directo del backend (lee de vuelta niveles y parámetros). Compilar con la línea de la cabecera del fichero.


## Estado 2026-12-06 (targets)
mirror/smaa/fsr migrados a rhi_target (rhi_gl_target_fbo/current/bind_raw como puentes). Capturas del menu dentro del ruido (SKIP_TOP=170). Siguiente: pasadas FBO del renderer, ibl, fx, paint, water, sky, particles; Vulkan despues.

Update: sombra direccional (RHI_FMT_D32F + RHI_WRAP_BORDER_WHITE) y reflexion planar del renderer migradas a rhi_target; menu y hub OK. Falta: sombras de focos (array, necesita target con capas), hdr/bloom/ssao/cloud, ibl, fx, paint, water, sky, particles.

Update 2: HDR+bloom, SSAO, nubes, captura de escena (rhi_capture) y triangulo de pantalla completa (rhi_draw) del renderer migrados; menu y hub OK. rhi_target_desc.depth_sampled + rhi_target_depth. Falta: sombras de focos (array), textura de ruido/blanca, ibl, fx, paint, water*, sky, particles, weather, fire, flow, sprite, occlusion, uniforms directos.
Update 3: sky/sprite quad -> rhi_geometry_create_floats; rhi_uniform_vec4_array/uvec4 (fsr, water ripples).
Update 4: fire, occlusion, mirror, particles, flow, fx migrados a rhi_geometry. Falta weather, water*, ibl, paint, spot array, ruido SSAO(RGB16F), samplers de sprite.
Update 5: weather + water caustics -> rhi_geometry_create_empty/draw. Falta: water_render (vao/vbo/ibo, field/foam tex R32F/R16F/RGBA32F), water_spectrum (texturas RGBA32F/array + compute), water_falls, ibl (cubemap, FBO), paint, spot array, ruido SSAO.
Update 6: texturas de datos en el RHI (R16F/R32F/RG16F/RGB16F/RGBA32F, array, cubo, storage; rhi_texture_update, rhi_texture_bind_image); water_spectrum y water_render (field/foam) migrados; water_falls migrado. Falta: ibl (cubemap+FBO por cara), paint, weather roof R32F, ssao noise RGB16F, spot array (target con capas), samplers de sprite, uniforms directos restantes.
Update 7: paint, ssao noise (RGB16F), weather roof (R32F) migrados.

## Estado 2026-12-06 (fin de sesion, fase 1 casi completa)
Migrado al RHI (GL por debajo, capturas del menu = referencia dentro del ruido; hub sin errores): buffers, geometria (incl. vacia y de floats), texturas 2D/array/cubo/float/storage, targets (color, D32F, profundidad muestreable, vistas con nivel/capa), capturas de escena, programas, uniformes (mat/vec/int/vec4[]/uvec4), dispatch/barreras.
Archivos ya sin GL de recursos: mesh, texture, gltf, shader, instance, terrain, smaa, fsr, mirror, sky, sprite, fire, occlusion, particles, flow, fx, weather, paint, ibl, water, water_render, water_spectrum, water_falls y las partes de recursos del renderer.
NO verificado: Vita/PS5/Web/Windows; camino G3D_SPOT_ARRAY (solo PS5) probado en PC con -DG3D_FORCE_SPOT_ARRAY (sin focos en escena); sprites y fire no salen en las escenas de prueba.
PENDIENTE de fase 1: ESTADO DE PIPELINE. Siguen directos en GL: glEnable/Disable (133), glDepthMask (41), glBlendFunc (25), glViewport (29), glClear (22), glBindFramebuffer (36, casi todo en el renderer), glActiveTexture+glBindTexture (180, ya hay rhi_texture_bind), glBindVertexArray (23). Plan: `rhi_state` (depth test/write/func, blend, cull, scissor) + `rhi_set_state`, y pasadas explicitas (`rhi_begin_pass(target, clear)`), sustituyendo los bloques de estado por pasada del renderer. Despues: quedan glUniform* (36, la mayoria en la ruta Vita), samplers de sprite (glGenSamplers), 3D textures.
Luego fase 2: backend Vulkan (ver prototipo ps5-vulkan/PS5_KartsVk), fase 3: selector.

## Decision 2026-12-06 noche: ir al backend Vulkan (el GL con RHI rinde igual: carrera 27-42 fps en PS5; g3d.cfg con renderscale 75/spot_casters 2/shadow_every 2 no cambio nada)
Camino y riesgos, en orden:
1. Cerrar estado de pipeline en el RHI (rhi_state + rhi_begin_pass): sin eso Vulkan no puede crear pipelines ni pasadas.
2. El 2D (libbggfx sobre SDL_gpu/GL) es el obstaculo grande: en PS5 no pueden convivir GL y Vulkan sobre la misma pantalla. Hay que dibujar el 2D (sprites, texto, HUD) por el RHI -> batch de quads propio en libbggfx para el modo Vulkan.
3. Backend rhi_vk.c: instancia/dispositivo RADV segun PS5_VulkanTemplate (ps5vkctl, enlace en dos pasadas), swapchain, pipelines cacheados por (programa, estado, formatos), descriptor sets, GLSL->SPIR-V en build (glslang) con reflexion para los uniformes sueltos.
4. Titulo de runtime con Vulkan (SDL2 sin GL) + selector de backend.
Prototipo de referencia: ~/Escritorio/ps5-vulkan/PS5_KartsVk (2,2 ms/fotograma a 4K).
Update 8: estado de pipeline: rhi_state + setters 1:1 (rhi_set_depth_test/write/func, cull, front_cw, blend(+custom), color_write, wireframe, depth_bias, scissor), rhi_state_sync, rhi_begin_pass; todo el estado fijo migrado salvo PROGRAM_POINT_SIZE. Capturas OK. Falta viewport/clear/bindFramebuffer, texture binds, VAO.
Update 9: viewport/clear/bind raw -> rhi_viewport/rhi_clear/rhi_gl_target_bind_raw, rhi_get_viewport; ojo: el IBL dependia del glClearColor ambiente (ahora g3d_renderer_get_clear_color explicito).

## Fase 2, paso 1 (2026-12-06): GLSL -> SPIR-V en build, HECHO para los programas vistos
- `G3D_DUMP_SHADERS=<dir>` (rhi.c) vuelca cada programa creado: `<fnv64>.{vert,tesc,tese,frag,comp}` + `programs.txt` (5 hashes por linea). `rhi_shader_hash()` es la clave.
- `tools/rhi_vk/glsl2spv.py <volcado> <salida>`: preprocesa con glslang, mete todos los uniformes sueltos (union de etapas) en un bloque std140 set 0/binding 0, samplers en set 1 (binding por orden), asigna locations a varyings/salidas/bloques de interfaz por nombre, gl_VertexID->gl_VertexIndex, gl_FragColor->salida 0; compila con glslangValidator a SPIR-V y escribe `<clave>.json` (offsets, stride de arrays, bindings). Offsets verificados contra la reflexion de glslang (0 diferencias en el PBR principal, 2112 B). Clave de programa = los 5 hashes unidos con `_`.
- Resultado: 20/20 programas de menu+hub de Karts compilan. Faltan cubrir escenas con agua, fuego, particulas, clima, sprites, compute, tesselacion real (G3D_DUMP_SHADERS en esas) y revisar los ES/Vita (no aplica a Vulkan).
- Siguiente: backend rhi_vk.c (instancia/dispositivo/swapchain en PC con SDL_Vulkan para iterar, luego PS5), cargando el SPIR-V+json por clave; primera prueba: triangulo texturizado por la API rhi en PC.

## Fase 2, paso 2 (2026-12-06): backend Vulkan `libmod_3d_rhi_vk.c` FUNCIONANDO en PC
- Compilar con `-DG3D_HAVE_VULKAN` (+ `-lvulkan`); `rhi_vk_init(SDL_Window*)` (ventana SDL_WINDOW_VULKAN), `rhi_select_backend(RHI_BACKEND_VULKAN)`, y por fotograma `rhi_vk_begin_frame()` ... `rhi_vk_present()`. SPIR-V desde `$G3D_SPV_DIR` (salida de glsl2spv.py; clave = 5 hashes). `G3D_VK_SHOT=fich.ppm` vuelca el fotograma.
- Implementado: buffers, geometrias (multi-VB, instancias), texturas 2D/cubo/array (RGBA8, BC1-7, float; mips por blit), destinos (color+D32, solo profundidad, vistas nivel/capa), pasadas perezosas (dynamic rendering, limpieza como loadOp o vkCmdClearAttachments), transiciones de layout automaticas, pipelines cacheados (programa+estado+layout vertices+formatos), uniformes sueltos -> UBO std140 en anillo con offset dinamico, samplers por descriptor set por draw, estado dinamico (viewport, scissor, bias), captura (blit/copy), z remapeado en shader.
- Convenio de orientacion: pantalla = viewport de altura negativa (como GL); destinos fuera de pantalla = viewport normal (fila 0 abajo, uv de GL) con frontFace espejado.
- Verificado: `tests/run_rhi_vk.sh` renderiza la misma escena (pasada fuera de pantalla muestreada, textura con mips, blend alpha, programas con uniformes y samplers) con GL y con Vulkan: DIFERENCIA 0 (pixel identico). Sin errores de capa de validacion.
- Falta: compute/imagenes de almacenamiento (agua espectral, etc.), redimensionar ventana, memoria device-local con staging (ahora todo host-visible; subidas con cola ociosa: no actualizar una textura varias veces por fotograma), rhi_begin_pass/ibl con caras de cubo (probar), tesselacion, el resto de ops (read_state), integrar en el renderer (el host debe llamar begin_frame/present y el 2D debe pasar por el RHI), cubrir todos los shaders (G3D_DUMP_SHADERS), PS5 (surface VK_KHR_display en vez de SDL_Vulkan).

## Fase 2, paso 3 (2026-12-06): el RENDERER COMPLETO corre sobre Vulkan en PC
- `tests/run_vk_scene.sh`: compila todo libmod_3d (sin el envoltorio BennuGD) con -DG3D_HAVE_VULKAN y `tests/test_vk_scene.c` dibuja una escena (cielo, plano, 2 cubos, sol, sombras, IBL, HDR, SSAO, bloom, SMAA, tonemap) con GL y con Vulkan: diferencia media 0.03/255 (sin bloom 0.09 con GL sin bloom: identico). Variables del test: NOHDR NOSSAO NOBLOOM NOSMAA NOSHADOW. `G3D_VK_TRACE=1` lista pasadas/draws; `G3D_VK_DEBUG=1` uniformes inexistentes.
- Cambios de diseno que hicieron falta: (1) command buffer del fotograma abierto bajo demanda (IBL y mapas se dibujan antes del primer begin_frame) y las subidas/copias/mips de texturas se GRABAN en ese mismo buffer (una cola ociosa las adelantaba a las pasadas ya grabadas); (2) enlazar un destino no cambia el viewport (como GL) y `rhi_target_attach` cierra la pasada; (3) los ids "GL" (texturas, destinos, buffers, VAO) y los puentes `rhi_gl_target_bind_raw/current`, `rhi_texture_bind_gl` pasan ahora por el vtable del backend: en Vulkan son ids de registro, asi el renderer (smaa/fsr/hdr con FBO "crudos") no cambia; (4) `g3d_glcaps_set_vulkan` fija las capacidades sin contexto GL (tier MID: sin compute ni teselacion todavia); (5) SMAA area/search como rhi_texture.
- Falta para jugar sobre Vulkan: integrar con libbggfx (2D por el RHI) y el arranque (ventana SDL_WINDOW_VULKAN, begin_frame/present), compute (agua espectral) y teselacion, shaders no volcados aun, uniformes de GL crudo de Vita, memoria device-local, resize, rendimiento (hoy: un set de descriptores y un copy de UBO por draw), PS5 (VK_KHR_display).

## Fase 2, paso 4: 2D por el RHI (hecho el renderer, falta cablearlo)
- `modules/libbggfx/g_gpu_rhi.c` (solo con -DBGD_RHI_VULKAN): renderer de sdl-gpu sobre el RHI. Lotes de quads con un programa (textura*color), anillo de vertices
  en 2 mitades, destinos fuera de pantalla (GetTarget), blend/clip por estado, formas por triangulos, Flip = present + begin_frame.
  NO: shaders de usuario (GPU_CompileShader -> 0), GetPixel/CopySurfaceFrom*/SaveImage/CopyImage, PrimitiveBatchV, redimensionado, bordes redondeados.
- Prueba: `libbggfx/tests/test_gpu_rhi.c` (GPU_Init -> imagen, rotacion, destino, alpha, linea, circulo, clip; captura con G3D_VK_SHOT). Funciona en PC.
- Cableado en g_video.c bajo BGD_RHI_VULKAN + env G3D_BACKEND=vulkan (sin SDL_WINDOW_OPENGL). Pendiente: CMake (-DBGD_RHI_VULKAN, enlazar libmod_3d_rhi*),
  que libmod_3d use el mismo rhi_vk (hoy se inicia GL desde el contexto de sdl-gpu), shaders 2D de BennuGD (g_shaders.c) y lectura de pixeles.

## Fase 2, paso 5: el juego real (menu de Karts) corre en Vulkan en PC
- g_gpu_rhi.c pasa a `libmod_3d_gpu2d.c` (comparte el RHI con el 3D: un solo rhi_vk por proceso). `module_initialize` de libmod_3d registra el renderer
  si `G3D_BACKEND=vulkan`; g_video.c quita SDL_WINDOW_OPENGL en ese caso. CMake: `-DG3D_VULKAN=ON` (build/linux-gnu ya configurado asi).
- Uso: `G3D_BACKEND=vulkan G3D_SPV_DIR=<dir con .spv> bgdi main.dcb`. Los .spv salen de `G3D_DUMP_SHADERS=<dir>` (en GL) + tools/rhi_vk/glsl2spv.py;
  OJO: el programa 2D (VS/FS de libmod_3d_gpu2d.c) solo se vuelca arrancando el modo vulkan sin .spv; hay que convertirlo tambien.
- Bug arreglado: limpieza pendiente por destino (antes global y se perdia al enlazar otro destino -> el 3D salia negro con 2D delante).
- Depuracion: G3D_OFF=hdr,smaa,ssao,bloom,shadow ; G3D_VK_FPS=1 ; G3D_VK_SHOT=f.ppm (escritura atomica, bloquea cada fotograma). Menu: ~48 fps en la 2070S.
- Pendiente: hub/carrera (agua, particulas, clima, fuego: faltan sus .spv y compute/teselacion), shaders 2D de BennuGD, GetPixel, PS5 (VK_KHR_display),
  empaquetar los .spv, coste CPU por draw (48 fps vs 60 de tope).

## Fase 2, paso 6: PS5 (en curso)
Hecho (compila, sin probar en consola):
- `libmod_3d_rhi_vk.c` con `-DG3D_VK_PS5`: funciones por volk (`volkInitializeCustom(vk_icdGetInstanceProcAddr)`), instancia con VK_KHR_display,
  superficie por `create_display_surface` (pantalla/plano/modo w x h; `G3D_PS5_RES=WxH`, defecto 1920x1080), SPIR-V desde `/app0/spv`.
  `libmod_3d_gpu2d.c`: sin SDL_Vulkan; tamano del destino = `rhi_vk_screen_size`. En esa build el backend es Vulkan siempre (g_video.c/libmod_3d.c).
- CMake: `-DG3D_VK_PS5=ON` (solo PROSPERO); `PS5_VK=1 ./build.sh ps5 static one-job` -> build/x86_64-sie-ps5-vk/bin/*.a (16 archivos, OK).
  Vendor: vendor/vulkan (volk + cabeceras Vulkan + vk_video), usado en PC y PS5 desde libbggfx.
Falta:
- ENLACE: el titulo Vulkan se enlaza con la receta de PS5_Vulkan (RADV .a + radv-link.sh + SDK/libc.prx propios, `ps5-native-tool`), no con native-app-boilerplate/libPS5OpenGL.
  Hay que meter ahi main.c/app_heap/ps5_paths de BennuGD2, el runtime de BennuGD2 (.a), SDL2 de PS5 (entrada/audio/ventana sin GL), ffmpeg, Jolt, freetype, theora..., y resolver simbolos.
  Modelo a copiar: ~/Escritorio/ps5-vulkan/PS5_KartsVk/ps5/tools/link-title.sh (enlace en dos pasadas con weak=0).
- empaquetar SPIR-V en /app0/spv (spv_cache), game.dcb y assets; titulo NUEVO (no tocar PPSA00120).

## Fase 3 (2026-12-07): todo BennuGD2 con Vulkan (rama `vulkan`)
- El RHI se muda a **libbggfx**, para que el 2D use Vulkan sin libmod_3d:
  - ACTUALIZADO (2026-12-10): todo esto vive ahora en la capa grafica **libbggpu**, fuera de libbggfx. BennuGD solo habla con
    SDL_gpu y con `bggpu.h` (`bggpu_register_renderers`, `bggpu_max_texture_size`, `bggpu_set_vsync`): ni `if vulkan` ni `gl*`.
  - `libbggpu/g_rhi.h` / `g_rhi.c`: el despachador. Se compila siempre. `libmod_3d_rhi.h` queda como reenvío.
  - `libbggpu/vulkan/g_rhi_vk.c`: el backend (antes `libmod_3d_rhi_vk.c`).
  - `libbggpu/vulkan/g_gpu_vk.c`: el renderer de SDL_gpu (antes `libmod_3d_gpu2d.c`).
  - `libmod_3d_rhi_gl.c` se queda en libmod_3d y se registra con `rhi_register_backend(RHI_BACKEND_GL, &rhi_gl_ops)` en
    `module_initialize`. Las capacidades (`g3d_glcaps`) salen de `rhi_backend_current()`.
- Elección del backend: `BGD_BACKEND=vulkan|opengl`; `G3D_BACKEND` es el nombre antiguo. Por omisión, OpenGL en PC
  (`BGD_BACKEND_DEFECTO_VULKAN` en libbggpu/bggpu.c). PS5 Vulkan: siempre Vulkan.
- Orden de SDL_gpu: [Vulkan, renderers GL]. Si Vulkan no arranca (sin cargador, GPU sin 1.3, fallo de dispositivo), se cierra
  su ventana y se sigue con OpenGL. `init_fail` deshace lo creado.
- PC: Vulkan se carga en ejecución con volk (`volkInitializeCustom(SDL_Vulkan_GetVkGetInstanceProcAddr())`). Ni libbggpu ni
  libmod_3d enlazan libvulkan / vulkan-1.dll. Las cabeceras están en `vendor/vulkan`, antes `vendor/ps5-vulkan`.
- CMake: `-DG3D_VULKAN=ON`. `build.sh` lo pone en Linux y Windows; `BGD_VULKAN=0` lo quita.
- Swapchain: se rehace al cambiar el tamaño de la ventana (`SetWindowResolution`, `SetFullscreen`, `OUT_OF_DATE`/`SUBOPTIMAL`).
- Lectura de la GPU: `rhi_vk_read_pixels`. Entrega lo grabado, espera y sigue el fotograma; el semáforo de adquisición se
  espera una sola vez por fotograma (`avail_used`). Da `GetPixel`, `CopySurfaceFromTarget` y `CopySurfaceFromImage`.
  `BGD_SHOT=N` captura igual en GL y en Vulkan.
- El SPIR-V del 2D va dentro de libbggfx (`vulkan/g_spv_builtin.h`, generado con `vulkan/spv_embed.py`): un juego 2D no
  necesita `G3D_SPV_DIR`.
- Probado en PC (Linux):
  - Karts con GL y Vulkan;
  - ocho juegos 2D con Vulkan sin libmod_3d: bennushooter, galaxian, pacman, Goody, Joselkiller, MrBike, puzsion, Zverealm;
  - la vuelta a OpenGL sin driver Vulkan;
  - Zverealm comparado GL contra Vulkan con BGD_SHOT.
- Windows: Pac-Man bajo Wine con Vulkan y con GL.
- Compila: PS5 Vulkan (sin probar en consola), Vita y web.
- Pendiente:
  - shaders de usuario (`g_shaders.c`, `GPU_CompileShader`) y el shader YUV de libmod_video en Vulkan;
  - `SaveImage`;
  - poner Vulkan por omisión en PC cuando lo anterior esté.
