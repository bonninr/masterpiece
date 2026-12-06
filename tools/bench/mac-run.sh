#!/bin/bash
# Render-thread benchmark: how many organ voices this Mac keeps in time,
# with today's settings and with the candidates. About 10 minutes; close
# other programs first. Writes results.txt next to this script.
cd "$(dirname "$0")"
xattr -d com.apple.quarantine mp_bench_threads run.sh 2>/dev/null
chmod +x mp_bench_threads
{
  sysctl -n machdep.cpu.brand_string hw.ncpu hw.perflevel0.logicalcpu hw.perflevel1.logicalcpu 2>/dev/null
  sw_vers -productVersion
  for frames in 128 256; do
    for pass in today "spin 0/0, atomic, real-time"; do
      MP_PAR_FRAMES=$frames MP_PAR_BLOCKS=150 MP_POLY_MATCH="$pass" ./mp_bench_threads --only perf.voice.max-polyphony
    done
  done
} 2>&1 | tee results.txt
echo
echo "Done. Please send back results.txt"
