# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Cuts the song to the story: the goat bites and the music dies with the
word "light", crickets in the dark, a shorter silence, birds in the morning.

    python3 tools/camp/song.py take.wav out.wav

Needs ffmpeg. The times are those of take a1 (seed 5101); see NOTES.md.
"""

import subprocess
import sys

import numpy as np

SR = 48000
src, dst = sys.argv[1:3]
x = np.frombuffer(subprocess.run(["ffmpeg", "-v", "error", "-i", src, "-ar", str(SR), "-ac", "2", "-f", "f32le", "-"], capture_output=True, check=True).stdout,
                  np.float32).reshape(-1, 2).copy()
rng = np.random.default_rng(8)
at = lambda s: int(round(s * SR))


def fade(y, a=0.0, b=0.0):
    y = y.copy()
    if a:
        y[:at(a)] *= np.linspace(0, 1, at(a))[:, None]
    if b:
        y[-at(b):] *= np.linspace(1, 0, at(b))[:, None]
    return y


def place(out, y, t, gain=1.0):
    i = at(t)
    n = min(len(y), len(out) - i)
    out[i:i + n] += y[:n] * gain


LEAD = 5.0   # crickets and the title, before the first note
CUT = 86.36  # the end of "light"
stop = 1.1   # the turntable without power: slower and slower
n = at(stop)
u = np.arange(n) / SR
pos = CUT * SR + (u - u * u / (2 * stop)) * SR
i = pos.astype(int)
f = (pos - i)[:, None]
tape = (x[i] * (1 - f) + x[i + 1] * f) * np.linspace(1, 0.35, n)[:, None]
x = np.concatenate([np.zeros((at(LEAD), 2), np.float32), x])  # from here on all is LEAD later
CUT += LEAD
voice_at = CUT + stop + 1.7
voice = fade(x[at(LEAD + 91.45):at(LEAD + 94.15)], 0.03, 0.15)
hoof_src = LEAD + 100.70  # the first stamp
hoof_at = voice_at + 2.7 + 3.3
tail = x[at(hoof_src):]
end = hoof_at + len(tail) / SR
total = end + 7.0
out = np.zeros((at(total), 2), np.float32)
place(out, fade(x[:at(CUT)], 0, 0.004), 0)
place(out, fade(tape, 0.004, 0.02), CUT)
place(out, voice, voice_at)
place(out, fade(tail, 0.004, 1.5), hoof_at)


def crickets(seconds):
    t = np.arange(at(seconds)) / SR
    y = np.zeros((len(t), 2))
    for k, (hz, rate, pan, g) in enumerate(((4150, 2.3, .25, 1), (4480, 1.9, .8, .8), (3900, 2.7, .55, .5), (5100, 1.4, .1, .4))):
        ph = (t * rate + k * .37) % 1
        env = np.where(ph < .42, np.abs(np.sin(np.pi * ph / .14)) ** 1.5, 0) * (0.75 + 0.25 * np.sin(t * .8 + k))
        s = np.sin(2 * np.pi * hz * t + 0.6 * np.sin(2 * np.pi * 31 * t)) * env * g
        y += np.stack([s * (1 - pan), s * pan], 1)
    return y.astype(np.float32)


def birds(seconds):
    y = np.zeros((at(seconds), 2), np.float32)
    t = 0.3
    while t < seconds - 1:
        kind, pan, g = rng.integers(0, 3), rng.random(), rng.uniform(.35, 1)
        for j in range(int(rng.integers(2, 7))):
            d = rng.uniform(.06, .16)
            q = np.arange(at(d)) / SR
            f0 = (2600, 3400, 4300)[kind] * rng.uniform(.92, 1.08)
            sweep = (900, -1200, 1500)[kind] * rng.uniform(.6, 1.2)
            s = np.sin(2 * np.pi * (f0 * q + sweep * q * q / (2 * d) + 60 / (2 * np.pi * 28) * np.sin(2 * np.pi * 28 * q))) * np.sin(np.pi * q / d) ** 1.3 * g
            i0 = at(t)
            if i0 + len(s) < len(y):
                y[i0:i0 + len(s), 0] += s * (1 - pan)
                y[i0:i0 + len(s), 1] += s * pan
            t += d + rng.uniform(.02, .09)
        t += rng.uniform(.15, .9)
    return y


place(out, fade(crickets(LEAD + 9), 1.5, 6), 0, 0.035)
place(out, fade(crickets(hoof_at - CUT + 1.0), 1.0, 3.0), CUT + 0.9, 0.045)
morning = LEAD + 162.9 - hoof_src + hoof_at
place(out, fade(birds(total - morning), 3.0, 3.0), morning, 0.050)
out *= 0.89 / np.abs(out).max()
# the badge's: small; and a good one for the videos
subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "f32le", "-ar", str(SR), "-ac", "2", "-i", "-", "-ar", "22050", "-ac", "1", "-c:a", "adpcm_ima_wav", dst,
                "-ar", "48000", "-ac", "2", dst.rsplit(".", 1)[0] + ".flac"], input=out.astype("<f4").tobytes(), check=True)
print(f"cut {CUT}, voice {voice_at:.2f}, first stamp {hoof_at:.2f}, the take is {hoof_at - hoof_src + LEAD:+.2f} s later there, morning {morning:.2f}, length {total:.2f}")
