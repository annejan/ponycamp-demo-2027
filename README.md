# PonyCamp demo 2027

A real-time 3D demo for the Tanmatsu badge (ESP32-P4, no GPU). It is the
invitation to PonyCamp 2027, 12 - 15 August: "The Shy Pony", the story of
one night in the pony field, in three minutes and one song. A pony alone in
the dark, deFEEST with a camp fire, and a goat with an appetite for cables.

[![The Shy Pony on YouTube](https://i.ytimg.com/vi/Ym2Dr68nZn4/hqdefault.jpg)](https://www.youtube.com/watch?v=Ym2Dr68nZn4)

Watch it on YouTube: https://www.youtube.com/watch?v=Ym2Dr68nZn4 (3:06,
rendered on a PC from this source code).

A deFEEST production by Kloot & Anus.

## What it shows of the badge

- A renderer made for this chip (`src/stage.c`): both cores, tiles in
  internal RAM, a triangle in one cache line. Each texel holds two
  pictures, lit by the lamps and by the fire, so baked light still flickers
  with the flames.
- A set with light baked by Blender's Cycles, for the night, the power cut
  and the morning; water that mirrors it; people and animals on skeletons,
  with shadows from the fire.
- The 3D picture is 400x240, or 320x192 in the crowded shots. The PPA scales
  it to the 800x480 panel, and puts the words and the logo on top at full
  resolution (`port-kit`'s `tpk_display` overlay hook).
- The fire glows over what is round it, the hot air above it wavers, mist
  lies on the field in the morning, and rings spread over the pond during
  the party. The glow and the mist are blended 8 pixels at a time with the
  chip's vector instructions (PIE).
- Music streams from the SD card (IMA ADPCM).

On the badge: 27 frames a second on average over the whole story.

The first show, with a camp that builds up on the beat, is still inside: it
plays when the story's files are not on the card.

## Install

1. Put `com.annejan.ponycamp2027` from the zip of the
   [latest release](https://github.com/annejan/ponycamp-demo-2027/releases/latest)
   in `/sd/apps/` on the SD card.
2. Unzip the [data](https://annejan.com/media/ponycamp2027.zip) in the root
   of the card.
3. Start "PonyCamp demo 2027" from the launcher.

It is not in the badge's app repository.

## Build

The badge (ESP-IDF 6.0.2, badge-bsp 2.0.3):

    git submodule update --init
    make build DEVICE=tanmatsu
    make install DEVICE=tanmatsu

Press F, at any moment, to leave the film and fly over the field yourself
while the last party goes round and round; F again goes back to where the film
was. W, A, S, D and the arrows fly and turn, space and C go up and down, E and
Q look up and down. On the badge a USB mouse or a USB gamepad works too (Start
lands). Go easy on the pony: she is shy.

The fire crackles, and the animals have their say: all of it made by code on
the badge (`src/sfx.c`), over the song.

The desktop (SDL2), same C code:

    make -C desktop
    ./desktop/story               # the story; F flies, Esc quits
    ./desktop/ponycamp            # the first show
    ./desktop/ponycamp --bench 600

## Data

The data is not in this repository. For the story, download
[ponycamp2027.zip](https://annejan.com/media/ponycamp2027.zip) (12.5 MB):

- The badge: unzip it in the root of the SD card. That makes
  `/sd/ponycamp/story/`.
- The desktop: put the files of its `ponycamp/story/` in `data/story/`.

The first show's data is not in the zip. Put it in `data/` for the desktop,
and in `/sd/ponycamp/` on the badge's SD card:

| File | From |
|---|---|
| `camp.bin` | `blender -b --factory-startup --python tools/glb2blob.py -- data/camp.bin pauw.glb:1000 geit.glb:1200 paard.glb:1200 caravan.glb:1500 cavia.glb:800 bitterbal.glb:300:73421c` (the models of [Martin](https://github.com/annejan/martin)) |
| `defeest.ov` | `tools/img2ov.py` from the deFEEST logo |
| `music.wav` | a song as IMA ADPCM WAV, 22050 Hz mono |
| `music.map` | the song's map, from `maps/` |

To make the story's files yourself: `set.bin`,
`dark.bin` and `dawn.bin` (`tools/camp/scene.py` and `bake.py` in Blender,
then `pack.py`), `crew.bin` (`tools/camp/crew.py`), `defeest.ov` and
`music.wav`.

Without a song map the first show runs its default 60 s timeline.

## Licences

The code is MIT. small3dlib (`third_party/`) is CC0. The Rye font (`tools/fonts/`, and the
font headers made from it) is OFL-1.1. See `LICENSES/`.
