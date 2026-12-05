#!/usr/bin/env python3
"""Write the benchmark's test MIDI: about 30 s of sustained chords, fast
passages and full releases. Three channels: 1 and 2 for the manuals, 3 for
the pedal.

    make-test-midi.py out.mid
"""
import struct
import sys

PPQ = 480
TEMPO = 500000  # 120 bpm: a beat is 0.5 s


def vlq(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.append((n & 0x7F) | 0x80)
        n >>= 7
    return bytes(reversed(out))


def seconds(t):
    return int(round(t * 2 * PPQ))


events = []  # (tick, order, bytes)


def note(ch, key, t_on, t_off, vel=90):
    events.append((seconds(t_on), 1, bytes([0x90 | (ch - 1), key, vel])))
    events.append((seconds(t_off), 0, bytes([0x80 | (ch - 1), key, 0])))


def chord(ch, keys, t_on, t_off, vel=90):
    for i, k in enumerate(keys):
        note(ch, k, t_on + 0.01 * i, t_off, vel)


# 0-4.5: C major, held, then released into silence
chord(1, [60, 64, 67, 72], 0.0, 3.8)
chord(2, [55, 64, 79], 0.0, 3.8)
note(3, 36, 0.0, 3.8)
# 5-9.5: A minor
chord(1, [57, 60, 64, 69], 5.0, 8.8)
chord(2, [52, 60, 76], 5.0, 8.8)
note(3, 33, 5.0, 8.8)
# 10-15: F chord held under a fast scale run (16 notes a second)
chord(1, [53, 57, 60, 65], 10.0, 14.6)
note(3, 29, 10.0, 14.6)
scale = [65, 67, 69, 70, 72, 74, 76, 77, 79, 77, 76, 74, 72, 70, 69, 67]
t = 10.5
i = 0
while t < 14.0:
    note(2, scale[i % len(scale)] + (12 if (i // 16) % 2 else 0), t, t + 0.0625 * 0.9, 80 + (i % 4) * 8)
    t += 0.0625
    i += 1
# 16-18: G7 into the final chord, then everything released at 22.5
chord(1, [55, 59, 62, 65, 71], 16.0, 17.9)
note(3, 31, 16.0, 17.9)
chord(1, [48, 55, 60, 64, 67, 72, 76], 18.0, 22.5, 105)
chord(2, [48, 60, 64, 67, 72, 79, 84], 18.0, 22.5, 105)
chord(3, [], 18.0, 22.5)
note(3, 36, 18.0, 22.5, 105)
note(3, 24, 18.0, 22.5, 105)
# 24-26: a short staccato figure, then the tail runs out to 30 s
for k, key in enumerate([72, 76, 79, 84, 79, 76, 72]):
    note(2, key, 24.0 + 0.25 * k, 24.0 + 0.25 * k + 0.2, 85)
note(1, 60, 24.0, 26.2)
events.sort(key=lambda e: (e[0], e[1]))
track = bytearray()
track += vlq(0) + b"\xff\x51\x03" + struct.pack(">I", TEMPO)[1:]
last = 0
for tick, _, data in events:
    track += vlq(tick - last) + data
    last = tick
track += vlq(seconds(30.0) - last) + b"\xff\x2f\x00"
smf = b"MThd" + struct.pack(">IHHH", 6, 0, 1, PPQ) + b"MTrk" + struct.pack(">I", len(track)) + bytes(track)
with open(sys.argv[1], "wb") as f:
    f.write(smf)
print("wrote", sys.argv[1], "30 s,", sum(1 for e in events if e[2][0] & 0xF0 == 0x90), "notes")
