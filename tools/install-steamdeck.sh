#!/usr/bin/env bash
# Skyrim FPV installer for Steam Deck (SteamOS, Desktop Mode) and other Linux PCs with Steam.
#
# Install, or update to the newest build. In Konsole:
#   curl -fsSL https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-steamdeck.sh | bash
# Remove it again:
#   curl -fsSL https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-steamdeck.sh | bash -s -- uninstall
#
# What it does:
#   1. Finds Skyrim Special Edition (internal drive or SD card)
#   2. Downloads the latest build and copies it into Data/. Settings you changed are kept, and so is your
#      radio calibration
#   3. Enables SkyrimFPV.esp in Plugins.txt
#   4. If SKSE is installed, makes Steam launch the game through it
#   5. Checks SKSE and Address Library, and tells you anything still missing
set -euo pipefail

APPID=489830
BUILT_FOR=1.7.104
RELEASE_URL="${SF_URL:-https://github.com/GreatestPanda/Skyrim-FPV/releases/latest/download/SkyrimFPV.zip}"

say()  { printf '\033[1;36m==>\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m  ✓\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m  !\033[0m %s\n' "$*"; }
die()  { printf '\033[1;31m  ✗ %s\033[0m\n' "$*"; exit 1; }

find_game() {
	say "Looking for Skyrim Special Edition"
	local steam vdf lib libs=()
	for steam in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
		vdf="$steam/steamapps/libraryfolders.vdf"
		[[ -d "$steam" ]] && libs+=("$steam")
		if [[ -f "$vdf" ]]; then
			while IFS= read -r lib; do libs+=("$lib"); done < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)".*/\1/p' "$vdf")
		fi
	done
	GAME=""
	for lib in ${libs[@]+"${libs[@]}"}; do
		if [[ -f "$lib/steamapps/common/Skyrim Special Edition/SkyrimSE.exe" ]]; then
			GAME="$lib/steamapps/common/Skyrim Special Edition"
			PREFIX="$lib/steamapps/compatdata/$APPID/pfx"
			break
		fi
	done
	[[ -n "$GAME" ]] || die "Skyrim Special Edition not found. Install it in Steam first. (On an SD card? Put it in.)"
	DATA="$GAME/Data"
	PLUGINS_DIR="$DATA/SKSE/Plugins"
	APPDATA="$PREFIX/drive_c/users/steamuser/AppData/Local/Skyrim Special Edition"
	GAMEVER="$(python3 - "$GAME/SkyrimSE.exe" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
at = data.find(struct.pack("<I", 0xFEEF04BD))  # the file's version block
high, low = struct.unpack_from("<II", data, at + 8) if at >= 0 else (0, 0)
print(f"{high >> 16}.{high & 0xffff}.{low >> 16}" if at >= 0 else "unknown")
PY
)"
	ok "Game: $GAME (version $GAMEVER)"
	if pgrep -f '^("?[A-Za-z]:\\(.*\\)?)?SkyrimSE\.exe' >/dev/null 2>&1; then  # by name, or as Proton shows it: Z:\...\SkyrimSE.exe
		die "Skyrim is running. Quit the game, then run this again."
	fi
}

# Adds the plugin to Plugins.txt, or takes it out. $1: add | remove
edit_plugins_txt() {
	python3 - "$APPDATA" "$1" <<'PY'
import os, sys
folder, what = sys.argv[1:3]
names = os.listdir(folder) if os.path.isdir(folder) else []
path = os.path.join(folder, next((n for n in names if n.lower() == "plugins.txt"), "Plugins.txt"))
lines = open(path, "rb").read().splitlines() if os.path.exists(path) else []
is_ours = lambda line: line.strip().lstrip(b"*").strip().lower() == b"skyrimfpv.esp"
place = next((i for i, line in enumerate(lines) if is_ours(line)), len(lines))
lines = [line for line in lines if not is_ours(line)]
if what == "add":
    lines.insert(place, b"*SkyrimFPV.esp")
os.makedirs(folder, exist_ok=True)
with open(path + ".new", "wb") as f:
    f.write(b"".join(line + b"\r\n" for line in lines))
os.replace(path + ".new", path)
PY
}

