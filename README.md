# FSR 4 engine module for MHGU Recomp

Adds AMD **FSR 4** upscaling to [MHGURecomp](https://github.com/morerokk/MHGURecomp)'s FSR option, as an *engine module*: a
native library the port loads from its `engine_modules/` folder. It is not a mod and not a Forge plugin, and it does not touch
either. The port itself has no FSR 4 code and no hooks for it; this module is separate software and is maintained here, not by
the port's maintainers. Please report problems with it here.

## Requirements

- Windows x64, or x86-64 Linux.
- A build of MHGURecomp that has engine modules (upstream master after the "Engine plugins are now engine modules" commit).
  Developed and tested against the 0.15.0 development build at upstream commit `81d5a93`. On Linux the port must export its FSR
  3.1 dispatch (`ffxVkPortableUpscaleContextRecordDispatch`) and import `vkCreateInstance`/`vkCreateDevice` from Vulkan.
- `[Upscaler] FSR = On` in `mhgurecomp.ini`. With FSR Off the module does nothing.
- A GPU AMD's FSR 4 supports. Tested here only on a Radeon RX 9070 XT under Windows (RDNA 4, the FP8 model). RDNA 2/3 use AMD's
  INT8 models and the module enables the features they need. On Linux, AMD's unmodified Windows SDK DLLs are loaded by the bundled
  `ffx-vk-linux` bridge (the `third_party/ffx-vk-linux` git submodule; initialize it before building, see Build); that project
  was tested on an RX 7900 XTX (RDNA 3) with Mesa RADV. AMD's own loader decides whether your GPU gets FSR 4; if it doesn't, the
  port keeps using FSR 3.1.

## Install

Either build it (below) or take a release zip. Then:

1. Copy the `fsr4` folder to `engine_modules\fsr4\` beside `mhgurecomp.exe` (on Linux, `engine_modules/fsr4/` beside the game).
2. Add a line `fsr4` to `engine_modules\enabled.txt` (create the file if it doesn't exist).
3. Start the game. `log.txt` should say `[engine modules] fsr4: loaded` and, once a quest renders,
   `[fsr4] first FSR 4.1.2 dispatch recorded`.

To uninstall, remove the line from `enabled.txt` (or delete the folder).

Engine modules are native code that runs with the game's rights. Only enable ones you trust; this one is open source here and
downloads nothing at run time.

## Build

Windows x64: MSYS2 UCRT64 with `clang`, `make` and `curl`.

Linux x86-64: first initialize the `ffx-vk-linux` submodule:

    git submodule update --init --recursive

Then you need `clang` (or `CC=gcc`), `make`, `curl`, `cmake`, Python 3, Vulkan headers and the Vulkan registry (`vk.xml`),
OpenSSL, `libdrm`/`libdrm_amdgpu` development files and SPIRV-Tools. On Linux `make` also builds `libffx_vk_linux.so` from
`third_party/ffx-vk-linux`; it is placed beside `fsr4.so`, which needs it at run time.

    make
    make install MODULES=/path/to/mhgurecomp/engine_modules     # copies it and adds `fsr4` to enabled.txt
    make package                                                # optional: build/fsr4-module-<version>.zip (needs zip)

`make` downloads AMD's FSR SDK 2.4.0 loader and upscaler DLLs from AMD's tagged release and checks their SHA-256. They are
not stored in this repository. On Linux they are the same Windows DLLs, loaded natively by `ffx-vk-linux` (a small PE loader and
Vulkan bridge); no Wine is used.

Linux notes:

- Only x86-64 Linux is supported (the bridge must satisfy AMD's MS-x64 DLL ABI and the module's hook is x86-64 code).
- `libffx_vk_linux.so` links against OpenSSL, SPIRV-Tools and libdrm at run time; `ldd build/fsr4/libffx_vk_linux.so` shows the
  libraries your distribution needs installed. A release folder carries `libffx_vk_linux.so` with its licence text.
- `ffx-vk-linux` assumes one application Vulkan device and one callback set per process. It was tested upstream on Mesa RADV
  (RDNA 3); other Vulkan drivers and multiple devices are untested.
- `ffx-vk-linux`'s own `FFXVK_*` environment variables apply (for example `FFXVK_FSR4_MODEL=lite`); on RADV its performance notes
  also recommend `radv_disable_dcc_stores=true`.

## How it works

The port exposes no FSR 4 hooks, so the module applies its changes in memory when the port loads it:

1. **Vulkan:** it intercepts `vkCreateInstance` and `vkCreateDevice` in the exe's import table (on Linux the executable's
   ELF GOT/PLT relocations for those symbols). The instance asks for Vulkan 1.3 (FSR 4's shaders use SPIR-V 1.6), and the device
   is given the extensions and features AMD's models use (cooperative matrix, float8, integer dot product, compute shader
   derivatives, coherent memory...), wherever the GPU has them. If the driver refuses, the module retries with exactly what the
   port asked for.
2. **Upscale:** the exe exports its FSR 3.1 dispatch (`ffxVkPortableUpscaleContextRecordDispatch`), which already receives
   everything FSR 4 needs: colour, depth, motion vectors, reactive mask, jitter, camera and sizes. The module takes that call and
   records AMD's FSR 4 into the same command buffer. On Windows it loads AMD's loader DLL directly; on Linux `ffx-vk-linux` loads
   the same Windows loader/upscaler DLLs and bridges their Windows calls to Vulkan.
3. **Failure:** if anything is missing or fails, the module puts the original code back for good and FSR 3.1 carries on from a
   fresh history, so the game never loses upscaling. Its entry point also undoes every change when it refuses to start.
4. **Exit:** On Windows, AMD's context is released when the game closes normally. On Linux it is released by process
   teardown, because `ffx-vk-linux`'s exit destructors run before the module's shutdown callback.

Because it depends on the port's internals (the exported FSR 3.1 dispatch function and its struct, and the way the port imports
Vulkan), a future port release may break it. It checks what it finds and declines to load rather than guess; the log says why.

## Settings and debugging

No settings of its own: it follows `[Upscaler] FSR`, `FSRQuality` and `Sharpness`. Environment variables, for testing:

| Variable | Effect |
|---|---|
| `MHGU_FSR_DEBUG=1` | FFX debug checking of the inputs (messages in the log) |
| `MHGU_FSR4_LOADER=<path>` | use another loader DLL (its upscaler DLL is looked up beside it); on Linux this names the directory holding AMD's DLLs (or a file in it) instead |
| `MHGU_FSR4_LINEAR=1` | A/B test: the colour is not flagged as gamma-encoded |
| `MHGU_FSR4_FAILTEST=<n>` | report the n-th upscale as failed, to see the FSR 3.1 fallback |

Log lines all start with `[fsr4]`.

## Licences

- This module: MIT (`LICENSE`).
- Bundled headers, the `ffx-vk-linux` submodule and the AMD DLLs it fetches: see `THIRD_PARTY_NOTICES.md`.
- Not affiliated with or endorsed by AMD or the MHGURecomp maintainers. "FSR" and "FidelityFX" are AMD's names.

## Keeping in step with the port

`engine_module_api.h` is the port's `runtime/engine_module_api.h`; copy it again when the port changes its API.
