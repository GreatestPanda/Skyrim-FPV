#!/usr/bin/env bash
# Runs the real Steam Deck installer against made-up Decks. Nothing outside a temporary folder is touched.
# shellcheck disable=SC2015,SC2016,SC2034,SC2329
R="$(cd "$(dirname "$0")/.." && pwd)"
T="$(mktemp -d)" || exit 1
trap 'rm -rf "$T"' EXIT
fails=0

check() {
	if eval "$2"; then echo "ok:   $1"; else
		echo "FAIL: $1"
		fails=$((fails + 1))
	fi
}

newzip() { # $1: where to, without .zip; $2: sed for the settings in it
	rm -rf "${T:?}/z"
	mkdir -p "$T/z/SKSE/Plugins"
	echo "dll $RANDOM" > "$T/z/SKSE/Plugins/SkyrimFPV.dll"
	echo esp > "$T/z/SkyrimFPV.esp"
	sed "${2:-}" "$R/dist/SKSE/Plugins/SkyrimFPV.ini" > "$T/z/SKSE/Plugins/SkyrimFPV.ini"
	(cd "$T/z" && python3 -c "import shutil; shutil.make_archive('$1', 'zip', '.')")
}

deck() { # a fresh Deck with Skyrim 1.7.104 on an SD card
	export HOME="$T/home"
	rm -rf "${T:?}/home" "${T:?}/sd"
	S="$HOME/.local/share/Steam"
	SD="$T/sd/deck card"
	G="$SD/steamapps/common/Skyrim Special Edition"
	D="$G/Data"
	P="$D/SKSE/Plugins"
	A="$SD/steamapps/compatdata/489830/pfx/drive_c/users/steamuser/AppData/Local/Skyrim Special Edition"
	mkdir -p "$S/steamapps" "$D" "$A"
	printf '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n\t"1"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n}\n' "$S" "$SD" > "$S/steamapps/libraryfolders.vdf"
	python3 -c "import struct; open('$G/SkyrimSE.exe', 'wb').write(b'x' * 100 + struct.pack('<4I', 0xFEEF04BD, 0x10000, 1 << 16 | 7, 104 << 16) + b'y' * 50)"
	echo original > "$G/SkyrimSELauncher.exe"
}

skse() { # with SKSE and Address Library
	echo loader > "$G/skse64_loader.exe"
	echo d > "$G/skse64_1_7_104.dll"
	mkdir -p "$P"
	echo b > "$P/versionlib-1-7-104-0.bin"
}

run() { # the way people run it
	# shellcheck disable=SC2002
	cat "$R/tools/install-steamdeck.sh" | SF_URL="${URL:-file://$T/one.zip}" bash -s -- "$@" > "$T/out.txt" 2>&1
	code=$?
}

newzip "$T/one"
newzip "$T/two" 's/^BlasterFireRate = 4/BlasterFireRate = 6/; s/^CameraUptiltDeg = 25/CameraUptiltDeg = 30/'

deck
skse
run
check "fresh install works" '[ $code = 0 ] && [ -f "$D/SkyrimFPV.esp" ] && [ -f "$P/SkyrimFPV.dll" ] && grep -q "All set" "$T/out.txt"'
check "settings are what ships" 'diff -q <(tr -d "\r" < "$P/SkyrimFPV.ini") <(tr -d "\r" < "$R/dist/SKSE/Plugins/SkyrimFPV.ini") > /dev/null'
check "plugin enabled in a new Plugins.txt" '[ "$(cat "$A/Plugins.txt")" = "$(printf "*SkyrimFPV.esp\r\n")" ]'
check "Play starts SKSE, original kept" '[ "$(cat "$G/SkyrimSELauncher.exe")" = loader ] && [ "$(cat "$G/SkyrimSELauncher.exe.original")" = original ]'
check "nothing half-written left" '[ -z "$(find "$SD" -name "*.new")" ]'