install_mod() {
	say "Downloading the latest Skyrim FPV build"
	TMP="$(mktemp -d)"
	trap 'rm -rf "$TMP"' EXIT
	curl -fL --retry 3 --retry-all-errors --progress-bar "$RELEASE_URL" -o "$TMP/SkyrimFPV.zip" || die "Download failed. Is the Deck online?"
	python3 - "$TMP/SkyrimFPV.zip" "$DATA" <<'PY' || die "The download is damaged. Nothing was changed: run this again."
import os, re, sys, zipfile

archive, data = sys.argv[1:3]
INI = "SKSE/Plugins/SkyrimFPV.ini"
# Settings older versions had that don't do anything any more
RETIRED = {"armswitch", "fireswitch", "detonateswitch", "invertcameraquat"} | {
    stick + end for stick in ("roll", "pitch", "yaw", "throttle") for end in ("axis", "invert")}
SETTING = re.compile(r"^\s*([^;=\[\]]+?)\s*=\s*(.*?)\s*$")


def settings(text):
    """{(section, key): (key as written, value)}, without the comments after a value"""
    found, section = {}, ""
    for line in text.splitlines():
        if header := re.match(r"^\s*\[(.+?)\]", line):
            section = header[1].lower()
        elif entry := SETTING.match(line):
            found[section, entry[1].lower()] = (entry[1], entry[2].split(";")[0].strip())
    return found


def merge(new_text, mine_text, before_text):
    """The new file, with every value the player had changed from what was shipped with it"""
    new, mine, before = settings(new_text), settings(mine_text), settings(before_text)
    kept = {k: v for k, v in mine.items() if k[1] not in RETIRED and v[1] != before.get(k, new.get(k, ("", None)))[1]}
    lines, section, extra = [], "", dict(kept)

    def rest_of_section():  # settings that work but aren't in the file as it ships
        for (where, key), (name, value) in list(extra.items()):
            if where == section and (where, key) not in new:
                lines.append(f"{name} = {value}")
                del extra[where, key]

    for line in new_text.splitlines():
        if header := re.match(r"^\s*\[(.+?)\]", line):
            rest_of_section()
            section = header[1].lower()
        elif (entry := SETTING.match(line)) and (section, entry[1].lower()) in kept:
            line = f"{entry[1]} = {kept[section, entry[1].lower()][1]}"
        lines.append(line)
    rest_of_section()
    return "\r\n".join(lines) + "\r\n", [f"{name} = {value}" for name, value in kept.values()]


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return None


with zipfile.ZipFile(archive) as z:
    names = [n for n in z.namelist() if not n.endswith("/")]
    if z.testzip() or not {"SkyrimFPV.esp", "SKSE/Plugins/SkyrimFPV.dll", INI} <= set(names):
        sys.exit(1)
    files = {name: z.read(name) for name in names}

ini = os.path.join(data, *INI.split("/"))
shipped = files[INI].decode("utf-8", "replace")
kept = []
if (mine := read(ini)) is not None:
    merged, kept = merge(shipped, mine, read(ini + ".default") or shipped)
    files[INI] = merged.encode("utf-8")
files[INI + ".default"] = shipped.encode("utf-8")

for name, content in files.items():
    path = os.path.join(data, *name.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".new", "wb") as f:  # complete before it takes the old one's place
        f.write(content)
    os.replace(path + ".new", path)
if kept:
    print("    Kept your settings: " + ", ".join(kept))
PY
	ok "Installed into Data/"
	[[ -f "$PLUGINS_DIR/SkyrimFPV_Calibration.ini" ]] && ok "Your radio calibration is still there"

	say "Enabling SkyrimFPV.esp"
	if [[ -d "$PREFIX" ]]; then
		edit_plugins_txt add
		ok "Plugins.txt updated"
	else
		MISSING=1
		warn "Start Skyrim once from Steam (it creates its Windows folder), quit, then run this again."
	fi
}

check_skse() {
	say "Checking SKSE"
	local loader="$GAME/skse64_loader.exe" launcher="$GAME/SkyrimSELauncher.exe" dll="skse64_${GAMEVER//./_}.dll"
	if [[ -f "$loader" && -f "$GAME/$dll" ]]; then
		ok "SKSE found for $GAMEVER"
		if cmp -s "$loader" "$launcher"; then
			ok "Steam's Play button already starts it"
		else
			[[ -f "$launcher.original" || ! -f "$launcher" ]] || cp "$launcher" "$launcher.original"
			cp "$loader" "$launcher.new" && mv -f "$launcher.new" "$launcher"
			ok "Steam's Play button now starts it (Skyrim's own launcher is kept as SkyrimSELauncher.exe.original)"
		fi
		return
	fi
	MISSING=1
	if [[ -f "$loader" ]]; then
		warn "SKSE is installed, but not for your game version $GAMEVER."
	else
		warn "SKSE is not installed."
	fi
	warn "  1. In a browser, open https://skse.silverlock.org and use the STEAM Anniversary Edition link (not GOG)"
	warn "  2. From the archive, copy skse64_loader.exe, $dll and the Data folder into:"
	warn "     $GAME"
}

