#!/usr/bin/env python3
"""The perceptual difference grade of a render against the reference: GstPEAQ
(an open implementation of ITU-R BS.1387, advanced version), over the whole
file and over the release tail. Prints  odg=...  and  odg_tail=...

    perceptual.py ref.wav test.wav       (reads ref.wav.meta for the tail start)

Needs GstPEAQ's `peaq` and its plugin: set PEAQ and PEAQ_PLUGINS, or leave
them at /srv/codec-tools/peaq.
"""
import os
import subprocess
import sys
import tempfile

import soundfile as sf

PEAQ = os.environ.get("PEAQ", "/srv/codec-tools/peaq/peaq")
PLUGINS = os.environ.get("PEAQ_PLUGINS", "/srv/codec-tools/peaq")


def odg(ref, test):
    out = subprocess.run(
        [PEAQ, "--advanced", "--gst-plugin-path=" + PLUGINS, ref, test],
        capture_output=True, text=True, check=False).stdout
    for line in out.splitlines():
        if line.startswith("Objective Difference Grade:"):
            return float(line.split(":")[1])
    return float("nan")


def tail_start(ref):
    try:
        for line in open(ref + ".meta"):
            k, v = line.split()
            if k == "last_off":
                return int(float(v))
    except OSError:
        pass
    return -1


def main():
    ref, test = sys.argv[1], sys.argv[2]
    print("odg=%.3f" % odg(ref, test))
    t0 = tail_start(ref)
    if t0 >= 0:
        with tempfile.TemporaryDirectory() as d:
            paths = []
            for name, src in (("a.wav", ref), ("b.wav", test)):
                x, rate = sf.read(src, dtype="float64", always_2d=True)
                p = os.path.join(d, name)
                sf.write(p, x[t0:], rate, subtype="PCM_24")
                paths.append(p)
            print("odg_tail=%.3f" % odg(*paths))


main()
