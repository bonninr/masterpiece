#!/usr/bin/env python3
"""Listening clips for the matrix's result (#1469).

    make-clips.py <outdir> [--seconds 10] [--trials 6] [--seed N]

For each codec: its smallest transparent level and the first detectable one
below it (from results.tsv), as 24-bit FLAC excerpts of the render, 10 s
long: the last chord of the piece from a second before it, and its release.
Each codec excerpt is level-matched to the reference (equal rms over the
excerpt). Written to <outdir>/clips:

  ref.flac                          the reference excerpt
  <codec>_<level>.flac              the codec's excerpt
  abx/<codec>_<level>/A.flac        the reference (known)
  abx/<codec>_<level>/B.flac        the codec (known)
  abx/<codec>_<level>/X_01.flac ... each the reference or the codec, at random
  abx-answers.txt                   which X is which: keep it unread

The answers are not in the abx folders.
"""
import argparse
import csv
import os
import random
import shutil

import numpy as np
import soundfile as sf

ap = argparse.ArgumentParser()
ap.add_argument("outdir")
ap.add_argument("--seconds", type=float, default=10.0)
ap.add_argument("--trials", type=int, default=6)
ap.add_argument("--seed", type=int, default=None)
a = ap.parse_args()

rng = random.Random(a.seed if a.seed is not None else int.from_bytes(os.urandom(8), "little"))
ref_path = os.path.join(a.outdir, "none.wav")
meta = dict(line.split() for line in open(ref_path + ".meta"))
ref, rate = sf.read(ref_path, dtype="float64", always_2d=True)
start = max(0, int(float(meta["final_on"])) - rate)
stop = min(len(ref), start + int(a.seconds * rate))
start = max(0, stop - int(a.seconds * rate))


def rms(x):
    return float(np.sqrt(np.mean(x * x)) + 1e-12)


ref_x = ref[start:stop]
clipdir = os.path.join(a.outdir, "clips")
shutil.rmtree(clipdir, ignore_errors=True)
os.makedirs(os.path.join(clipdir, "abx"))
sf.write(os.path.join(clipdir, "ref.flac"), ref_x, rate, subtype="PCM_24")

rows = list(csv.DictReader(open(os.path.join(a.outdir, "results.tsv")), delimiter="\t"))
by = {}
for r in rows:
    by.setdefault(r["codec"], []).append(r)
picks = []
for codec, rs in by.items():
    if codec in ("none", "srice"):
        continue
    ok = [r for r in rs if r["transparent"] == "Y"]
    det = [r for r in rs if r["detectable"] in ("FIRST", "ALL")]
    if ok:
        picks.append(max(ok, key=lambda r: float(r["size_ratio_vs_24bit"])))
    if det:
        picks.append(det[0])
    elif ok:
        picks.append(rs[-1])  # transparent all the way down: its lowest level
    picks = list(dict.fromkeys(id(p) and (p["codec"], p["quality"]) for p in picks))
    picks = [next(r for r in rows if (r["codec"], r["quality"]) == k) for k in picks]

answers = []
for r in picks:
    tag = "%s_%s" % (r["codec"], r["quality"])
    test, _ = sf.read(os.path.join(a.outdir, tag + ".wav"), dtype="float64", always_2d=True)
    x = test[start:stop]
    x = x * (rms(ref_x) / rms(x))
    peak = float(np.max(np.abs(x)))
    if peak >= 1.0:
        print("warning: %s peaks at %.3f after level matching" % (tag, peak))
        x = np.clip(x, -1.0, 8388607 / 8388608)
    sf.write(os.path.join(clipdir, tag + ".flac"), x, rate, subtype="PCM_24")
    d = os.path.join(clipdir, "abx", tag)
    os.makedirs(d)
    sf.write(os.path.join(d, "A.flac"), ref_x, rate, subtype="PCM_24")
    sf.write(os.path.join(d, "B.flac"), x, rate, subtype="PCM_24")
    for k in range(1, a.trials + 1):
        which = rng.choice("AB")
        sf.write(os.path.join(d, "X_%02d.flac" % k), ref_x if which == "A" else x, rate, subtype="PCM_24")
        answers.append("%s X_%02d %s" % (tag, k, which))
    print("clips for", tag, "(transparent=%s detectable=%s)" % (r["transparent"], r["detectable"]))
with open(os.path.join(clipdir, "abx-answers.txt"), "w", newline="\n") as f:
    f.write("\n".join(answers) + "\n")
