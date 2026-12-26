# Third-party code

libmod_3d itself is MIT licensed (see `LICENSE`). It bundles the following
third-party code, each under its own license:

| Component | Where | License | License text |
|---|---|---|---|
| Jolt Physics (Jorrit Rouwe) | `jolt/` | MIT | `jolt/LICENSE` |
| Recast & Detour (Mikko Mononen) | `recast/` | zlib | `recast/LICENSE` |
| cgltf (Johannes Kuhlmann) | `cgltf.h` | MIT | end of `cgltf.h` |
| ufbx (Samuli Raivio) | `ufbx.c`, `ufbx.h` | MIT or Unlicense (public domain), at your choice | https://github.com/ufbx/ufbx/blob/master/LICENSE |
| AMD FidelityFX Super Resolution 1 | `fsr/`, `fsr_shader.h` | MIT | headers of `fsr/ffx_a.h`, `fsr/ffx_fsr1.h` |
| AMD FidelityFX Super Resolution 3.1 | `fsr3/ffx/` | MIT | `fsr3/ffx/LICENSE.txt` |
| SMAA (Jorge Jimenez et al.) | `smaa/`, `smaa_shader.h` | MIT | header of `smaa/SMAA.hlsl` |

## Not bundled

- **NVIDIA DLSS SDK.** The optional `libg3d_dlss` plugin (`dlss/`) is built
  only against an SDK the user downloads from NVIDIA. The SDK is covered by the
  NVIDIA RTX SDKs license and is never part of this repository; do not add it.
