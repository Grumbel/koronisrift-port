# Head-mounted displays

`src/vr.cpp` has the OpenXR session, `src/vr_math.hpp` the geometry, and
`Renderer::draw_eye()` draws what an eye sees.

## Scene

`rift_scene_matrix()` turns the game's projection into a real scene: one unit of
side/depth is 192 pixels, each 0.9365 lines wide, but one of up/depth is only 96
lines. So heights are 0.53 of what the cells suggest. Tilt and roll of the rover
are moved lines in the game, and a shear here. Because of that a picture with
the angles of the cockpit window is the same as that of `rift_matrix()`, which
`tests/test_vr.cpp` checks.

- A cell is 32 m, the eyes are then 2 m above the ground. This is only a choice
  for the depth impression and head movement, the game has no such unit.
- The cockpit is 0.8 m away, other screens are 2 m away and smaller.
- Crosshair, shots and debris come from the original picture and are at infinity.
  Both eyes see them on the target, also if the head is not in the center.
- "Around cockpit: Black" draws the inside of a black box over the scene, with a
  hole at the window of the cockpit. The rift is behind it, so leaning to the side
  shows more of it, like with a real window.
- Fog and visibility use the distance, not the depth along the camera. Otherwise
  they would change when the head turns.
- Saucers and hulks are in the game's memory for all directions, also behind.
- "Objects: Pictures" are upright pictures that face the seat.

## OpenXR

The window's context is GLX, or EGL if the runtime has `XR_MNDX_egl_enable` as
Monado and WiVRn do. `--vr` prefers X11 because SteamVR has only GLX. Colors are
already sRGB and copied to an sRGB swapchain without conversion.

`xrWaitFrame()` sets the pace instead of vsync. The game still runs at the speed
of the sound card.

## SteamVR on NixOS

SteamVR's `vrclient.so` needs `libuuid.so.1`, `libGL.so.1` and `libEGL.so.1`, and
loads `libvulkan.so.1` by name. A program from the Nix store has none of them in
its search path:

- Without libuuid no runtime is found.
- Without the Vulkan loader `xrCreateInstance()` fails with -2, and Steam's
  `logs/xrclient_koronisrift.txt` has "failed to find vulkan library".

`preload_libraries()` loads them before OpenXR is used, then they are found by
name. The package has them in its RUNPATH (`postFixup` in `flake.nix`), the
development shell in `LD_LIBRARY_PATH`. `steam-run` is not needed.

If SteamVR is not running, `vrclient.so` starts its `vrserver` as a child of the
game. That program needs libSDL2, libpipewire and others from Steam's own runtime,
and fails with "libSDL2-2.0.so.0: cannot open shared object file". Start SteamVR
from Steam first, then it has them.

## Testing without a headset

`koronis-headless` writes pictures of both eyes, see `vr:` in its help. The
session itself works with Monado's simulated headset:

    sleep 1000 | XRT_COMPOSITOR_NULL=1 SIMULATED_ENABLE=1 monado-service &
    XR_RUNTIME_JSON=.../share/openxr/1/openxr_monado.json build/koronisrift --vr ...
