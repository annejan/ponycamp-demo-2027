#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The show's party track: country house at 128 beats a minute, 32 bars of
# exactly 60 s that loop, in A minor (Am F C G). Four-on-the-floor kick,
# claps, open hats on the off-beat, a pumping bass and supersaw chords, a
# banjo hook from a Karplus-Strong string, and a cowbell in the drop.
#
#   bars  1-4   intro: filtered chords, hats, a riser       ( 0.0 - 7.5 s)
#   bars  5-8   the kick and the bass come in                ( 7.5 - 15 s)
#   bars  9-16  the groove with the banjo hook               (15 - 30 s)
#   bars 17-20  breakdown, a snare roll builds up             (30 - 37.5 s)
#   bars 21-28  the drop: everything and the cowbell          (37.5 - 52.5 s)
#   bars 29-32  outro into the loop                           (52.5 - 60 s)
#
# Every sound is made here; nothing is sampled. Writes 16-bit mono PCM;
# make the badge's file with ffmpeg (IMA ADPCM, a quarter of the size):
#
#   tools/make_party.py party.wav
#   ffmpeg -i party.wav -ar 22050 -ac 1 -c:a adpcm_ima_wav data/music.wav
import sys
import wave

import numpy as np
from scipy import signal

RATE = 22050
BPM = 128
BEAT = 60.0 / BPM
BAR = 4 * BEAT
STEP = BEAT / 4  # a sixteenth
BARS = 32
N = int(round(BARS * BAR * RATE))
rng = np.random.default_rng(2027)

NOTE = {n: i for i, n in enumerate("C C# D D# E F F# G G# A A# B".split())}


def hz(name):
    """'A3' -> 220.0"""
    pitch, octave = name[:-1], int(name[-1])
    return 440.0 * 2 ** ((NOTE[pitch] + 12 * (octave + 1) - 69) / 12)


def t_of(bar, step=0.0):
    return int(round((bar * BAR + step * STEP) * RATE))


def add(track, at, sound):
    end = min(N, at + len(sound))
    if at < N:
        track[at:end] += sound[: end - at]


def env(n, attack, decay):
    t = np.arange(n) / RATE
    a = np.minimum(1.0, t / max(attack, 1e-4))
    return a * np.exp(-t / decay)


def lowpass(x, f, q=0.7):
    b, a = signal.iirfilter(2, f / (RATE / 2), btype="low", ftype="butter")
    return signal.lfilter(b, a, x)


def highpass(x, f):
    b, a = signal.iirfilter(2, f / (RATE / 2), btype="high", ftype="butter")
    return signal.lfilter(b, a, x)


def bandpass(x, lo, hi):
    b, a = signal.iirfilter(2, [lo / (RATE / 2), hi / (RATE / 2)], btype="band", ftype="butter")
    return signal.lfilter(b, a, x)


def saw(f, n, phase=0.0):
    t = np.arange(n) / RATE
    return 2.0 * ((t * f + phase) % 1.0) - 1.0


# --------------------------------------------------------------- sounds


def kick():
    n = int(0.35 * RATE)
    t = np.arange(n) / RATE
    f = 48 + 140 * np.exp(-t / 0.035)
    body = np.sin(2 * np.pi * np.cumsum(f) / RATE) * np.exp(-t / 0.16)
    # a small speaker plays little below 300 Hz: drive it, so its
    # harmonics carry the thump, and give it a click
    body = np.tanh(body * 2.2)
    click = bandpass(rng.uniform(-1, 1, n), 1500, 5000) * np.exp(-t / 0.004)
    return body * 0.9 + click * 0.5


def clap():
    n = int(0.25 * RATE)
    t = np.arange(n) / RATE
    noise = bandpass(rng.uniform(-1, 1, n), 900, 3500)
    e = np.exp(-t / 0.09)
    for burst in (0.0, 0.011, 0.022):  # three hands, a little apart
        e += np.where(t >= burst, np.exp(-(t - burst) / 0.006), 0) * 1.5
    return noise * e * 0.45


