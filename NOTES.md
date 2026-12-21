# PonyCamp demo 2027

A real-time 3D demo for the Tanmatsu badge (ESP32-P4, no GPU): the PonyCamp
night diorama of Martin (github.com/annejan/martin,
`productions/camping/campsite-max.show`), rebuilt with textured meshes
instead of Gaussian splats.

## Brief (from the "Tanmatsu skills" session, 2026-12-14)

The human chose this plan; this session starts it. Read the `tanmatsu` and
`port-game` skills first; `port-game` covers the badge rules, the shared
badge (claim, queue, release in BadgeLink mode) and the unattended test
pattern (autorun.txt, timed exit, badge_look). Ask the human before you
push anything.

### Engine

- small3dlib (drummyfish, CC0, one C header): an integer-only software
  rasterizer for small chips. Fetch it yourself and record the source and
  commit in this file.
- Render at 400x240 (or 320x240), let the PPA scale to 800x480. Start
  from tanmatsu-port-kit (`~/Projects/tanmatsu-port-kit`, example
  `minimal`): display with PPA scaling, audio, input, SD log.
- Split the frame over both cores (top half / bottom half) once one core
  works.
- Keep a desktop build (SDL2) of the same C code from the start: tune
  the scene on the laptop, build for the badge only to measure speed.
