#!/usr/bin/env python3
"""Fill a Hauptwerk organ definition with plausible samples, to load and play a
set at its full size without its recordings.

Every sample the definition names is written under the organ's folder, at the
path the player looks for it (OrganInstallationPackages/<package>/<file>):
attacks as a tone at the pipe's pitch, a few harmonics with a little noise,
with a seamless sustain loop in a smpl chunk; releases as a decaying tail.
Files already there are kept, so a run can be resumed.

  fill-set.py <definition> <organ root> [--seconds 4] [--release 1.5]
              [--rate 48000] [--bits 24] [--channels 2] [--jobs N] [--limit N]

<organ root> is the folder that holds OrganDefinitions/ and
OrganInstallationPackages/. Needs numpy.
"""
import argparse
import os
import struct
import sys
import xml.etree.ElementTree as ET
from concurrent.futures import ProcessPoolExecutor

import numpy as np


def rows(root, table):
    for lst in root.iter():
        if lst.tag.lower() == "objectlist" and lst.get("ObjectType") == table:
            for row in lst:
                yield row


def field(row, full, code):
    e = row.find(full)
    if e is None and code is not None:
        e = row.find(code)
    return (e.text or "").strip() if e is not None else ""


def field_int(row, full, code, default=0):
    v = field(row, full, code)
    try:
        return int(round(float(v)))
    except ValueError:
        return default


def read_definition(path):
    """(relative path, MIDI note, is attack) for every sample file named."""
    root = ET.parse(path).getroot()
    samples = {}
    for r in rows(root, "Sample"):
        sid = field_int(r, "SampleID", "a")
        pkg = field(r, "InstallationPackageID", "b")
        name = field(r, "SampleFilename", "c").replace("\\", "/")
        note = field_int(r, "Pitch_NormalMIDINoteNumber", "f", 0)
        if sid and name:
            samples[sid] = (pkg, name, note)
    pipe_note = {field_int(r, "PipeID", "a"): field_int(r, "NormalMIDINoteNumber", "d", 60)
                 for r in rows(root, "Pipe_SoundEngine01")}
    layer_pipe = {field_int(r, "LayerID", "a"): field_int(r, "PipeID", "b")
                  for r in rows(root, "Pipe_SoundEngine01_Layer")}
    role = {}  # SampleID -> (note, attack?)
    for table, attack in (("Pipe_SoundEngine01_AttackSample", True), ("Pipe_SoundEngine01_ReleaseSample", False)):
        for r in rows(root, table):
            sid = field_int(r, "SampleID", "c")
            note = pipe_note.get(layer_pipe.get(field_int(r, "LayerID", "b")), 60)
            if sid not in role or attack:
                role[sid] = (note, attack)
    out = {}
    for sid, (pkg, name, note) in samples.items():
        pipe, attack = role.get(sid, (60, True))
        rel = os.path.join("OrganInstallationPackages", pkg.zfill(6), name)
        out[rel] = (note if note > 0 else pipe, attack)
    return out


def tone(note, frames, rate, channels, rng):
    hz = 440.0 * 2.0 ** ((note - 69) / 12.0)
    t = np.arange(frames) / rate
    x = np.zeros(frames)
    for h in range(1, 7):
        if hz * h >= rate / 2:
            break
        x += (0.6 / h) * np.sin(2 * np.pi * hz * h * t + rng.uniform(0, 2 * np.pi))
    x += 0.01 * rng.standard_normal(frames)
    out = np.empty((frames, channels))
    for c in range(channels):
        out[:, c] = x * (1.0 - 0.1 * c)
    return out, hz


def pcm(data, bits):
    peak = float(2 ** (bits - 1) - 1)
    v = np.clip(np.round(data * 0.3 * peak), -peak, peak).astype("<i4")
    if bits == 16:
        return v.astype("<i2").tobytes()
    b = v.view(np.uint8).reshape(-1, 4)[:, :3]
    return b.tobytes()


def wav(path, data, rate, bits, loop=None):
    channels = data.shape[1]
    body = pcm(data, bits)
    fmt = struct.pack("<HHIIHH", 1, channels, rate, rate * channels * bits // 8, channels * bits // 8, bits)
    chunks = b"fmt " + struct.pack("<I", len(fmt)) + fmt
    if loop is not None:
        smpl = struct.pack("<9I", 0, 0, 1_000_000_000 // rate, 60, 0, 0, 0, 1, 0)
        smpl += struct.pack("<6I", 0, 0, loop[0], loop[1] - 1, 0, 0)
        chunks += b"smpl" + struct.pack("<I", len(smpl)) + smpl
    chunks += b"data" + struct.pack("<I", len(body)) + body
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".part"
    with open(tmp, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WAVE" + chunks)
    os.replace(tmp, path)


def make(job):
    path, note, attack, a = job
    if os.path.exists(path):
        return 0
    rng = np.random.default_rng(abs(hash(path)) % (2 ** 32))
    if attack:
        frames = int(a.seconds * a.rate)
        data, hz = tone(note, frames, a.rate, a.channels, rng)
        env = np.minimum(1.0, np.arange(frames) / (0.05 * a.rate))
        data *= env[:, None]
        # A loop of whole cycles over the second half, so it is seamless.
        period = a.rate / hz
        start = frames // 2
        cycles = max(1, int((frames - start) / period))
        end = start + int(round(cycles * period))
        end = min(end, frames)
        wav(path, data[:end], a.rate, a.bits, loop=(start, end))
    else:
        frames = int(a.release * a.rate)
        data, _ = tone(note, frames, a.rate, a.channels, rng)
        data *= np.exp(-np.arange(frames) / (0.3 * a.rate))[:, None]
        wav(path, data, a.rate, a.bits)
    return os.path.getsize(path)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("definition")
    p.add_argument("root")
    p.add_argument("--seconds", type=float, default=4.0)
    p.add_argument("--release", type=float, default=1.5)
    p.add_argument("--rate", type=int, default=48000)
    p.add_argument("--bits", type=int, default=24, choices=(16, 24))
    p.add_argument("--channels", type=int, default=2)
    p.add_argument("--jobs", type=int, default=os.cpu_count())
    p.add_argument("--limit", type=int, default=0)
    a = p.parse_args()

    files = read_definition(a.definition)
    jobs = []
    skipped = 0
    for rel, (note, attack) in sorted(files.items()):
        if not rel.lower().endswith(".wav"):
            skipped += 1
            continue
        jobs.append((os.path.join(a.root, rel), note, attack, a))
    if a.limit:
        jobs = jobs[: a.limit]
    attacks = sum(1 for j in jobs if j[2])
    print(f"{len(jobs)} samples to write ({attacks} attacks, {len(jobs) - attacks} releases); "
          f"{skipped} not WAV, left out", flush=True)
    total = 0
    with ProcessPoolExecutor(max_workers=a.jobs) as pool:
        for i, size in enumerate(pool.map(make, jobs, chunksize=16), 1):
            total += size
            if i % 2000 == 0:
                print(f"  {i} of {len(jobs)}, {total / 2**30:.1f} GB written", flush=True)
    print(f"done: {total / 2**30:.1f} GB written", flush=True)


if __name__ == "__main__":
    sys.exit(main())
