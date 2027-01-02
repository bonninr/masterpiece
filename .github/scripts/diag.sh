#!/bin/bash
# diag.sh <window manager> <name=program>...: full screen and the Settings window over it, looked at closely: every window from back to front, with its state, after each step
WM=$1; shift; O=$PWD/out; mkdir -p "$O"; HERE=$(cd "$(dirname "$0")" && pwd)
export DISPLAY=:77; Xvfb :77 -screen 0 1600x900x24 > /dev/null 2>&1 & sleep 1.5
export METACITY_VERBOSE=1 MARCO_VERBOSE=1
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
win() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //; s/,//g'); do xprop -id $w WM_NAME 2>/dev/null | grep -q -- "$1" && echo $w && return; done; }
await() { for i in $(seq $2); do w=$(win "$1"); [ -n "$w" ] && echo $w && return; sleep 0.25; done; }
at() { xwininfo -id $1 | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} END{print x, y}'; }
press() { xdotool mousemove $1 $2; sleep 0.15; xdotool mousedown 1; sleep 0.08; xdotool mouseup 1; }
click() { local o; o=($(at $1)); press $((o[0] + $2)) $((o[1] + $3)); }
shot() { import -window root "$O/$WM-$N-$1.png"; }
# every managed window, the lowest first
look() {
  echo "$WM | $N | $1 | active $(xprop -root _NET_ACTIVE_WINDOW | sed 's/.*# //')"
  for w in $(xprop -root _NET_CLIENT_LIST_STACKING | sed 's/.*# //; s/,//g'); do
    echo "$WM | $N |    $w $(xprop -id $w WM_NAME | sed 's/.*= //') $(xwininfo -id $w | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} /Width/{a=$2} /Height/{b=$2} END{printf "%sx%s at %s,%s", a, b, x, y}') frame $(xprop -id $w _NET_FRAME_EXTENTS | sed 's/.*= //; s/.*not found.*/-/') state $(xprop -id $w _NET_WM_STATE | sed 's/.*= *//; s/_NET_WM_STATE_//g; s/.*not found.*/-/') for $(xprop -id $w WM_TRANSIENT_FOR | sed 's/.*# //; s/.*not found.*/-/') type $(xprop -id $w _NET_WM_WINDOW_TYPE | sed 's/.*= *//; s/_NET_WM_WINDOW_TYPE_//g; s/.*not found.*/-/')"
  done
}
begin() { "$P" --odf "$PWD/two/OrganDefinitions/TwoScreens.Organ_Hauptwerk_xml" $1 > "$O/$WM-$N.out" 2>&1 & prog=$!; await "Two Screens" 120 > /dev/null; sleep 4; main=$(win "Two Screens"); }
end() { kill $prog; wait $prog 2>/dev/null; sleep 1; }
for a in "$@"; do
  N=${a%%=*}; P=${a#*=}; export HOME=${RUNNER_TEMP:-/tmp}/home-$N; mkdir -p "$HOME/.config/Masterpiece/organs"
  printf 'samplecache 0\ncompress 0\nupdatecheck 0\n' > "$HOME/.config/Masterpiece/settings.mpglobal"
  printf '# Masterpiece per-organ settings\n' > "$HOME/.config/Masterpiece/organs/Two-Screens-4711.mporgan"
  printf 'pcm.!default { type null }\nctl.!default { type null }\n' > "$HOME/.asoundrc"
  echo "==== $N: full screen, in and out"
  begin ""; look "windowed"; xdotool mousemove 800 450; xdotool key F11; sleep 2; main=$(win "Two Screens"); look "F11"; shot in-1
  xdotool key F11; sleep 2; main=$(win "Two Screens"); look "F11 again"; shot out-1
  xdotool key F11; sleep 2; main=$(win "Two Screens"); wmctrl -i -r $main -b add,fullscreen; sleep 1.5; look "F11 and the standard request"; shot in-2
  wmctrl -i -r $main -b remove,fullscreen; sleep 1; look "the request taken back"; xdotool key F11; sleep 2; main=$(win "Two Screens"); look "F11: left"; shot out-2; end
  echo "==== $N: Settings over full screen"
  begin --fullscreen; look "started full screen"
  (xprop -root -spy _NET_ACTIVE_WINDOW _NET_CLIENT_LIST_STACKING 2>/dev/null | while read -r l; do echo "$(date +%M:%S.%N | cut -c1-9) $l"; done > "$O/$WM-$N-spy.txt") & spy=$!
  xdotool mousemove 200 400; sleep 0.3; xdotool mousemove 200 0; sleep 0.8; click $main 200 18; sleep 1; click $main 215 47
  s=$(await "\"Settings\"" 24); sleep 1.5; look "Settings opened"; shot set-1
  press 200 430; sleep 1; look "a stop pressed"; shot set-2
  wmctrl -i -a $s; sleep 1; look "Settings asked to the front"; shot set-3
  press 200 430; sleep 1; look "a stop pressed again"; shot set-4
  wmctrl -i -r $s -b add,above; sleep 1; look "Settings above"; shot set-5
  press 200 430; sleep 1; look "a stop pressed, third time"; shot set-6
  pkill -P $spy; kill $spy 2>/dev/null; end
done
for f in $WM.out; do wc -l < "$O/$f"; grep -a -i "constraining\|promoting\|from layer\|legacy\|fullscreen" "$O/$f" | tail -400 > "$O/$WM-stack.txt"; tail -c 200000 "$O/$f" > "$O/$f.end"; rm -f "$O/$f"; done
