# LegendsVR

A VR mod for the Legends recomps (Legends: Arceus first, Legends Z-A next), built as a runtime plugin: a shared
library the recomp loads at startup (`runtime/plugin.h` in the recomp's source, LegendsA branch). It uses OpenXR,
so any OpenXR runtime works (SteamVR, Monado, WiVRn...). Nothing in the game files changes.

## Build and run

```sh
make                      # build/libvrmod.so (RECOMP=../PLARecomp: the recomp's source, for plugin.h)
cd ../PLARecomp && LARECOMP_PLUGINS=/mnt/ssd/PLA/LegendsVR/build/libvrmod.so ./play.sh   # (or ../ZARecomp)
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
