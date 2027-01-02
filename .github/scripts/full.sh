#!/bin/bash
# full.sh <window manager> <name=program>...: the console in full screen: its size and title bar, the windows in front of it, the way
# back, an end by the desktop, a start in full screen with the loading window, and a second screen. One line for each scene.
WM=$1; shift; O=$PWD/out; mkdir -p "$O"; HERE=$(cd "$(dirname "$0")" && pwd); RT=${RUNNER_TEMP:-/tmp}
ODF="$PWD/two/OrganDefinitions/TwoScreens.Organ_Hauptwerk_xml"
prop() { timeout 5 xprop "$@" 2>/dev/null < /dev/null; }
desktop() { # <Xvfb's screens>...: a screen and its window manager
  Xvfb $DISPLAY "$@" > /dev/null 2>&1 & xpid=$!; sleep 1.5
  case $WM in
    xfwm4) xfwm4 --compositor=off ;;
    mutter) mutter --x11 --sm-disable ;;
    muffin) XDG_SESSION_TYPE=x11 muffin --x11 --sm-disable ;;
    marco) marco --no-composite --sm-disable ;;
    metacity) metacity --no-composite --sm-disable ;;
    kwin) KWIN_COMPOSE=N kwin_x11 ;;
    *) $WM ;;
  esac >> "$O/$WM.out" 2>&1 & wpid=$!
  for i in $(seq 40); do prop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id" && break; sleep 0.25; done
  echo "desktop: $(prop -id "$(prop -root _NET_SUPPORTING_WM_CHECK | sed 's/.*# //')" _NET_WM_NAME | sed 's/.*= //') screens $(timeout 5 xdotool getdisplaygeometry)"
}
ids() { prop -root $1 | grep -o '0x[0-9a-f]*'; }
win() { for w in $(ids _NET_CLIENT_LIST); do prop -id $w WM_NAME | grep -q -- "$1" && echo $w && return; done; }
await() { for i in $(seq $2); do w=$(win "$1"); [ -n "$w" ] && echo $w && return; sleep 0.25; done; }
box() { timeout 5 xwininfo -id $1 | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} /Width/{w=$2} /Height/{h=$2} END{print w "x" h "+" x "+" y}'; }
at() { box $1 | sed 's/^[^+]*+//; s/+/ /'; }
state() { prop -id $1 _NET_WM_STATE | sed 's/.*= *//; s/_NET_WM_STATE_//g; s/.*not found.*/-/; s/^_NET.*//'; }
bar() { prop -id $1 _NET_FRAME_EXTENTS | sed 's/.*= //; s/.*not found.*/-/'; }
press() { xdotool mousemove $1 $2; sleep 0.15; xdotool mousedown 1; sleep 0.08; xdotool mouseup 1; }
click() { local o; o=($(at $1)); press $((o[0] + $2)) $((o[1] + $3)); }
over() { local s=" $(ids _NET_CLIENT_LIST_STACKING | tr '\n' ' ')"; case "$s" in *" $1 "*) case "${s#* $1 }" in *"$2 "*) echo NO ;; *) case "$s" in *" $2 "*) echo yes ;; *) echo '?' ;; esac ;; esac ;; *) echo '?' ;; esac; }
shot() { import -window root "$O/$WM-$N-$1.png"; }
say() { echo "$WM | $N | $*"; }
start() { # <definition> <options>
  "$P" --odf "$@" > "$O/$WM-$N.out" 2>&1 & prog=$!; main=$(await "Two Screens" 160); sleep 2; main=$(win "Two Screens"); [ -n "$main" ] || say "the program shows no window"
}
stop() { kill $prog 2>/dev/null; wait $prog 2>/dev/null; sleep 1; }
key() { xdotool mousemove ${X:-800} 450; sleep 0.2; xdotool key $1; sleep 2; main=$(win "Two Screens"); }
# The menus of a full-screen console come with the mouse at the top edge.
menu() { local o; o=($(at $main)); xdotool mousemove $((o[0] + $1)) 400; sleep 0.3; xdotool mousemove $((o[0] + $1)) ${o[1]}; sleep 0.8; click $main $1 18; sleep 1; click $main $2 $3; }
# A stop pressed at its place on the screen: whether it answers, and what lies in front after that.
stop_answers() { shot $1-a; local p; p=$(python3 "$HERE/knob.py" "$O/$WM-$N-$1-a.png"); [ -z "$p" ] && { echo "no stop in sight"; return; }; press ${p% *}; sleep 1.2; shot $1-b; python3 "$HERE/knob.py" "$O/$WM-$N-$1-b.png" ${p% *}; }
scene() { # <name> <title> <menu x> <item x> <item y> <button x> <button y> <file dialog's title>
  local s c r; menu $3 $4 $5; s=$(await "$2" 24); [ -z "$s" ] && { shot $1-none; say "$1 | no such window"; xdotool key Escape Escape; sleep 1; return; }
  sleep 1; r="opens in front: $(over $s $main)"
  if [ -n "$8" ]; then click $s $6 $7; c=$(await "$8" 40); sleep 1; shot $1-dialog; if [ -n "$c" ]; then r="$r | file dialog in front: $(over $c $s)"; pkill -x zenity; sleep 1; else r="$r | no file dialog"; fi; fi
  r="$r | stop answers: $(stop_answers $1) | in front after that: $(over $s $main)"
  say "$1 | $r | $(state $s) for $(prop -id $s WM_TRANSIENT_FOR | grep -o '0x[0-9a-f]*') main $main"; last=$s
}
scenes() {
  # In and out, twice: no title bar, the whole screen, and back where it was.
  start "$ODF"; a=$(box $main); key F11; f=$(box $main); b=$(bar $main); s=$(state $main); shot f11; key F11; c=$(box $main); key F11; g=$(box $main); key F11; d=$(box $main)
  say "F11 | full $f frame $b state $s | again $g | window before $a, after $c, after the second time $d"
  # The desktop ends full screen by itself, and the program follows: F11 then goes in again.
  key F11; wmctrl -i -r $main -b remove,fullscreen; sleep 2; main=$(win "Two Screens"); e=$(box $main); key F11; h=$(box $main); say "ended by the desktop | window $e | F11 after that $h"
  key F11; wmctrl -i -r $main -b add,maximized_vert,maximized_horz; sleep 1; i=$(box $main); key F11; j=$(box $main); key F11; k=$(box $main); say "from a maximised window | $i | full $j | after $k"
  stop
  # The windows in front of it.
  start "$ODF"; key F11
  scene settings '"Settings"' 200 215 47 892 250 "sample cache be written"; set1=$last
  scene organ-settings '"Organ settings"' 83 102 135 106 120 "Choose an impulse response"; set2=$last
  say "both open | $(over $set1 $main) $(over $set2 $main) | places $(box $set1) $(box $set2)"
  wmctrl -i -c $set1; wmctrl -i -c $set2; sleep 1
  scene combinations 'Combinations' 83 110 190 0 0 ""; scene recorder '"Recorder' 271 290 69 0 0 ""
  scene open '"Open' 26 60 47 0 0 ""; xdotool key Escape; sleep 1
  key F11; p1=$(box $last 2>/dev/null); say "back in a window | $(box $main) | windows open: $(for w in $(ids _NET_CLIENT_LIST); do prop -id $w WM_NAME | sed 's/.*= //'; done | tr '\n' ' ')"; shot back
  stop
  # A start in full screen, the organ still loading.
  LD_PRELOAD="$PWD/slow.so" "$P" --odf "$ODF" --fullscreen > "$O/$WM-$N-big.out" 2>&1 & prog=$!; l=$(await '"Loading' 60); for i in 1 2 3 4; do sleep 0.7; shot load$i; done
  m=$(win '"Masterpiece'); n=$(win '"Loading'); say "start in full screen | console $(box $m) $(state $m) | loading window ${n:-none} $([ -n "$n" ] && echo "in front: $(over $n $m)")"
  await "Two Screens" 160 > /dev/null; sleep 1; main=$(win "Two Screens"); shot loaded; say "loaded | console $(box $main) $(state $main)"; stop
}
for a in "$@"; do
  N=${a%%=*}; P=${a#*=}; export HOME=$RT/home-$N; mkdir -p "$HOME/.config/Masterpiece/organs"
  printf 'samplecache 0\ncompress 0\nupdatecheck 0\n' > "$HOME/.config/Masterpiece/settings.mpglobal"
  printf '# Masterpiece per-organ settings\n' > "$HOME/.config/Masterpiece/organs/Two-Screens-4711.mporgan"
  printf 'pcm.!default { type null }\nctl.!default { type null }\n' > "$HOME/.asoundrc"
done
export DISPLAY=:77; desktop -screen 0 1600x900x24
for a in "$@"; do N=${a%%=*}; P=${a#*=}; export HOME=$RT/home-$N; scenes; done
kill $wpid $xpid; sleep 1
# Two screens side by side, the console on the second.
export DISPLAY=:78; X=2400; desktop +xinerama -screen 0 1600x900x24 -screen 1 1600x900x24
for a in "$@"; do
  N=${a%%=*}; P=${a#*=}; export HOME=$RT/home-$N; start "$ODF"; wmctrl -i -r $main -e 0,1750,60,-1,-1; sleep 1; a1=$(box $main); key F11; f=$(box $main); s=$(state $main); shot second; menu 200 215 47; w=$(await '"Settings"' 24); sleep 1; shot second-settings
  say "second screen | window $a1 | full $f $s | Settings in front: $([ -n "$w" ] && over $w $main)"; [ -n "$w" ] && wmctrl -i -c $w; sleep 1; key F11; say "second screen | after $(box $main)"; stop
done
kill $wpid $xpid
