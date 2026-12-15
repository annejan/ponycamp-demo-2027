# PonyCamp demo 2027

A real-time 3D demo for the Tanmatsu badge
(ESP32-P4, no GPU). It is the invitation to PonyCamp 2027, 12 - 15 August:
deFEEST in the pony field with tents, a caravan, the campfire, ponies,
goats, peacocks and an inflatable unicorn. The show follows a song: the
camp builds up on the beat, flies away in the break and comes back for the
drop with fireworks.

A deFEEST production by Kloot & Anus.

## What it shows of the badge

- An own float rasterizer (`src/r3d.c`): Gouraud shading, fog, near
  clipping, 80x48 tiles over both cores, a 4x4 Bayer dither, particles.
- The 3D scene renders at 400x240. The PPA scales it to the 800x480 panel,
  and puts the text and logos on top at full resolution
  (`port-kit`'s `tpk_display` overlay hook).
- Music streams from the SD card (IMA ADPCM, 22050 Hz). A song map
  (`maps/`) gives the bpm and the sections; the timeline is made from it.

Build 8 on the badge: 18.3 frames a second, 45 ms a frame on average.

## Build

The badge (ESP-IDF 6.0.2, badge-bsp 2.0.3):

    git submodule update --init
    make build DEVICE=tanmatsu
    make install DEVICE=tanmatsu

The desktop (SDL2), same C code:

    make -C desktop
    ./desktop/ponycamp            # the show; Esc quits
    ./desktop/ponycamp --bench 600

## Data

The data is not in this repository. Put it in `data/` for the desktop, and
in `/sd/ponycamp/` on the badge's SD card:

| File | From |
|---|---|
| `camp.bin` | `blender -b --factory-startup --python tools/glb2blob.py -- data/camp.bin pauw.glb:1000 geit.glb:1200 paard.glb:1200 caravan.glb:1500 cavia.glb:800 bitterbal.glb:300:73421c` (the models of [Martin](https://github.com/annejan/martin)) |
| `defeest.ov` | `tools/img2ov.py` from the deFEEST logo |
| `music.wav` | a song as IMA ADPCM WAV, 22050 Hz mono |
| `music.map` | the song's map, from `maps/` |

Without a song map the show runs its default 60 s timeline.

## Licences

The code is MIT. small3dlib (`third_party/`) is CC0. The Rye font (`tools/fonts/`, and the
font headers made from it) is OFL-1.1. See `LICENSES/`.
