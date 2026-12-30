# Linux port for PengVIn

Volumetric Drift Smoke 2.3 by robin00795, running in [PengVIn](https://git.gtahub.st/pengvin-community), the native
Linux build. The simulation shader is the original one; only its bindings and explicit bounds checks were changed for
Vulkan (`shaders/port.py` does it). The D3D12, VISE, MinHook and DLSS parts are replaced by a Vulkan engine and
PengVIn's mod interface. Settings are the same as in `fumee_drift.ini`, in `drift-smoke.ini` beside the mod.

The port was written with the help of an AI assistant. It is offered to the author of the mod: use, change, relicense
or ignore it as you like. No credit is needed for the port.

## State

- Works in the title (build 1.0.2.1, PengVIn unstable `d0ee89f1`) on an RTX 4080 with NVK. Other cards: not tested.
- Tested with a car slid by a script and normal play, not by comparing drifts side by side with Windows.
- Cost at 1440p with DLSS 5 on: 39 fps with smoke, 43 without (about 2.5 ms).
- **It needs a small change to PengVIn** (`pengvin-d0ee89f1-hook.patch`): the pre-upscale hook then also gives mods the
  picture formats and the frame's camera. Without it the smoke has to guess the camera. PengVIn does not have this
  change yet, so the mod cannot go into the PengVIn mod list as it is.

## Build

Needs g++ 12 or newer, glslangValidator, spirv-val, Python 3 and the Vulkan headers.

```sh
sh build.sh
```

Then copy `mod.toml`, `drift-smoke.ini` and `build/drift-smoke.so` to `~/.local/share/PengVIn/mods/drift-smoke/`.
