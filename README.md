# Skyrim FPV

![with slowblink](assets/banner.svg)

Fly through Skyrim like an FPV drone, with a real **ExpressLRS / EdgeTX radio** (USB or Bluetooth) and
Uncrashed-style acro physics. Works on **Steam Deck** and **Windows**.

Three Conjuration spells, all **free to cast**:

| Spell | Range | Your trigger switch | On impact |
|---|---|---|---|
| **FPV Teleport** | Unlimited | Land on the ground below you | You step out of a summoning portal where it struck |
| **FPV Kamikaze** | 300 m | Detonate: **Fire Storm** | Fire Storm. Also goes off if it leaves its range |
| **FPV Blaster** | 300 m | Fire the spell in your **other hand** (hold to keep firing) | The flight ends, no explosion |

- **You travel with the drone**, hidden and unhurt, so the world loads as you fly, as far as you like. After
  Kamikaze and Blaster you're back where you cast from.
- **The drone never waits** for the world to load. It flies on, and the world catches up.
- **Blaster ammo:** any aimed spell works. Anything that can't be shot from a drone (bound weapons,
  summons, wards, cloaks, runes, healing yourself, or no spell at all) is replaced by **Ice Spike**.
- **Acro flight model:** Betaflight rates (copy yours from Betaflight or Uncrashed), thrust, drag,
  motor lag and camera uptilt.
- **Contact only:** a flight ends when it touches terrain, buildings, rocks, trees, props, water or a
  creature. It flies straight through invisible walls, trigger zones and collision boxes.
- **HUD in Skyrim's style, out of its way:** the spell's name and a **distance meter** at the right edge, clear
  of the compass, enemy health, messages and your own bars. Live **stick gimbals** so people watching can see
  your inputs, and a small *SlowBlinkFPV* tag.
