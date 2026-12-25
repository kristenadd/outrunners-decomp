# OutRunners on Android (the Arcade1Up Ridge Racer cabinet)

The game built for Android, aimed at the Arcade1Up Ridge Racer cabinet: a MediaTek MT8168 with four Cortex-A53
cores running **32-bit** Android 10, a 1280×960 panel at 63.65 Hz, a wheel and two pedals. It runs at **full speed
(60 fps)** there, races included, with about 5 ms of every frame to spare.

It is the same game and board as the desktop and headless builds (`src/`, `runtime/`); `main.c` only wraps them, as
`ports/sdl2/main.c` does. The frames it draws are the reference's, bit for bit: see "Checked" below.

## Building

You need the Android SDK (`ANDROID_HOME`, or `~/Library/Android/sdk`) with an NDK, build-tools and a platform, a
JDK 17, CMake, Ninja, Python 3.10+, and your ROM set (MAME's `orunners`). Then:

```bash
ports/android/build.sh path/to/orunners.zip
```

Without an argument it takes the ROM set from `rom/`, as the desktop build does. It writes
`build/android/OutRunners.apk` (package `io.github.cheviman.outrunners`), for `armeabi-v7a`, signed with a key of
its own (`ports/android/debug.keystore`, made the first time and not committed). No Gradle.

The APK carries the game's assets, taken out of your ROM set (about 20 MB, with the USA and Japan programs' data
when the set has their chips). It is your own copy: don't hand it out.

```bash
adb install -r build/android/OutRunners.apk
```

The first start copies the assets into the app's own folder (about 5 s, and again only after an APK with other
assets); each start loads them (about 5 s, a black screen).

## Controls

On the cabinet the game reads the wheel, pedals and buttons itself (`/dev/umidokey3`, `/dev/umidokey`). That is why
the manifest's `targetSdkVersion` is 25: only apps in SELinux's `untrusted_app_25` domain may read them. It doesn't
need the Wheel Bridge.

The cabinet also repeats the wheel and pedals as key presses from an input device called `umidokey2`. The game ignores
everything from it.

