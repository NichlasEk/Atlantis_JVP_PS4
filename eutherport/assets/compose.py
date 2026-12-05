"""Compose Sounding Line, a four-voice score made from synthesized one-shots."""

import math
import random
import struct
from pathlib import Path

assets = Path(__file__).parent
rng = random.Random(1901)
sin = math.sin
tau = math.tau
samples = []


def synth(name, count, volume, wave):
    pcm = bytes(
        round(max(-1, min(1, wave(i, i / count))) * 120) % 256 for i in range(count)
    )
    samples.append((name.encode(), volume, pcm))


synth(
    "Pressure bell",
    12288,
    42,
    lambda i, t: (
        min(i / 48, 1)
        * math.exp(-5 * t)
        * (
            0.62 * sin(tau * i / 32)
            + 0.28 * sin(tau * i / 32 * 2.013) * math.exp(-4 * t)
            + 0.1 * sin(tau * i / 32 * 3.94)
        )
    ),
)
synth(
    "Deep hull",
    8192,
    55,
    lambda i, t: (
        min(i / 80, 1)
        * math.exp(-4 * t)
        * (0.8 * sin(tau * i / 64) + 0.2 * sin(tau * i / 32))
    ),
)
synth(
    "Breathing glass",
    16384,
    28,
    lambda i, t: (
        min(i / 1400, 1)
        * math.exp(-3 * t)
        * (
            0.46 * sin(tau * i / 32)
            + 0.32 * sin(tau * i / 32 * 1.005)
            + 0.2 * sin(tau * i / 32 * 1.5)
        )
    ),
)
synth(
    "Ballast drum",
    3600,
    60,
    lambda i, t: math.exp(-7 * t) * sin(80 * t + 13 * (1 - math.exp(-20 * t))),
)
synth("Copper brush", 2200, 28, lambda i, t: rng.uniform(-1, 1) * math.exp(-8 * t))
patterns = bytearray(8 * 1024)


def note(p, r, c, inst, midi, fx=0, arg=0):
    period = round(3546894.6 / (32 * 440 * 2 ** ((midi - 69) / 12)))
    off = 1024 * p + 16 * r + 4 * c
    patterns[off : off + 4] = bytes([period >> 8, period & 255, inst << 4 | fx, arg])


roots = [62, 58, 65, 60, 62, 55, 58, 60]
leads = [
    (0, 7, 10, 5, 2, 7),
    (7, 12, 9, 5, 4, 0),
    (0, 4, 7, 12, 9, 7),
    (7, 2, 5, 9, 7, 2),
]
for p, root in enumerate(roots):
    third = 3 if p in (0, 3, 4, 5, 7) else 4
    for bar in range(4):
        row = 16 * bar
        note(
            p, row, 1, 2, root, 15 if p == bar == 0 else 0, 116 if p == bar == 0 else 0
        )
        note(p, row + 10, 1, 2, root + (7 if bar % 2 else 0))
        note(p, row, 2, 3, root + (third if bar % 2 else 7))
        for t in (0, 8):
            note(p, row + t, 3, 4, 62)
        for t in (4, 12, 14):
            note(p, row + t, 3, 5, 70 if t == 14 else 65)
        for j, t in enumerate((2, 6, 9, 12)):
            if (bar + j + p) % 5:
                note(p, row + t, 0, 1, root + 12 + leads[p % 4][(bar + j) % 6])
head = bytearray(1084)
head[:13] = b"Sounding Line"
for n, (name, volume, pcm) in enumerate(samples):
    off = 20 + 30 * n
    head[off : off + len(name)] = name
    head[off + 22 : off + 30] = struct.pack(">HBBHH", len(pcm) // 2, 0, volume, 0, 1)
head[950:952] = bytes((8, 0))
head[952:960] = bytes(range(8))
head[1080:1084] = b"M.K."
(assets / "sounding-line.mod").write_bytes(
    head + patterns + b"".join(s[2] for s in samples)
)
