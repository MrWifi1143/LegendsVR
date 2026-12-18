# LegendsVR changelog

## 0.1.0-alpha (the first release - EXPERIMENTAL, needs headset testing)

Built and checked with a simulated headset (Monado) and made-up controllers; comfort and controller feel are untested in
a real headset.

For LZ&A Recomp Legends: Arceus 1.5.0 and Legends: Z-A 1.4.0 (older versions: fewer features, see INSTALL.md).
Windows x64 (SteamVR, Meta Quest Link, Virtual Desktop, WMR - any OpenXR runtime), Linux x64 (SteamVR, Monado, WiVRn,
ALVR), Linux arm64 (experimental: a self-built native recomp on a Steam Frame).

- **First person, head-tracked, both eyes every frame** (the recomp draws each frame a second time for the right eye),
  eye-shaped rendering at your headset's resolution, the game's interface brought in where you can read it.
- **Comfort first:** snap turning; the game camera's own turns reach you in steps; cutscenes, talks and battles in first
  person without turning your view for you (a talk's turns held, a big move as one cut); the head pose 1:1.
- **Your body:** your hands where your controllers are (default), or the whole body with arm IK, standing legs, leaning,
  crouching for real; fingers from hand tracking (Index, Steam Frame) or from the grip / trigger / touch; your height
  and arm span matched to the character's (in-headset menu: hold the menu button a second).
- **Touch:** hands and arms stop at people, Pokémon and the world; petting (the Pokémon's glad motion and cry), a punch
  makes them flinch, shoving by weight, picking up small Pokémon in one hand and medium ones with both, climbing rocks,
  walls and ledges hand over hand with a mantle at the top, nothing ever comes into your face.
- **The Poké Ball belt:** your party's balls on your character's hips (on the outfit you wear), taken by hand, thrown by
  letting go; an empty ball over your shoulder to catch; recall by pointing. Arceus: the game's own balls; Z-A: drawn
  into the game's picture against its depth (needs Z-A 1.4.0).
- **Mega Evolution by touch (Z-A):** tap the Mega Ring on your left wrist.
- **Cinema mode** for menus and loading screens; the desktop window keeps a normal picture.
- The OpenXR loader is opened at run time: without VR software (or a headset) the game runs flat with a clear log line.
