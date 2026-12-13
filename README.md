# Skyrim-FPV — SlowBlinkFPV

Fly yourself through Skyrim like an FPV drone, with a real **ExpressLRS / EdgeTX radio** (USB or Bluetooth)
and Uncrashed-style acro physics. Cast **SlowBlinkFPV** and you *become* the spirit: your character flies
with it, the world loads around you, and wherever it strikes, there you stand.
Works on **Steam Deck** and **Windows**.

- **One spell: SlowBlinkFPV.** Conjuration, **free to cast**, **unlimited** flight time and range.
- **You travel with it.** Your hidden character is carried along, so the world streams in as you fly.
  You land where it hits something, or right away on your land switch. No fall damage, and you can't be
  hurt while flying.
- **Acro flight model:** Betaflight rates (copy yours from Betaflight or Uncrashed), thrust, drag,
  motor lag and camera uptilt.
- **Contact only:** it lands you when it touches terrain, buildings, rocks, trees, props, water or a
  creature. It flies straight through invisible walls, trigger zones and collision boxes.
- **HUD in Skyrim's style:** *SLOWBLINKFPV* under the compass, live **stick gimbals** so people watching
  can see your inputs, and a small *SlowBlinkFPV* tag.
- **Calibration wizard:** maps any radio on your first cast, with no config editing.

