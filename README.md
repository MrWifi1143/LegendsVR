# LegendsVR

A VR mod for the Pokémon Legends recomps (Legends: Arceus and Legends: Z-A), built as a runtime plugin: a shared
library the recomp loads at startup through a small interface (`include/plugin.h`). It uses OpenXR, so any OpenXR
runtime works (SteamVR, Monado, WiVRn...). Nothing in the game files changes, and no game files or game code are in
this repository.

Written for LZ&A Recomp (the static recompilations of both games, built on
[Let's Go Recomp](https://github.com/raulzrrs/letsgo-recomp) and [LAS Recomp](https://github.com/peiikai/LASRecomp)),
whose runtime implements the interface; another recomp can implement it too - see *Using it with another recomp*.

> **EXPERIMENTAL - needs headset testing.** 0.1.0-alpha is the first release: almost everything in it was built and checked
> with a simulated headset (Monado) and made-up controllers; comfort and controller feel are untested in a real headset.

**Version 0.1.0-alpha** (the first release - CHANGELOG.md). **Installing it: [docs/INSTALL.md](docs/INSTALL.md)**
(Windows, Linux, Steam Frame; the VR runtimes; what the log says). Needs LZ&A Recomp Legends: Arceus 1.5.0 / Legends:
Z-A 1.4.0 or newer. Before your first session: *Comfort* and *Known issues* below.

## Build and run

```sh
make                      # build/libvrmod.so (Vulkan headers and the OpenXR headers; the loader is opened at run time)
make windows              # build/win/legendsvr.dll (zig: ZIG=<path to zig>; ship Khronos' openxr_loader.dll with it)
make arm64                # build-arm64/libvrmod.so (Linux arm64, zig)
cd <the recomp> && LARECOMP_PLUGINS=<this folder>/build/libvrmod.so ./play.sh
```

Or copy `build/libvrmod.so` into the game folder's `plugins/`. Without an OpenXR loader, runtime or headset the mod stays
out (the log's `[vr]` line says which) and the game runs as usual. `LEGENDSVR=0` turns it off.

## Comfort

The defaults are for comfort: snap turning (30 degrees a flick of the right stick); the game camera's own turns reach
you in 20-degree steps, never as a slide; cutscenes, talks and battles in first person without the game turning your
view (a talk's turns are held - you turn your head; a scene that moves you far turns your view once, as a cut); your
head's pose 1:1. The left stick still walks you smoothly - the strongest nausea trigger left: start with short sessions
and stop at the first sign of discomfort. If first person in scenes is too much: `cutscene = screen`, `battle = screen`
(the game's own camera on a virtual screen). Low frame rates are uncomfortable: lower `resolution` if the log's frame
rate is low.

## Known issues (0.1.0-alpha)

- **Headless-only testing:** almost everything was built and checked with a simulated headset (Monado) and made-up
  controllers; comfort (first person in scenes, snap turn, walking) is untested in a real headset. Controller bindings other than the Steam Frame's, Index's and Touch's are SteamVR's remapping. Grip
  thresholds, the climbing / pickup feel, the height menu's feel are untuned in a real headset.
- Walking with the stick is smooth movement (no teleport, no vignette yet).
- The belt's balls in Legends: Z-A are drawn into the game's picture with Z-A 1.4.0 or newer; older: over the picture
  in the headset only (hidden while your arm is in front).
- The scene's depth for those balls is picked by the recomp from the frame's draws (checked in Lumiose by day and night,
  Hotel Z and its lobby, an Arceus field); a scene where it picks wrong shows the balls through things or hidden - report it with the
  log (`LARECOMP_SCENE_LOG=1`).
- Legs stand on the model's ground under each foot only when standing still; drawn steps don't move the character.
- Recall (Arceus) only knows the Pokémon the belt sent out. Other players (multiplayer) don't see your hands or balls.
- Steam Frame native: no public arm64 game builds yet; the Frame runs hot with VR - keep it at 30 fps.

## What you get

**Legends: Arceus and Legends Z-A, head-tracked, in first person.** The game draws from your headset's view, with
both eyes at the character's head: the head joint as it's drawn, so crouching, riding and swimming move your eyes with
it (its animated bobbing kept out of your eyes). The head, neck, hair and hat are folded away so they don't block the view (looking down you see your shoulders and chest, not the inside of a neck). Both
eyes see the same moment: the game draws the left eye, and the recomp draws that same frame again from the right eye
(plugin interface 6: LZ&A Recomp after 2026-11-04; an older one gets one eye per frame, alternating -
`LEGENDSVR_PAIRS=0` too). Uncapped, both eyes: Legends: Arceus' Jubilife walk 135 times a second (1% lows 98), Legends Z-A's Lumiose
benchmark walk 113 (1% lows 85). Each image is shown with the exact pose and field of view
it was drawn with, so the world stays put while your head moves (the compositor reprojects between frames). The
game's camera gives the direction: the right stick still turns it. Its pitch is dropped so the horizon stays level
and your head does the looking up and down. The field of view is the headset's own. `LEGENDSVR_FIRST_PERSON=0`: the
game's third-person camera instead.

**Your hands.** In first person you see just the player's two hands, where your controllers are and turned as you
hold them; the rest of the body is folded away and the drawn hands stay still (the game's walk and idle animation would
bob them). Only what's drawn changes: the game's own pose, its animation, movement and physics are untouched.
`LEGENDSVR_BODY=arms`: the whole body - the legs and hips as the game animates them while you walk and run with the
stick, the upper body still and upright on them, its chest turned toward where you look, its arms reaching for the
controllers (two-bone IK) with the fingers as above; an arm without a controller keeps the game's swing. Standing still
(on foot, no stick, no event) the legs are yours, not the game's idle (its weight on one leg and hips pushed out
sideways had the straightened upper body looking tilted): the hips level under your head, the feet planted a shoulder
width apart, toes ahead, knees soft, each leg a two-bone IK with the knee over the toes and the foot flat (the ankle
takes the rest). It blends to and from the game's walk in a quarter of a second. `LEGENDSVR_BODY=game`: as the game
animates it.

**Hands that meet people and Pokémon.** Your hands (just the hands, or the arms) stop at the bodies of the people and
Pokémon near you instead of passing through them: reach into a Pokémon and your hand rests on its fur. A hand resting
on a Pokémon's head or back, or stroking it slowly, for a moment pets it: it reacts with a motion of its own (Legends
Z-A: its glad motion; Legends: Arceus: its glad emotion) and the controller buzzes. A touch buzzes lightly too.

**Hands that meet the world.** In first person your hands stop at walls, rocks, the ground - the game's own solid
collision, not people or Pokémon (above), water, grass or triggers. A hand pressed into a wall rests on it and slides
along it; push the controller far through (35 cm past the surface) and the hand lets go and snaps to it, coming back
out once the way from your head is clear - as in Boneworks. A touch buzzes, harder the faster your hand came. Your
forearms and elbows meet the world and bodies too: with a wall beside you the elbow swings away from it instead of into
it, an arm reaching down beside a Pokémon at your feet keeps out of it, and where the arm can't reach your hand without
going through, the hand stops short. Standing still, your character's feet stand on the ground under them - a slope, a curb - not on a flat
floor through it.

**Shoving.** Push a hand (or a forearm) on into a Pokémon or a person and they're pushed - by how far your controller is
behind their surface and how fast it comes, times how easily they move for their weight: a Pikachu goes along with your
hand, a Gardevoir or a person (60 kg) gives a little, a Snorlax or an Aggron barely moves. What they don't give, you do:
lean both hands on a heavy one and you're pushed back off it. A punch keeps its flinch and cry and knocks them back by
the same rule. They're moved through the game's own movers and stay out of walls; nothing starts a battle, and nothing
is shoved during one, an event or a menu.

**Picking Pokémon up.** Squeeze the grip with your hand on a small Pokémon (up to 15 kg - Pikachu, Eevee) and it
comes up in that hand, held by the spot you took it at - its body, its head, an ear: your hand stays on that spot, the
palm on it, the fingers around it, and it turns as your wrist turns; let go and it's set down on the ground. A medium one (up to 70 kg -
Gardevoir, Lucario) takes both hands, one on either side under its arms, and only comes up so far - the lighter, the
higher (half a metre at 15 kg, 17 cm for Gardevoir, a few cm near 60 kg); your hands stay on it where you took it, it
turns with the line between them (tipped a little as you tip your hands), and while it's up it does its happy motion
and cries now and then. It has weight: a light one follows your hands at once, a heavy one lags behind and sags a
little - your drawn hands lag with it, never off it - it's held where your arms reach and never in your chest, and
what you hold doesn't pass through the world. Let go while swinging and you toss it a short way (gently: its speed capped); it lands on the ground where
it comes down and goes about its business. Heavier ones and people don't budge: a buzz, a Pokémon's cry.
Never your ride while riding; a menu, a cutscene or talk, a battle or leaving first person sets it down at
once - and while a Legends Z-A battle is on (yours: in the field, no screen of its own), no Pokémon is picked up,
petted or punched. The grip stays the game's L / R (Arceus' throw wheel...) except while it takes hold of a Pokémon or
holds one.

**Climbing.** Squeeze the grip with a hand resting on the world - a rock, a wall, a fence, a ledge - and that hand holds
on where it is; now moving the controller moves *you* the other way, as in Boneworks or Blade & Sorcery: pull down and
you go up, pull back and you go toward it, push and you go away along it. Both hands together share the pull; hand over
hand you go along a railing or up a rock, the other hand taking hold in the air. With your eyes over a ledge's top (a
surface facing up) and that hand pushing down on it, you mantle - up over its edge and on over onto it (if the game
has ground there with room to stand), and you're standing on it. Hold still and you hang; let go of everything and the
game has you back - its gravity, its fall, its landing. Your view moves exactly as your hands say: the hand you hold with
stays where it took hold (the arms reach it), the player's own collision keeps you out of the world, and a buzz says a
hand took hold. Only on foot - not riding (Arceus' rides, Sneasler's wall climb and Braviary's glide included), not in
a menu, a cutscene, a talk or a battle, not out of first person; the first hand only with the ground under your feet
(not falling, not on one of the game's own climbs). A Pokémon or a person under your hand is picking up's, not climbing's.
While a hand holds on the grip isn't the game's L / R and the left stick doesn't walk; any of the above, or the game
moving you itself (a knockback, a warp), lets go at once. Nothing is saved but your place, as the game saves it.

**Close enough to touch (Legends Z-A).** The game keeps you a body's width from a Pokémon - a metre from Gardevoir,
nearly two from Charizard: out of arm's reach. In first person you walk right up to it and stop at its body (its own
shape, a hand's breadth off), close enough to pet it; outside first person the game's distance as before.

**Your height, matched.** The character is shorter (or taller) than you: your head's and hands' movement is scaled
by its eye height over yours, so your reach is its reach - its arms neither stretch for a tall player's hands nor bunch
up for a short one's - and since the world, your hands and your eyes' distance apart all scale alike, your hands still
look exactly where they are. Your height comes from the floor (or `height = 180` in cm, or the height menu), and the
Poké Ball belt sits at your hips by it. Standing straight, your eyes are at the character's: your head's height over the
floor against your eye height (seated: where your head was at the start). Your arms' reach is matched too: the
character's arm is straight where yours is straight, from your arm span (the height menu measures it; until then from
your height), so its hand meets your controller instead of stopping short of it. With `body = arms` the body also follows
your head: lean (your head moved and tipped the same way) and the torso leans over the planted feet, the hips going the
other way a little; crouch and the knees and hips bend to match (a slight dip to a full squat - the heels lift in a deep
one - the torso tipping forward as the hips go back); look down at your feet and you see them. Walk around your room,
lean far or turn your body past 45 degrees and the feet step - one at a time, a short arc - to stay under you (drawn
only: the character the game moves stays put). Seated: no crouch.

**Crouch for real.** Crouch and your character crouches too (Legends: Arceus' sneak - B pressed for you; Legends Z-A's
crouch - its "Crouch/rise", the left stick click, pressed for you; the left stick at rest); stand up and it stands. A
crouch you made with the button stays. `crouch = 0`: off; seated: off.

**The height menu.** Hold the menu button (+) for a second - a short press still goes to the game; the Valve Index has
no menu button: hold both stick buttons - and a panel opens in front of you (both games; on the cinema screen when
there's no first-person view). Point at it with a controller's laser and pull the trigger; the sticks work it too (up /
down a row, left / right changes it). While it's open the controllers are the menu's: the game gets nothing.

| Row | What it does |
|---|---|
| Calibrate | Stand straight, arms out to the sides, pull a trigger: your height (your eyes over the floor) and your arm span (controller to controller) in one go. The arm reach is then the one that has the character's arm straight where yours is |
| Height | -/+ a centimetre (held: repeats), Auto: measured from the floor |
| Floor | -/+ a centimetre when the headset's floor is off; Touch floor: put a controller on the floor and pull its trigger |
| Arm reach | your hands' reach x this, -/+ 0.01; Auto: from your arm span (calibrated), else your height |
| Posture | Standing, or Seated: your height isn't measured (set it, or Calibrate takes it from your arm span), the view starts where your head is, crouching is off |
| View | Recenter: where you face becomes ahead, your head the character's (the mod's own - OpenXR has no recenter an application can ask for; SteamVR's Reset View is followed too). Reset all: the defaults, the calibration forgotten |
| Done | closes it (so do the held menu button and B) |

Changes apply at once - you see the body follow - and are written into `legendsvr.ini` (`height`, `floor_offset`,
`seated`, `arm_span`, `arm_scale`: their lines changed in place, your other lines and comments kept). A setting an
environment variable sets wins and shows as locked.

**The interface where you can read it.** The game's interface (the dialogue, the ball counter, the hints) is pulled in
from the lenses' rim toward the middle of your view: `hud_scale` (0.6) of the eye's width.

**What the game draws follows your view** (Arceus): it decides what to draw from its camera's direction; in first person
that's set to where you look, so nobody vanishes when you turn your head to them or a cutscene's camera looks away.

**Your fingers.** With a Valve Index or a Steam Frame (SteamVR's hand tracking, `XR_EXT_hand_tracking`, from their
finger sensing) every finger joint bends as yours does, held as around the controller. With other controllers (Quest /
Touch, Vive...) from what they sense: the grip closes the middle, ring and little fingers, the trigger the index (resting
on it bends it a little), and the thumb goes down while it touches the stick, a button or the thumbrest. Each game's
fingers are found by the skeleton's shape (no table of joints to keep). The poses come from measurements of SteamVR's own reference hand (its relaxed, gripping, trigger and
thumb-on-a-button poses): no hand is ever stiff and flat. Tracked fingers go through a One Euro filter (no shimmer,
no lag on quick moves), and a tracked hand sits at your real wrist, so it shows without a controller too.

**Fingers that grip what they hold.** A hand holding a Pokémon, or holding on to the world (a ledge, a rail, a rock -
climbing), closes finger by finger: each joint, knuckle first, turns in until its part of the finger touches the
surface and stops there, so the fingers end on it and around it as far as it lets them - round an ear, over a ledge's
edge, along a body; the thumb the same way, across the palm. A hand resting on a body (petting, pushing) or on the world
lies along it: its palm laid on the surface, each joint bending in to meet it (a curved head: the fingers follow it) or
lifting out of it. The surface: the bodies' shapes near the hand as drawn, or the world's surface under the hand - a few
thin rays once when it comes to rest (none while it stays). Free hands keep your fingers as above. About 15-60 us a hand.

**The belt on your body.** The party's balls ride on your character's hips as it's drawn - walking, crouching,
leaning, turning - on the outfit you are wearing: the worn trousers, skirt, top or coat (the save's dress-up as the game
keeps it, so a change of clothes counts). At its belt when it has one - a sash, an obi, a belt (a part named so, or one
that rings the body in a narrow band) - else at the hips; on its surface there, its meshes' vertices taken direction by
direction (the 85th percentile of their distance: the cloth, not a pocket flap), a ball's radius and a centimetre off it.
So the balls hang on a sash rather than below it, rest on a coat rather than inside it, and on slim clothes rather than
out in the air. Until the outfit's
meshes are read (a few frames), or with none readable, the band goes by the hip joints' width as before. From your
dominant side across the front; you reach for them where you see them (your hand as drawn), and looking down you see
them on your waist. (In Legends: Arceus the game's own balls are put there.)

**Nothing comes into your face.** A small sphere just ahead of your eyes (9 cm, 4 cm ahead) is kept off every body's
mesh - its face, its eyes, a crest, not just its rough shape - so you can get nose to nose with anyone and the picture
never cuts into them. They give way as a person would: the head and neck turn a little (a trunk, neck and head 17
degrees in all), then they step back through their own movement, at a walk; you are never moved. A Pokémon you hold is
turned in your hands so its head goes beside yours, and only moved off your hands if that can't clear it. Every part of
you - head, chest, arms, the hands as you hold them - meets every part of them the same way: their joints give and spring
back; an arm of theirs against you swings down and out of the way. Ears and antennae fold back from the root under your
palm (pinned back already as a petting hand comes down) and spring back up with a little wobble, like cartilage.

**Cutscenes, talks and battles: first person** - you're there, from your character's eyes, as the game moves it
(`cutscene = follow`, `battle = follow`, the defaults). Your eyes stay in your character's body (found once, then kept
for good - the cutscene camera looks at whoever acts, never where you are) and face the way you faced when it began:
the cutscene camera's cuts and pans don't turn you, nor does your character turning toward who's talking - your head
does the looking. Only a scene that turns your character far away (over `event_turn`, 60 degrees, for a second) turns
your view, once, as a cut. In battle the game's letterbox stays hidden (made for a 16:9
picture, in the headset it crossed the middle of your view); your Pokémon's panel and the menus stay. `cutscene = screen` /
`battle = screen`: the game's own camera on a virtual screen instead (16:9 while it's up) - the signs are an event
script running (never in free roam) and the battle updater (only while a battle runs).

