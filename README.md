# LegendsVR

A VR mod for the Pokémon Legends recomps (Legends: Arceus and Legends: Z-A), built as a runtime plugin: a shared
library the recomp loads at startup through a small interface (`include/plugin.h`). It uses OpenXR, so any OpenXR
runtime works (SteamVR, Monado, WiVRn...). Nothing in the game files changes, and no game files or game code are in
this repository.

Written for LZ&A Recomp (the static recompilations of both games, built on
[Let's Go Recomp](https://github.com/raulzrrs/letsgo-recomp) and [LAS Recomp](https://github.com/peiikai/LASRecomp)),
whose runtime implements the interface; another recomp can implement it too - see *Using it with another recomp*.

## Build and run

```sh
make                      # build/libvrmod.so (needs the OpenXR loader and Vulkan headers)
cd <the recomp> && LARECOMP_PLUGINS=<this folder>/build/libvrmod.so ./play.sh
```

Or copy `build/libvrmod.so` into the game folder's `plugins/`. Without an OpenXR runtime or headset the mod stays out
and the game runs as usual. `LEGENDSVR=0` turns it off.

## What you get

**Legends: Arceus and Legends Z-A, head-tracked.** The game draws from your headset's view. One eye per game frame, alternating,
gives real stereo depth. Each image is shown with the exact pose and field of view it was drawn with, so the world
stays put while your head moves (the compositor reprojects between frames). The game's camera is the base: the
right stick still turns it, and the player is still in third person. Its pitch is dropped so the horizon stays level
and your head does the looking up and down. The field of view is the headset's own.

**Everything else (and loading screens): cinema mode.** The game's picture on a big screen in front of you.

## Settings (environment variables)

| Variable | Default | Meaning |
|---|---|---|
| `LEGENDSVR_CAMERA` | 1 | 0: cinema mode only, even in Legends: Arceus |
| `LEGENDSVR_STEREO` | 1 | 0: mono, one view for both eyes (smoother at 30 fps, no depth) |
| `LEGENDSVR_KEEP_PITCH` | 0 | 1: keep the game camera's pitch (your head adds to it) |
| `LEGENDSVR_WORLD_SCALE` | 1 | game units per meter of head movement |
| `LEGENDSVR_PREDICT_MS` | 100 | how far ahead the head pose is predicted (the game shows a camera update ~3 frames later) |
| `LEGENDSVR_SCREEN_M` / `LEGENDSVR_DISTANCE_M` | 3.2 / 2.2 | cinema screen width and distance, meters |

The game's internal resolution is the per-eye image size: Video > Internal resolution (2x etc.) for a sharper image.
Turn on the launcher's **60 fps (experimental)** option (or `LARECOMP_PLA_60FPS=1`, both games): stereo then gets
30 updates per eye instead of 15. The world keeps its speed at 60.

## How it works

- **The Vulkan device is shared with OpenXR.** The plugin's hooks hand OpenXR the instance and device extensions and
  the GPU it wants. Each presented frame is copied into a swapchain image on the game's own command buffer. A thread
  runs the OpenXR frame loop at the headset's rate.
- **The cameras.** Legends: Arceus 1.1.1 updates its render camera at `0x7002994b70` (eye, view matrix, field
  of view, aspect). Legends Z-A updates every camera at `0x70018cff60`, including shadows and reflections; that
  function computes the projection too. `src/camera.c` hooks the update, runs it, then sets the scene's camera from
  the headset's eye pose on top of the game's levelled camera. The scene's camera is the one whose view most of a
  frame's draws read, so cutscene camera switches are followed. They were found with the recomp's research
  switches: `LARECOMP_FIND_VIEW_AT`, `LARECOMP_CAMSCAN[_WATCH]`, `LARECOMP_HWWATCH[_SRC]`, `LARECOMP_HOOK_DUMP`.
- **Which image is which eye.** The time from a camera update to its image varies (2 to 3 presents). So the mod
  matches the view matrix each frame's draws read (the runtime's `cbuf_bound` hook, the per-view constants) to the
  setups it wrote. Every image goes to the eye, pose and field of view it was really drawn with.

## Using it with another recomp

The mod needs from the recomp what `include/plugin.h` describes (ABI 1):

- **Loading:** `dlopen` the plugin and call its `larecomp_plugin_init(api, hooks)`; it fills in the hooks it wants.
- **Guest function hooks:** `register_fnhook(addr, fn)` runs `fn` when the game calls `addr` (addresses as the
  game has them, main at `0x7000000000`), and `call_original` runs the game's function from inside a hook. The hooks
  read the guest's registers as the first 31 64-bit words of the recomp's CPU struct (`x0`..`x30`).
- **Vulkan:** the extra instance / device extensions OpenXR asks for, the physical device it picks, and the created
  instance, device and queue (`vk_ready`); a lock around queue use from the plugin's thread.
- **Frames:** each presented frame's final image with a command buffer of that frame's submission (`frame`), then
  `frame_submitted`; whether that image is stored bottom row first.
- **Constant buffers:** `cbuf_bound(stage, addr, size)` for every vertex / fragment constant buffer a draw reads
  (the mod matches each image to the camera it was drawn with by its view constants).

The camera hooks are per game build (`src/camera.c`): Legends: Arceus 1.1.1 (main build id `AEE8F150DDA1B5A8`) and
Legends: Z-A with main build id `B1F12FD919EAE86A`. Another build of a game needs its own addresses.

## Testing without a headset

Monado's simulated headset with the null compositor works headless. Build Monado, then:

```sh
XR_RUNTIME_JSON=<monado>/build/openxr_monado-dev.json XRT_COMPOSITOR_NULL=1 LARECOMP_PLUGINS=... ./play.sh
```

Test switches: `LEGENDSVR_TEST_NOHEAD=1` (ignore the head pose: the simulated one wobbles),
`LEGENDSVR_TEST_YAW=<deg>`, `LEGENDSVR_TEST_FOV=<deg>`, `LEGENDSVR_TEST_STEP=<present>` (turn 45° from then:
latency), `LEGENDSVR_TEST_EYEYAW=1` (±20° per eye: shows which eye each frame drew), `LEGENDSVR_LOG_EYES=<present>`.

## Not yet

- The HUD is drawn into the 3D image, so it sits at the edges of your view.
- A first-person option (the camera at the player's head; the aiming view, holding ZL, is close to it).
- Motion controls and recentering.