> **Status:** early and actively developed. Built for **Skyrim 1.7.104 (Steam)**.
> Use the newest build from [Releases](../../releases/latest).
>
> Also have [Spectral Fairy](https://github.com/GreatestPanda/spectral-fairy) installed? Use one or the
> other, not both: they both take over the camera.

---

## Requirements

| What | Where | Notes |
|---|---|---|
| Skyrim Special Edition / Anniversary Edition, **Steam**, game version **1.7.104** | Steam | GOG and older game versions aren't supported by current builds |
| **SKSE64 2.3.1** (Steam AE build) | [skse.silverlock.org](https://skse.silverlock.org) → links to Nexus | Use the **Steam** build, not the GOG one |
| **Address Library for SKSE Plugins**, *All in One (1.7.104.0)* | [Nexus Mods 32444](https://www.nexusmods.com/skyrimspecialedition/mods/32444) | Free Nexus account, **Manual download** |
| An ELRS / EdgeTX radio | USB cable, or an ESP32-based ELRS TX module for Bluetooth | See [Connect your radio](#connect-your-radio) |

---

## Install on Steam Deck

Do the setup in **Desktop Mode** (Steam button → Power → Switch to Desktop). Play in **Gaming Mode** as normal afterwards.

1. **Run Skyrim once** from Steam, to the main menu, then quit.
2. **SKSE:** download it (Manual download) and extract it in `~/Downloads`. Then in Konsole
   (change `skse64_2_03_01` if your folder is named differently):
   ```
   G="$HOME/.local/share/Steam/steamapps/common/Skyrim Special Edition"
   S="$HOME/Downloads/skse64_2_03_01"
   cp "$S/skse64_1_7_104.dll" "$S/skse64_loader.exe" "$G/" && cp -r "$S/Data/." "$G/Data/" && echo "SKSE copied"
   ```
3. **Address Library:** download *All in One (1.7.104.0)* (Manual download) and extract it in `~/Downloads`. Then:
   ```
   G="$HOME/.local/share/Steam/steamapps/common/Skyrim Special Edition"
   mkdir -p "$G/Data/SKSE/Plugins" && find ~/Downloads -name 'versionlib-*.bin' -exec cp {} "$G/Data/SKSE/Plugins/" \; -print
   ```
4. **Skyrim-FPV:** run the installer in Konsole:
   ```
   curl -fsSL https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-steamdeck.sh | bash
   ```
   It finds Skyrim (internal drive or SD card), installs the mod, enables the plugin, makes Steam's **Play**
   button start SKSE, and checks SKSE and Address Library. Every line should end in a green ✓.
5. Switch to **Gaming Mode** and press **Play**.

Deck tips:
- `.local` is a hidden folder. In Dolphin, press **Ctrl+H**. Konsole commands work either way.
- Open Skyrim's console in Gaming Mode with **Steam + X** (on-screen keyboard, `~` key).
- Character name box won't confirm? Press **Steam + X** and hit **Enter** on the on-screen keyboard.
- If Steam updates Skyrim or you verify its files, run the installer again.

---

## Install on Windows

### Option A: one-line installer (no mod manager)
1. Install **SKSE**: from the archive, copy `skse64_loader.exe`, `skse64_1_7_104.dll` and the `Data` folder into
   your Skyrim folder (e.g. `C:\Program Files (x86)\Steam\steamapps\common\Skyrim Special Edition`).
2. Install **Address Library**: copy `versionlib-1-7-104-0.bin` into `Skyrim Special Edition\Data\SKSE\Plugins\`.
3. Open **PowerShell** and run:
   ```
   irm https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-windows.ps1 | iex
   ```
   It installs the mod, enables the plugin, checks SKSE and Address Library, and adds a
   **"Skyrim (SKSE)"** desktop shortcut.
4. **Start the game from that shortcut** (or `skse64_loader.exe`).

### Option B: Mod Organizer 2 or Vortex
Download **SkyrimFPV.zip** from [Releases](../../releases/latest) and install it as a mod (MO2: *Install a new
mod from an archive*; Vortex: drag it onto the Mods page). Enable it, make sure `SkyrimFPV.esp` is ticked,
and launch through **SKSE**.

### Option C: manual
Extract `SkyrimFPV.zip` into `Skyrim Special Edition\Data\`, so you get `Data\SkyrimFPV.esp` and
`Data\SKSE\Plugins\SkyrimFPV.dll` / `.ini`. Then enable `SkyrimFPV.esp` (Mods menu, or the line
`*SkyrimFPV.esp` in `%LOCALAPPDATA%\Skyrim Special Edition\Plugins.txt`).

---

## Connect your radio

The mod finds an ExpressLRS/EdgeTX radio by name. The Steam Deck's own controller and Xbox pads are
ignored, so your normal controls keep working for regular play.

**USB (EdgeTX):** plug the radio in and choose **USB Joystick (HID)**.

**Bluetooth (ELRS BLE Joystick):** needs an ESP32-based ELRS TX module. In the ExpressLRS Lua script,
choose **BLE Joystick** (the module doesn't transmit to receivers in this mode), then pair
**"ExpressLRS Joystick"**:
- **Steam Deck:** Desktop Mode → Bluetooth settings. Check with `grep -i -A4 expresslrs /proc/bus/input/devices`.
- **Windows:** Settings → Bluetooth & devices → Add device.

---

## First flight: calibration

1. Open **Magic → Conjuration** and equip **SlowBlinkFPV** (it's added when a save loads).
2. Cast it. **The first time, a calibration wizard runs** while you hold still. Follow the prompts:
   throttle down, throttle up, left stick right, right stick forward, right stick right, then flip the
   switch you want for **land here now** (or wait about 7 s to skip).
3. "Radio calibrated. Fly!" means you're flying immediately, so have some throttle ready.

The calibration is saved to `SkyrimFPV_Calibration.ini`, which updates never overwrite.
To redo it, set `Calibrate = 1` in `SkyrimFPV.ini`.

### Controls (Mode 2)
| Input | Action |
|---|---|
| Left stick ↑↓ | Throttle |
| Left stick ←→ | Yaw |
| Right stick ↑↓ | Pitch |
| Right stick ←→ | Roll |
| Land switch | Land right where you are, now |

---

## Settings

`Data/SKSE/Plugins/SkyrimFPV.ini`. Highlights:

| Section | Key | Default | What |
|---|---|---|---|
| `[Input]` | `Calibrate` | 0 | 1 = run the wizard on the next cast |
| `[Input]` | `DebugInput` | 0 | 1 = show raw axis values on screen |
| `[Rates]` | `RollRcRate` … `YawExpo` | 1.0 / 0.70 / 0.0 | Betaflight rates |
| `[Quad]` | `MaxThrustN`, `MassKg`, `Drag*`, `CameraUptiltDeg` | 5" freestyle | Flight feel |
| `[Spell]` | `MaxFlightSeconds` | 0 | 0 = unlimited |
| `[Spell]` | `GiveSpellOnLoad` | 1 | Add SlowBlinkFPV when a save loads |
| `[Camera]` | `ShowSticks` | 1 | Stick gimbals on screen |

---

## Troubleshooting

**Log file**
- Steam Deck: `~/.local/share/Steam/steamapps/compatdata/489830/pfx/drive_c/users/steamuser/Documents/My Games/Skyrim Special Edition/SKSE/SkyrimFPV.log`
- Windows: `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimFPV.log`

| Problem | Fix |
|---|---|
| Crash while loading, or nothing happens | SKSE or Address Library doesn't match your game version (check the installer's output) |
| "No radio found" when casting | Connect the radio first (USB Joystick mode or BLE paired), then cast again |
| Sticks wrong or reversed | Set `Calibrate = 1` and redo the wizard |
| Landed for no visible reason | Run `grep Impact` on the log: each impact logs what it hit |
| View mirrored | `[Camera] InvertCameraQuat = 1` |

## Known limitations
- The view follows pitch and yaw, but **not roll** yet.
- Flying very fast can outrun the world loading on slower hardware. The terrain heightmap still
  catches the ground.

---

## Building from source

Push to GitHub and the **Actions** workflow builds everything on Windows. It runs the flight-model tests,
generates `SkyrimFPV.esp`, compiles `SkyrimFPV.dll` (CommonLibSSE-NG via
[alandtse/CommonLibVR](https://github.com/alandtse/CommonLibVR) v20, which supports 1.7.104) and publishes
the **latest** release. Cached builds take a few minutes; the very first build takes about 30.

```
src/FlightModel.*   acro physics (pure C++, unit tested: tests/flight_test.cpp)
src/Input.*         DirectInput radio input
src/Drone.*         camera takeover, carrying the player, impacts, calibration wizard
src/Overlay.*       Dear ImGui HUD: title, stick gimbals, prompts
src/Plugin.cpp      SKSE entry, spell-cast events
src/Config.*        INI + calibration file
tools/make_esp.py   generates SkyrimFPV.esp (no Creation Kit needed)
tools/install-steamdeck.sh / install-windows.ps1   installers
```

Sister project: [Spectral Fairy](https://github.com/GreatestPanda/spectral-fairy) (Fire, Ice and Lightning fairies).
