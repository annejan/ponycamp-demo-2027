#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# A stand-in tune for the show until a real track is chosen: 60 s of
# boom-chick country in G at 112 beats a minute (28 bars), plucked strings
# from a Karplus-Strong delay line. Writes 16-bit mono PCM; make the badge's
# file with ffmpeg (IMA ADPCM, a quarter of the size):
#
#   tools/make_tune.py tune.wav
#   ffmpeg -i tune.wav -ar 22050 -ac 1 -c:a adpcm_ima_wav data/music.wav
import math
import random
import struct
import sys
import wave

RATE = 22050
BPM = 112
BEAT = 60.0 / BPM
LENGTH = 60.0

NOTE = {n: i for i, n in enumerate("C C# D D# E F F# G G# A A# B".split())}


def freq(name, octave):
    return 440.0 * 2 ** ((NOTE[name] + 12 * (octave + 1) - 69) / 12)


def pluck(f, dur, bright=0.5, gain=0.5):
    n = int(dur * RATE)
    period = max(2, int(RATE / f))
    buf = [random.uniform(-1, 1) for _ in range(period)]
    out = []
    for i in range(n):
        a = buf[i % period]
        b = buf[(i + 1) % period]
        buf[i % period] = (a * bright + b * (1 - bright)) * 0.996
        out.append(a * gain)
    return out


CHORDS = {  # root, fifth, and the notes of the strum
    "G": (("G", 1), ("D", 2), [("G", 3), ("B", 3), ("D", 4), ("G", 4)]),
    "C": (("C", 2), ("G", 2), [("C", 4), ("E", 4), ("G", 4), ("C", 5)]),
    "D": (("D", 2), ("A", 2), [("D", 4), ("F#", 4), ("A", 4), ("D", 5)]),
}
PROGRESSION = "G G C G D D G G G G C C G D G G".split()
MELODY = [  # (beat in the 16-bar phrase, note, octave, beats)
    (0, "B", 4, 1), (1, "D", 5, 1), (2, "G", 5, 1.5), (3.5, "E", 5, 0.5),
    (4, "D", 5, 2), (6, "B", 4, 2), (8, "C", 5, 1), (9, "E", 5, 1), (10, "G", 5, 2),
    (12, "D", 5, 1), (13, "B", 4, 1), (14, "G", 4, 2), (16, "A", 4, 1), (17, "B", 4, 1),
    (18, "C", 5, 1), (19, "D", 5, 1), (20, "F#", 5, 2), (22, "A", 5, 2), (24, "G", 5, 3),
    (28, "D", 5, 1), (29, "B", 4, 1), (30, "G", 4, 2),
]


def main():
    random.seed(2027)
    total = int(LENGTH * RATE)
    mix = [0.0] * (total + RATE * 2)

    def add(samples, at):
        start = int(at * RATE)
        for i, v in enumerate(samples):
            if start + i < len(mix):
                mix[start + i] += v

    bars = int(LENGTH / (BEAT * 4))
    for bar in range(bars):
        root, fifth, strum = CHORDS[PROGRESSION[bar % len(PROGRESSION)]]
        t = bar * 4 * BEAT
        add(pluck(freq(*root), BEAT * 1.6, 0.3, 0.55), t)
        add(pluck(freq(*fifth), BEAT * 1.6, 0.3, 0.45), t + 2 * BEAT)
        for b in (1, 3):
            for k, n in enumerate(strum):
                add(pluck(freq(*n), BEAT * 0.9, 0.55, 0.16), t + b * BEAT + k * 0.012)
        if bar >= 4:  # the tune comes in after the first phrase
            phrase = ((bar - 4) % 8) * 4
            for beat, name, octave, beats in MELODY:
                if phrase <= beat < phrase + 4:
                    add(pluck(freq(name, octave), BEAT * beats + 0.3, 0.7, 0.32), t + (beat - phrase) * BEAT)
    # fade the last two seconds, so that the loop starts again cleanly
    for i in range(total):
        left = (total - i) / RATE
        if left < 2:
            mix[i] *= left / 2
    peak = max(abs(v) for v in mix[:total]) or 1
    with wave.open(sys.argv[1], "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(v / peak * 26000)) for v in mix[:total]))


if __name__ == "__main__":
    main()