def hat(open_=False):
    n = int((0.18 if open_ else 0.05) * RATE)
    t = np.arange(n) / RATE
    noise = highpass(rng.uniform(-1, 1, n), 7000)
    return noise * np.exp(-t / (0.06 if open_ else 0.012)) * (0.32 if open_ else 0.22)


def snare():
    n = int(0.18 * RATE)
    t = np.arange(n) / RATE
    tone = np.sin(2 * np.pi * 190 * t) * np.exp(-t / 0.05)
    noise = bandpass(rng.uniform(-1, 1, n), 1200, 7000) * np.exp(-t / 0.07)
    return (tone * 0.5 + noise) * 0.5


def cowbell():
    n = int(0.3 * RATE)
    t = np.arange(n) / RATE
    sq = np.sign(np.sin(2 * np.pi * 562 * t)) + np.sign(np.sin(2 * np.pi * 845 * t))
    return bandpass(sq, 500, 3000) * env(n, 0.001, 0.07) * 0.22


def banjo(f, dur):
    """A plucked string (Karplus-Strong), bright and short"""
    n = int(dur * RATE)
    period = max(2, int(round(RATE / f)))
    buf = list(rng.uniform(-1, 1, period))
    out = np.empty(n)
    for i in range(n):
        j = i % period
        a, b = buf[j], buf[(j + 1) % period]
        out[i] = a
        buf[j] = (0.62 * a + 0.38 * b) * 0.993
    # the banjo's twang: a ring at 1.6 kHz
    return (out + bandpass(out, 1200, 2400) * 1.2) * 0.4


def supersaw(freqs, dur, cutoff):
    n = int(dur * RATE)
    x = np.zeros(n)
    for f in freqs:
        for d in (-0.12, -0.05, 0.0, 0.05, 0.12):
            x += saw(f * 2 ** (d / 12), n, rng.uniform())
    x /= len(freqs) * 5
    x = lowpass(x, cutoff)
    return x * env(n, 0.005, dur * 0.9)


def bass_note(f, dur):
    n = int(dur * RATE)
    x = saw(f, n) * 0.6 + np.sign(np.sin(2 * np.pi * f * np.arange(n) / RATE)) * 0.4
    x = lowpass(x, 1400)
    return np.tanh(x * 1.5) * env(n, 0.003, dur * 0.7) * 0.42


# --------------------------------------------------------------- the song

CHORDS = [  # a bar each, around: Am F C G
    ("A", ["A3", "C4", "E4"], "A2"),
    ("F", ["F3", "A3", "C4"], "F2"),
    ("C", ["G3", "C4", "E4"], "C3"),
    ("G", ["G3", "B3", "D4"], "G2"),
]

