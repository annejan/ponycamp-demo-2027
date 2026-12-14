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

## Questions for the human

## Decisions

- Name: "PonyCamp demo 2027" (the human, 2026-12-14).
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
| 1 | 37c8609 | peacock bench: 1000 triangles, 1216 vertices, 128x128 texture; 1, 2, 4 copies on a grid | desktop: 0.27 / 0.41 / 0.85 ms a frame (`--bench 600`); badge: waiting for the badge |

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

- Claim with `badge_claim`, `sd_folders: ["/sd/ponycamp"]`. Ask the
  sessions that hold or wait for it first (8 peers on 2026-12-14).
- Unattended bench: upload `autorun.txt` (`bench`, then seconds per
  copy count) to `/sd/ponycamp/autorun.txt`, `app_start`, `console_read`
  until `AUTORUN done`, `badgelink_mode`, `fs_download
  /sd/ponycamp/log.txt`. Lines `FT c<copies>` hold 16 frame times each
  (µs), `BENCH` lines the summary per copy count.

## Lessons for the skill
