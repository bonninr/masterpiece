"""Maximum polyphony per system, from perf.voice.max-polyphony.

Files are named max-<leg>-<frames>-<load>-<mix>.txt. One table per load and
voice mix: a row per
block size, for each leg today's settings and the best option with its name.
"""
import collections
import re
import sys

ROW = re.compile(r"^\s+(\d+ threads, |)(.+?)\s+max voices\s+(\d+)")
NAME = re.compile(r"max-(.+)-(\d+)-(\d)-(\d)\.txt$")

data = collections.defaultdict(dict)  # (load, mix, frames) -> leg -> (today, best, best name)
legs = []
for path in sys.argv[1:]:
    m = NAME.search(path.replace("\\", "/"))
    if not m:
        continue
    leg, frames, load, mix = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
    if leg not in legs:
        legs.append(leg)
    today, best, best_name = 0, 0, ""
    for line in open(path, encoding="utf-8", errors="replace"):
        r = ROW.match(line)
        if not r or not r.group(1):
            continue
        name, voices = r.group(2).strip(), int(r.group(3))
        # What players run: today's sharing with real-time threads (on by
        # default since #533, where the system offers them).
        if name == "today, real-time" or (name == "today" and today == 0):
            today = voices
        if voices > best:
            best, best_name = voices, name
    data[(load, mix, frames)][leg] = (today, best, best_name)

legs.sort()
for load in (0, 1):
    for mix in (0, 1):
        rows = sorted(k for k in data if k[0] == load and k[1] == mix)
        if not rows:
            continue
        where = "quiet machine" if load == 0 else "half the threads busy beside"
        voices = "voices of equal cost" if mix == 0 else "mono and stereo voices mixed"
        print(f"\n## Maximum voices, {where}, {voices}\n")
        print("| Block | " + " | ".join(f"{leg} today | {leg} best" for leg in legs) + " |")
        print("|---:|" + "---:|---:|" * len(legs))
        for key in rows:
            cells = []
            for leg in legs:
                today, best, _ = data[key].get(leg, (0, 0, ""))
                cells += [str(today), str(best)]
            print(f"| {key[2]} | " + " | ".join(cells) + " |")
        print("\nBest option per cell:\n")
        for key in rows:
            for leg in legs:
                if leg in data[key]:
                    print(f"- {leg}, block {key[2]}: {data[key][leg][2]} ({data[key][leg][1]} voices)")