# The banjo hook: two bars, in sixteenths (step, note, length in steps),
# over Am F and then over C G: a roll that climbs and a call that answers
HOOK = [
    [(0, "A4", 2), (2, "C5", 1), (3, "E5", 2), (6, "A4", 1), (7, "C5", 2), (10, "E5", 1), (11, "G5", 2),
     (14, "E5", 2)],
    [(0, "F4", 2), (2, "A4", 1), (3, "C5", 2), (6, "F5", 2), (8, "E5", 1), (9, "C5", 1), (10, "A4", 2),
     (13, "C5", 1), (14, "D5", 2)],
    [(0, "E5", 2), (2, "G4", 1), (3, "C5", 2), (6, "E5", 1), (7, "G5", 3), (10, "E5", 1), (11, "C5", 2),
     (14, "D5", 2)],
    [(0, "B4", 2), (2, "D5", 1), (3, "G5", 3), (7, "D5", 1), (8, "B4", 2), (10, "G4", 2), (12, "A4", 1),
     (13, "B4", 1), (14, "D5", 2)],
]


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "party.wav"
    drums = np.zeros(N)
    music = np.zeros(N)  # pumped by the kick
    lead = np.zeros(N)
    fx = np.zeros(N)
    K, C, H, O, S, B = kick(), clap(), hat(), hat(True), snare(), cowbell()

    for bar in range(BARS):
        name, chord, root = CHORDS[bar % 4]
        intro = bar < 4
        groove = 4 <= bar < 16 or 20 <= bar < 32
        breakdown = 16 <= bar < 20
        drop = 20 <= bar < 28
        outro = bar >= 28

        # drums
        for beat in range(4):
            if groove:
                add(drums, t_of(bar, beat * 4), K)
            if (groove and bar >= 8) and beat in (1, 3):
                add(drums, t_of(bar, beat * 4), C)
            if not breakdown or bar >= 18:
                add(drums, t_of(bar, beat * 4 + 2), O if bar >= 8 else H * 0.7)
            if groove and bar >= 8:
                for s in (1, 3):
                    add(drums, t_of(bar, beat * 4 + s), H * 0.6)
            if drop and beat in (1, 3):
                add(drums, t_of(bar, beat * 4 + 2), B)
                add(drums, t_of(bar, beat * 4 + 3), B * 0.6)
        if breakdown and bar >= 18:  # the snare roll: eighths, then sixteenths
            steps = range(0, 16, 2) if bar == 18 else range(16)
            for s in steps:
                gain = 0.35 + 0.65 * ((bar - 18) * 16 + s) / 32
                add(drums, t_of(bar, s), S * gain)

        # chords: off-beat stabs in the groove, long pads elsewhere
        freqs = [hz(n) for n in chord]
        if intro or breakdown:
            cutoff = 500 + 2500 * ((bar % 4) + 1) / 4 if intro else 1200
            add(music, t_of(bar), supersaw(freqs, BAR, cutoff) * 0.9)
        else:
            for beat in range(4):
                add(music, t_of(bar, beat * 4 + 2), supersaw(freqs, STEP * 1.6, 3800 if drop else 2600) * 1.1)

        # bass: off-beat eighths, the root, an octave up on the last one
        if groove:
            r = hz(root)
            for beat in range(4):
                f = r * (2 if beat == 3 and bar % 2 else 1)
                add(music, t_of(bar, beat * 4 + 2), bass_note(f, STEP * 1.8))
                if drop or outro:
                    add(music, t_of(bar, beat * 4 + 3), bass_note(r, STEP * 0.9) * 0.7)

        # the banjo hook
        if 8 <= bar < 16 or drop or (breakdown and bar < 18):
            for step, note, length in HOOK[bar % 4]:
                add(lead, t_of(bar, step), banjo(hz(note), STEP * length + 0.15))

    # The riser into the groove (bar 4) and into the drop (bar 20)
    for end_bar, bars in ((4, 2), (20, 2)):
        n = t_of(bars)
        t = np.arange(n) / n
        noise = rng.uniform(-1, 1, n)
        swept = np.zeros(n)
        for i in range(0, n, 512):  # a band that climbs
            seg = noise[max(0, i - 1024): i + 512]
            f = 400 + 6000 * (i / n) ** 2
            swept[i: i + 512] = bandpass(seg, f, min(f * 1.6, RATE / 2 - 100))[-len(swept[i: i + 512]):]
        add(fx, t_of(end_bar - bars), swept * t ** 2 * 0.35)
    # a crash at the drop and at the groove
    for bar in (4, 8, 20, 28):
        n = int(1.5 * RATE)
        add(fx, t_of(bar), highpass(rng.uniform(-1, 1, n), 4000) * env(n, 0.001, 0.5) * 0.25)

    # Sidechain: everything but the drums ducks under each kick
    pump = np.ones(N)
    t = np.arange(int(BEAT * RATE)) / RATE
    shape = 1.0 - 0.75 * np.exp(-t / 0.07)
    for bar in range(BARS):
        if 4 <= bar < 16 or 20 <= bar < 32:
            for beat in range(4):
                at = t_of(bar, beat * 4)
                pump[at: at + len(shape)] = shape[: N - at]

    mix = drums * 0.9 + (music + lead * 0.8) * pump + fx
    mix = np.tanh(mix * 1.4)
    mix *= 0.89 / np.max(np.abs(mix))
    pcm = (mix * 32767).astype("<i2")
    with wave.open(out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())
    print(f"{out}: {N / RATE:.2f} s at {BPM} bpm, {BARS} bars")


if __name__ == "__main__":
    main()