**Mega Evolution by touch (Legends Z-A).** In a battle, with your partner out and the Mega gauge full (the ring at the
bottom right of the battle interface lit, the right stick's click shown), tap the Mega Ring on your left wrist with your
right index fingertip: the game gets its own Mega input - a click of the right stick - and your partner Mega Evolves, as
if you had pressed it. Both hands buzz; a light buzz in the left hand says Mega is ready. The tap counts when the
fingertip comes onto the ring (within 3 cm of the band) from at least 6 cm off it, moving toward it at a hand's pace -
not a hand resting there or swinging past, not a closed hand or one holding a ball - once per Mega moment, and only in a
battle (yours, or your partner fighting beside you). The real right stick still works as before; the height menu's
both-sticks hold never sees the tap's click. The ring itself (the game's bangle prop) is drawn on your wrist as your
hand holds it, not where the game's animation had the hand. `LEGENDSVR_MEGA=0`: off.

**Everything else (and loading screens): cinema mode.** The game's picture on a big screen in front of you.

## Settings

`legendsvr.ini` in the game folder (written on the first start with every setting below, commented out at its default):
`body = arms`, `snap_deg = 45`... - the names without `LEGENDSVR_`, any case. An environment variable of the same name
(`LEGENDSVR_BODY=arms`) wins over the file.