- Runner-up if small3dlib does not fit: TinyGL (software OpenGL 1.x,
  in ScummVM's tree, `~/Projects/tanmatsu-scummvm`).

### Content: Martin's meshes

Counted from the repository on 2026-12-14 (`assets/*.glb`):

| model | triangles | vertices | texture |
|---|---|---|---|
| pauw.glb (peacock) | 6106 | 4878 | 1 PNG, 1.45 MB |
| geit.glb (goat) | 8902 | 6155 | 1 PNG, 1.34 MB |
| paard.glb (horse) | 9049 | 6681 | 1 PNG, 1.32 MB |
| caravan.glb | 13648 | 9619 | 1 PNG, 1.15 MB |
| cavia.glb (guinea pig) | 14467 | 9694 | 1 PNG, 1.31 MB |
| bitterbal.glb | 186178 | 93014 | none |

- Decimate each model in Blender to 500-1500 triangles; shrink each
  texture to 128x128 RGB565. A Python converter writes one binary blob
  per scene to /sd/ponycamp/ (meshes, textures). The .glb files and the
  converted data are the human's assets: ask before committing them.
- The splatgen parts of the show (stars, moon, galaxy, embers, flame,
  mountains, terrain) become point sprites (a few thousand) and simple
  meshes.
- Aurora backdrop: a per-pixel effect at a quarter resolution, upscaled.
- Timeline: the `.show` lines (`@pos *scale rot`, `in build out
  breakdown`, `travel`, `sway`, `bob`) map to a small C timeline on the
  score's sections: intro 0, build 14, drop 43, breakdown 99, climax 129,
  outro 185, end 228 s (140 BPM). Music: decide with the human (tracker
  module or a stream from the SD card).

### Budget (an estimate, not measured)

About 5000 textured triangles per frame at 400x240. Measure before you
plan the scene.

## First milestone

One decimated peacock (pauw.glb, about 1000 triangles, 128x128 texture),
spinning, on the badge. Log the frame time per frame to the SD log and
report frames per second at 1, 2 and 4 copies of the peacock. Prove the
picture with badge_look (exposure 140 in a dark room).

## First milestone: result (2026-12-14, build 1, on the badge)

Render time per frame (`demo_render`, one core, 400x240, PPA to
800x480), 10 s per row, log in `bench/2026-12-14-build1-log.txt`:

| copies | triangles | pixels drawn | render avg | min | max | fps |
|---|---|---|---|---|---|---|
| 1 | 1000 | 7 184 | 8.29 ms | 7.36 | 10.78 | 120.7 |
| 2 | 2000 | 7 715 | 11.25 ms | 10.19 | 13.66 | 88.9 |
| 4 | 4000 | 15 761 | 20.65 ms | 18.71 | 25.04 | 48.4 |

- About 4.1 µs a triangle at these small sizes, and about 4.2 ms that
  does not depend on the triangles: the sky fill (96 000 pixels written
  to PSRAM) and the z-buffer clear. 5000 triangles: about 25 ms, 40 fps,
  on one core.
- The models cover only 7 to 16% of the screen here. A real scene
  covers all of it: the cost per pixel is not measured yet.
- The human saw one, two and four peacocks on the panel. `badge_look`
  gave black pictures: the laptop's lid (the camera) was closed.
- AppFS was full: the human chose to delete Quake II
  (com.annejan.quake2) for room; its session was told.

## Full resolution (the human, 2026-12-14)

- "we want full resolution . . scaling only for smaller things", then
  "overlay can indeed fake it": the 3D scene stays 400x240, scaled 2x by
  the PPA; text, the deFEEST logo and sprites are drawn at the panel's
  full 800x480 as an overlay that the PPA scales, rotates, mirrors and
  blends (alpha) onto the panel after the scene. The desktop build does
  the same in software.
- Music (the human: "stream from SD I guess (cheapest)"): an IMA ADPCM
  WAV from /sd/ponycamp/music.wav (src/music.c, bit-exact with ffmpeg's
  decoder), a reader task on core 0 keeps a ring of 16 blocks full, the
  audio task decodes and resamples to 44100 Hz. The show's clock is the
  music's, scaled to the show's 60 s. Until the human picks a track, the
  stand-in is made by tools/make_party.py (CC0): country house at 128 bpm, 32 bars =
  60 s, Am F C G, banjo hook, cowbell in the drop at 37.5 s. The human,
  2026-12-15: "boring ass contry music . . this should be a party".
- "at-least 25 FPS since we are in PAL teretory": the show must hold
  25 fps on the badge, 40 ms a frame.

## Speed of the show (build 2)

- The 3D scene is 88% of the frame: two cores next. Plan: two small3dlib
  instances (the second with every external `S3L_` symbol renamed,
  `src/s3l_rename_b.h`), each drawing one half of the screen, left and
  right, 200x240. A band's own projection: focal length doubled, and a
  shear in camera space (`x += 0.5 z`, matrix element `m[0][2] = ±256`,
  an exact integer) moves its centre to the band's edge. Left and right
  balance better than top and bottom, where the top is mostly sky.
- The sky (a plain gradient) costs 5.84 ms on the badge and 0.07 ms on
  the desktop (80x, against 27x for the scene): it writes all 96 000
  pixels to PSRAM. Draw it above the horizon only, 32 bits at a time.
- Internal RAM free at the start of the show: 65 KB (the 8-bit z-buffer
  is 96 KB of it).

## Questions for the human

## Decisions

- Name: "PonyCamp demo 2027" (the human, 2026-12-14).
- **The demo is a PonyCamp 2027 invitation, not a rebuild of Martin's
  campsite show** (the human, 2026-12-14, after build 1: "the idea is a
  ponycamp invitation . . not a recreation of the Martin one"). This
  overrides the brief's "Content" and "Timeline" parts: Martin's meshes
  and `.show` timeline are material we may use, not the plan.
- Content of the invitation (the human, 2026-12-14): ponies, tents, the
  caravan, a campfire, "stuff like that". No website, no address. Text:
  PonyCamp 2027, Country and Western, 12-15 August 2027.
- Music: a stream from the SD card (the human, 2026-12-14: "stream from
  SD I guess (cheapest)"). Raw 16-bit PCM costs no CPU to decode; IMA
  ADPCM is 4x smaller and nearly free. The track itself: open.
- **Two purposes, equal** (the human, 2026-12-14): "just as much a demo of
  the Tanmatsu P4, PPA, display etc as a thing for deFEEST members". So
  parts that show off the hardware (PPA scaling, rotation, mirroring,
  blending; both cores; the 800x480 panel) next to the invitation for
  deFEEST members. Martin's assets hold deFEEST material: `deFEEST.ttf`,
  `defeest.glb`, `defeest-logo.png`, `defeest.svg` (ask before shipping
  them).
- The event: PonyCamp 2027, theme "Country and Western", 12-15 August
  2027 (the human, 2026-12-14). The demo is shown there: the deadline.
  The theme is open for the content: Martin's camp diorama is the start,
  a western look (cowboy hats, a saloon, tumbleweed, a lasso, a desert
  sunset instead of the aurora) is the human's call.
- Engine: small3dlib, desktop build first (the human agreed to the plan).
- small3dlib source: https://gitlab.com/drummyfish/small3dlib, commit
  c986e9b025a14d6cdcd0ca58e6a14e6e4396ed93 (2023-06-01, "Update readme"),
  a submodule at `third_party/small3dlib`, unchanged. The Codeberg and
  git.coom.tech addresses did not answer (2026-12-14).
- Martin: https://github.com/annejan/martin, read at b584ced (shallow
  clone in the session's scratchpad, not in this repository).
- Port kit: submodule `port-kit` at ae58c7b. Used: tpk_display,
  tpk_sdlog, tpk_crashlog. No sound yet, no USB input.
- Slug `com.annejan.ponycamp2027`, data folder `/sd/ponycamp`.
- Render settings (src/demo.c): 400x240, perspective correction 2 (every
  16 pixels), near-cross strategy 1 (push), 8-bit z-buffer (96 KB,
  granularity 5: depth steps of 1/16 unit, 16 units deep). The 32-bit one
  is `-DDEMO_ZBUFFER=1` (384 KB; it would not fit internal RAM).
- The scene blob (tools/glb2blob.py, layout in its docstring): glTF axes;
  the loader mirrors Z for small3dlib and centres each mesh on its box.
  The .glb files and blobs stay out of git (`data/` is ignored).

## Builds

| # | commit | what | result |
|---|---|---|---|
| 4 | 025a4fa | two cores (left and right halves), 32-bit sky writes, the 800x480 PPA overlay (text, deFEEST logo) | badge, 2026-12-14 22:51, 60 s: 22.7 fps shown, render 43.8 ms (35.1 to 58.8): sky 3.75, scene 38.74 (61.02 on one core: 1.57x), particles 0.85. Overlay on the present task 4.37 ms a frame, 0 PPA failures, 0 pictures replaced. Log: `bench/2026-12-14-build4-show-log.txt`. Short of 25 fps (40 ms) |
| 2 | 0e303c3 | the invitation, first cut: sunset to night, 23 meshes, 1292 triangles drawn, 85 000 pixels a frame (full screen) | badge, 2026-12-14 22:29, 60 s: 14.5 fps, render 69.0 ms (55.5 to 98.5): sky 5.84, scene 61.02, particles 0.77, text 1.01. Desktop 2.36 ms. Log: `bench/2026-12-14-build2-show-log.txt`. The human: "yeah that was fun" |
| 1 | 8429a47 | peacock bench: 1000 triangles, 1216 vertices, 128x128 texture; 1, 2, 4 copies on a grid; one core | badge, 2026-12-14 22:05, two runs, the same to 0.01 ms: see "First milestone: result". Desktop: 0.27 / 0.41 / 0.85 ms (`--bench 600`) |

All six camp models in one blob (`data/camp.bin`, 372 KB, 2026-12-14):
pauw 1000, geit 1200, paard 1200, caravan 1500, cavia 800 triangles
read well on the desktop (`--mesh 0..5`). Bitterbal (519
triangles) has no texture: `bitterbal.glb:300:73421c` gives it the brown
of Martin's `bitterbal.mtl` (Kd 0.45 0.26 0.11). Without lighting it is a
flat brown disc: needs per-vertex light (S3L_computeModelNormals). A few sky-coloured specks on the goat and
the guinea pig: decimation holes or thin parts culled from behind.

Make the data: `blender -b --factory-startup --python tools/glb2blob.py --
data/pauw.bin <martin>/assets/pauw.glb:1000`; the camp: `data/camp.bin
pauw.glb:1000 geit.glb:1200 paard.glb:1200 caravan.glb:1500 cavia.glb:800
bitterbal.glb:300:73421c`. Desktop: `make -C desktop`,
then `./desktop/ponycamp` (keys 1-9 copies) or `--bench 600`, or
`--shot out.ppm --at 1500 --copies 4`.

## Badge protocol

- The night of 14 to 15 December (the broker, from the human): work on
  without the human, questions into NOTES.md; one test per claim of at most
  10 minutes, a timed exit, volume 15, badge_recover with our ELF if the app
  still runs, release in BadgeLink mode. The camera sees the whole screen:
  badge_look with exposure 140, timed from app_start. No pushes, and no
  Martin .glb in git, until the human says so.

- Claim with `badge_claim`, `sd_folders: ["/sd/ponycamp"]`. Ask the
  sessions that hold or wait for it first (8 peers on 2026-12-14).
- Unattended bench: upload `autorun.txt` (`bench`, then seconds per
  copy count) to `/sd/ponycamp/autorun.txt`, `app_start`, `console_read`
  until `AUTORUN done`, `badgelink_mode`, `fs_download
  /sd/ponycamp/log.txt`. Lines `FT c<copies>` hold 16 frame times each
  (µs), `BENCH` lines the summary per copy count.

### Music options (2026-12-15, for the human)

The show is 60 s and its beat effects follow the track's tempo, so any
track gets a bar-aligned 60 s edit (or the show grows to the song's
length; then the timeline must stop being scaled to 60 s, src/show.c).
The SD card takes any length: 3:30 of IMA ADPCM is about 2.3 MB.

1. Our own party track (tools/make_party.py, CC0): 128 bpm, made to fit
   the show, drop at 37.5 s. In now.
2. A 60 s edit of one of the human's sunA code tracks
   (~/Projects/music/code/renders, MIT code; the renders with Piper voices
   are non-commercial, credit the voice data): The Rhythm Of The Badge
   (134 bpm, dark eurodance about flashing a badge, 3:36), Blinky (132,
   bubblegum, 3:25), Segfault (132, 3:25), Lego op de vloer (132, C,
   2:20), Overclocked Heart (128, 3:32), Solder Harder (180, 2:31).
   Without voices: Warm Boot (120, deep house).
3. A tracker module from ~/Projects/music/mod/out (.mod: Flash The C6,
   Floppy Hardcore, LGTM, ...): tiny, but needs a MOD player on the badge.
4. A new PonyCamp track with the human's engine (code/engine.py, numpy,
   CPU) or ACE-Step (acestep.cpp, needs the GPU: not while Qwen has it).

### The full-song show (2026-12-15)

The human chose "Full song, longer show", and: "you can plan for the
future ponycamp anthem", "it needs a lot more", "luckily we had some
ideas in Martin". So the show follows a song map (src/song.c, music.map
next to music.wav: bpm, length, the bar of each section) and lays itself
out over the sections; the anthem, when it exists, brings only its map.
The Rhythm Of The Badge (the human's sunA track, 134 bpm, 3:37) stands in.

The arc, after Martin's camping SHOWBOOK (our own code, his ideas):
1. intro: sunset over the mesas, the title.
2. the camp pitches in, prop by prop on the beat (the first riff/verse);
   the deFEEST logo flips in.
3. choruses: the party: festoon lights, bitterballen swarm, camera cuts on
   the bar, the text bounces on the kick.
4. break: "zonder deFEEST ..." the camp flies away into the night, the
   fire goes out, one pony stays under the stars.
5. build: the camp comes back down while "Uploading PonyCamp 2027" fills.
6. drop: "met deFEEST": fireworks, flashes on the beat, bitterballen rain.
7. outro: greetings scroller (Martin's greetings.txt), credits, deFEEST.

Open for the human: the anthem itself (when the GPU is free); the credits
names (Martin's showbook has ANUS | KLOOT | CINDER).

### The pony field (2026-12-15)

The human: "make it about us deFEEST members camping in the pony field like
every year . . roasting chickens . . seeing the goats and peacocks and horses
and having fun". Then: "dunno about roast chicken images" (no chicken on
screen; it stays in the song's words), "no uploading" and "make it its own
. . the uploading is from rythm of the badge" (the build stokes the fire).

- The desert is now a meadow (tex_grass) with a row of poplars and oaks
  (proc.c); the mesas and cacti are built but not drawn.
- Five campers in cowboy hats around the fire, one by the corral; three
  goats at the hay; Martin's peacock (pauw) twice strutting, once on the hay.
- A party tent behind the corral.
- The anthem: `~/Projects/music/code/ponycamp_anthem.py` (sunA kit
  template, hi-nrg 128 bpm Bm, a banjo roll; spoken lines about the field,
  the goats, the peacocks and the chicken). Its map is the template's:
  0 intro, 16 riff, 32 verse, 48 chorus, 64 break, 72 build, 80 chorus, 96 outro.

### Build 8 on the badge (2026-12-15 01:14, 400x240)

The pony field with Saddle Up: 150 s show, timed exit, no errors, the song
map loaded (Show: 212000 ms). 18.3 fps shown (2750 frames); render average
45.38 ms (min 23.11, max 111.70), scene 44.13 ms of it, overlay 2.56 ms a
frame, 0 PPA failures, 3375 triangles. Up from 14.5 fps (build 2). 25 fps
needs the scene under 40 ms: the 111 ms worst frames come first.
Log: bench/2026-12-15-build8-pony-field-log.txt.

### The song: ACE-Step take 2 (2026-12-15)

The human on the kit anthem: "the female singer is .. terrible", then "perhaps we are overthinking the music and
should just do an ACE-Step 3:30 song instead of doing our own arrangements". Three full songs from one ACE-Step
run (SFT DiT, 128 bpm, B minor, male lead and crowd; request and lyrics in
~/Projects/music/code/renders/ace/ponycamp_song/). The human: "number 2 is nicest".

- data/music.wav: song10.wav with the first 45 ms cut (the beat grid then starts at 0), IMA ADPCM 22050 Hz mono,
  211.4 s. The tempo is 128.0 bpm (onset autocorrelation); the bass drops out on bars 15, 28, 39 and 62-63,
  which fixed the bar lines.
- data/music.map: verse 1 from bar 0, pre-chorus 12, chorus 16, verse 24, build 36 ("Stoke up the campfire"),
  chorus 40, bridge 48 as a break with kick, build 56, drop 64 (the last chorus and the band), outro 96 (the
  credits, 31 s). An outro at 88 gave 46 s of credits: too long.
- Preview: ~/Videos/ponycamp-demo-2027-preview-song2.mp4 (desktop render, 25 fps).
- Build 12 (ca80aaa, volume keys) is installed with the new song on the card.

### Speed, builds 13 to 16 (2026-12-15, the human: "let's go . . you can do timing checks")

Full 211 s show, unattended, volume 25 (the human: "if you turn the sound down to 25% you can do some tests").

| Build | Change | fps | render avg |
|---|---|---|---|
| 10 | (before) | 24.5 | 40.6 ms |
| 13 | LOD by triangle density (0.15 a square pixel of radius), a third LOD | 26.7 | 37.2 ms |
| 14 | fade-out ending; the scroller over 69 s instead of 31 | 25.6 | 38.8 ms |
| 15 | one light for triangles under 40 pixels | 25.7 | 38.7 ms |
| 16 | draw_tiles, setup, object_vertices in IRAM | 25.8 | 38.6 ms |

- The camp at night with fireworks (120-180 s) is still 42-47 ms a frame: raster 21-28 ms a core.
- Flat light and IRAM gained nothing: the raster waits on data (tri_t and textures in PSRAM), not on code
  or on light steps.
- The scroller costs 6-8 ms of CPU a frame while it runs (800 x 78 ARGB written each frame).
- Next candidates: the scroller as an A8 strip written in the panel's orientation and blended with a fixed
  colour (no SRM); tri_t smaller or in internal RAM per tile.

### Release (2026-12-16)

The human: "ponycamp is not for the app repository". Tags and pushes to GitHub
are fine; no pull request to the app repository. The badge gets the demo from
the SD card: `/sd/apps/com.annejan.ponycamp2027`, with its data in
`/sd/ponycamp`. v0.1.20 is build 20 (3274319).

### "The Shy Pony": the story (night of 18 to 19 December 2026)

The human, after seeing Quake 3 and Unreal on the badge: "look a lot more
impressive than our demo", then "you go right ahead", "also make it a
story", "also making new ACE step music that fits better", "the fireworks
add nothing imo . . let's do without in the storyline". Made on branch
`campfire`, in master since v0.2.36 (build 36). The data for the card:
https://annejan.com/media/ponycamp2027.zip. The old show is still in the
program, and is what starts when `/sd/ponycamp/story/set.bin` is not there;
its pictures are unchanged (nine stills, byte for byte).

**The story**, 186 s, on one song: the moon on the pond, a pony alone in
the dark; a spark; deFEEST lights the camp fire; the party, the ponies
watch; she comes one step closer at a time; the goat bites the cable, and
out go the light and the music; she stamps the beat with one hoof, and
everybody claps along; light and music are back, and she dances in the
circle; the morning, asleep by the ashes, with the date and the names.

**Files.** `src/camp.c` (cues, camera, sparks, words), `src/story_song.h`
(when the song does what; made by `tools/camp/song.py`), `src/crew.c` and
`src/moves.c` (the cast and how it moves), `src/stage.c` (the renderer),
`src/meter.c` (cycles, instructions and cache misses of each step),
`src/fastmath.h`. `desktop/story.c` plays it: `./desktop/story`, `--at MS
--shot F.ppm`, `--video FPS [--from MS --to MS]` (raw RGB565 pictures to
stdout), `--bench`, `--large`, `--small`.

**Data**, not in git: `data/story/` here, `/sd/ponycamp/story/` on the card
(set, dark, dawn and crew.bin, defeest.ov, music.wav; music.flac is for
videos). `tools/camp/scene.py` builds the set in Blender, `bake.py` bakes
its light with Cycles in two layers (lamps and moon, camp fire), `pack.py
bake_dir data/story` packs it, `crew.py data/story/crew.bin` makes the cast.

**The song**: ACE-Step 1.5, our words, take a10 (seed 5101). Other takes are
in `~/Projects/music/code/renders/ace/ponycamp_story/`: b20 and b10 are good
too. Not checked by a human ear yet: how it says "deFEEST".

**Speed** on the badge. Real runs are the whole film with music and words;
the probe is 120 moments from it, rendering only (its "large" line before
build 31).

| Build | Change | Probe | Real run |
|---|---|---|---|
| 23 | the first show's renderer (`r3d.c`) | 118 ms | 8.5 fps |
| 25 | `stage.c`: cache-line triangles, texels with both lights | 62 ms | |
| 26 | own `minf`/`maxf` | 49.1 ms | |
| 28 | integer rows, flames and sparks as work for either core | 42.9 ms | |
| 29 | quads | 40.6 ms | |
| 30 | a tile's rows first, then the pixels; RGB565 texels | 40.0 ms | |
| 32 | a fifth mesh for far people; crowded shots at 320x192 | 33.9 ms | 27.8 fps |
| 33 | the dawn small too | | 28.5 fps |
| 35 | fast sines | 32.6 ms | **29.0 fps** |

Build 35: median 34.2 ms a frame, 95% under 38.8, 2% over 40; 0 audio
underruns. Two blocks of 32 frames are under 25 fps: 24.6 at 8.6 s and 24.8
at 123.1 s. `bench/2026-12-19-build35-story-show-log.txt`.

**What it costs in picture**: about half of the film is drawn at 320x192
instead of 400x240 (`crowded` in the list of shots, `src/camp.c`); the PPA
scales it by 2.5 instead of 2. The words are 800x480 always.
`camp_set_size(CAMP_LARGE)` draws all at 400x240: 38 ms on average in the
probe, up to 51 in the parties, so about 20 fps there.

**A slip**: one 8-byte upload of `/sd/ponycamp/autorun.txt` went to the badge
while the Quake 3 session had the claim, from a script of mine that called
badgelink directly. The script is gone, that session was told; all uploads
since then went through `fs_upload`, which checks the claim.

### PIE, the vector instructions (build 37, 2026-12-19): not merged

Tried on the branch `pie` (on GitHub since 2026-12-20); master does not have
its code. The loops over the set's pixels store the texel; when a tile is done,
`light_up()` (src/light.h) lights it 8 pixels at a time. On the badge the
vectors give the same pixels as C and take 8.2 cycles a pixel where that C
takes 49. The picture as a whole gained 0.1 ms:

| Probe | build 36 | build 37 |
|---|---|---|
| as shown | 32.57 ms | 32.44 ms |
| all at 400x240 | 37.99 ms, worst 51.02 | 37.85 ms, worst 50.97 |
| core 0: props, ground, cut-outs | 11.14 ms | 9.53 ms |
| core 0: light, all at once | - | 1.14 ms |
| core 0: actors | 3.50 ms | 3.76 ms |

The light was a small part of a pixel: the depth test, the texel's place and
its fetch stay, one pixel at a time. The pass goes over pixels that did not
need it (actors, sky, tufts), and the tile's 32-bit pixels take twice the
first cache. So the 400x240 crowded shots stay out of reach this way.

### Shimmer, mist, ripples (2026-12-21, branches shimmer, mist, ripples)

- **Shimmer** (`shimmer()`): the hot air above the fire moves pixels to the
  side by up to 2.4, between two of them, in rising waves; done in the tile,
  not before what stands in front of the fire. 0.5 to 2.7 ms a picture when
  worked out for each pixel, so now for four at a time.
- **Mist** (`draw_mist()`): the thickness from the depth and the height, by a
  table for each picture (60 rows, 64 steps of 1/z), the blend in PIE with
  `stage_mist_test()` at start. Only from T_DAWN. About 2 ms; the glow is
  off then, which pays for half.
- **Ripples** (`rings()`): rings in the field's own measure that bend the
  mirror. The human: "just in the intro and ending it is lame", "the ripple
  effect elsewhere is dope". So from T_FIRE to T_OUTRO, and in flight.
- The probe never draws the morning, so it was too kind: measure with
  `show` and 185 in autorun.txt. Whole film: v0.2.42 36.30 ms, 611 of 5046
  pictures over 40 ms; with the three effects
  36.56 ms, 743 of 5013 over 40 ms, 27.2 shown a second, 0 underruns.
- In flight leave seams alone: the human likes to see how it is made, and
  would like a guided tour of the effects one day.
- `story --video 30 --sound F` writes the sounds made by code as well.

## Lessons for the skill

- PIE that is 6 times faster than C in a loop of its own can still give
  nothing: lighting a whole tile afterwards saved 1.6 ms a core in the span
  loops, cost 1.1 ms itself and 0.3 ms in the actors. Before writing vectors,
  count the instructions of a pixel that they can replace; a texel fetch
  cannot be one of them. Source: src/light.h (2356fdd, branch `pie`),
  bench/2026-12-19-build37-pie-probe-log.txt. Badge: yes, 32.57 to 32.44 ms.
  Belongs: port-game symptoms/dead-ends.md.
- PIE code can be checked with the badge in use elsewhere: run the loop from
  `objdump -d` in a small simulator of its 12 instructions (Python, 60
  lines) against the C formula. It was right on the badge the first time.
  Source: this session, 2026-12-19. Badge: yes. Belongs: port-game
  diagnostics.md, "Test on the host first".

- GCC's `fminf` and `fmaxf` become a call to `__issignalingf` in newlib, also
  with -O3 and -ffast-math -fno-finite-math-only: 433 calls in one file. Own
  `a < b ? a : b` inlines took a frame from 62 to 49 ms. Check with `objdump
  -d` for calls in the hot loops. Source: src/stage.c (b41b71b). Badge: yes.
  Belongs: port-game symptoms/6-slow.md.
- newlib's `sinf` and `cosf` take a long division for angles above some 200
  radians: `sinf(t * 17)` gets there after 12 s of show. A 7th-order
  polynomial on turns (src/fastmath.h) took 250 sparks from 348 to 47
  thousand instructions, 1.5 to 0.5 ms. Source: 86e8601. Badge: yes.
  Belongs: port-game symptoms/6-slow.md.
- Count instructions and cache misses for each step, not only time
  (src/meter.c): the P4's counters showed a rasterizer at 1.5 cycles an
  instruction, so fewer instructions paid and fewer misses did not. Source:
  b41b71b. Badge: yes. Belongs: port-game diagnostics.md.
- For meshes of tubes and boxes, draw convex quads, not pairs of triangles:
  a quarter fewer shapes and rows. Pair them at load (`stage_pair`), test
  at run time that the quad has no dents. Source: be9ca00. Badge: yes,
  42.9 to 40.6 ms. Belongs: port-game symptoms/6-slow.md.
- The PPA can scale each picture differently: 320x192 by 2.5 and 400x240 by
  2 both fill 800x480. Choose the size for each camera shot, so that it
  changes at a cut only. tpk_display knows one size; a linker `--wrap` of
  `ppa_do_scale_rotate_mirror` puts the picture's own in. Source:
  main/ppa_overlay.c (1fe6cdf). Badge: yes, 50 to 40 ms in the worst shots.
  Belongs: port-game display.md, and a port-kit issue.
- An average hides the slow parts: 27.8 fps was 29 s under 25. Log the show
  time every 32 frames and look at each block. Source:
  bench/2026-12-19-build32-story-show-log.txt. Badge: yes. Belongs: tanmatsu
  references/unattended.md.
- A script that calls badgelink directly passes by the claim: upload only
  with the MCP server's `fs_upload`. Source: this session, 2026-12-19. Badge:
  yes. Belongs: port-game shared-badge.md.

- tpk_display_present_async() creates its present task at the first call. When internal RAM is short by then, the creation fails, and every present runs on the caller's thread with an ESP_LOGW each frame (2750 warnings in build 8, about 9 ms a frame lost). Start the task right after tpk_display_init(): present a picture with present_async and wait. The kit should warn once and could give the stack PSRAM. Source: port-kit tpk_display.c:452-457; main/main.c (2ba7468). Badge: yes. Belongs: port-game display.md, and a port-kit issue.
- With CONFIG_SPIRAM_USE_MALLOC and ALWAYSINTERNAL=16384, every malloc under 16K goes to internal RAM. Many small mesh arrays (normals, per-triangle data) took ~200K of it. Routing them to PSRAM (heap_caps_malloc in scene.c and proc.c) raised free internal RAM from 48K to 256K. Source: src/scene.c, src/proc.c (2ba7468). Badge: yes. Belongs: port-game storage-memory.md.
- Count triangles per object before you optimise a rasterizer. Eight 5 px bitterballen had 2091 triangles, and the "every triangle costs" curve was mostly tiny objects. Vertex-clustering LODs, made at load time and chosen by radius on the screen, halved the triangles with the same picture. Keep low-poly meshes (<300 triangles) out: a copy loses heads and horns. Source: src/scene.c make_lod, src/r3d.c pick_lod (2ba7468). Badge: pending. Belongs: port-game symptoms/6-slow.md.

- A probe or bench run that renders without presenting leaves the panel
  black for its whole length; the human watching took it for a crash.
  Present every few frames, outside the timing. Source: main/main.c
  probe() (1624f71). Badge: yes. Belongs: tanmatsu references/unattended.md.

- small3dlib (c986e9b) with S3L_NEAR_CROSS_STRATEGY 2 or 3 splits a
  triangle that the near plane cuts into two, but S3L_drawScene tests only
  the first part against the screen and drops the second with it
  (small3dlib.h:2882): holes in the ground at the bottom of the picture.
  Rare on a full screen, common once the screen is drawn in parts. Fix
  without changing the library: a scene loop of your own from its parts
  (_S3L_projectTriangle, S3L_drawTriangle), testing each part; the same
  loop can skip a model whose bounding sphere is out of view. Source:
  src/render_core.c draw_models (9c8e8dc). Badge: no (desktop, every
  100 ms of the show). Belongs: port-game `references/symptoms/5-picture.md`.
- Two small3dlib instances in one program: build the header twice, the
  second time after a header of `#define S3L_x S3Lb_x` for every external
  symbol (src/s3l_rename_b.h, made from `nm`). Each instance draws one
  half of the screen with its own projection: twice the focal length and
  a shear in camera space (`x += 0.5 z`, an exact 256 in its fixed point)
  that puts the half's centre at its edge. The halves meet without a seam;
  the threaded output equals the sequential one byte for byte. Source:
  src/render_core.c (9fa835f). Badge: yes, scene 61.0 to 38.7 ms.
  Belongs: port-game `references/symptoms/6-slow.md`.

- An overlay drawn by the PPA after the scale (scale-rotate-mirror an
  ARGB8888 picture into a scratch buffer, then blend it onto the RGB565
  framebuffer in place) cost 4.4 ms a frame on the present task for 1 or 2
  items of up to 560x206 at 800x480, with no failed call: text at the
  panel's resolution over a 400x240 scene. Source: main/ppa_overlay.c,
  bench/2026-12-14-build4-show-log.txt (025a4fa). Badge: yes. Belongs:
  port-game `references/display.md`.
- The console can stay silent for a whole run while the app works (this
  run wrote its log to the card and left as planned); badge_recover then
  finds the launcher, not the app. Read the SD log before you call it a
  hang. Source: this run, 2026-12-14 22:51. Badge: yes. Belongs: tanmatsu
  `references/unattended.md`.

- small3dlib ran 27x slower on the P4 than on a desktop (Ryzen laptop,
  -O2) for the same scene, but a plain fill of a 400x240 RGB565 frame in
  PSRAM ran 80x slower (5.84 against 0.07 ms): time the platform's own
  memory traffic before scaling a desktop measurement. Source:
  bench/2026-12-14-build2-show-log.txt (0e303c3). Badge: yes. Belongs:
  port-game `references/diagnostics.md`, "Test on the host first".

- `/sd/<app>` must exist before `fs_upload` to it: the upload fails with
  "Requested file/resource not found". `badgelink.sh fs mkdir /sd/<app>`
  first. Source: this session, 2026-12-14. Badge: yes. Belongs:
  tanmatsu `references/unattended.md`.
- An all-black `badge_look`, also with automatic exposure, can be a
  closed laptop lid: ask the human before changing anything. Source: the
  human, 2026-12-14. Badge: yes. Belongs: tanmatsu
  `references/unattended.md`, "See and hear the badge".
- `badge_look` right after `app_start` photographs the boot (black):
  wait for the app's first log line. Source: this session, 2026-12-14.
  Badge: yes. Belongs: tanmatsu `references/unattended.md`.
- small3dlib on the P4 (one core, -O2, 400x240, 8-bit z-buffer,
  perspective correction every 16 pixels, textured): about 4.1 µs a
  small triangle plus 4.2 ms a frame of fixed cost. Source: this
  repository, bench/2026-12-14-build1-log.txt (8429a47). Badge: yes.
  Belongs: port-game `references/other-ports.md`.

### The human's answers (2026-12-15, morning)

- Push port-kit 0cedac6: yes. Pushed to annejan/tanmatsu-port-kit master.
- The demo's repository: a new one on GitHub, public:
  https://github.com/annejan/ponycamp-demo-2027 (8eb1848 first push).
- The crew handles in the scroller are OK to publish.
- Credits: Kloot and Anus. The finale shows "by Kloot & Anus".
- The anthem take: not heard yet. share.SONGS: not yet. The music repo
  stays unpushed.
- An IRAM_ATTR function inlined into a caller in flash runs from flash: check the object's sections
  (objdump -t: .iram1.*), not the source. Here it gained nothing (the raster waits on PSRAM data), but the
  attribute had silently done nothing. Source: src/r3d.c draw_tri, 777c9ab. Badge: yes. Belongs: port-game
  symptoms/6-slow.md.
- Likely (not yet confirmed): a PPA SRM with alpha_scale_ratio 0 fails (the overlay's 2-5 "PPA failures" a run, since the fades came in): skip items with
  alpha 0. Source: main/ppa_overlay.c, 78c60a4. Badge: the failures yes, the cause not checked. Belongs: port-game display.md.

### F to fly (2026-12-20, branch fly)

- F leaves the film for a free camera in the last party. The music goes round
  16 bars, 124.365 to 154.841 s (music_go() in src/music.c, to the sample),
  so film time stays the music's place and the dancers keep the beat. F again
  seeks back. The dawn is not loaded in the air: the dark must stay in memory
  for a landing before it.
- The fence (src/camp.c): a grid of 25 cm cells made from the set's own
  triangles, a ring of 8.2 m, a ceiling of 5.2 m that comes down towards the
  edge (from high up there one sees where the ground ends). Checked with
  42,000 random pictures (never inside anything) and 5,640 views from the
  ring (no black).
- The sky ends at 74.5 degrees. Looking straight up showed a hole with old
  tiles in it, "a weird pacman in the sky" (the human, at the badge): look up
  stops at 0.76 rad. The first scan for black missed it, since it did not
  look up and the hole holds old pictures, not black.
- Badge, scripted flights of 50 and 40 s: 19.5 ms a picture on average, 49.5
  and 49.8 fps, worst 42.4 ms, 1 picture over 40 ms in each, 0 underruns.
  Internal memory 56 KB free before, 41 KB with USB started. The mouse, the
  gamepad and the keys themselves need a human.
- The volume keys show how loud it is (from Nurds & New).
- Unattended: autorun "fly" and the seconds: 5 s of film, the flight, 8 s of film.
- A free camera in a set made for fixed shots needs a scan from everywhere the
  eye can be, in every direction it can turn, the zenith too. Source: this
  branch. Badge: yes. Belongs: port-game `references/playtest.md`.

### From Nurds & New: tile clear, the launcher's volume, sounds (2026-12-21, branch sfx)

- `draw_tiles()` clears a tile's colours too: a pixel between two triangles
  kept another tile's old colour (Nurds & New found it). Badge probe: 32.57 to
  32.90 ms as shown, 37.99 to 38.34 at 400x240.
- The sound starts at the launcher's volume for the speaker or headphones
  (`launcher_volume()`, from Nurds & New).
- `src/sfx.c`: sounds made by code over the music: the fire crackles all
  through the film, as loud as the fire is high; a peacock at "the peacocks
  are dancing", the goat at the cable and at the zap. In the flight the pony
  whinnies when she steps back, the goat bleats and the peacock calls when one
  comes near. An animal is a sawtooth through two formants, with a pitch that
  moves, vibrato and a flutter. Badge: 4.6 ms of work for a second of sound
  in the film, 34 ms while animals call (pitch worked out every 32 samples;
  every sample cost 42 ms); the flight stayed at 49.7 fps; 0 dropped.
- The unattended flight's route now starts at the take-off: before, it went
  by the time since the boot, so a slower card load flew another route
  (25.9 against 19.5 ms a picture for the same build).

### The fire's glow (2026-12-21, branch glow)

- What is brighter than 58 (of 63) is gathered into cells of 8x8 while the
  tile is still in internal RAM; the cells are blurred (a box of 5, twice,
  each way, in running sums) and the glow is added while the next picture's
  tiles are copied. One picture late; cells that do not glow are copied as
  they are, and values under 2 are dropped. `stage_frame_t.bloom` (camp.c
  sets 1; `CAMP_BLOOM` on the desktop). `--shot` draws the picture 40 ms
  before as well, so a still has the glow.
- Probe on the badge, as shown: 32.90 ms without, 34.76 with (worst 40.37
  and 42.63); large 41.48 → 40.87 vs 38.34 without; small 31.75 vs 29.93.
- The first try, a pass over the finished picture in PSRAM, cost 3.07 ms and
  the film fell to 39-43 ms. That build also stalled once in the small probe
  (cause not found; that pass and its job for core 1 are gone).
- The copy with the glow in PIE (branch pie-glow), 8 pixels at a time;
  `stage_glow_test()` compares it with C in 16000 random pixels at start
  (badge: the same), and C draws if one differs. Each part of the glow is
  now rounded down on its own, in C too (at most one step). Copy a core:
  1.61 ms without the glow, 2.0-2.1 in C, 1.7 in PIE. As shown 34.40 ms
  (worst 40.70), large 40.42, small 31.33.
- Purple in the pond (v0.2.41, the human): the glow was added to the
  water's key colour (0xF81F), so the mirror did not find it. Key pixels are
  now copied as they are (v0.2.42, branch water-glow).