printf '[Input]\r\nDone=1\r\n' > "$P/SkyrimFPV_Calibration.ini"
sed -i 's/^RollRcRate = 1.0/RollRcRate=1.35 ; mine/; s/^BlasterFireRate = 4/BlasterFireRate = 9/' "$P/SkyrimFPV.ini"; echo "RollDeadbandX = 1" >> "$P/SkyrimFPV.ini"
URL="file://$T/two.zip" run
check "update keeps changed settings" 'grep -q "^RollRcRate = 1.35" "$P/SkyrimFPV.ini" && grep -q "^BlasterFireRate = 9" "$P/SkyrimFPV.ini"'
check "and brings new defaults for the rest" 'grep -q "^CameraUptiltDeg = 30" "$P/SkyrimFPV.ini"'
check "keeps a setting it doesn't list, once" '[ $(grep -c "^RollDeadbandX = 1" "$P/SkyrimFPV.ini") = 1 ]'
check "says so" 'grep -q "Kept your settings:.*RollRcRate = 1.35" "$T/out.txt"'
check "calibration untouched" 'grep -q Done=1 "$P/SkyrimFPV_Calibration.ini" && grep -q "calibration is still there" "$T/out.txt"'
URL="file://$T/two.zip" run; cp "$P/SkyrimFPV.ini" "$T/a.ini"; URL="file://$T/two.zip" run
check "running it again changes nothing" 'cmp -s "$T/a.ini" "$P/SkyrimFPV.ini" && [ $(grep -c SkyrimFPV "$A/Plugins.txt") = 1 ]'

# From a version that didn't keep the shipped settings and had some that are gone now
deck; skse; mkdir -p "$P"
sed 's/^ShowSticks = 1/ShowSticks = 0/; s/^\[Rates\]/RollAxis = 0\nArmSwitch = button:3\n[Rates]/; s/^RollView.*/InvertCameraQuat = 1/' "$R/dist/SKSE/Plugins/SkyrimFPV.ini" > "$P/SkyrimFPV.ini"
printf 'Dawnguard.esm\r\n*Other.esp' > "$A/plugins.txt"; run
check "from an older version: changed settings kept, retired ones gone" 'grep -q "Kept your settings: ShowSticks = 0$" "$T/out.txt" && grep -q "^ShowSticks = 0" "$P/SkyrimFPV.ini" && ! grep -qi "^ArmSwitch\|^InvertCameraQuat\|^RollAxis" "$P/SkyrimFPV.ini"'
check "a list without a last line break, in lower case, stays intact" '[ "$(cat "$A/plugins.txt")" = "$(printf "Dawnguard.esm\r\n*Other.esp\r\n*SkyrimFPV.esp\r\n")" ] && [ ! -e "$A/Plugins.txt" ]'
printf 'skyrimfpv.esp\r\n*Other.esp\r\n' > "$A/plugins.txt"; run
check "a disabled entry is enabled where it is" '[ "$(cat "$A/plugins.txt")" = "$(printf "*SkyrimFPV.esp\r\n*Other.esp\r\n")" ]'

cp "$P/SkyrimFPV.dll" "$T/dll"; head -c 700 "$T/one.zip" > "$T/bad.zip"; URL="file://$T/bad.zip" run
check "a damaged download changes nothing" '[ $code = 1 ] && cmp -s "$T/dll" "$P/SkyrimFPV.dll" && grep -q damaged "$T/out.txt"'
URL="file://$T/nothing.zip" run
check "no internet: says so" '[ $code = 1 ] && grep -q "Is the Deck online" "$T/out.txt"'
(exec -a 'Z:\run\media\deck\Skyrim Special Edition\SkyrimSE.exe' sleep 20) & game=$!; sleep 0.3; run; kill $game 2>/dev/null
check "Skyrim running: refuses" '[ $code = 1 ] && grep -q "Quit the game" "$T/out.txt" && cmp -s "$T/dll" "$P/SkyrimFPV.dll"'
wait 2>/dev/null

mv "$G/skse64_1_7_104.dll" "$G/skse64_1_6_1170.dll"; run
check "SKSE for another version is noticed" 'grep -q "not for your game version 1.7.104" "$T/out.txt" && ! grep -q "All set" "$T/out.txt"'
touch "$P/SpectralFairy.dll"; run; check "Spectral Fairy is noticed" 'grep -q "Use one or the other" "$T/out.txt"'
run uninstall
check "uninstall takes everything of ours out" '[ -z "$(find "$D" -name "SkyrimFPV*")" ] && [ "$(cat "$A/plugins.txt")" = "$(printf "*Other.esp\r\n")" ] && [ -f "$P/versionlib-1-7-104-0.bin" ]'

