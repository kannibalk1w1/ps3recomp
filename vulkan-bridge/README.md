# Vulkan bridge (Linux)

This bridge is the Linux presenter used by the Tokyo Jungle port. It drives upstream ps3recomp's Vulkan draw engine and
backend (`libs/video`) from this runtime's GCM FIFO, through a tap (`libs/video/rsx_gcm_tap.h`).

This runtime branch is based on an older upstream. Upstream's newer engine is built as a sealed object:
1. `bundle/build-bundle.sh` copies the engine, backend and fragment decompiler from a pinned upstream checkout.
2. It applies `patches/upstream-*.patch`.
3. It compiles them.
4. It localises every symbol not listed in `bundle/exports.txt`, so nothing collides with this runtime's own `libs/video`
   symbols. `bundle/redefine.txt` points the rest at bridge-owned names.

The upstream checkout is never modified.

Most of the patches are also offered upstream as sp00nznet/ps3recomp#938, and the SDL lock as #937.

## Pinned inputs

The two pinned inputs sit next to this ps3recomp checkout by default. Either can be overridden with a CMake cache
variable or an environment variable of the same name.

| Input | Default path | Revision |
| --- | --- | --- |
| `PS3RECOMP_UPSTREAM_DIR` | `../ps3recomp-upstream` | sp00nznet/ps3recomp `e85647a33ce5f9391788f0e3f52ab395a7fe6a89` |
| `VULKAN_HEADERS_DIR` | `../research/Vulkan-Headers` | KhronosGroup/Vulkan-Headers `27673755cc88467e5d201001df7152475275a97f` |

    git clone https://github.com/sp00nznet/ps3recomp ps3recomp-upstream
    git -C ps3recomp-upstream checkout e85647a33ce5f9391788f0e3f52ab395a7fe6a89
    git clone https://github.com/KhronosGroup/Vulkan-Headers research/Vulkan-Headers
    git -C research/Vulkan-Headers checkout 27673755cc88467e5d201001df7152475275a97f

The bundle script refuses any other revision, and any local change in either checkout.

## Building

Configure ps3recomp, or a title that adds it, with `-DPS3RECOMP_RSX_VULKAN_BRIDGE=ON`. That defines the
`ps3recomp_vulkan_bridge` library. Tokyo Jungle links it with `-DTJ_ENABLE_VULKAN_BRIDGE=ON`.

Requirements:
- Linux.
- clang and clang++.
- SDL2.
- glslang and SPIRV-Tools libraries.

`build-tests.sh` builds the runtime and the bridge tests (`-DPS3RECOMP_BUILD_GRAPHICS_TESTS=ON`).

## Runtime switches (selection)

- `PS3RECOMP_VKB_POLICY=development-gpu-depth`: the GPU-owned policy the port plays with. Draws, depth and copies stay
  on the GPU.
- `PS3RECOMP_VK_RENDER_SCALE=2..4`: render scale.
- `PS3RECOMP_VK_POST_AA=fxaa`: host FXAA, on the world only.
- `PS3RECOMP_VK_UI_SCALE=0..4`: the UI is drawn on a layer of its own at this scale, over the finished world. Unset, it
  follows the window, up to `PS3RECOMP_VK_UI_MAX` (3); 0 draws it with the world. `PS3RECOMP_VK_UI_SHARPEN=0`: no sharpened copies of UI pictures.
- Kill switches: `PS3RECOMP_VK_DEPTH_AS_COLOR=0` and `PS3RECOMP_VK_GPU_COPY=0`.
- `TJ_VKB_PERF=1`: per-second profile.
- `RSX_ENGINE_COHERENCE_LOG=N`: guest/GPU coherence log.

These files were written with AI assistance (Claude Code) for the Tokyo Jungle Linux / Steam Deck port.