| Variable | Default | Meaning |
|---|---|---|
| `LEGENDSVR_CAMERA` | 1 | 0: cinema mode only, even in Legends: Arceus |
| `LEGENDSVR_STEREO` | 1 | 0: mono, one view for both eyes (smoother at 30 fps, no depth) |
| `LEGENDSVR_KEEP_PITCH` | 0 | 1: keep the game camera's pitch (your head adds to it) |
| `LEGENDSVR_WORLD_SCALE` | 1 | game units per meter of head movement |
| `LEGENDSVR_HEIGHT` | auto | your height (cm), for matching it to the character's (the height menu sets it). Auto: your eye height measured over the floor (SteamVR's play area) - the highest you've stood, from 3 s of standing on, again after a Reset View; seated: from your arm span |
| `LEGENDSVR_FLOOR_OFFSET` | 0 | cm the headset's floor is off (+: the real floor is higher than it says) - the height menu's Floor row |
| `LEGENDSVR_SEATED` | 0 | 1: you play seated - your height isn't measured, the view starts where your head is (not from the floor), no crouching |
| `LEGENDSVR_ARM_SPAN` | 0 | your arm span, cm from controller to controller with your arms out to the sides (the height menu's Calibrate measures it; 0: 0.92 of your height) |
| `LEGENDSVR_MATCH_HEIGHT` | 1 | 0: your movement 1:1 in meters whatever your height and the character's (1: scaled by the character's eye height over yours - its arms reach exactly as far as yours) |
| `LEGENDSVR_BODY_FOLLOW` | 1 | `body = arms`: 0 keeps the body where the game has it when you lean, crouch or step (1: it follows your head - the torso leans as your head tips, the hips go where your head is, the feet stay planted and step; drawn only) |
| `LEGENDSVR_PREDICT_MS` | measured | how far ahead the head pose is predicted (default: the measured delay from a camera update to its image - frames between them x the frame time) |
| `LEGENDSVR_SCREEN_M` / `LEGENDSVR_DISTANCE_M` | 3.2 / 2.2 | cinema screen width and distance, meters |
| `LEGENDSVR_FIRST_PERSON` | 1 | 0: the game's third-person camera (head-tracked around it) |
| `LEGENDSVR_EYE_UP` / `LEGENDSVR_EYE_FORWARD` | 0.08 / 0.10 | the eyes above / in front of the head joint, meters |
| `LEGENDSVR_HEAD_SETTLE` | 0.5 | seconds the eyes take to follow the character's head (a running stride's bob stays out: 12 cm of it reached the eyes before, 2.4 cm now; 0: at once) |
| `LEGENDSVR_EYE_HEIGHT` / `LEGENDSVR_FACE_OFFSET` | 1.45 / 0.12 | before the head is known: eyes this high above the feet, this far ahead |
| `LEGENDSVR_NEAR` | 0.03 | the near plane in first person, meters (both games; Z-A's own 0.10 cut the sleeves open near the eyes) |
| `LEGENDSVR_BODY` | hands | first person: `hands` (just them, at the controllers), `arms` (the body, arms reaching for the controllers), `game` |
| `LEGENDSVR_FINGERS` | tracking | `controller`: from the grip / trigger / touch even with hand tracking; `off`: the hands open |
| `LEGENDSVR_STILL_UPPER` | 1 | arms: 0 keeps the game's animation on the upper body (the run's lean and twist) |
| `LEGENDSVR_IK` | 1 | 0: the arms as the game animates them |
| `LEGENDSVR_HIDE_HEAD` | 1 | 0: keep the character's head and neck in first person |
| `LEGENDSVR_BODY_TURN` | 70 | degrees the chest may turn toward your view (0: never) |
| `LEGENDSVR_ARM_SCALE` | auto | your hands' distance from your head x this. Auto (0 too): the character's arm straight where yours is straight - your T-pose from your arm span, mapped as the IK maps your hands, the reach that puts the character's wrist an arm's length from its shoulder there; 1: your hands' real reach (the character's hand stops short of it: its arms are shorter for its size) |
| `LEGENDSVR_RESOLUTION` | 1 | the render height x this of the headset's recommended eye height (0: the game's own setting) |
| `LEGENDSVR_HUD_DEPTH` | 2 | meters away the game's interface (ball count, prompts) appears (0: at infinity, as drawn) |
| `LEGENDSVR_EYE_SHAPED` | 1 | 0: the game's image 16:9 (the desktop window normal; about half of it drawn for nothing) |
| `LEGENDSVR_WRIST_OFFSET` | 0.07 | meters from where the controller is held back to the wrist |
| `LEGENDSVR_PALM_OFFSET` | 0.025 | meters from the handle's middle (the grip pose) to the hand, toward its back |
| `LEGENDSVR_PAIRS` | 1 | 0: one eye per frame, alternating (as with a recomp before plugin interface 6) |
| `LEGENDSVR_BELT` | 1 | 0: no Poké Ball belt |
| `LEGENDSVR_SCENE_DRAW` | 1 | 0: the belt's balls over the picture even where the recomp offers drawing them into the scene |
| `LEGENDSVR_AIM_ASSIST` | 10 | belt, drawn balls / `throw_on = swing` only: a throw within this many degrees of the game's aim (its ZL lock on a Pokémon) takes the game's direction (0: never) |
| `LEGENDSVR_THROW_GAIN` | 2.5 | a let-go ball's velocity x this (a firm throw, ~8 m/s, lands near the game's own speed) |
| `LEGENDSVR_HUD_SCALE` | 0.6 | the game's interface in first person, x the eye's width (1: edge to edge) |
| `LEGENDSVR_CROUCH` | 1 | 0: your crouching doesn't crouch your character (the drawn legs still bend with you) |
| `LEGENDSVR_WAIT_GPU` | on with SteamVR | 1: an eye's image goes to the compositor once drawn (SteamVR 2.19.1 reads it unfinished: a Steam Frame's sharp gaze region showed an old image) |
| `LEGENDSVR_CULL_FIX` | 1 | 0: the game decides what to draw from its own camera (characters vanish when you look away from where it faces) |
| `LEGENDSVR_TURN` | snap | `smooth`: the right stick turns the view as on a gamepad. Snap: a flick of it turns at once |
| `LEGENDSVR_SNAP_DEG` | 30 | degrees a snap turn turns |
| `LEGENDSVR_CUTSCENE` | follow | cutscenes and talks in first person, from your character's eyes (`screen`: on the virtual screen, the game's own camera) |
| `LEGENDSVR_BATTLE` | follow | battles in first person (`screen`: the game's battle camera on the virtual screen) |
| `LEGENDSVR_EVENT_TURN` | 60 | first person in a cutscene or talk: the view's heading is held where it was when it began, unless your character turns more than this many degrees away for a second (then once, as a cut). 0: it follows the character's body as it turns |
| `LEGENDSVR_MEGA` | 1 | 0: no Mega Evolution by touch (Z-A) |
| `LEGENDSVR_DEPTH_LAYER` | 1 | 0: the scene's depth isn't handed to the VR runtime. With it (`XR_KHR_composition_layer_depth`, where the runtime offers it; the scene's depth from the recomp's scene drawing - Arceus 1.5.0 / Z-A 1.4.0 with the VR hooks) a runtime that reprojects by depth fills the frames between the game's with near and far things moving apart as your head moves, instead of the whole picture as one sheet |
| `LEGENDSVR_OPENXR_LOADER` | - | a file: that OpenXR loader first (default: `plugins/legendsvr/openxr_loader.dll` on Windows, the system's `libopenxr_loader.so.1` on Linux, then SteamVR's) |
| `LEGENDSVR_YAW_STEP` | 20 | snap turning: the game camera's own turns (a cutscene's pan, a gamepad's stick) reach your view in steps of this many degrees, never as a slide (0: as they come) |

**The Poké Ball belt (prototype).** In Legends: Arceus:
- **Your team on your belt:** a ball for each Pokémon in your party around your waist, from your dominant side (party 1)
  across the front (34° apart), each the game's own model of the ball its Pokémon was caught in, with a streak of paint in
  that Pokémon's color (the color its icon shows most; `belt_marks = icon` for the icon instead, `both`, `none`); the
  one your hand can take glows. Squeeze the grip near one and throw it: that Pokémon is sent out.
- **It stays in your hand until you let go.** Open your hand moving and the ball leaves it with your hand's velocity
  (x `throw_gain`, 2.5) and flies by physics - gravity, a bounce, rolling to a stop; open it still and it drops at your feet
  (gone 8 s after it stops). A throw also throws the game's own ball, for the catch or the send-out: it takes over from
  yours where yours has got to, as fast, about 0.2 s later - one ball the whole way. `throw_on = swing`: the old trigger
  (a fast swing throws). A ball you dropped can be picked up again: squeeze the grip with your hand on it.
- **In your character's fingers:** a ball you hold sits in the drawn hand's attach joint - the joint under each hand
  where the game itself puts what the character holds (`attach_on` in Arceus, `attach` in Z-A; the balls' models are
  centered on it) - its fingers closed around it. Where the arm can't reach your hand (`body = arms`), the ball stays
  in the hand it's drawn in rather than out at the controller, and a throw or a drop starts it from there.
- **Calling it back:** grab its ball again, point it ahead, hold the trigger and flick your wrist back.
- **An empty ball over your shoulder:** reach over your dominant hand's shoulder and squeeze; while you hold it, flick that
  hand's stick sideways for the next / last kind of ball (the stick doesn't snap turn then; the ball in your hand takes
  that kind's colors). Throw it to catch.
- Buzzes as you take, cycle, throw and recall.

**Real balls (Arceus, the default):** the belt's party balls and the ball in your hand are the game's own Poké Balls -
real objects in the world, lit and shadowed like everything else, each the kind its Pokémon was caught in (no items are
used). `belt_balls = drawn`: drawn over the image instead (no throwing physics then). (A real ball is drawn 8.3 cm off its
physics body along x, y and z - the ball object's +0x620; the balls are placed by where they're drawn, since 2026-11-19:
before, the belt's balls and the one in hand showed 14 cm up and aside of their places.)

The ball starts at your hand (`LEGENDSVR_HAND_START=0`: from the
game's hand). In Legends Z-A the same belt: your party's balls (their Pokémon picked on the party bar), the empty ball
over your shoulder is the aim's picker - its stick flick steps through your balls and the one in your hand is the one
picked. Throw where the game lets you (not in Jubilife Village). `dominant_hand = left` for left-handed.
`LEGENDSVR_BELT=0`: off.

**Snap turning.** A flick of the right controller's stick across turns your view 30° at once (both games): the world never slides past you, which is what makes smooth turning sickening. It turns the
game's own camera, so walking follows. Your gamepad's stick still turns it smoothly. Needs a recomp whose plugin hooks
chain (LZ&A Recomp after 2026-11-04): an older one runs its own mouse-look hook there instead. When the game turns the camera itself (a cutscene's pan, a gamepad's stick), your view follows in steps
(`LEGENDSVR_YAW_STEP`, 20°) rather than sliding, and catches up with the rest once it stops.

**The controllers are the game's controller** (recomp plugin interface 2), by position as a gamepad maps:

| Steam Frame | Oculus Touch | Valve Index | Switch |
|---|---|---|---|
| right b / a / y / x | a / b / y / x | right a / b, left b / a | A / B / X / Y |
| bumpers | grips | grips | L / R |
| triggers | triggers | triggers | ZL / ZR |
| sticks (click) | sticks (click) | sticks (click) | sticks (L / R stick buttons) |
| menu / view | left menu / - | - | + / - (+ held a second: the height menu) |
| left d-pad | - | - | d-pad |

Other controllers get SteamVR's remapping of one of these. Your gamepad and keyboard still work alongside. The height
menu: + held a second (Valve Index: both stick buttons held a second); while it's open the controllers drive it only.

**Sharp in the headset.** The game renders as many lines as the headset recommends for an eye (SteamVR's resolution
slider changes that; `LEGENDSVR_RESOLUTION` scales it, 0: the game's Internal resolution setting instead), in the eye's
own near-square shape (plugin interface 7) - the headset uses all of it. At the Steam Frame's 3052 lines with both eyes
drawn that's twice the frame rate of a 16:9 image (Legends: Arceus, Jubilife: 68.6 vs 34.8 a second on an RTX 4090 -
the GPU is what limits VR there: lower SteamVR's resolution for 90). The desktop window shows the eye's image fitted
(narrower than 16:9, the HUD squeezed); `LEGENDSVR_EYE_SHAPED=0`: 16:9 again.

**The desktop window stays normal.** The game draws its usual 16:9 image, undistorted, with the eye's full height and
a wider view across (a headset's eye is nearly square); the headset is given just the part its eye sees (about the
middle half at 16:9: 1336 x 1440 of a 2560 x 1440 image). The HUD's corners fall outside that part.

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
- **The body.** Both games pose a character in one function (Legends: Arceus `0x7002a6ba60`, Z-A `0x700188e920`,
  the skeleton as `x0`), which ends by having its skinning write the bone palette the vertex shaders read through
  `0x70029c983c` / `0x7000e79680` (inverse binds, bone matrices, palette slots, count). `src/body.c` hooks both:
  for the player's skeleton (the one built as the player's is - its bones and parents hashed - at the player's body's
  place, or up to 3 m from it outside events: riding, Arceus' body's place is the mount's and the rider sits 1.3 m over
  it - then "mounted": the arms posed, the legs left in the game's riding pose, no stepping; a new one, an outfit changed,
  taken from a skeleton of a person's size right at that place once the known one hasn't been posed for 10 presents, any
  within half a metre after 2 s; never a skeleton under 100 bones - a mount; each taken logged) it hands the palette
  maker a posed copy
  of the bones instead of the game's. The skeleton holds the bones' parents and its world matrix (the one drawn: the
  body object's turns later than what's seen). The joints it needs (neck, head, the arm chains) are palette slots,
  the same for every human of a game. Z-A's clothes copy the body's bones rather than hang from them: bones that
  stood exactly where a moved one stood move with it. Found with the recomp's `LARECOMP_HWWATCH` on a palette entry.
- **The legs.** Their joints are palette slots past the arms' (Legends: Arceus' waist 1, thighs 64 / 69, knees 65 / 70,
  feet 66 / 71, toes 67 / 72; Z-A's waist 0, then 63 / 69, 64 / 70, 65 / 71, 66 / 72 - `LEGENDSVR_SKEL_LOG=1` lists
  every body slot with its bind place). Standing still the waist is put level at the standing height (the knees
  soft, 12°), the spine and hips' joints straight on it, the body moved so the head is where yours is; each leg's thigh
  turns to its new direction and its hinge's new axis (the bind's thigh x the bind's forward, +z - the knee only bends
  ahead), the shin folds on the same axis (145° at most), the foot and toe flat as in the bind pose, turned the feet's
  way. A heel lifts (about the ball of the foot, up to 50°) where the ankle would bend past 30° or the knee past its
  limit. The feet are planted in the world where the game's feet were as it stopped (nothing slides); settling steps
  (after stopping, while crouching, and whenever 0.4 s pass without a step) put any foot 3 cm or 10° off its place
  mirrored about the hips (a shoulder width, both as far ahead, toes the hips' way) there - one foot further out or
  ahead bends one knee more and the body looks tilted; when the balance (the hips, and some of the head: 0.7 / 0.3) drifts
  0.28 leg lengths from between them or the hips turn 40° from them, the foot farther from its place steps there
  (0.25 s, an arc 0.12 leg lengths high), then the other if it's still needed. The hips face your body's way: your
  head's ahead and, twice that, your hands' middle when it's ahead of the hips; they follow it past 20°. A lean is your
  head moved and tipped the same way: the torso leans up to as far as the head tips (35° at most), a third of it in the
  pelvis; tipped without moving (looking down) a little; crouching tips it forward up to 25°. Moving (the model's place,
  or the left stick) hands the legs back to the game's animation over 0.25 s, the planted feet carried along: the
  game's ankle, foot and knee side are the IK's targets, blended with the stance's.
- **The arms.** The elbow is a hinge that bends the way an elbow does: the upper arm turns to both its new direction
  and its hinge's new axis (the bind pose's upper arm x the bind's forward - found from the thumbs, the model faces
  +z - carried by the bone), so the forearm only folds ahead of it, at most 145°. Where the elbow goes about the
  shoulder-wrist line is chosen each frame from candidates: the one that keeps the hand's twist on the forearm, the
  wrist's bend and the upper arm's roll in a human's range, the elbow down, out and a little back, the elbow and
  forearm out of the chest, the upper arm no more than 50° behind the chest or across it, and near the last frame's.
  What's still out of range comes off the hand (its twist to ±90°, its bend 70° toward the palm, 60° back, 20° toward
  the thumb, 30° away); the twist joints share the twist (the wrist's all of it, the forearm's half). A hand inside
  the chest is put on its surface. Bones are only turned, never stretched (the IK pose sweep checks it: below).
  Reaching past the arm's length, the shoulder comes along as a shoulder blade slides: the joint above the upper arm
  (the collarbone's) turns toward the target - forward up to 25°, up 30°, back 10°, down 6° - just far enough to have
  the arm at full length, easing in from 0.988 of it (an arm held straight ahead reaches the controller again with the
  eyes 10 cm ahead of the head joint; poses in reach are as they were). The helper joints the games pose from the arm
  each frame follow the game's own rules: the upper arm's roll joint (it skins the sleeve's top) takes none of the upper
  arm's twist in Z-A, 0.4 of it in Arceus, the elbow's helper half the elbow's bend.
- **Other bodies.** Every skinned skeleton goes through the same palette maker: the ones that aren't the player's go to
  `src/collide.c` (bones, parents, inverse binds, palette slots, world matrix). The skeleton update's caller has the
  game object: Z-A's scene node (`x21` - 0x190 when called from `0x7001903ae8`: its name, and a Pokémon's component
  `0x7003d2a0b0` with its species at +0x110), Arceus' model owner (`[sp + 8]`, from `0x70029abfec`). Arceus' species
  comes from the Pokémon's own scene object at the same place (found by its animation component, below): its
  character component (`0x700413d130`) holds its PokemonParam at +0x730, whose `GetMonsNo` / `GetFormNo`
  (`0x7002b5be48` / `0x7002b5be50`) are called once per Pokémon on a game thread. Those within reach get a shape each
  time they're posed: Pokémon a capsule per joint fitted once to their own mesh (species, then romfs.c's catalog, then
  the `.trmdl`, `.trmsh` and `.trmbf` - Arceus' out of the Pokémon's `bin/archive/pokemon/<pm>.gfpak`, through the
  game's own Oodle; each joint's vertices: main axis, ends at the 10th and 90th percentiles, radius their median
  distance - 1.1 cm from Lucario's vertices on average, in both games); other creatures a
  capsule per bone segment, its radius guessed from the bones (3.6 cm median off over 65 of Z-A's meshes); people of
  the player's rig a torso, head and limbs from its slots. The hand's wrist, middle and fingers are spheres: any of
  them inside a shape moves the wrist (the IK's target) out to the surface. Arceus' ride Pokémon while you ride it is left
  out (mounted, the creature at the player's body's own place - or the player's attach component, vtable `0x70040ec370`,
  holding a weak reference to its model owner, `+0x58` / `+0x60`), and so are props of a few bones; anything else is kept
  however close it stands.
- **Petting.** A hand on a Pokémon's upper side (the surface's normal at least 20 degrees above level), not pressed 25 cm in, slower than 0.8 m/s
  across it, for 0.6 s: Z-A sets `once_action_int` 7 and `once_action_trigger` on the node's animation blackboard (its
  setters `0x700010aad4` / `0x700010ba8c`; once-action 7 is `00550_glad01` in the motion sets); Arceus sets
  `one_emotion_int` 1, `loop_emotion_bool` and `one_emotion_trigger` on the Pokémon's animation component (setters
  `0x7001951334` / `0x700195bd74` / `0x700194f4d4`), the bool off again the next frame. Arceus' animation component
  isn't reachable from the skeleton: they're page-aligned objects of vtable `0x7004147c18`, found by a thread of
  their own (the guest heap's resident pages, ~20 ms, off the game's frames) and matched to the petted body by their
  owner's place (`[[component + 0x1a8] + 0x18] - 0x50`, +0xa0). Both from the camera update (a game thread). Once per
  3 s per Pokémon. And the Pokémon's own cry (below, Z-A `GLAD1`, Arceus type 0).