check_address_library() {
	say "Checking Address Library for SKSE Plugins"
	local bin="versionlib-${GAMEVER//./-}-0.bin"
	if [[ -f "$PLUGINS_DIR/$bin" ]]; then
		ok "Address Library found for $GAMEVER"
		return
	fi
	MISSING=1
	warn "Address Library is not installed for your game version."
	warn "  1. In a browser, open https://www.nexusmods.com/skyrimspecialedition/mods/32444 (free account needed)"
	warn "  2. Files tab: Manual download of the 'All in One' file that covers $GAMEVER"
	warn "  3. From the archive, copy $bin into:"
	warn "     $PLUGINS_DIR/"
}

uninstall() {
	say "Removing Skyrim FPV"
	rm -f "$DATA/SkyrimFPV.esp" "$PLUGINS_DIR"/SkyrimFPV.{dll,ini,ini.default,ini.bak} "$PLUGINS_DIR/SkyrimFPV_Calibration.ini" \
		"$PLUGINS_DIR"/SkyrimFPV.{LICENSE,THIRD-PARTY-NOTICES}.txt
	[[ -d "$APPDATA" ]] && edit_plugins_txt remove
	ok "Skyrim FPV is gone. SKSE and Address Library are still there for your other mods."
}

# If the game crashed lately: where, and what the drone was doing. Short enough for a photo.
last_crash() {
	python3 - "$PREFIX/drive_c/users/steamuser/Documents/My Games/Skyrim Special Edition/SKSE" <<'PY' || true
import os, re, sys, time

folder = sys.argv[1]

def read(name):
    try:
        with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
            return f.read().splitlines()
    except OSError:
        return []

def short(line):
    line = line.replace("SkyrimSE.exe+", "S+").replace("SkyrimFPV.dll+", "FPV+")
    if line.startswith("  registers:"):  # only those that say what they point to
        line = "  registers: " + " ".join(re.findall(r"\w+=\w+\([^)]*\)", line))
    return line

crash = read("SkyrimFPV.crash.log")
starts = [i for i, line in enumerate(crash) if line.startswith("[")] + [len(crash)]
reports = [crash[a:b] for a, b in zip(starts, starts[1:])]
ends = [i for i, report in enumerate(reports) if "THE GAME ENDED HERE" in report[0]]
when = lambda line: time.mktime(time.strptime(line[1:20], "%Y-%m-%d %H:%M:%S"))
if not ends or time.time() - when(reports[ends[-1]][0]) > 3 * 86400:
    sys.exit()
last = ends[-1]
report = reports[last]
if len(report) < 3 and last > 0:  # who called whom stands in the one before
    report = report + reports[last - 1][:1] + reports[last - 1][2:]
print("\n" + "-" * 20 + " Skyrim crashed " + reports[last][0][1:20] + ". A photo of this helps to fix it: " + "-" * 20)
print("\n".join(short(line) for line in report))
# The flight log of that session: the game keeps this one and the one before
ended = reports[last][0][12:20]
for name in ("SkyrimFPV.log", "SkyrimFPV.previous.log"):
    lines = read(name)
    seconds = lambda text: sum(int(n) * m for n, m in zip(re.findall(r"\d+", text)[:3], (3600, 60, 1)))
    timed = [line for line in lines if re.match(r"\[\d\d:\d\d:\d\d", line)]
    if timed and -2 <= seconds(ended) - seconds(timed[-1]) < 120:
        print("  " + "\n  ".join(line[:200] for line in timed[-7:]))
        break
PY
}

main() {
	MISSING=0
	command -v python3 >/dev/null || die "python3 is needed and wasn't found."
	find_game
	if [[ "${1:-}" == uninstall ]]; then
		uninstall
		return
	fi
	install_mod
	[[ "$GAMEVER" == "$BUILT_FOR" ]] || warn "This build is made for Skyrim $BUILT_FOR and yours is $GAMEVER. It may not start."
	check_skse
	check_address_library
	if compgen -G "$PLUGINS_DIR/[Ss]pectral*[Ff]airy*.dll" >/dev/null; then
		warn "Spectral Fairy is installed too. Use one or the other: they both take over the camera."
	fi

	echo
	if [[ $MISSING -eq 0 ]]; then
		say "All set. Switch to Gaming Mode and press Play on Skyrim."
		echo "    Log: $PREFIX/drive_c/users/steamuser/Documents/My Games/Skyrim Special Edition/SKSE/SkyrimFPV.log"
	else
		say "Skyrim FPV is installed. Finish the steps marked ! above, then run this again."
	fi
	last_crash
}

main "$@"
