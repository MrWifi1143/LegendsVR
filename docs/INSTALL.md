# Installing LegendsVR

LegendsVR is a plugin for the LZ&A Recomp games (Legends: Arceus and Legends: Z-A). It adds nothing to the game files:
you drop it into the game's `plugins` folder, start your VR software, then start the game. Without VR software (or with
the headset off) the game starts as usual, flat, and the log says why VR stayed off.

**Version 0.1.0-alpha - the first release, EXPERIMENTAL: it needs headset testing.** It has been played in a headset only briefly (a Steam Frame, an early
version); most of it was built and checked with a simulated headset. Expect rough edges: read *Comfort* below before
your first session, and report what you find (the log helps: `lasrecomp.log` in the game folder).

## What you need

- **The game:** LZ&A Recomp **Legends: Arceus 1.5.0** or **Legends: Z-A 1.4.0** or newer. Older versions load the plugin
  with fewer features (no balls drawn into the scene; Z-A before 1.4.0: the interface at full width; very old ones:
  one eye per frame).
- **A PC VR setup with OpenXR**: a headset and its runtime - see your platform below. A GPU that runs the game well
  flat at 1440p: VR draws the game twice a frame (once per eye) at your headset's resolution.
- Your gamepad and keyboard keep working alongside the VR controllers.

## Windows

1. Unzip `LegendsVR-v0.1.0-alpha-windows-x64.zip` **into the game folder** (the one with `PLARecomp.exe` or
   `ZARecomp.exe`). You should now have:
   ```
   plugins\legendsvr.dll
   plugins\legendsvr\openxr_loader.dll      (Khronos' official OpenXR loader 1.1.60)
   plugins\legendsvr\README.md, INSTALL.md, legendsvr.ini.example, licenses
   ```
2. Set up and **start your OpenXR runtime before the game**, headset connected:
   - **SteamVR** (Valve Index, Vive, Pimax, Bigscreen, WMR headsets through SteamVR, a Quest through Steam Link or
     Virtual Desktop in SteamVR mode, a Steam Frame streaming from the PC): start SteamVR. In SteamVR's
     Settings > OpenXR, "Current OpenXR runtime" must be SteamVR (click *Set SteamVR as OpenXR runtime* if it isn't).
   - **Meta Quest with Quest Link / Air Link (Oculus app)**: in the Meta Quest Link app (the Oculus app), Settings >
     General > *OpenXR Runtime*: *Set Meta Quest Link as active*. Start Link in the headset.
   - **Virtual Desktop**: its own runtime (VDXR) works, or SteamVR through it.
   - **Windows Mixed Reality**: the Mixed Reality Portal with the OpenXR runtime set active (Windows 10 / 11 before
     24H2, which removed WMR). Or SteamVR with the WMR for SteamVR add-on.
3. Start the game (its launcher as usual). The headset shows the title on a big screen; once you're in the world you're
   in first person.

Check: `lasrecomp.log` in the game folder has lines starting `[vr]` - `[vr] LegendsVR 0.1.0-alpha (Windows x64)`, then
`[vr] headset: <your headset>` and `[vr] session created`. If it says
- `no OpenXR loader` - `plugins\legendsvr\openxr_loader.dll` is missing: unzip again, keeping the folders;
- `no OpenXR runtime active` - no runtime is set active, or it isn't running: step 2;
- `no headset found` - the runtime runs but sees no headset: connect it and start the runtime before the game.

The game runs normally (flat) in all three cases.

## Linux

1. Unzip `LegendsVR-v0.1.0-alpha-linux-x86_64.zip` into the game's data folder:
   - the folder build (the `.tar.gz`): the game folder (`plugins/` is next to `lasrecomp`);
   - the AppImage: `~/.local/share/plarecomp` (Arceus) or `~/.local/share/zarecomp` (Z-A) - create `plugins/` there if
     it isn't there yet.

   You should have `plugins/liblegendsvr.so` and `plugins/legendsvr/` (the docs).
2. An OpenXR runtime, running before the game, and the OpenXR loader (`libopenxr_loader.so.1`: the `openxr` package on
   Arch, `libopenxr-loader1` on Debian / Ubuntu, `openxr-libs` on Fedora; SteamVR's own copy is found too):
   - **SteamVR** (Linux SteamVR, a Valve Index or a Steam Frame / other headset it supports): start SteamVR, and set it
     as the OpenXR runtime (SteamVR Settings > OpenXR), or `XR_RUNTIME_JSON=~/.steam/steam/steamapps/common/SteamVR/steamxr_linux64.json`.
   - **Monado** (open source; many PC headsets): `monado-service` running, `XR_RUNTIME_JSON` pointing at its
     `openxr_monado.json` if it isn't the active runtime (`/etc/xdg/openxr/1/active_runtime.json`).
   - **WiVRn** (a Quest or other standalone headset streamed over Wi-Fi): start the WiVRn server and connect the headset;
     WiVRn sets itself active.
   - **ALVR** goes through SteamVR.
3. Start the game. The log checks are the same as on Windows (`no OpenXR loader`: install the loader package).

## Steam Frame

- **Streaming from a PC** (the usual way): install on the PC as above (SteamVR on Windows or Linux) and stream to the
  Frame with SteamVR. The Frame's controllers have their own bindings (see the README's controller table).
- **Native on the Frame (experimental)**: there is no public Linux arm64 build of the games yet. If you built one
  yourself, `LegendsVR-v0.1.0-alpha-linux-arm64.zip` is the plugin for it (SteamOS on arm64, glibc 2.34+); it uses
  SteamVR's own OpenXR loader on the Frame (`/opt/steamvr/bin/linuxarm64`). Keep the game at 30 fps there, and keep an
  eye on the heat.

## Settings

The first start writes `legendsvr.ini` into the game folder (Linux AppImage: the data folder) with every setting,
commented out at its default - the README's *Settings* table explains each. The most useful ones:

| Setting | Default | |
|---|---|---|
| `legendsvr = 0` | (on) | the mod off (or switch it off in the start screen's plugin list) |
| `body` | `hands` | `arms`: the whole body, arms reaching for your controllers, legs |
| `turn` / `snap_deg` | `snap` / `30` | `smooth`: turning with the stick as on a gamepad (less comfortable) |
| `cutscene` / `battle` | `follow` | `screen`: the game's own camera on a virtual screen instead of first person |
| `height` | auto | your height in cm (the in-headset menu sets it: hold the menu button a second) |
| `seated` | `0` | `1`: playing seated |
| `resolution` | `1` | x the headset's recommended size: lower it (0.7) if the frame rate is low |
| `hud_scale` | `0.6` | the game's interface size in your view |

An environment variable `LEGENDSVR_<NAME>` overrides the file.

## Comfort

- First person in cutscenes, talks and battles is the default: your view is never turned for you - turn your head to
  look; a scene that moves you far turns your view once, as a cut. `cutscene = screen` / `battle = screen` puts them on a
  virtual screen instead if first person is too much.
- Turning is snap turning (30 degrees a flick of the right stick); the game camera's own turns reach you in 20-degree
  steps. Walking with the left stick is smooth movement - the main nausea source left; take breaks, stop at the first
  sign of discomfort, and start with short sessions.
- Keep the frame rate up: VR at a low frame rate is uncomfortable. Lower `resolution` or SteamVR's resolution, turn the
  game's 60 fps option on if your PC holds it.

## Removing it

Delete `plugins/legendsvr.dll` (Linux: `plugins/liblegendsvr.so`) and `plugins/legendsvr/`; `legendsvr.ini` can go too.