- **Punching.** A hand whose touch begins at more than 2 m/s into the surface (its wrist's speed relative to where the
  player stands - your walking doesn't count; the touch's first 70 ms, the normal of each frame) punches: a hard buzz,
  the body's own reaction, a Pokémon's cry - and nothing else (no damage, no battle, no aggression, no friendship
  change). Z-A Pokémon and townspeople: `damage_int` 1 + `damage_trigger` on their blackboard (the Pokémon's motion
  set's `00500_damage01`; a townsperson's net has the same parameters - one without them gets `move_to_bump`, the
  stumble when walked into, for 0.6 s). Arceus Pokémon: `damage01_bool` + `damage01_trigger`, the bool off 0.5 s
  later. Arceus people: `add_one_action_int` 2 + `add_one_action_trigger` (the upper-body head shake every person's
  set has, `07002_no01`) on their animation component (`0x7004146210`, found by the same page scan). Once a second per
  body; a punched body (and the punching hand) isn't petted for 1.5 s; a slow touch or a hand resting never punches.
- **The world.** The hands meet the game's own collision (`src/world.c`), asked from the scene camera's update once a
  frame. Arceus: `FieldPhysics` (the field singleton `+0x230`) - its sphere cast `0x7002af6354` (the field scripts'
  `CastSphereToLayerMask`) with the ground layers `0x2e000`. Z-A: the physics manager's ray `0x700003a5ac` (manager
  `[0x700610a190]`), layers Ground, FieldGimmick, ClimbableWall (1, 6, 26); a sphere of 2 cm and more is the game's own
  sphere cast `0x70000c8110` (what its character controllers use: it builds an hknp sphere and casts it through
  `hknpWorld::castShape`, results of 0x40 bytes - point, normal, fraction at `+0x20`), a thinner one its middle's ray. Both
  take the lock the world's step holds; the steps (Arceus `0x7002af25b4`, Z-A `0x70011ca7e0`) are hooked and nothing is
  asked while one runs. Each hand: a 3.5 cm sphere at the grip and a 1.5 cm one at the fingertips, swept from where the
  hand was drawn to where the controller is (the rest of the move slid along the surface met, up to three); a free hand
  checks once for anything within 6 cm of its whole way and then asks nothing more until it moves that far. The drawn
  grip is placed through the arms' scale, as body.c reaches for it. The standing legs' feet: the ground under each spot a
  foot plants or steps on, asked once (a thin ray 0.6 m over to 0.6 m under it), its height against the ground under
  the character's root and its slope (30 degrees at most) - the hips lower so the lower foot still reaches; both feet within
  1.5 cm of the model's ground on under 4 degrees: nothing changed (a paving's unevenness isn't followed).
