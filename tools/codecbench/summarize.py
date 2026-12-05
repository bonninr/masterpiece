#!/usr/bin/env python3
"""Collects the matrix's rows into results.tsv and writes summary.txt.

A level is transparent when its perceptual grade, over the whole render and
over the release tail, is at or above ODG -1.0 (PEAQ: -1 is "perceptible but
not annoying"; above it the difference is at most just audible). Going down
a codec's ladder, the first level that is not transparent is marked
detectable.
"""
import csv
import math
import os
import sys

OUT = sys.argv[1]
ODG_LIMIT = -1.0


def num(s, default=float("nan")):
    try:
        return float(s)
    except (TypeError, ValueError):
        return default


def fmt(x, digits=2):
    if x is None or (isinstance(x, float) and math.isnan(x)):
        return "n/a"
    if isinstance(x, float) and math.isinf(x):
        return "inf" if x > 0 else "-inf"
    return ("%." + str(digits) + "f") % x


rows = []
rowdir = os.path.join(OUT, "rows")
for name in sorted(os.listdir(rowdir)):
    if not name.endswith(".kv"):
        continue
    kv = {}
    for line in open(os.path.join(rowdir, name)):
        line = line.strip()
        if "=" in line:
            k, v = line.split("=", 1)
            kv[k] = v
    rows.append(kv)

speed = {}
sp = os.path.join(OUT, "speed.tsv")
if os.path.exists(sp):
    for r in csv.DictReader(open(sp), delimiter="\t"):
        speed[(r["codec"], num(r["quality"]))] = r

ladder = {}
for line in open(os.path.join(OUT, "ladder.txt")):
    parts = line.split()
    if parts:
        ladder[parts[0]] = [num(x) for x in parts[1:]]
order = {c: i for i, c in enumerate(ladder)}

for r in rows:
    q = num(r["quality"])
    pcm24 = num(r.get("pcm24_bytes"))
    lossless = num(r.get("lossless_bytes"))
    enc = num(r.get("codec_bytes"))
    r["_q"] = q
    r["size_ratio"] = pcm24 / enc if enc else float("nan")
    r["size_vs_lossless"] = lossless / enc if enc else float("nan")
    s = speed.get((r["codec"], q))
    r["ns"] = num(s["ns_per_sample"]) if s else float("nan")
    r["us"] = num(s["us_per_jump"]) if s else float("nan")
    r["odg"] = num(r.get("odg"))
    r["odg_tail"] = num(r.get("odg_tail"))

# Transparent and detectable, per codec, highest quality first.
bycodec = {}
for r in rows:
    bycodec.setdefault(r["codec"], []).append(r)
for codec, rs in bycodec.items():
    rs.sort(key=lambda r: -r["_q"] if codec != "wavpack" else -r["_q"])
    seen_transparent = False
    marked = False
    for r in rs:
        worst = min(x for x in (r["odg"], r["odg_tail"]) if not math.isnan(x)) if not (
            math.isnan(r["odg"]) and math.isnan(r["odg_tail"])) else float("nan")
        r["transparent"] = "n/a" if math.isnan(worst) else ("Y" if worst >= ODG_LIMIT else "N")
        r["detectable"] = "-"
        if r["transparent"] == "Y":
            seen_transparent = True
        elif r["transparent"] == "N" and not marked:
            r["detectable"] = "FIRST" if seen_transparent else "ALL"
            marked = True

rows.sort(key=lambda r: (order.get(r["codec"], 99), -r["_q"]))
cols = ["codec", "quality", "size_ratio_vs_24bit", "size_vs_lossless", "ns_per_sample", "us_per_jump",
        "snr_overall", "snr_tail", "snr_worst_window", "odg", "odg_tail", "transparent", "detectable"]
with open(os.path.join(OUT, "results.tsv"), "w", newline="\n") as f:
    f.write("\t".join(cols) + "\n")
    for r in rows:
        f.write("\t".join([
            r["codec"], r["quality"], fmt(r["size_ratio"]), fmt(r["size_vs_lossless"]), fmt(r["ns"]), fmt(r["us"]),
            r.get("snr", "n/a"), r.get("tail", "n/a"), r.get("worst", "n/a"),
            fmt(r["odg"], 3), fmt(r["odg_tail"], 3), r["transparent"], r["detectable"]]) + "\n")

with open(os.path.join(OUT, "bands.tsv"), "w", newline="\n") as f:
    f.write("codec\tquality\t63\t125\t250\t500\t1000\t2000\t4000\t8000\t16000\n")
    for r in rows:
        b = dict(x.split(":") for x in r.get("bands", "").split(",") if ":" in x)
        f.write("\t".join([r["codec"], r["quality"]] + [b.get(k, "n/a") for k in
                ("63", "125", "250", "500", "1000", "2000", "4000", "8000", "16000")]) + "\n")

lines = ["Transparent means ODG >= %.1f (GstPEAQ, advanced) over the whole render and over the release tail." % ODG_LIMIT,
         "Smallest transparent level per codec, and the first level below it that is detectable:", ""]
lines.append("%-8s %-14s %-12s %-10s %-9s %-14s" % ("codec", "transparent at", "size vs 24", "ns/sample", "us/jump", "first detectable"))
for codec in ladder:
    rs = bycodec.get(codec)
    if not rs or codec == "none":
        continue
    ok = [r for r in rs if r["transparent"] == "Y"]
    det = [r for r in rs if r["detectable"] in ("FIRST", "ALL")]
    if ok:
        best = max(ok, key=lambda r: r["size_ratio"])
        t = "%s" % best["quality"]
        lines.append("%-8s %-14s %-12s %-10s %-9s %-14s" % (
            codec, t, fmt(best["size_ratio"]) + "x", fmt(best["ns"]), fmt(best["us"]),
            det[0]["quality"] if det else "none on the ladder"))
    else:
        lines.append("%-8s %-14s %-12s %-10s %-9s %-14s" % (
            codec, "none", "-", "-", "-", det[0]["quality"] if det else "-"))
open(os.path.join(OUT, "summary.txt"), "w", newline="\n").write("\n".join(lines) + "\n")
print("\n".join(lines))
