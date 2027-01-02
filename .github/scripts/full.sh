#!/bin/bash
# full.sh <window manager> <name=program>...: the console in full screen: its size and title bar, the windows in front of it, the way
# back, an end by the desktop, a start in full screen with the loading window, and two screens. One line for each scene.
WM=$1; shift; O=$PWD/out; mkdir -p "$O"; HERE=$(cd "$(dirname "$0")" && pwd); RT=${RUNNER_TEMP:-/tmp}
ODF="$PWD/two/OrganDefinitions/TwoScreens.Organ_Hauptwerk_xml"; CONSOLE='"Masterpiece.*Two Screens'
# "wayland": GNOME's Wayland session with two monitors, the program in it through Xwayland. The script starts itself again inside it.
if [ $WM = wayland ] && [ -z "$INSIDE" ]; then
  export INSIDE=1 XDG_RUNTIME_DIR=$(mktemp -d); chmod 700 $XDG_RUNTIME_DIR
  exec timeout 1200 mutter --wayland --headless --virtual-monitor 1600x900 --virtual-monitor 1600x900 -- bash "$0" $WM "$@" 2> "$O/mutter.err"
fi
prop() { timeout 5 xprop "$@" 2>/dev/null < /dev/null; }
desktop() { # a window manager for the display that is there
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
# The screen; in a Wayland session it is put together from the windows, back to front.
shot() {
  [ $WM = wayland ] || { import -window root "$O/$WM-$N-$1.png"; return; }
  local all=() w d; d=$(mktemp -d); for w in $(ids _NET_CLIENT_LIST_STACKING); do timeout 10 import -window $w $d/$w.png 2>/dev/null && all+=($d/$w.png -geometry "+$(at $w | tr ' ' '+')" -composite); done
  convert -size 3200x900 xc:black "${all[@]}" "$O/$WM-$N-$1.png"; rm -rf "${d:?}"
}
say() { echo "$WM | $N | $*"; }
start() { # <definition> <options>
  "$P" --odf "$@" > "$O/$WM-$N.out" 2>&1 & prog=$!; main=$(await "$CONSOLE" 160); sleep 2; main=$(win "$CONSOLE"); [ -n "$main" ] || say "the program shows no window"
}
stop() { kill $prog 2>/dev/null; wait $prog 2>/dev/null; sleep 1; }
title() { prop -id $1 _NET_WM_WINDOW_TYPE | sed 's/.*TYPE_//'; }
key() { xdotool mousemove ${X:-800} 450; sleep 0.2; xdotool key $1; sleep 2; main=$(win "$CONSOLE"); }
# The menus of a full-screen console come with the mouse at the top edge.
menu() { local o; o=($(at $main)); xdotool mousemove $((o[0] + $1)) 400; sleep 0.3; xdotool mousemove $((o[0] + $1)) ${o[1]}; sleep 0.8; click $main $1 18; sleep 1; click $main $2 $3; }
# A stop pressed at its place on the screen: whether it answers, and what lies in front after that.
stop_answers() { shot $1-a; local p; p=$(python3 "$HERE/knob.py" "$O/$WM-$N-$1-a.png" $2); [ -z "$p" ] && { echo "no stop in sight"; return; }; press ${p% *}; sleep 1.2; shot $1-b; python3 "$HERE/knob.py" "$O/$WM-$N-$1-b.png" ${p% *}; }
scene() { # <name> <title> <menu x> <item x> <item y> <button x> <button y> <file dialog's title>
  local s c r; menu $3 $4 $5; s=$(await "$2" 24); [ -z "$s" ] && { shot $1-none; say "$1 | no such window"; xdotool key Escape Escape; sleep 1; return; }
  sleep 1; r="opens in front: $(over $s $main)"
  if [ -n "$8" ]; then click $s $6 $7; c=$(await "$8" 40); sleep 1; shot $1-dialog; if [ -n "$c" ]; then r="$r | file dialog in front: $(over $c $s)"; pkill -x zenity; sleep 1; elif pgrep -x zenity > /dev/null; then r="$r | file dialog of the session itself, X windows with the focus: $(prop -root _NET_ACTIVE_WINDOW | sed 's/.*# //')"; pkill -x zenity; sleep 1; r="$r, after it $(prop -root _NET_ACTIVE_WINDOW | sed 's/.*# //')"; else r="$r | no file dialog"; fi; fi
  r="$r | stop answers: $(stop_answers $1) | in front after that: $(over $s $main)"
  say "$1 | $r | $(state $s) for $(prop -id $s WM_TRANSIENT_FOR | grep -o '0x[0-9a-f]*') main $main"; last=$s
}
scenes() {
  # Settings beside a console in a window: where it opens, and that it stays there on the way in and out.
  start "$ODF"; click $main 200 18; sleep 1; click $main 215 47; l=$(await '"Settings"' 24); sleep 1; say "in a window | console $(box $main) | Settings $(box $l) $(prop -id $l _NET_WM_WINDOW_TYPE | sed 's/.*TYPE_//') | in front: $(over $l $main)"
  q0=$(box $l); key F11; q1=$(box $l); key F11; say "Settings through F11 | $q0 | in full screen $q1 in front: $(over $l $main) | after $(box $l) in front: $(over $l $main) | console $(box $main)"; stop
  # In and out, twice: no title bar, the whole screen, and back where it was.
  start "$ODF"; a=$(box $main); key F11; f=$(box $main); b=$(bar $main); s=$(state $main); shot f11; key F11; c=$(box $main); key F11; g=$(box $main); key F11; d=$(box $main)
  say "F11 | full $f frame $b state $s | again $g | window before $a, after $c, after the second time $d"
  # The desktop ends full screen by itself, and the program follows: F11 then goes in again.
  key F11; wmctrl -i -r $main -b remove,fullscreen; sleep 2; main=$(win "$CONSOLE"); e=$(box $main); key F11; h=$(box $main); say "ended by the desktop | window $e | F11 after that $h"
  # Ended by the desktop and given another place, as its own shortcuts do: the window stays there.
  wmctrl -i -r $main -b remove,fullscreen; wmctrl -i -r $main -e 0,200,150,900,600; sleep 2; main=$(win "$CONSOLE"); e=$(box $main); key F11; h=$(box $main); key F11; say "ended by the desktop and moved | window $e | F11 after that $h | and back $(box $main)"
  wmctrl -i -r $main -b add,maximized_vert,maximized_horz; sleep 1; i=$(box $main); key F11; j=$(box $main); key F11; k=$(box $main); say "from a maximised window | $i | full $j | after $k"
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
  await "$CONSOLE" 400 > /dev/null; sleep 1; main=$(win "$CONSOLE"); shot loaded; say "loaded | console $(box $main) $(state $main)"; stop
}
max() { wmctrl -i -r $main -b $1,maximized_vert,maximized_horz; sleep 1; }
# What the window goes through as it starts: each change of its size and state, for about four seconds.
trace() { local w n l; for i in $(seq 50); do w=$(win '"Masterpiece'); [ -n "$w" ] && { n="$(box $w) $(state $w)"; [ "$n" != "$l" ] && echo "$WM | $N | at the start | $1 | $n"; l=$n; }; sleep 0.05; done; }
# Maximised, once through full screen, closed and started again; then closed in full screen and started again. The window comes back
# maximised each time, and has its own size once it is no longer maximised.
again() {
  local a i j k t s="$HOME/.config/Masterpiece/window.txt"; rm -f "$s"
  start "$ODF"; a=$(box $main); max add; i="$(box $main) $(state $main)"; key F11; key F11; j="$(box $main) $(state $main)"; stop; k=$(cat "$s")
  case $WM in mutter|wayland) trace "after full screen" & t=$! ;; esac
  start "$ODF"; [ -n "$t" ] && wait $t
  say "maximised, through full screen, started again | own size $a | maximised $i | back from full screen $j | saved $k | the new start $(box $main) $(state $main) | no longer maximised $(max remove; box $main)"
  max add; key F11; stop; k=$(cat "$s"); start "$ODF"
  say "closed in full screen, started again | saved $k | the new start $(box $main) $(state $main) | no longer maximised $(max remove; box $main)"; stop
}
# Closed and started again, twice maximised and twice in a window: the state, the place and the own size stay. WAYS: the ways to start.
restart() {
  local r t s="$HOME/.config/Masterpiece/window.txt" way="way ${MP_START:-0}"; rm -f "$s"
  start "$ODF"; r="own $(box $main)"; max add; r="$r | maximised $(box $main)"; stop
  start "$ODF"; r="$r | again $(box $main) $(state $main)"; stop
  trace "$way" & t=$!; start "$ODF"; wait $t; r="$r | again $(box $main) $(state $main)"; max remove; say "$way | maximised | $r | no longer maximised $(box $main)"
  wmctrl -i -r $main -e 0,200,150,1000,600; sleep 1; r="placed $(box $main)"; stop
  start "$ODF"; r="$r | again $(box $main)"; stop; start "$ODF"; say "$way | in a window | $r | again $(box $main) $(state $main)"; stop
}
# The console closed with Settings open beside it: the question is answered, and the program ends by itself.
closing() {
  local q; start "$ODF"; click $main 200 18; sleep 1; click $main 215 47; await '"Settings"' 24 > /dev/null; sleep 1; wmctrl -i -c $main; sleep 2; q=$(win 'favourites')
  if [ -n "$q" ]; then
    say "the question before the end | in front of the console: $(over $q $main) | $(title $q) | focus $(prop -root _NET_ACTIVE_WINDOW | sed 's/.*# //') question $q"; shot question
    xdotool key Escape; sleep 2; if [ -n "$(win 'favourites')" ]; then say "the question before the end | Escape does not answer it"; click $q 418 177; else say "the question before the end | Escape answers it"; fi
  fi
  for i in $(seq 40); do kill -0 $prog 2>/dev/null || break; sleep 0.25; done
  if kill -0 $prog 2>/dev/null; then say "closed with Settings open | still running after 10 s"; stop; else wait $prog; say "closed with Settings open | the program ended, exit code $?"; fi
}
for a in "$@"; do
  N=${a%%=*}; P=${a#*=}; export HOME=$RT/home-$N; mkdir -p "$HOME/.config/Masterpiece/organs"
  printf 'samplecache 0\ncompress 0\nupdatecheck 0\n' > "$HOME/.config/Masterpiece/settings.mpglobal"
  printf '# Masterpiece per-organ settings\n' > "$HOME/.config/Masterpiece/organs/Two-Screens-4711.mporgan"
  printf 'pcm.!default { type null }\nctl.!default { type null }\n' > "$HOME/.asoundrc"
done
if [ $WM = wayland ]; then echo "display $DISPLAY"; for i in $(seq 40); do prop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id" && break; sleep 0.25; done
else export DISPLAY=:77; Xvfb $DISPLAY -screen 0 1600x900x24 > /dev/null 2>&1 & xpid=$!; sleep 1.5; export DISPLAY=:77; desktop; fi
# The program from before runs the last two scenes alone.
for a in "$@"; do N=${a%%=*}; P=${a#*=}; export HOME=$RT/home-$N; [ $N = before ] || scenes; again; closing; for w in ${WAYS:-0}; do export MP_START=${w#0}; restart; done; unset MP_START; done
[ $WM = wayland ] || { kill $wpid $xpid; sleep 1; }
# Two screens side by side: the console goes to the second one, the page "Right jamb" has a window of its own on the first.
X=2400
# GNOME's own X11 window manager ends at once on this display driver: its Wayland session has the two screens.
[ $WM = mutter ] && exit 0
[ $WM = wayland ] || { export DISPLAY=:78
sudo Xorg $DISPLAY -config "$HERE/two-screens.conf" -noreset -novtswitch -sharevts -ac -logfile /tmp/xorg.log > /tmp/xorg.out 2>&1 & sleep 3
for o in DUMMY0 DUMMY1; do xrandr --addmode $o 1600x900; done; xrandr --output DUMMY0 --mode 1600x900 --pos 0x0 --output DUMMY1 --mode 1600x900 --pos 1600x0; sleep 1
}
xrandr | grep -E "Screen| connected"; [ $WM = wayland ] || desktop
for a in "$@"; do
  N=${a%%=*}; P=${a#*=}; [ $N = before ] && continue; cp -r "$RT/home-$N" "$RT/two-$N"; export HOME=$RT/two-$N; rm -f "$HOME/.config/Masterpiece/window.txt"
  printf '# Masterpiece per-organ settings\npagewindow 1 40 60 900 420 -1 0 0\n' > "$HOME/.config/Masterpiece/organs/Two-Screens-4711.mporgan"
  start "$ODF"; page=$(await 'Right jamb' 40); wmctrl -i -r $main -e 0,1750,60,-1,-1; sleep 1; a1=$(box $main); key F11; f=$(box $main); s=$(state $main); shot two
  say "two screens | window $a1 | full $f $s | the page's window $(box $page) | its stop answers: $(stop_answers two-page page) | the console's: $(stop_answers two-main)"
  menu 200 215 47; w=$(await '"Settings"' 24); sleep 1
  say "two screens, Settings open | $(box $w) in front: $(over $w $main) | the page's stop answers: $(stop_answers two-set-page page) | the console's: $(stop_answers two-set-main) | console $(box $main) $(state $main)"
  [ -n "$w" ] && wmctrl -i -c $w; sleep 1; key F11; say "two screens | after $(box $main)"; stop
done
[ $WM = wayland ] || { kill $wpid; sudo pkill -x Xorg; }