| Cabinet | Game |
|---|---|
| Wheel | wheel |
| Gas, brake | gas, brake (each pedal's full press is learned: floor each pedal once) |
| Shifter up, down | shift up, shift down |
| START | start |
| LIVE | a coin |
| VIEW | DJ (changes the music) |
| **START + LIVE, held 1 s** | **quit** (back to the launcher) |
| VIEW + LIVE, held 2 s | test (the operator's menu; the shifter moves, START picks) |

Elsewhere (a phone, an emulator), with no cabinet devices: the arrows or a D-pad for the wheel, gas and brake (or
A and B), Q and A (or R1 and L1) to shift, Space (or Y) for the DJ, 5 (or Select) for a coin, 1 or Enter (or Start)
to start, F2 test, 9 service, and a game controller's left stick and triggers. Back quits.

The pedals' learned travel is kept in the app's folder (`pedals.txt`), with the EEPROM (`orunners.eeprom`: the
settings) and the bookkeeping (`orunners.bookkeeping`: the course records, credits and coin counts).

## Launch extras

Every extra is optional. Strings, ints and booleans are all accepted (`--es`, `--ei`, `--ez`). An extra that is
left out keeps what was there.

### Region

| Extra | Values | Default | What it does |
|---|---|---|---|
| `region` | `world`, `usa`, `japan` | `world` | Which version of the program runs. `world` is the set's own (OUTRUNNERS EUROPA: km/h, 9 credits). `usa` is orunnersu: the speed in **mph**, a screen of its own between power-on and the title, up to 24 credits. `japan` is orunnersj: a warning typed out at power-on, and the car select's texts in Japanese. The USA and Japan programs need their code chips in the ROM set when the APK is built (the World set's .zip from MAME has them, or `orunnersu.zip` / `orunnersj.zip` beside it). Each region keeps its own settings and records (`orunners_usa.eeprom`...), since each region's program resets another's settings to its defaults. |

### Display

| Extra | Values | Default | What it does |
|---|---|---|---|
| `screen` | `left`, `right`, `both` | `left` | Which of the arcade's two monitors to show. `left` is player 1's, the one the cabinet's wheel drives; it fills the 4:3 panel as the arcade monitor did. `both` shows the two side by side (letterboxed). Only the screens shown are drawn. |
| `filter` | `sharp`, `smooth`, `nearest` | `sharp` | How the 320×224 picture is scaled to 1280×960. `sharp`: whole pixels, smoothed only at their edges. `smooth`: bilinear. `nearest`: blocky, uneven rows (960 isn't a multiple of 224). |

### The game's settings

These are the game's own settings, the ones its test mode (the operator's menu) sets. The game keeps them in its
EEPROM, so they stay until changed again, by another launch or in the test mode. They're written before the game
boots, so it starts with them. On the first start the port writes the game's defaults into the new EEPROM first,
as the game would, then the extras.

| Extra | Values | Test mode's | What it does |
|---|---|---|---|
| `difficulty` | `1`–`8` | GAME DIFFICULTY | 1 the easiest, 8 the hardest (the game sets how much traffic it puts on the road by it). The game's default is 4. |
| `time` | `-5`–`5` | TIME DIFFICULTY | Seconds added to (or taken from) the time limit of every stage, the pre-stage and the final stage too. 0, the game's default, is its normal time. |
| `free_play` (or `freeplay`) | `1`/`true`/`on`, `0`/`false`/`off` | COIN ASSIGNMENTS: FREE PLAY | Free play: START starts a game with no coin. Off sets one coin, one credit (the game's default). |
| `attract_sound` | `1`/`on`, `0`/`off` | ADVERTISE SOUND | Sound in the attract mode. The game's default is off; this port's is on (written on the first start, into the new EEPROM); after that the game's test mode or this extra decides. |

**Speed units:** the program decides them, so they follow the region: km/h for `world` and `japan`, mph for `usa`.

### For tests and measurements

| Extra | Values | What it does |
|---|---|---|
| `stats` | `1` | Every 5 s, logs the frame rate and what each frame's parts took: `adb logcat -s OutRunners`. |
| `script` | a file's path | Plays a control script (`tests/controls/*.txt`, `runtime/include/s32/script.h`) instead of the controls, from a blank EEPROM and backup RAM that it doesn't keep, and quits at its end. A repeatable load: `race_to_goal.txt` is a whole race. |
| `video_hashes` | a file's path | Writes each frame's video hash, as `orunners_game_headless --video-hashes` does. With `screen` `both`, they compare with the desktop's frame for frame. |

The app can read and write its own external folder without any permission:
`/sdcard/Android/data/io.github.cheviman.outrunners/files/`.

### Examples

```bash
adb shell am start -n io.github.cheviman.outrunners/.OutRunnersActivity --ez free_play true --ei difficulty 4 --ei time 0
```

```bash
adb shell am start -n io.github.cheviman.outrunners/.OutRunnersActivity --es stats 1 --es script /sdcard/Android/data/io.github.cheviman.outrunners/files/race_to_goal.txt
```

A Grid Start game sidecar (Grid Start's README has the format), with the settings as options:

```json
{
  "title": "OutRunners",
  "subtitle": "Sega · 1992",
  "launch": {
    "package": "io.github.cheviman.outrunners",
    "activity": ".OutRunnersActivity",
    "extras": {
      "region": "${region}",
      "free_play": "${free_play}",
      "difficulty": "${difficulty}",
      "time": "${time}"
    },
    "flags": ["clear_task"]
  },
  "options": [
    { "id": "region", "label": "Region", "default": "world",
      "values": [ { "label": "World (km/h)", "value": "world" }, { "label": "USA (mph)", "value": "usa" },
                  { "label": "Japan", "value": "japan" } ] },
    { "id": "free_play", "label": "Free play", "default": "1",
      "values": [ { "label": "On", "value": "1" }, { "label": "Off", "value": "0" } ] },
    { "id": "difficulty", "label": "Difficulty", "default": "4",
      "values": [ { "label": "1 (easiest)", "value": "1" }, { "label": "2", "value": "2" },
                  { "label": "3", "value": "3" }, { "label": "4", "value": "4" },
                  { "label": "5", "value": "5" }, { "label": "6", "value": "6" },
                  { "label": "7", "value": "7" }, { "label": "8 (hardest)", "value": "8" } ] },
    { "id": "time", "label": "Time", "default": "0",
      "values": [ { "label": "-5 s", "value": "-5" }, { "label": "Normal", "value": "0" },
                  { "label": "+3 s", "value": "3" }, { "label": "+5 s", "value": "5" } ] }
  ]
}
```

The game quits by itself on START + LIVE, so it needs no `return` block.

## How it reaches full speed

Measured on the cabinet (Cortex-A53 at 1.83 GHz). Drawn on one thread, the board's video (`runtime/src/video.c`)
took about 26 ms a frame for both screens, and the game's logic about 3 ms. Four things bring a frame down to about
11 ms of the 16.7 a 60 fps frame has:

- **The frame is drawn on four threads.** The layers, the mixer and the sprite list are each drawn in four bands of
  rows, one band to a core (`s32_video_parallel`). Each band writes only its own rows, so the picture is the same
  as one thread's.
- **Only the screen shown is drawn** (`s32_video_screens`): the arcade's second monitor is player 2's.
- **Showing the frame has a thread of its own.** The game's thread hands over a copy (about 0.9 ms) while another
  uploads, draws and swaps.
- **The state's hash is worked out only when asked for.** The game hashed its whole state at the end of every frame,
  for the tools that compare it with the reference: about 4.5 ms a frame here. Now the tools ask for it.

The game keeps the sound card's time: after each frame it waits until no more than 67 ms of sound is queued
(sampled up from 44,643 Hz to the card's 48 kHz). So it runs at the arcade's 60 fps; the panel's 63.65 Hz shows
about one frame in sixteen twice.

In a race (`race_to_goal`, about 11 minutes), every 5-second window ran between 59.7 and 60.35 fps:

| Part of a frame | Time |
|---|---|
| The game's logic and sound program | up to 3.2 ms |
| The video (four threads) | up to 4.7 ms |
| Handing the frame over | 0.9 ms |
| Left over (waiting for the sound card) | at least 5.5 ms |

## Checked

- The banded renderer draws the same frames as before, on the Mac, for every scenario in `tests/controls`, whole and
  in 4 bands (`ports/android/tools/compare_video.sh`, with `orunners_game_headless --video-parts`).
- On the cabinet, with all its threads: `coin_start` and `game_over` (11,400 frames, both screens) hash the same as
  the Mac, frame for frame.
- The state hashes (`--hashes`) are the same as before the hash became lazy.
- Home and back, and Back to quit, on the cabinet. START + LIVE needs a try on the real buttons.
