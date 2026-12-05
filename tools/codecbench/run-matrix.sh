#!/usr/bin/env bash
# The lossy-codec matrix (#1469): renders the organ once per codec and level,
# compares each render with the lossless one, times the decoders, and writes
# <outdir>/results.tsv (one row per codec and level), summary.txt and the
# WAVs. Any organ and any MIDI file.
#
#   run-matrix.sh <organ> <midi> <from> <to> <outdir>
#
# Environment (all optional):
#   BIN=path/to/mp_codecbench     default: the dev-fast build next to this tree
#   CODECS="bfp lowbit opus"      only these codecs (default: all)
#   TAIL=4                        seconds of release after <to>
#   DEFINITION=0                  which definition of a package to load
#   SKIP_PEAQ=1                   leave out the perceptual score
#   SKIP_SPEED=1                  leave out the decode-speed run
#   PEAQ, PEAQ_PLUGINS            GstPEAQ's peaq program and plugin folder
set -euo pipefail

if [ "$#" -ne 5 ]; then
  echo "usage: $0 <organ> <midi> <from> <to> <outdir>" >&2
  exit 2
fi
ORGAN=$1 MIDI=$2 FROM=$3 TO=$4 OUT=$5
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=${BIN:-$HERE/../../build/dev-fast/tools/codecbench/mp_codecbench}
TAIL=${TAIL:-4}
DEFINITION=${DEFINITION:-0}
mkdir -p "$OUT/rows" "$OUT/logs"
run() { "$BIN" --organ "$ORGAN" --midi "$MIDI" --from "$FROM" --to "$TO" --tail "$TAIL" --definition "$DEFINITION" "$@"; }

# The lossless reference. The organ's tutti is far above full scale, so a
# first pass finds its peak and the reference is rendered again at a gain that
# leaves 3 dB of room. Every render uses that same gain.
if [ ! -f "$OUT/none.wav" ] || [ ! -f "$OUT/gain.txt" ]; then
  run --codec none --gain 0 --out "$OUT/none-probe.wav" > "$OUT/logs/none-probe.log" 2>&1
  PEAK=$(awk '$1=="peak"{print $2}' "$OUT/none-probe.wav.meta")
  GAIN=$(awk -v p="$PEAK" 'BEGIN{ if (p>0.7) printf "%.2f", -20*log(p/0.7)/log(10); else print "0" }')
  echo "$GAIN" > "$OUT/gain.txt"
  rm -f "$OUT/none-probe.wav" "$OUT/none-probe.wav.meta" "$OUT/none-probe.wav.stats"
  run --codec none --gain "$GAIN" --out "$OUT/none.wav" > "$OUT/logs/none.log" 2>&1
fi
GAIN=$(cat "$OUT/gain.txt")
echo "reference rendered at gain $GAIN dB"

# The decoder speeds, once, for every codec and level.
if [ -z "${SKIP_SPEED:-}" ] && [ ! -s "$OUT/speed.tsv" ]; then
  CODECS_ARG=()
  [ -n "${CODECS:-}" ] && CODECS_ARG=(--codecs "$(echo "$CODECS" | tr ' ' ',')")
  "$BIN" --organ "$ORGAN" --definition "$DEFINITION" --speed "${CODECS_ARG[@]}" --speed-out "$OUT/speed.tsv" \
    > "$OUT/logs/speed.log" 2>&1
fi

# The levels: "codec q1 q2 ..." from the tool.
"$BIN" --list | awk '{ printf "%s", $1; for (i = 2; i <= NF && $i ~ /^[0-9.]+$/; i++) printf " %s", $i; printf "\n" }' > "$OUT/ladder.txt"
while read -r codec levels; do
  [ "$codec" = none ] && continue
  if [ -n "${CODECS:-}" ] && ! echo " $CODECS " | grep -q " $codec "; then continue; fi
  for q in $levels; do
    tag="${codec}_${q}"
    row="$OUT/rows/$tag.kv"
    [ -s "$row" ] && continue
    echo "== $tag"
    run --codec "$codec" --quality "$q" --gain "$GAIN" --out "$OUT/$tag.wav" > "$OUT/logs/$tag.log" 2>&1
    "$BIN" --compare "$OUT/none.wav" "$OUT/$tag.wav" > "$OUT/logs/$tag.compare" 2>&1
    {
      echo "codec=$codec"
      echo "quality=$q"
      awk '$1 ~ /_bytes$/ {printf "%s=%s\n", $1, $2}' "$OUT/$tag.wav.stats"
      awk '$1=="skipped"||$1=="mismatched"{printf "%s=%s\n", $1, $2}' "$OUT/$tag.wav.stats"
      sed -n 's/^RESULT //p' "$OUT/logs/$tag.compare" | tr ' ' '\n'
    } > "$row.part"
    if [ -z "${SKIP_PEAQ:-}" ]; then
      python3 "$HERE/perceptual.py" "$OUT/none.wav" "$OUT/$tag.wav" >> "$row.part" 2>> "$OUT/logs/$tag.peaq" || true
    fi
    mv "$row.part" "$row"
  done
done < "$OUT/ladder.txt"

python3 "$HERE/summarize.py" "$OUT"