deck; rm -rf "$SD/steamapps/compatdata"; skse; run
check "never started from Steam: says what to do" 'grep -q "Start Skyrim once" "$T/out.txt" && [ -f "$P/SkyrimFPV.dll" ]'
deck; rm "$G/SkyrimSE.exe"; run; check "no game: says so" '[ $code = 1 ] && grep -q "not found" "$T/out.txt"'

# The download of the script itself is cut off anywhere: nothing may happen
deck; skse; size=$(stat -c %s "$R/tools/install-steamdeck.sh"); touched=0
for n in $(seq 200 97 $((size - 8))); do
	head -c "$n" "$R/tools/install-steamdeck.sh" | SF_URL="file://$T/one.zip" timeout 20 bash > /dev/null 2>&1
	[ -e "$D/SkyrimFPV.esp" ] && touched=1
done
check "cut off at $(( (size-208)/97 )) different places: nothing happens" '[ $touched = 0 ]'
# ---- the last crash ----
deck
skse
K="$SD/steamapps/compatdata/489830/pfx/drive_c/users/steamuser/Documents/My Games/Skyrim Special Edition/SKSE"
mkdir -p "$K"
day="$(date -d '-10 minutes' '+%Y-%m-%d')"
now="$(date -d '-10 minutes' '+%H:%M:%S')"
printf '[%s] abc1234: access violation (C0000005) at nvwgf2umx.dll+1 reading 8\r\n  after 1 min 2 s | thread 9 | the mod was doing: nothing | memory: game 4.0 GB, 5.0 of 14.0 GB left\r\n  called from: nvwgf2umx.dll+1\r\n  registers: rax=0\r\n[%s %s] abc1234: access violation (C0000005) at SkyrimSE.exe+757111 reading 0\r\n  after 21 min 5 s | thread 8 (the game'"'"'s) | the mod was doing: landing | memory: game 5.0 GB, 3.0 of 14.0 GB left\r\n  called from: SkyrimSE.exe+757111 < SkyrimFPV.dll+1200\r\n  registers: rax=0 rcx=7FF612345678(SkyrimSE.exe+1A2B3C) rdx=5\r\n[%s %s] abc1234: THE GAME ENDED HERE. access violation (C0000005) at SkyrimSE.exe+757111 reading 0\r\n  after 21 min 5 s | thread 8 (the game'"'"'s) | the mod was doing: landing | memory: game 5.0 GB, 3.0 of 14.0 GB left\r\n' "$day 00:00:01" "$day" "$now" "$day" "$now" > "$K/SkyrimFPV.crash.log"
printf '[00:00:01.000] [info] started again\r\n' > "$K/SkyrimFPV.log"
printf '[%s.100] [info] Landing: flight ended\r\n' "$now" > "$K/SkyrimFPV.previous.log"
run
check "a crash is shown after the install" '[ $code = 0 ] && grep -q "Skyrim crashed $day $now" "$T/out.txt" && grep -q "THE GAME ENDED HERE. access violation (C0000005) at S+757111" "$T/out.txt"'
check "...with who called whom, and what the registers point to" 'grep -q "called from: S+757111 < FPV+1200" "$T/out.txt" && grep -q "registers: rcx=7FF612345678(S+1A2B3C)$" <(tr -d "\r" < "$T/out.txt")'
check "...and the flight log of that session" 'grep -q "Landing: flight ended" "$T/out.txt" && ! grep -q "started again" "$T/out.txt"'
sed -i "s/$day/2020-01-01/" "$K/SkyrimFPV.crash.log"
run
check "an old crash isn't" '[ $code = 0 ] && ! grep -q "Skyrim crashed" "$T/out.txt"'
echo nonsense > "$K/SkyrimFPV.crash.log"
run
check "a broken file does no harm" '[ $code = 0 ] && ! grep -qi "traceback" "$T/out.txt"'

echo
if [ $fails = 0 ]; then echo "ALL PASSED"; else
	echo "$fails FAILED. The last run said:"
	cat "$T/out.txt"
	exit 1
fi