- **Climbing.** `src/climb.c`: a squeeze (as picking up's: past 0.6) while world.c has that hand resting on a surface
  anchors it - drawn there from then on (world.c asks nothing for it), the controller's place at that moment kept as its
  target. Each camera update the move wanted is the anchored controllers' whole miss of their targets plus their last
  frame's motion again (the step comes a frame after the frame is set up), at most 3 m/s; camera.c's body hook (the
  player's character proxy, Arceus hkpCharacterProxy vtable 0x7004187048 / Z-A hknpCharacterProxy 0x7003be6218, just
  before the game integrates it) runs the step itself with the proxy's velocity (+0xc0) set to that move over the step's
  dt (its info's +0x8) - the game's own integration and collision move the player. After the step the velocity is left
  up by the gravity the game adds before its next look (Arceus: a fixed 9.8 / 30, measured as it happens), so the game
  never sees a fall - Arceus otherwise lands a falling player on ground near under it at once. Arceus still snaps the
  player down (as the feet pass ~0.35 m over the ground under them) or up (onto a sloped rock beside them) between steps:
  set as a position in the game's proxy job just before the step, undone there (up to 0.7 m, 0.3 m across) while lifted.
  From the ground the climb stands until a pull lifts it 7 cm clear (the game's snap would put a smaller lift back down -
  a bounce), keeping the game's own hold on the ground under the pull meanwhile. While climbing the eyes stay where they
  are on the body and the controllers' places are reckoned from them (the game's fall and landing poses move its head on
  its feet by 10-15 cm); body.c's standing stance is off (the legs hang as the game animates them). A mantle: an anchored
  surface facing up 41 degrees or more, the eyes 5 cm over it and the hand 4 cm under its target; the ground 0.3 m (then
  0.18, 0.45) past the edge, at most 0.3 m over it, with room for a body from 0.5 to 1.5 m over it - risen to 5 cm over
  the edge, then over at 1.4 m/s, then the game's. Let go: the velocity zeroed once at the next step. Measured 1:1: a
  0.5 m pull moves the view 0.5 m (times the arms' scale); the controller's miss of its anchor under a millimetre pulling
  (0.5 and 1.5 m/s) and holding still.
- **The arms.** Each frame body.c hands world.c the arm as posed (shoulder, elbow, wrist, world) and where the elbow
  would be with nothing in the way; world.c sweeps the upper arm (from the shoulder) and the forearm (from the wrist)
  toward both elbows - spheres of the arm's thickness - and keeps what they meet as planes for 0.6 s, only surfaces facing
  the shoulder (a ray started behind a wall meets its far side); nothing near: a sphere 6 cm bigger along each, once, then
  nothing until the arm moves that far; within 3 cm of its last sweep: nothing. The swivel (the elbow's angle about the shoulder-wrist line)
  scores each candidate also by how deep its upper arm and forearm (to the wrist's last quarter) are in those planes and in
  the shapes of the bodies near (collide.c's capsules, `vr_collide_caps_near`) - from 1 cm in, squared (1 cm costs about
  what the elbow's preferred direction is worth). If the best still goes over 1.5 cm in, the wrist is brought back toward
  the shoulder, 8% at a time down to 60%, until it's under 1 cm. Nothing near: the same swivel as before, to the bit.
- **Shoving.** A hand's contact (its depth: how far the controller is asked into the body, its speed into the surface)
  and an arm held into a body (the free swivel's arm against the capsules) push the body across (the normal's level part)
  at `mobility x (speed in - 0.15 + (depth - 3 cm) / 0.15 s)`, at most 2 m/s, `mobility = 1 / (1 + kg / 18)` (weights from
  the personal tables, people 60 kg); the player goes back at `(1 - mobility) x (depth - 3 cm) / 0.3 s`, at most 0.6 m/s. A
  punch adds a knockback of `0.6 x mobility x` its speed (at most 2.5 m/s), fading at 8/s. On a game thread once a present
  each move is swept against the world (the body's feet's sphere, then slid), then made: Arceus Warp on the body's
  physics character (a Pokémon's `0x700413ef88`, a person's `0x700413cad8`), set on the ground under it; Z-A its
  character proxy's `+0x90` before its step (the body hook), or its scene node's `+0xe0` (station Pokémon, spawned
  people). The player: its body's `+0x90` before its own step (both games). Not in a battle (Z-A's `wait_int`), an event,
  a menu, out of first person; not the body held.
- **Held at the grab points.** A squeeze takes the point of the body's shapes nearest where the hand touches it (the
  contact), kept in that shape's joint's frame, and turns the hand (100 degrees at most) so its palm faces into the
  surface there; the body's turn against that hand is kept. Each present (whichever of the player's pose and the held
  body's palette comes first) the hold is solved: one hand - its grab point at the hand's grip point (the palm's middle:
  0.25 / 0.06 of the forearm's length along the fingers / out of the palm; `LEGENDSVR_HAND_GRIP="lp tp"`), its turn the
  hand's; both - their middle between the hands', the line between them turned to the hands' line (tipped 37.5 degrees
  at most), pitched by the hands' mean turn about it (25 at most). Its root kept over its ground (its lowest point -
  turned, that's under the root) and under its lift; its grab points within the arms' reach (pulled in); where it's held
  its thickness there and 12 cm off the chest. The drawn hands go on its grab points, turned with it; the held body's
  palette is its bones turned and moved so the grab points are there (the game's mover, a present ahead along its
  velocity, has its root there already: the palette adds the frame and the pitch and roll the movers can't do). The
  fingers bend around the grabbed shape by its curvature along them. Arms (`body = arms`): a hand whose turn the wrist's
  limits change is posed again with its wrist moved so the grip point stays (up to twice). Let go: the game's pose is
  put upright under the grab point and the turn goes over ~0.25 s about it - no jump.
- **Weight and tossing.** A held Pokémon's grab point (both hands: their middle) and turn follow the hold through a
  critically damped spring of `40 * sqrt(6 / kg)` rad/s (8..45), sagging `g / w^2`; the drawn hands with them.
  Each frame (game thread) its feet's and (a tall one) head's spheres are swept from where the world let it be to the
  target; a surface stops it, the rest slides. Let go faster than 0.6 m/s (the fastest of the last 0.12 s), it's tossed:
  3 m/s at most for one hand's, 1.5 for two hands', 2 m/s of it up; its flight swept against the world each frame
  (walls bounce it, slower), landing on ground under it, then lowered the last bit and the game's again.
- **Picking up.** By weight, from the game's own personal tables: Z-A `avalon/data/personal_array.bin` (root field 0,
  each entry's field 0 a struct - species u16, form u16, height cm at +8, weight hg at +10), Arceus
  `bin/pml/personal/personal_data_total.perbin` (fields 0 species, 1 form, 21 weight hg). A squeeze (the grip past 0.6,
  within 0.4 s) with the hand touching a Pokémon: up to 15 kg it follows that hand (held at its grab point, above);
  up to 70 kg it needs both hands on it, gripping, on opposite sides (each surface facing
  away from the other hand, not from above, over a third of its height up) and goes at most 0.5 m over its ground at
  15 kg down to 0.05 m at 60 kg and nothing at 70 (`lift_max`) - the hands held back by what it can't follow; heavier
  ones and people: a buzz and, once per 3 s, its cry. Held, the hands aren't pushed by it. The game's L / R (the
  grips on Touch and Index) are kept from the game only from a squeeze that starts on a Pokémon it could lift (one it
  can take in that hand, or a medium one - the other hand may follow) until it's let go, and while holding one: a
  squeeze in the air, on a person, on one too heavy, or a hand just resting on a body is the game's (Arceus' L / R
  step its throw wheel - which ball, which Pokémon; Z-A's did nothing seen in the field, its party bar and balls being the
  d-pad and ZR - not tried during a lock-on). Moved by the game's own physics each frame from the camera update: Arceus -
  the Pokémon's physics character (`0x700413ef88`, on its own scene object - found through its animation, as for
  petting) `Warp 0x7001983770` + `SetForwardDirection 0x70019853a8`, its navigator's path stopped (`0x700171b198`);
  Z-A - its character proxy (`0x7003be6218`, matched by place) written as the physics steps it (`+0x90`, its velocity
  `+0xc0..+0xef` cleared - gravity built up there), or, for a townsperson's partner Pokémon whose proxy isn't stepped,
  its scene node's place (`+0xe0`); its physics presences (the hknp world's bodies at its place) get the filter None
  while held so they don't shove the player (runtime `warp.c`'s stand-ins), put back after. Let go: lowered at 1 m/s to
  the world's ground under it (else where it stood, moved with the player's feet), then the game's again. Let go at once: a menu, an event (or an
  Arceus battle), out of first person, the game paused (no camera update for 0.5 s), the player 3 m off, its body gone; the
  hands unposed for 1 s lower it. Medium ones held up: the glad motion every 2.6 s, the glad cry every other time;
  small ones: once when taken. Cost: Z-A 5-24 µs a frame, Arceus 40-55 µs (two game calls), a station Pokémon's
  presence search ~2 ms once when taken.
