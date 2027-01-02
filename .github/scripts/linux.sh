#!/bin/bash
# linux.sh <window manager> <name=program>...: Settings and Organ settings beside the console, a file dialog from each, a stop pressed;
# one line for each scene says which window lies in front
WM=$1; shift; O=$PWD/out; mkdir -p "$O"; HERE=$(cd "$(dirname "$0")" && pwd)
export DISPLAY=:77; Xvfb :77 -screen 0 1600x900x24 > /dev/null 2>&1 & sleep 1.5
case $WM in
  xfwm4) xfwm4 --compositor=off ;;
  mutter) mutter --x11 --sm-disable ;;
  muffin) XDG_SESSION_TYPE=x11 muffin --x11 --sm-disable ;;
  marco) marco --no-composite --sm-disable ;;
  metacity) metacity --no-composite --sm-disable ;;
  kwin) KWIN_COMPOSE=N kwin_x11 ;;
  *) $WM ;;
esac > "$O/$WM.out" 2>&1 &
for i in $(seq 40); do xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q "window id" && break; sleep 0.25; done
echo "desktop: $(xprop -id "$(xprop -root _NET_SUPPORTING_WM_CHECK | sed 's/.*# //')" _NET_WM_NAME 2>/dev/null | sed 's/.*= //') zenity $(zenity --version 2>/dev/null)"
win() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //; s/,//g'); do xprop -id $w WM_NAME 2>/dev/null | grep -q -- "$1" && echo $w && return; done; }
await() { for i in $(seq $2); do w=$(win "$1"); [ -n "$w" ] && echo $w && return; sleep 0.25; done; }
at() { xwininfo -id $1 | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} END{print x, y}'; }
press() { xdotool mousemove $1 $2; sleep 0.15; xdotool mousedown 1; sleep 0.08; xdotool mouseup 1; }
click() { local o; o=($(at $1)); press $((o[0] + $2)) $((o[1] + $3)); }
over() { python3 - $1 $2 $(xprop -root _NET_CLIENT_LIST_STACKING | sed 's/.*# //; s/,//g') <<'P'
import sys
a, b, *all = [int(x, 16) for x in sys.argv[1:]]
print('yes' if a in all and b in all and all.index(a) > all.index(b) else 'NO')
P
}
shot() { import -window root "$O/$WM-$1.png"; }
scene() { # <name> <settings window's title> <menu x> <item x> <item y> <button x> <button y> <file dialog's title>
  local s c r p
  # Full screen the menus come once the mouse is at the top edge.
  [ -n "$FULL" ] && { xdotool mousemove $3 400; sleep 0.3; xdotool mousemove $3 0; sleep 0.8; shot "$N-$1-band"; }
  click $main $3 18; sleep 1; click $main $4 $5; s=$(await "$2\"" 24)
  [ -z "$s" ] && { shot "$N-$1-none"; echo "$WM | $N | $1 | no such window"; xdotool key Escape Escape; return; }
  sleep 1; click $s $6 $7; c=$(await "$8" 40); sleep 1; shot "$N-$1-dialog"
  if [ -n "$c" ]; then r="file dialog in front: $(over $c $s)"; pkill -x zenity; else r="no file dialog"; fi
  sleep 1; shot "$N-$1-before"
  p=$(python3 "$HERE/knob.py" "$O/$WM-$N-$1-before.png")
  if [ -n "$p" ]; then press ${p% *}; sleep 1.2; shot "$N-$1-console"; r="$r | stop answers: $(python3 "$HERE/knob.py" "$O/$WM-$N-$1-console.png" ${p% *})"; else r="$r | no knob in sight"; fi
  r="$r | window over the console after that: $(over $s $main)"
  echo "$WM | $N | $1 | $r | $(xprop -id $s _NET_WM_STATE WM_TRANSIENT_FOR | sed 's/.*[=#] *//; s/_NET_WM_STATE_//g; s/.*not found.*/-/' | tr '\n' ' ')"
  wmctrl -i -c $s; sleep 1; [ -n "$(win "$2\"")" ] && echo "$WM | $N | $1 | the window did not close"
}
for a in "$@"; do
  N=${a%%=*}; export HOME=${RUNNER_TEMP:-/tmp}/home-$N; mkdir -p "$HOME/.config/Masterpiece/organs"
  printf 'samplecache 0\ncompress 0\nupdatecheck 0\n' > "$HOME/.config/Masterpiece/settings.mpglobal"
  printf '# Masterpiece per-organ settings\n' > "$HOME/.config/Masterpiece/organs/Two-Screens-4711.mporgan"
  printf 'pcm.!default { type null }\nctl.!default { type null }\n' > "$HOME/.asoundrc"
  for FULL in "" --fullscreen; do
    f=${FULL:+full-}
    "${a#*=}" --odf "$PWD/two/OrganDefinitions/TwoScreens.Organ_Hauptwerk_xml" $FULL > "$O/$WM-$N.out" 2>&1 & prog=$!
    main=$(await "Two Screens" 120); [ -z "$main" ] && { shot "$N-${f}start"; echo "$WM | $N | ${f}the program shows no window"; kill $prog; continue; }
    sleep 3; shot "$N-${f}start"; [ -n "$FULL" ] && echo "$WM | $N | full screen: $(xwininfo -id $main | awk '/Width/{w=$2} /Height/{h=$2} END{print w "x" h}') at $(at $main)"
    scene ${f}settings "\"Settings" 200 215 47 892 250 "sample cache be written"
    scene ${f}organ-settings "\"Organ settings" 83 102 135 106 120 "Choose an impulse response"
    kill $prog; wait $prog 2>/dev/null
  done
done
