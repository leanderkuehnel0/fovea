# fovea

Film looks, grain and shooting aids for early Olympus Micro Four Thirds cameras.

fovea adds a small mod loader to the camera's firmware. At every boot the loader reads a plugin,
`FOVEA.BIN`, from the SD card and runs it next to the stock firmware. You flash the firmware once;
after that, updating fovea means copying a file to the card, and removing that file gives you the
stock camera back.

![The info screen with the main plugin: battery percentage, focus distance and depth of field, focus meter](pics/main-info-screen.png)

> [!CAUTION]
> This is experimental software that patches your camera's firmware. A failed flash can brick the
> camera. Only use it on a camera you can afford to lose.

> [!NOTE]
> Most of the code and the reverse engineering in this repository were written with frontier LLMs.
> Read and run it with that in mind.

## Features

The `main` plugin, mostly on the E-PL3:

**Film simulation**
- 21 film looks modelled on stocks such as Portra 400, Gold 200, Ektar 100, Kodachrome, Velvia,
  Superia, CineStill, Tri-X, HP5 and Acros, with adjustable strength and warmth. Colour runs through
  the camera's own image pipeline, so live view shows what the JPEG gets.
- Tone curves and a Color Chrome style effect on stills.
- Film grain (fine or coarse) and halation on stills, added to the raw image before the camera
  develops it.
- The look's name goes into the photo's EXIF description, and a tag on screen shows the active look.
- A quick panel on the Fn button to change look, strength, warmth and grain without the menu.

**Shooting aids**
- Focus distance and depth of field on screen
- Focus meter
- Focus peaking
- Battery percentage
- Manual lens data in the EXIF: focal length, aperture and lens model for lenses without contacts
- Fn button: screenshot or the film panel
- Pre-capture on the E-M10 Mark II: while you half press, a silent burst keeps the last 6 frames,
  and the full press saves them with the shot

Everything is configured on a settings page inside the camera's own menu.

## Supported cameras

