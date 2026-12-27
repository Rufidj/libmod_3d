# Third-party code

libmod_3d itself is MIT licensed (see `LICENSE`). It bundles the following
third-party code, each under its own license:

| Component | Where | License | License text |
|---|---|---|---|
| Jolt Physics (Jorrit Rouwe) | `third_party/jolt/` | MIT | `third_party/jolt/LICENSE` |
| Recast & Detour (Mikko Mononen) | `third_party/recast/` | zlib | `third_party/recast/LICENSE` |
| cgltf (Johannes Kuhlmann) | `third_party/cgltf.h` | MIT | end of `third_party/cgltf.h` |
| ufbx (Samuli Raivio) | `third_party/ufbx.c`, `third_party/ufbx.h` | MIT or Unlicense (public domain), at your choice | https://github.com/ufbx/ufbx/blob/master/LICENSE |
| AMD FidelityFX Super Resolution 1 | `third_party/fsr/`, `src/fsr_shader.h` | MIT | headers of `third_party/fsr/ffx_a.h`, `third_party/fsr/ffx_fsr1.h` |
| AMD FidelityFX Super Resolution 3.1 | `third_party/fsr3/`, `src/libmod_3d_fsr3_shaders.h` | MIT | `third_party/fsr3/LICENSE.txt` |
| SMAA (Jorge Jimenez et al.) | `third_party/smaa/`, `src/smaa_shader.h` | MIT | header of `third_party/smaa/SMAA.hlsl` |
| volk (Arseny Kapoulkine) and the Vulkan headers (Khronos) | `third_party/vulkan/` | MIT (volk); Apache-2.0 or MIT (headers) | `third_party/vulkan/LICENSE.md`, headers of `third_party/vulkan/vulkan/*.h` |

## Not bundled

- **NVIDIA DLSS SDK.** The optional `libg3d_dlss` plugin (`dlss/`) is built
  only against an SDK the user downloads from NVIDIA. The SDK is covered by the
  NVIDIA RTX SDKs license and is never part of this repository; do not add it.
