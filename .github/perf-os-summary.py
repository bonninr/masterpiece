"""Best render-thread options per block size, from perf.voice.parallel-options.

For each section (voices, load) of each file: the option of the day and the
five with the lowest 99th percentile, as a share of the block.
"""
import re
import sys

ROW = re.compile(r"^\s+(\d+ threads, .+?|one thread)\s+p50\s+([\d.]+)\s+p99\s+([\d.]+)\s+worst\s+([\d.]+)\s+late\s+(\d+)")
SECTION = re.compile(r"^\s+-- (.+) --")
FRAMES = re.compile(r"block (\d+) at")

for path in sys.argv[1:]:
    leg = re.sub(r"^.*/|-\d+\.txt$", "", path)
    frames = "?"
    sections = {}
    current = None
    for line in open(path, encoding="utf-8", errors="replace"):
        if m := FRAMES.search(line):
            frames = m.group(1)
        elif m := SECTION.match(line):
            current = m.group(1)
            sections[current] = []
        elif current and (m := ROW.match(line)):
            sections[current].append((m.group(1).strip(), float(m.group(2)), float(m.group(3)),
                                      float(m.group(4)), int(m.group(5))))
    for name, rows in sections.items():
        print(f"\n### {leg}, block {frames} frames, {name}\n")
        print("| Option | p50 % | p99 % | worst % | late |")
        print("|---|---:|---:|---:|---:|")
        today = [r for r in rows if "(today)" in r[0] or r[0] == "one thread"]
        best = sorted((r for r in rows if r[0] != "one thread"), key=lambda r: (r[4], r[2]))[:5]
        for r in today + [r for r in best if r not in today]:
            print(f"| {r[0]} | {r[1]:.1f} | {r[2]:.1f} | {r[3]:.1f} | {r[4]} |")