| camera | firmware | status |
|---|---|---|
| Olympus PEN E-PL3 | body 1.6 | main target, everything above |
| Olympus OM-D E-M10 Mark II | body 1.4 | partial: a settings tab, battery percentage, focus meter, focus distance and depth of field, pre-capture, film looks (colour, tint, tone and curve) and film grain, screenshot or next film look on a button (Button Function). Ported from fenykl, where it ran on the camera; the fovea build and loader have not run on it yet ([install](#install-on-the-e-m10-mark-ii)) |

## Install on the E-PL3

You need Linux or macOS with [uv](https://docs.astral.sh/uv/) (Python 3.12+), and an E-PL3 with
body firmware 1.6 (Setup menu > Firmware).

### 1. Get the stock firmware

fovea does not distribute Olympus firmware. Find `OLY_E_086_1600_0000_0000.BIN` yourself (dumps of
it circulate online, or extract it from the Olympus updater) and put it into `firmware/`. Check it:

```sh
sha256sum firmware/OLY_E_086_1600_0000_0000.BIN
# 89b70dd65c6739de1cd762777205953ee15864df73369b84815df7ed8a0eb4b1
```

### 2. Build the toolchain

Plugins are built with an mn10300-elf cross toolchain (GCC 16.2, binutils 2.47). The script
downloads the sources and needs a host C/C++ compiler, make, about 3.5 GB of disk and about 15
minutes. It installs into `toolchain/install/`:

```sh
toolchain/build.sh /tmp/fovea-dl /tmp/fovea-build
```

### 3. Patch the firmware

```sh
uv sync
uv run fovea patch apply epl3/fovea-loader --output E0869999.BIN
# wrote E0869999.BIN (46596160 bytes, sha256 c1f2bd955542b1a3bf52c52ab5ef74f4195122cb1cdf4da27373c077fc04ca18)
```

### 4. Flash it from the SD card

1. Charge the battery fully. Take off the lens and anything on the accessory port.
2. Format a plain SD/SDHC card in the camera (no Eye-Fi or other Wi-Fi card).
3. Create the folder `DCOLYMP` in the card root and copy `E0869999.BIN` into it. The name must be
   exactly `DCOLYMP/E0869999.BIN`, upper case, and it must be the only `E086*.BIN` there.
4. Camera off, card in. Hold **OK** and switch the camera on. Keep holding OK until the orange lamp
   on the front lights up, then let go. The screen stays black.
5. Wait a few minutes until the lamp blinks rapidly. **Do not switch off or open the battery or
   card door while the lamp is lit.** An interrupted flash is the main way to brick the camera.
6. Switch off, delete `DCOLYMP` from the card (otherwise every power-on with OK held reinstalls it),
   and switch on.

The camera now behaves like stock, and Setup menu > Firmware still shows body 1.6. If the camera
boots into live view in step 4, the update did not start: try again, holding OK firmly before
switching on.

> [!CAUTION]
> Never run a USB firmware update from a PC with `FOVEA.BIN` on the card.

### 5. Install the main plugin

```sh
uv run fovea plugin build sdk/projects/main
uv run fovea payload info sdk/projects/main/build/epl3/FOVEA.BIN   # must end with "loader accepts"
```

Copy `sdk/projects/main/build/epl3/FOVEA.BIN` into the **root** of the card, not into `DCOLYMP/`,
and switch the camera on.

To update, build again and replace `FOVEA.BIN`. Nothing needs to be flashed again.

### Coming from fenykl

The fovea loader opens `FOVEA.BIN` instead of `FENYKL.BIN`, so flash the new firmware once. Old
settings are not carried over; delete the `FENYKL.*` files from the card.

## Install on the E-M10 Mark II

> [!WARNING]
> The E-M10 II port comes from fenykl, where its loader, settings tab, Button Function entry, film
> looks and grain ran on the camera (2026-11-17 to 11-25). fovea's own loader and plugin have not
> run on an E-M10 II yet. Expect rough edges, and report what you see (`FOVEA.LOG` helps).

You need the same tools as for the E-PL3, and an E-M10 Mark II with body firmware 1.4 (Setup menu >
Firmware).

### 1. Get the stock firmware

Find `OLY_E_120_1400_0000_0000.BIN` (dumps of it circulate online, or extract it from the Olympus
updater) and put it into `firmware/`. Check it:

```sh
sha256sum firmware/OLY_E_120_1400_0000_0000.BIN
# ff9d302318ecf6e06c0b31c181fc6a185e93623e819749db31cec7977fa92052
```

### 2. Build the toolchain

The same toolchain as for the E-PL3; skip this if you built it already:

```sh
toolchain/build.sh /tmp/fovea-dl /tmp/fovea-build
```

### 3. Patch the firmware

```sh
uv sync
uv run fovea patch apply em10ii/fovea-loader --output E1209999.BIN
# wrote E1209999.BIN (69599232 bytes, sha256 b7fe78eab43183ee10e15391a176118084607f1047555df99b92adc8afe8f69f)
```

### 4. Flash it from the SD card

1. Charge the battery fully. Take off the lens.
2. Format a plain SD/SDHC card in the camera (no Eye-Fi or other Wi-Fi card).
3. Create the folder `DCOLYMP` in the card root and copy `E1209999.BIN` into it. The name must be
   exactly `DCOLYMP/E1209999.BIN`, upper case, and it must be the only `E120*.BIN` there.
4. Camera off, card in. Hold **OK** and switch the camera on. Keep holding OK until the orange lamp
   on the front lights up, then let go. The screen stays black.
5. Wait a few minutes until the lamp blinks rapidly. **Do not switch off or open the battery or
   card door while the lamp is lit.** An interrupted flash is the main way to brick the camera.
6. Switch off, delete `DCOLYMP` from the card (otherwise every power-on with OK held reinstalls it),
   and switch on.

The camera now behaves like stock, and Setup menu > Firmware still shows body 1.4. If the camera
boots into live view in step 4, the update did not start: try again, holding OK firmly before
switching on.

To go back, flash the stock `OLY_E_120_1400_0000_0000.BIN` the same way, renamed to
`DCOLYMP/E1209999.BIN`. The OK-held update runs before the loader, so this works whatever
`FOVEA.BIN` or `FOVEA.TST` holds.

> [!CAUTION]
> Never run a USB firmware update from a PC with `FOVEA.BIN` on the card.

### 5. Install the main plugin

```sh
uv run fovea plugin build sdk/projects/main
uv run fovea payload info sdk/projects/main/build/em10ii/FOVEA.BIN   # must end with "loader accepts"
```

Copy `sdk/projects/main/build/em10ii/FOVEA.BIN` into the **root** of the card, not into
`DCOLYMP/`, and switch the camera on. To update, build again and replace `FOVEA.BIN`.

**Trying a build once:** copy it to the card root as `FOVEA.TST` instead. At the next boot without
a USB cable, the loader reads it, deletes it from the card and only then runs it, so it runs exactly
once; if it is missing or broken, the loader runs `FOVEA.BIN`. The boot after that runs `FOVEA.BIN`
again.

When the loader runs a plugin:

| boot | plugin |
|---|---|
| power switch On | yes |
| battery connected while the switch is already On | yes, unless a USB cable is in |
| OK held at power-on (firmware update from the card) | no |
| USB cable plugged into the switched-off camera | no |
| battery inserted with the switch Off | no |
| watchdog reset after a crash | no (expected, not measured on the camera) |

### Coming from fenykl

The fovea loader opens `FOVEA.BIN` and `FOVEA.TST` instead of `FENYKL.BIN` and `FENYKL.TST`, so
flash the new firmware once. Old settings are not carried over; delete the `FENYKL.*` files from
the card.

## Using it

### E-PL3

Open the settings with MENU > Custom menu, tab **J**, last row **Fovea**, then OK. If the row is
there, the plugin is running. A changed setting takes effect at once and is saved two seconds later.
fovea takes over the Eye-Fi row, so Eye-Fi cannot be configured while it runs.

On the card, the plugin keeps its settings in `FOVEA.CF0`/`FOVEA.CF1` (delete them to reset) and
writes a log to `FOVEA.LOG`.

**If something goes wrong:** switch off (take the battery out if the camera hangs), delete
`FOVEA.BIN` from the card on a computer, and the camera boots like stock again.

### E-M10 Mark II

Open the settings with MENU > Custom menu: after tab K there is a tab **L. Fovea**. Its first row
reads **Fovea Loaded**: if it is there, the plugin is running. Every other row is one setting,
edited like any stock Custom menu row (OK, pick a value, OK). A changed setting takes effect at once
and is saved two seconds later.

**Screenshot or film look on a button:** MENU > Custom menu > B > Button Function, pick Fn1, Fn2,
Fn3, REC or L-Fn and choose **Screenshot** (its help line starts with "(Fovea)"). A press then
saves `SHOTnnnn.PPM` to the card root. To step through the film looks with that button instead,
set **Fn entry** (System rows of tab L) to FilmLook and switch the camera off and on: the entry
becomes **Film look**. Without fovea loaded the button does nothing.

**Film looks:** the colour applies at once. The look's tint, tone and curve need the camera's
image-processing hooks, which fovea installs shortly after power-on during a brief live-view pause,
or at the first visit to playback if that pause is refused. The look's tag on the INFO screen is
white until then and yellow once the whole look applies. Film grain goes into the raw image of each
still and adds a few seconds to every shot. Not on this camera yet: Color Chrome, toning, the fitted
curves of Rose Matte and Coral Haze (their colour matrix applies), halation, peaking and the EXIF
fields.

On the card, the plugin keeps its settings in `FOVEA.CF0`/`FOVEA.CF1` (delete them to reset) and
writes a log to `FOVEA.LOG`.

**If something goes wrong:** switch off. If the camera hangs, take the battery out and set the
switch to Off before you put it back: a battery inserted with the switch On runs the plugin again.
Delete `FOVEA.BIN` and `FOVEA.TST` from the card on a computer, and the camera boots like stock
again.

## Writing plugins

A plugin is a directory of C files with a `plugin.toml`. `uv run fovea plugin build <dir>` turns it
into a `FOVEA.BIN` for every camera it lists. Everything fovea does on the camera lives in
`sdk/projects/main`. To change it, read:

- [`sdk/README.md`](sdk/README.md): the SDK, the firmware API, hooks, the ABI and the development loop
- [`sdk/docs/`](sdk/docs): one document per library (logging, config, HUD, settings page, keys, ...)
  and the reverse-engineering notes (image pipeline, EXIF)

Run the tests with `uv run pytest -q`. They build plugins and run them in the GDB simulator, so they
need the toolchain; tests that need a stock firmware image skip without one.

| path | contents |
|---|---|
| `py/fovea/` | the `fovea` command: firmware unpacking and patching, payload packing, plugin builds |
| `sdk/include/`, `sdk/lib/` | the plugin SDK: headers and libraries |
| `sdk/arch/<camera>/` | per camera: firmware tables, loader, link script |
| `sdk/projects/main/` | the plugin |
| `tests/` | pytest suite and simulator tests |
| `toolchain/` | the cross-toolchain build script |
| `firmware/` | put stock firmware images here (never committed) |

## Credits and license

fovea started as a fork of [fenykl](https://github.com/atx/fenykl) by Josef Gajdusek, which created
the loader, the SDK and the first plugins. MIT licensed, see [LICENSE](LICENSE).

fovea is not affiliated with or endorsed by OM Digital Solutions or Olympus. Camera and film names
are trademarks of their owners and are used only to describe compatibility and looks.