- **Battles (Z-A).** Its battles are in the field (the player walks on, no screen of their own), so nothing like
  Arceus' battle list says one is on. Every character's animation blackboard has `wait_int`, and 3 is battle wait (each
  motion set's `#0_battlewait#_loop`): the game sets it on the trainer and both Pokémon as a battle starts (traced in
  a wild battle: the partner, the player, the opponent within a frame of the attack) and back as it ends. The value
  isn't kept in the blackboard (only who listens), so the int setter `0x700010aad4` (x0 the blackboard, x1 -> {u8 1,
  u32 index}, w2 the value) is hooked and a set whose index is `wait_int`'s is noted. The player's blackboard (its node,
  from the skeleton update's caller) at 3: no Pokémon taken, petted or punched, one held let go at once; a Pokémon's own
  at 3 (someone else's battle): not it. `LEGENDSVR_ZA_BATTLES=0` (an A/B) ignores them.
- **Personal space (Z-A).** What keeps the player a body's width from a Pokémon is physics, not its AI: the player's
  character proxy (layer 3) is stopped by the Pokémon's presences (layers 4 / 5, as wide as it is). Traced: a Gardevoir
  put 0.45 m away never moved while the player slid back to 1.01 m; with its presences' filter None the player stayed.
  In first person (out of events and menus) the player's own step (`0x7000081ce0` on the player's proxy) is run by the
  mod with the presences of the Pokémon within 3 m out (filter None, put back right after; found once per Pokémon
  beside its proxy's record), so only the player's step misses them - every other body's step (the crowd, the traffic,
  the Pokémon's own) meets them as ever; then the player is kept 0.22 m off the Pokémon's own capsules (the hands'
  shapes) at the heights the player spans. Walking in: Gardevoir 1.02 -> 0.59 m from its middle, Charizard 1.94 ->
  1.40 m (its belly in reach). 3-10 µs a frame. `LEGENDSVR_PERSONAL_SPACE=game`: the game's distance (an A/B).
- **Cries.** The game's own calls, from the camera update: Z-A `0x7000ad029c(&place, species, form, voice type, 0)` (what
  `Title/PokeVoice/PlayPokeVoice3D` calls: Wwise `PLAY_PV_<species>` with its `FORM` and `PV` switches - voice types 0
  INDEX, 1 SAD, 2 ANGER, 3 ATK, 4 SPATK, 5-7 GLAD1-3, 8-11 EX1-4, 12 ENV, read from the game's table), at the Pokémon;
  Arceus `0x7000f91160(species, form, type)` (`SoundCommand.PlayPokeVoice2d`: `PLAY_PV_<species>_<form>_<type>`,
  types 0-4 in `PM_VOICE.bnk`, their names not in the game - a punch 2, assumed in Z-A's order). Arceus' field Pokémon
  have no audio component of their own, so theirs is 2D (at arm's length, where it is anyway). A pet's cry is a
  happy one, a punch's an angry one.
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
- **Input and resolution (ABI 2, optional):** `set_pad` (the controllers' buttons and sticks, added to the
  player's own) and `set_render_height`. With an ABI 1 recomp the mod works without them.
- **Constant buffers:** `cbuf_bound(stage, addr, size)` for every vertex / fragment constant buffer a draw reads,
  whether it's bound in place or copied (the mod matches each image to the camera it was drawn with by its view
  constants; without these calls the head tracking never finds the scene's camera and stays in cinema mode).

The camera and body hooks are per game build (`src/camera.c`, `src/body.c`): Legends: Arceus 1.1.1 (main build id `AEE8F150DDA1B5A8`) and
Legends: Z-A with main build id `B1F12FD919EAE86A`. Another build of a game needs its own addresses.

## Testing without a headset

Monado's simulated headset with the null compositor works headless. Build Monado, then:

```sh
XR_RUNTIME_JSON=<monado>/build/openxr_monado-dev.json XRT_COMPOSITOR_NULL=1 LARECOMP_PLUGINS=... ./play.sh
```

Test switches: `LEGENDSVR_TEST_NOHEAD=1` (ignore the head pose: the simulated one wobbles),
`LEGENDSVR_TEST_YAW=<deg>`, `LEGENDSVR_TEST_FOV=<deg>`, `LEGENDSVR_TEST_STEP=<present>` (turn 45° from then:
latency), `LEGENDSVR_TEST_EYEYAW=1` (±20° per eye: shows which eye each frame drew), `LEGENDSVR_LOG_EYES=<present>`,
`LEGENDSVR_TEST_PITCH=<deg>` (look down: -45), `LEGENDSVR_TEST_SNAP=<present>` (one snap turn right then), `LEGENDSVR_TEST_CURL=1` (the made-up hands close and open), `LEGENDSVR_TEST_JOINTS=1` (the hand-tracking bends checked on a made-up hand), `LEGENDSVR_TEST_TRACK=1` (a made-up tracked hand through the whole tracking path), `LEGENDSVR_TEST_CAM=x,y,z` (the picture drawn from there, meters in the character's frame, -z ahead: a mirror to see the body, with `LEGENDSVR_TEST_YAW=165`), `LEGENDSVR_TEST_ONEHAND=0|1`, `LEGENDSVR_TEST_REACH=1` (the made-up hands through reach poses: high, wide, low, crossed, far, close), `LEGENDSVR_TEST_IPD=<k>` (the eyes k times as far apart: eye 1's artifacts show), `LEGENDSVR_TEST_THROW=<present>` (a made-up belt throw: the right hand to the hip, a grip, a swing ahead and right; with `LEGENDSVR_TEST_HOLD=1` the grip kept - the ball held out where the swing ended; `LEGENDSVR_TEST_AHEAD=1` that is a metre ahead), `LEGENDSVR_TEST_BALL_AT_GRIP=1` (the held ball at the controller, 3.5 cm ahead of the grip, as before the hand's socket), `LEGENDSVR_SOCKET_LOG=1` (where each hand's attach joint is from its controller), `LEGENDSVR_SC_SHOT=<present>[,<present>...]` (the headset's eye 0, balls drawn, to legendsvr_eye[_<present>].ppm), `LEGENDSVR_TEST_BIND=1` (the player in its bind pose), `LEGENDSVR_BELT_MESH=0` (the belt's band by the hip joints alone, not the worn outfit's meshes - for comparing), `LEGENDSVR_BELT_DEBUG=1` (the band's places now and then), `LEGENDSVR_SKEL_LOG=1`, `LEGENDSVR_TEST_HANDS=1` (made-up controllers in front of you, waving
slowly: the simulated headset has none), `LEGENDSVR_IK_LOG=1` (each arm's target and where its wrist got to),
`LEGENDSVR_WORLD=0` (the hands pass into the world, the held Pokémon too - an A/B), `LEGENDSVR_ARM_WORLD=0` (the
forearms and elbows pass into the world and bodies, as before - their depth still measured: the IK check's `apen=`),
`LEGENDSVR_SHOVE=0` (nothing shoved), `LEGENDSVR_REACT=0` (bodies don't yield, the camera's sphere off - an A/B), `LEGENDSVR_FINGER_IK=0` (the fingers as the controllers have them, holding or not - an A/B), `LEGENDSVR_FINGER_LOG=<presents>` (each hand's grip every that many presents: grips / rests / free, each finger's angles and how far it is off the surface, the cost; the drawn gap - the palm's and each fingertip's skin from the Pokémon's drawn mesh; and once a skeleton, each hand's finger joints and their lengths), `LEGENDSVR_MESH_DBG=1` (each hand's sample points against the drawn mesh's vertices near, every 30 presents), `LEGENDSVR_BEND_LOG=1` (each stiff appendage joint's turn every present - an ear's spring back), `LEGENDSVR_TEST_POSE_BURST=<pose>,<n>,<every>` (that sweep pose shot n times every that many presents from its start, the first view's camera - a frame strip), `LEGENDSVR_TEST_POSE_AIM=l|r` / `LEGENDSVR_TEST_POSE_DIST=<eye heights>` / `LEGENDSVR_TEST_POSE_DIR=x,y,z` (the sweep's outside views at that hand, from that far, the front view from that way round - close-ups), `LEGENDSVR_CLIMB=0` (no climbing - an A/B), `LEGENDSVR_CLIMB_LOG=<presents>` (the
climb's state every that many presents - the hands holding, the feet, the move, the controllers' miss of their anchors in
room meters, the steps, the queries, the cost - and why a squeeze took nothing), `LEGENDSVR_CLIMB_TRACE=1` (each step of
the player while climbing: where, the game's velocity, the gravity it adds), `LEGENDSVR_CLIMB_TAU=<s>` (the pull followed
with that time constant instead of all at once - an A/B), `LEGENDSVR_CLIMB_PREDICT=0` (no frame of the controllers'
motion ahead - an A/B), `LEGENDSVR_WORLD_PROBE=6` (once: the heights around, a grid 3 m across every 0.25 m - "world
heights" lines; `LEGENDSVR_WORLD_PROBE_R=<cells>` a square that many cells each way: where to climb), `LEGENDSVR_WORLD_ZACAST=0` (Z-A: spheres as rays, not the game's sphere cast),
`LEGENDSVR_WORLD_RAYS=1|5` (... with its middle's ray only, as in phase 6, or that and four around it),
`LEGENDSVR_WORLD_PROBE=5` with `LEGENDSVR_WORLD_PROBE_AT=x,y,z` (once: a hand's sphere swept past that spot in 1 cm steps
across, then up - with one ray, five, the game's cast: "world rays" lines), `LEGENDSVR_WORLD_PROBE_FROM=<present>` (the
probe not before then), `LEGENDSVR_ARM_LOG=<presents>` (the arms' IK time), `LEGENDSVR_TEST_SIG_LOSE=<present>` (the player's skeleton's
signature forgotten then - as an outfit change makes it: "the player's skeleton:" lines say when it's taken again),
`LEGENDSVR_WORLD_PROBE=4` (once: rays all round every 2 degrees at three heights, out to 20 m - a map of what's near:
"world lidar" lines), `LEGENDSVR_GROUND=0` (the standing
feet on the model's flat ground - an A/B), `LEGENDSVR_WORLD_LOG=<presents>` (the hands' contacts, the queries' count and
cost, the steps, every that many presents), `LEGENDSVR_WORLD_TRACE=1` (each hand each frame), `LEGENDSVR_WORLD_PROBE=1|2|3`
(research: walls ahead and the layers; each layer around; slopes and steps around), `LEGENDSVR_WORLD_MASK=<hex>` (the
layers asked), `LEGENDSVR_GROUND_LOG=1` (each foot's ground), `LEGENDSVR_TEST_AIM_TRUNK=<height share>` (the sweep's `at=`
aims at the trunk at that height - its radius as the half size), `LEGENDSVR_COLLIDE=0` (the hands pass through other bodies - an A/B), `LEGENDSVR_ZA_BATTLES=0` (Z-A's battles not looked at - an A/B), `LEGENDSVR_PERSONAL_SPACE=game` (Z-A: the game's distance from Pokémon in first person too - an A/B), `LEGENDSVR_TEST_GRIP_BUTTONS=1` (the made-up hands' grips are the game's L / R too, "input:" lines say what the game got), `LEGENDSVR_TEST_AIM=<species>` (the sweep's `at=` aims at that one), `LEGENDSVR_COLLIDE_MESH=0` (Pokémon shaped from their bones only - an A/B), `LEGENDSVR_PET=0` (no petting), `LEGENDSVR_PUNCH=0` (no punching), `LEGENDSVR_HOLD=0` (no picking up), `LEGENDSVR_HOLD_GRAB=0` (held by the old relation: its place from the hands, turned with the view only, the hands shifted by its lag - an A/B), `LEGENDSVR_HOLD_LOG=1` (each present: each holding hand's grip point against its grab point as the body is drawn - "grab:" lines - and the palette's change from the game's pose), `LEGENDSVR_CRY=0` (no cries), `LEGENDSVR_VEL_LOG=1` (each hand's speed and place, every frame), `LEGENDSVR_PET_PLA=1|2|3` (Arceus' petting reaction: 1 glad, the bool off the next frame - the default; 2 off two frames later; 3 the notice motion, idle_emotion 1 - a test's A/B), `LEGENDSVR_COLLIDE_LOG=<presents>` (every that many presents: the bodies near, their shapes, each hand's contact - where, how deep, how long, how fast across, how fast it came in - the cost, a held Pokémon's target against where its body is, and "pet:" / "punch:" / "hold:" / "cry:" lines as they happen), `LEGENDSVR_GIRDLE=<k>` (the shoulder girdle's limits x k: 0 off - an A/B), `LEGENDSVR_ARM_HELPERS=0` (the arms' helper joints left as they hang - an A/B), `LEGENDSVR_NEAR=0` (the game's own near plane - an A/B), `LEGENDSVR_TEST_POSES=<file>[@<present>]` (the IK pose sweep: the body seen from outside - made-up hands and head go
through the file's poses (`test/ikposes.txt`, made by `test/ikposes.py`; camera.c says the format) once the body has
been posed for 5 s after that present; each pose is checked (`ikcheck` lines in the log: stretch, the elbow's bend and
its side, the twists, the wrist, the shoulder, the hand in the chest - body.c's `ik_check` says what each number is)
and shot from each view to `legendsvr_pose_<n>_<name>_<view>.ppm`; with `LEGENDSVR_BODY=arms`),
`LEGENDSVR_TEST_POSE_VIEWS=eye,front,left,right,back,above`, `LEGENDSVR_TEST_POSE_SETTLE=<presents>` (24),
`LEGENDSVR_TEST_POSE_HOLD=<presents>` (16 per view), `LEGENDSVR_TEST_POSE_FRAME=body` (the outside views at the hips
from further away: the whole body, the feet too; the view `down` is the eye looking 65 degrees down; a pose line may end
with a head roll, degrees, + to the left, and `m=<presents>`: the hands glide there from the pose before over that many
presents - a punch, a slow touch - and `g=<l|r|lr>`: those hands' grips squeezed through the pose - picking up - and `at=<l|r|lr>`: those hands from the
nearest Pokémon's middle where it is now, not from the eyes - a wandering one too; a place written `0.8h` is that much
of its half size along that axis), `LEGENDSVR_TEST_HIDE_OUTSIDE=1` (the outside views keep the first person's folded head and neck - what's left of them seen from around), `LEGENDSVR_IK_CHECK=<presents>` (the same check every that many
presents, outside a sweep; with it the legs' check: "legcheck" lines - the knee's bend and its axis, its twist and where it
points against the toes, the ankle, the heel, the foot over the ground and the game's own foot, the most a planted foot
moved in a frame, the hips' line, the lean, the balance over the feet; body.c's `leg_check` says what each is; the leg
sweep is `test/legposes.txt`, made by `test/legposes.py`, and `test/leg_report.py` puts two runs' side by side),
`LEGENDSVR_LEG_LOG=1` (each frame how far the drawn hips, knees and ankles moved against the game's own - "legpop" - and
each step), `LEGENDSVR_TEST_STICK=<present>` (the left stick from then: a walk ahead, still, a run, still, a walk right,
still - the legs' blend), `LEGENDSVR_TEST_NO_STANCE=1` (the game's legs while standing, as before), `LEGENDSVR_TEST_MENU=<script>[@<present>]` (the height menu through made-up controllers and
presses: open it, point at a row, pull a trigger, a T-pose, a hand on the floor, a game button, outside views and eye
shots to `legendsvr_menu_<name>.ppm` - `src/menu.c` says the commands, `test/menu_test.txt` runs through all of it;
`@<present>!` starts at that present whatever is shown, the title's cinema screen too). `LEGENDSVR_TEST_MEGA_TAP=<present | ready[+n]>[,...]` (the made-up hands tap the Mega Ring: the left wrist held up
before the chest, the right index finger brought onto the ring from 12 cm away - "ready+n": n presents after Mega first
became ready), `LEGENDSVR_TEST_MEGA_FILL=<present>[,<every>]` (the Mega gauge filled through the game's own setter then -
instead of fighting for ten minutes), `LEGENDSVR_TEST_MEGA_BATTLE=1` (the tap's battle rule ignored), `LEGENDSVR_MEGA_LOG=<presents>`
(the fingertip's distance from the ring, and why a tap isn't ready), `LEGENDSVR_MEGA_RING_MOVE=0` (the ring prop where the
game's hand is - an A/B). `test/ik_sheet.py` makes contact sheets of a sweep's shots (a row per pose, a column per
view, its flags), `test/ik_report.py` a table of the flagged poses (two logs: before and after).

## Not yet

- The world: the hands and arms meet it, not the rest of the body (the torso leaning into a wall); Z-A's benches and
  props (FieldGimmick) weren't tried for the hands (Lumiose benches were climbed).
- Climbing: checked with made-up hands only (the thresholds - the squeeze's 0.6, the 7 cm lift off the ground, the
  mantle's push - not felt in a headset). Z-A won't stand the player on a bench's narrow seat (a mantle onto it goes on
  over it); its ladders and any ledge grabs of its own weren't found as a state - the first hand needs ground under the
  feet, which keeps them out. No limit on how high you climb: the game's own walls (and its invisible ones, which hands
  don't meet) still stop the player.
- Collision: shoving only moves bodies across (not up); a shoved Pokémon's own AI isn't paused (it may walk back). In
  Z-A the arms' and hands' world queries cost about 30 µs a frame near walls (the game's sphere cast is ~60 µs a query).
  Riding was checked on Wyrdeer only; the mount is recognised by the riding state (the attach component's reference to it
  wasn't seen to match). An outfit changed in the game wasn't tried (a forgotten signature was: taken again in 11 presents).
  Petting, punching, shoving and picking up were
  checked with Monado's simulated headset and made-up hands only, the cries from their calls (the playing id Wwise
  gave back), not by ear; Arceus' voice types' names aren't known (a punch's cry is type 2). Arceus people's head
  shake was seen from the front on Laventon. Picking up: Pokémon of Lua scripts in both games and a station Pokémon of
  Z-A's Lumiose; not yet a wild one or Arceus' sent-out partner (the sweep's `at=` now follows a wandering one, but on
  Arceus' plain build none came within reach at the spots tried - Jubilife, a Fieldlands save). Z-A has no AI pause
  found - a held Pokémon is only pinned where it's held each step (its AI may still animate); Arceus' wild Pokémon's
  character controllers weren't seen (the navigator's path is stopped). Z-A battles: seen starting in real wild battles;
  the rules (no taking hold in one, one held let go) checked with the player's wait_int set through the game's setter, a
  scripted battle's start being unreliable in tests. A game menu letting go is by the camera update stopping - not
  seen in a test.
- Real hardware: first tried in a Steam Frame (SteamVR 2.19.1, streaming) on 2026-11-05 - cutscenes, the name entry,
  the controllers, culling and the cinema screen were fixed from it; throwing by letting go, crouching, hud_scale and
  the swapchain lock fix were checked with Monado's simulated headset and made-up controllers only so far, and so was
  the height menu (its feel - the panel's size and distance, the laser, the hold - is untried in a headset), and so
  were the standing legs (leaning, crouching, stepping: made-up head poses and a scripted stick).
- The belt: in Legends: Z-A with a recomp that offers scene drawing (its `larecomp_plugin_scene_draw`, za-vrdepth) the
  balls - on the belt and in hand - are drawn into the game's picture before its interface, against the scene's depth (a
  coat's edge, your arm, your fingers in front hide them) and lit by the picture's brightness around them; they then show
  in the desktop window too. Without it (an older recomp, `LEGENDSVR_SCENE_DRAW=0`) they're drawn over the game's image
  in the headset only, hidden while your drawn arm is in front of them. Recall only knows what the belt sent out.
- Finger spread (the fingers fanning out) from hand tracking; a comfort vignette; the phone as a menu.
- The legs stand on the model's ground plane (its origin's height): on a slope a foot can float or sink - the game's own
  ground under each foot isn't read yet; the drawn steps don't move the character the game moves (room-scale walking is
  drawn only). Crouching only crouches (no kneeling, no sitting). (Recentering: the runtime's own - SteamVR's Reset View - is followed: where
  your head is then becomes the character's head; the height menu has its own.)
