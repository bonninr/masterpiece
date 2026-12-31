#!/bin/bash
# The published app opens an organ; the new build goes over it, keeps the settings and opens the organ again.
P=org.masterpiece.player; D=/data/user/0/$P/Masterpiece; bad=0
no() { echo "FAIL $1"; bad=1; }
adb root; sleep 3; adb wait-for-device
start() { adb shell rm -f "$D/masterpiece.log"; adb logcat -c; adb shell monkey -p $P -c android.intent.category.LAUNCHER 1 > /dev/null; }
opened() { for i in $(seq 40); do adb shell "cat $D/masterpiece.log" 2>/dev/null | grep -q "load: TOTAL" && return 0; sleep 2; done; return 1; }
look() { adb exec-out screencap -p > shots/$1.png; adb shell "cat $D/masterpiece.log" > shots/$1.log; adb shell "cat $D/settings.mpglobal" > shots/$1.mpglobal; adb logcat -d > shots/$1.logcat; adb shell pidof $P > /dev/null || no "$1: the app is not running"; grep -E "FATAL EXCEPTION|Fatal signal" shots/$1.logcat && no "$1: a crash"; head -1 shots/$1.log; grep "load: TOTAL" shots/$1.log; }
version() { adb shell dumpsys package $P | grep -E "versionName|versionCode|firstInstallTime|lastUpdateTime"; }
adb install old/*.apk || no "the published app does not install"; version
start; sleep 25; D=$(adb shell find /data/user/0/$P -name masterpiece.log | head -1 | tr -d "\r" | xargs -r dirname); echo "data folder: $D"; [ -n "$D" ] || { no "no data folder"; exit 1; }; look 1-published-first
adb shell am force-stop $P
python3 - <<'PY'
import math, os, struct
os.makedirs('organ/OrganInstallationPackages/000001', exist_ok=True); os.makedirs('organ/OrganDefinitions', exist_ok=True)
b = b''.join(struct.pack('<h', int(9000 * math.sin(2 * math.pi * 130.81 * i / 48000))) for i in range(48000))
for n in ('001-C.wav', '001-C_Trem.wav'):
    open('organ/OrganInstallationPackages/000001/' + n, 'wb').write(b'RIFF' + struct.pack('<I', 36 + len(b)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 48000, 96000, 2, 16) + b'data' + struct.pack('<I', len(b)) + b)
PY
cp tests/fixtures/minimal.Organ_Hauptwerk_xml organ/OrganDefinitions/
adb shell mkdir -p $D; adb push organ $D/ > /dev/null
printf 'consoleasked 1\nreopenlastorgan 1\nlastorgan %s\n' "$D/organ/OrganDefinitions/minimal.Organ_Hauptwerk_xml" > settings.mpglobal
adb push settings.mpglobal $D/ > /dev/null
U=$(adb shell stat -c %u /data/user/0/$P | tr -d '\r'); adb shell chown -R $U:$U $D; adb shell restorecon -R /data/user/0/$P
start; opened || no "the published app does not open the organ"; sleep 5; look 2-published-organ
adb shell am force-stop $P
adb install -r new/*.apk || no "the new build does not install over the published one"; version
start; opened || no "the new build does not open the organ"; sleep 8; look 3-new-organ
grep -q "^lastorgan .*minimal" shots/3-new-organ.mpglobal || no "the settings are gone"
adb shell input tap 160 320; sleep 5; look 4-new-touched
[ $bad = 0 ] && echo "UPDATE OK"; exit $bad