- **Settings in the game:** rates with a live curve, camera angle, field of view, throttle, the drone's feel and
  your radio, right in the pause menu. [See below](#settings).
- **Calibration wizard:** maps any radio on your first cast, with no config editing.
- **Offline and free:** no accounts, no downloads while you play, nothing sent anywhere.

> Built for **Skyrim 1.7.104 (Steam)**. The installers below always fetch the
> [newest build](../../releases/latest).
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

**Already have SKSE and Address Library?** This is all, for installing and for every update:
```
curl -fsSL https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-steamdeck.sh | bash
```

**Starting from nothing:** do the setup in **Desktop Mode** (Steam button → Power → Switch to Desktop). Play in **Gaming Mode** as normal afterwards.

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
   button start SKSE, and checks SKSE and Address Library. Every line should start with a green ✓.
5. Switch to **Gaming Mode** and press **Play**.

Deck tips:
- `.local` is a hidden folder. In Dolphin, press **Ctrl+H**. Konsole commands work either way.
- Open Skyrim's console in Gaming Mode with **Steam + X** (on-screen keyboard, `~` key).
- Character name box won't confirm? Press **Steam + X** and hit **Enter** on the on-screen keyboard.
- If Steam updates Skyrim or you verify its files, run the installer again.
- Updating keeps your radio calibration and every setting you've changed.
- To remove the mod: the same command with `| bash -s -- uninstall` at the end instead of `| bash`.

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

Run step 3 again to update: your radio calibration and the settings you've changed are kept. To remove the mod,
see the top of [install-windows.ps1](tools/install-windows.ps1).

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

1. Open **Magic → Conjuration** and equip an FPV spell (they're added when a save loads).
2. Cast it. **The first time, a calibration wizard runs** while the drone holds still. Follow the prompts:
   throttle down, throttle up, left stick right, right stick forward, right stick right. Then flip the switch
   you want as your **trigger** on, leave it on until it says which one it saw, and flip it off. (No trigger?
   Wait 12 seconds to skip.)
3. "Radio calibrated. Fly!" means you're flying immediately, so have some throttle ready.

The calibration is saved to `SkyrimFPV_Calibration.ini`, which updates never touch.
To redo it: pause → **FPV Settings** → **Radio** → **Calibrate**, then cast.

### Controls (Mode 2)
| Input | Action |
|---|---|
| Left stick ↑↓ | Throttle |
| Left stick ←→ | Yaw |
| Right stick ↑↓ | Pitch |
| Right stick ←→ | Roll |
| Trigger switch | Teleport: land below you. Kamikaze: detonate. Blaster: fire |

A trigger that's already on when you cast doesn't count until you've flipped it off once, so a switch left on
from the last flight never sets off a Kamikaze in your face.

---

## Settings

**Pause the game, then press View** (Steam Deck), **Back** (Xbox pad) or **F8**. Works with the buttons, the
keyboard or the mouse. Changes count right away, even in the middle of a flight, and are saved when you go back.

![The rates page of FPV Settings](assets/settings.png)

| Page | What's on it |
|---|---|
| **Rates** | RC rate, super rate and expo for roll, pitch and yaw: the same numbers as in Betaflight or Uncrashed, with the curve and degrees per second. Or start from a ready-made set |
| **Camera** | Camera angle, field of view, whether the picture leans with the drone, stick gimbals on screen |
| **Drone** | Throttle mid, expo and idle, power, air drag, motor response, gravity |
| **Radio** | Your sticks and trigger live, calibrate again, deadbands, fly without a radio |
| **Spells** | Ranges, time in the air, Blaster's rate of fire, the landing portal, launch height |

**X** (or R) puts one setting back to its default, **Y** (or P) twice the whole page.

It's all in `Data/SKSE/Plugins/SkyrimFPV.ini` too, along with a few things that aren't on the screen: which radio
to use, a second switch to end a flight, and which spells Kamikaze and Blaster fall back on. Changes to the file
count the next time the game starts. Updates keep your settings either way.

---

## Troubleshooting

**Log file**
- Steam Deck: `~/.local/share/Steam/steamapps/compatdata/489830/pfx/drive_c/users/steamuser/Documents/My Games/Skyrim Special Edition/SKSE/SkyrimFPV.log`
- Windows: `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimFPV.log`

Next to it: `SkyrimFPV.previous.log` (the session before, so it survives a restart after a crash) and
`SkyrimFPV.crash.log`, where the last thing a crash leaves is a line with **THE GAME ENDED HERE**: what went wrong,
where, and what the mod was doing. Lines above it without those words are faults the game caught itself.
[Open an issue](../../issues) with those files if something goes wrong. On Steam Deck, this shows the end of all of
them:
```
find ~/.local/share/Steam/steamapps /run/media -name 'SkyrimFPV*.log' -exec tail -n 40 {} + 2>/dev/null
```

| Problem | Fix |
|---|---|
| Crash while loading, or nothing happens | SKSE or Address Library doesn't match your game version (check the installer's output) |
| "No radio found" when casting | Connect the radio first (USB Joystick mode or BLE paired), then cast again |
| "Waiting for your radio" | It's connected but silent. Move a stick; if nothing happens, reconnect it |
| The trigger does nothing | Flip it off once: it doesn't count if it was already on when you cast |
| Wrong switch is the trigger | *TRIGGER* shows between the sticks while it's on. FPV Settings → Radio → Calibrate, then cast |
| Sticks wrong or reversed | FPV Settings → Radio shows what the mod sees. Calibrate there, then cast |
| It turns too fast or too slow | FPV Settings → Rates. Copy the numbers from Betaflight or Uncrashed |
| Landed for no visible reason | Run `grep Impact` on the log: each impact logs what it hit |
| Flying through things | Look at the `World:` lines in the log (one every 5 s): state 7 means the area under the drone was loaded |

## Known limitations
- Skyrim only has collision in the area it has loaded around you. The mod never slows or stops your flight for
  it, so if your drive can't keep up you may briefly pass through things.
- You can't save while flying: such a save would load you in the air with no body. Saving is back when you land.
- Walled cities such as Whiterun are their own small worlds. Launch outside the gates for long flights.
- Not on horseback.

---

## Building from source

Push to GitHub and the [workflow](.github/workflows/build.yml) does everything: it runs the tests, generates
`SkyrimFPV.esp`, compiles `SkyrimFPV.dll` on Windows (with
[alandtse/CommonLibVR](https://github.com/alandtse/CommonLibVR) v20, which supports 1.7.104) and publishes the
**latest** release. CommonLib is compiled once and stored, so builds take a few minutes; the first one after a
CommonLib or compiler update takes about 30.

```
src/Plugin.*        SKSE entry point, spells
src/Hooks.*         where the game calls the mod
src/Drone.*         a flight from launch to landing
src/View.*          the camera, and giving the view back afterwards
src/Caster.*        carrying the hidden player along and putting them down
src/Portal.*        the summoning portal they step out of
src/World.*         cells, collision rays, creatures
src/Blaster.*       shooting the other hand's spell
src/Overlay.*       the on-screen display and the logo on the title screen (Dear ImGui)
src/Menu.*          FPV Settings in the pause menu: buttons, keys, mouse
src/Settings.*  SettingsDraw.*  Draw.h
                    what's on that screen, and how it looks
src/Input.*         finding and reading the radio (DirectInput)
src/Config.*        settings and calibration files
src/CrashTrail.*    SkyrimFPV.crash.log
src/FlightModel.*  Calibration.*  Controls.h  Timing.h  Trigger.h  WorldStream.h
                    physics, wizard, sticks, frame timing: plain C++ without the game
tests/              flight_test, radio_test, input_test, settings_test (the files), screen_test (FPV
                    Settings), crash_test, both installers, and game_test: whole flights in a
                    stand-in for Skyrim (tests/fakegame)
tools/              make_esp.py (no Creation Kit needed), make_font.py, the installers
```

## License

[GPL-3.0-or-later](LICENSE) with a [modding exception](EXCEPTIONS.md), like the CommonLibSSE NG library it's built
on: use it, change it and share it, as long as you share your version's source the same way.
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt) lists the other work in it. Skyrim itself belongs to Bethesda;
this is a fan-made mod and not affiliated with them.

The SlowBlink name and logo aren't part of that license. If you publish your own version, give it your own name
and put your own in place of them.

Sister project: [Spectral Fairy](https://github.com/GreatestPanda/spectral-fairy) (Fire, Ice and Lightning fairies).
