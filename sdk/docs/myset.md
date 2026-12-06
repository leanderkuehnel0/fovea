# Myset events and the mode dial (`sdk/lib/myset.c`)

Status: simulator (`tests/test_sim.py`, program `myset`; `tests/test_cfg_sim.py` for the
profiles); **on the camera** in one run (2026-12-06, section 5). E-PL3 only (capability `myset`). Used by
`projects/main` (`main_myset.c`). The firmware facts come from static analysis (section 4).

## 1. What it does

The camera's Myset (Shooting Menu 1 > Reset/Myset) saves and recalls the camera's own settings.
fovea's options live in the plugin and on the card (`config.md`), so a Myset never saw them. With
this library and `projects/main`:

- **fovea follows the Mysets.** Saving Myset n also saves fovea's options into profile n
  (`config.md` 2, profiles); recalling Myset n sets them back; resetting Myset n empties the
  profile. A button set to Myset n (Button Function) loads it while held and goes back when
  released, and fovea does the same. Options in a global group (System, MySet) are in no profile.
- **Mode dial positions can recall a Myset**, as on later Olympus bodies. On the settings page's
  **MySet** page, each of Mode P, A, S and M is `Normal` or `MySet1`..`MySet4`. Turning the dial
  to a mapped position and leaving it there half a second loads that Myset as the menu would. The shooting mode is then the one set in **MySet1 mode**..**MySet4 mode** on
  the same page (P, A, S, M), or with `Saved` the one the Myset was saved in.

A Myset recalled through a position or from the menu is the same recall: the camera applies its
settings, then fovea applies the profile.

## 2. API

Header `sdk/include/myset.h` (the reference).

| Call | Context | Does |
|---|---|---|
| `fovea_myset_install()` | CPU0 task, once | replaces the three methods (all or none): 0, `FOVEA_MYSET_ESLOT` |
| `fovea_myset_poll(&e)` | plugin task | the oldest event {kind SAVE/CLEAR/LOAD, bank 0..3, cmd RECALL/SHORTCUT/RESTORE}; false if none |
| `fovea_myset_load(bank)` | CPU0 task | loads Myset bank + 1 as the menu does (its event is queued like the menu's): 0, `EBUSY` (a picture is being taken: retry), `EEMPTY`, `ECTL`, `EFAIL`, `EINVAL` |
| `fovea_myset_registered(bank)` | CPU0 task | the Myset holds settings (setting 1003 + bank) |
| `fovea_myset_active()` | CPU0 task | the active bank as the camera records it (setting 63), for logs |
| `fovea_mode_dial()` | CPU0 task | the mode the camera's dial value says: `FOVEA_DIAL_P`..`_M` = 1..4, movie 0x0A, iAuto 0x31, ART 0x33 |
| `fovea_mode_dial_physical()` | CPU0 task | where the dial physically is (the dial reader's reading), 0 if unknown or between positions |
| `fovea_mode_dial_set(v)` | CPU0 task | moves the camera to mode v as a dial turn does (a key level): 0, `EBUSY` (key ring busy), `EFAIL` |
| `fovea_mode_dial_resync()` | CPU0 task | sets the camera's dial snapshot back to the physical reading: 1, 0 (nothing to do), `EBUSY` |
| `fovea_myset_get_stats(&s)` | any | calls per kind, stock failures, lost events, CPU1 calls |

The events are queued by the replaced methods in the caller's task (the GUI task for the menu),
in a ring of 8 under the CPU0 interrupt mask; only calls whose stock method returned 0 are
queued. A full ring drops the event (`lost`).

## 3. `projects/main`

`main_myset.c` runs from main's task loop (50 ms): it takes the events and stores, clears or
recalls cfg profiles, and watches the dial. Its options form the **MySet** page (group order 7,
`.page`, `.global`), one row `MySet >` on the main list:

| option | file name | values |
|---|---|---|
| Follow MySet | `main.myset.follow` | On (default): saves, resets and recalls reach the profiles |
| Mode P, A, S, M | `main.myset.p` .. `.m` | `off` (Normal, default), `myset1`..`myset4` |
| MySet1 mode .. MySet4 mode | `main.myset.mode1` .. `.mode4` | `saved` (default: the mode it was saved in), `p`, `a`, `s`, `m`: the mode a Myset loaded from a position shoots in |

The remap follows the physical dial (`fovea_mode_dial_physical`: the dial reader's own reading,
which a load or a mode set does not move). Turning the dial shows the camera's mode display (GUI
02:1D) until about 1 s after the dial stops; the camera refuses a Myset load once the display has
gone and the shutter is ready (section 4), but not while it shows. So when the dial has rested
500 ms on a mapped position, the Myset is loaded, then the camera is set to its mode option with
`fovea_mode_dial_set` (when it is not `Saved` and the camera is not there yet; only with the key
ring empty). The camera's own dial value now differs from the dial; turning the dial to that mode
would post nothing. So once the dial has held still 1 s (and the key ring is empty),
`fovea_mode_dial_resync` sets the camera's dial snapshot back to the dial's position; the camera
keeps its mode, and the next turn is seen (the display shows, the next load works). Readings
between two positions are ignored. A refused load is logged and not retried. No load at boot: the
first position read is the baseline. The mode option applies to loads from a position only, not
to menu recalls. Without the dial reader (not found at start, logged), the camera's dial value is
used and a change to the mode fovea set within 1 s is taken as fovea's own.

The log module `myset` writes every event, dial change (with the GUI state) and load, and a status
line every 30 s.

## 4. Firmware (E-PL3 v1.6, static analysis)

- **SettingController** (OlyShell singleton, `setting_ctl_get` 0x6EB8CE9E, vtable 0x6EE3F58C):
  saveCustom +0x44 (0x6EB8D82A), clearCustom +0x48 (0x6EB8D017), loadCustom +0x4C
  (0x6EB8D499). Each word occurs once in the image and nothing CALLs the methods directly: the
  menu's Set/Reset (0x6F0EE951), the menu recall (0x6F100612, cmd 0), the Myset button function
  (0x6EFD0470.., cmd 1 on press, 2 on release) and a debug command all load the word from the
  vtable. The slots (`firmware.toml` `slots.setting_ctl_*`, `target.toml` `sdk_slots`) are the
  first E-PL3 slots inside the code image (RAM). Evidence high.
- Save and clear go through `usrset_set(1003 + bank, 1 / 0)` (and a twin bank whose use is
  unknown); the recall applies settings
  0..580 with raw writes (no `usrset_change_cb` per setting). loadCustom refuses with 0xF0000058
  while a picture is taken or the release is armed.
- **Mode dial** (`api_modedial_get` 0x6E874334): the store *0x606014EC if set, else the dial key's
  state. Values 1 P, 2 A, 3 S, 4 M (`mode_dial_table` 0x6E91453C), high. The store is 0 in normal
  use. The dial is an A/D ladder: its reader (0x6E7115E2) keeps the debounced reading as one bit
  per position in `dial_raw` and pushes it into the key ring; the key task diffs it against the
  kind-5 snapshot (`dial_snapshot` 0x60551919), posts the dial event and sets the position the
  camera reports. A load or an injected level changes the snapshot and that position, not the
  reading. `api_modedial_set` 0x6E87430E writes the store, posts the
  dial's APPEVENT and injects the level (console `app modedial`, HFW setModeDialState); a non-zero
  store pins the dial, and the camera's own mode steps stop working until power-off (camera,
  2026-12-06). `fovea_mode_dial_set` injects the level only (`ui_key_inject_level`).
- **Load refusals**: OlyHfwUserSettingManager::loadCustomSetting (0x6EC0981B) returns 0xF0000058
  when TraShareTakeStatus::getTakeCbsState(TAKE_CBS_SHOOTING_PICTURE) == TAKE_CBS_RUN
  (0x60357BF4[0]) or getActiveReleasePermission() is true (0x60357BB8, set by
  setCtrlReleaseStatus). On the camera this is the case in live view with the shutter ready and
  not while the mode display or a menu shows.
- **A Myset holds the shooting mode** (save copies setting 34 into 65): medium-high.
- **Risk**: a plain mode change runs the bank switch with bank 0, which may restore the state from
  before a recall while a Myset is active (medium). After a load the camera reports no active
  Myset (63 = 0), so this probably does not apply to the mode option's set; not yet checked.

## 5. Camera status

First run 2026-12-06 (E-PL3, P/A/S/M mapped to Myset1..4): the slots installed, menu saves stored
profiles 1 and 2 (16 options each, `p1:`/`p2:` lines in the CF file), remap loads recalled the
Myset and then its profile. Seen:

- A load applies the Myset's saved mode and the dial follows at once (A -> Myset2 saved in S:
  `dial now 3`). Setting 63 reads 0 after a load (`active 0`): the Myset is not held as active.
- The E-PL3 has a physical mode dial (the docs said "virtual" before this run). A turn moves the
  dial value at once (in live view, 02:03) and shows the mode display, GUI
  state 02:1D inside SS_REC, from ~0.35 s after the step to ~1 s after the last one. Builds tried
  on the camera: loading 800 ms after the last change (inside the display: loads work, but the
  next steps were taken as the load's own); waiting for the display to close (refused 93 times,
  0xF0000058, active release permission); acting on OK in the display (there is no OK: the display
  closes by itself). The 500 ms rest inside the display (section 3) works on the camera
  (2026-12-06): each mapped mode loads its Myset. Setting the mode option with
  `api_modedial_set` pinned the dial (section 4); as a key level it works, but a turn to the mode
  a Myset had set was not seen (the camera's snapshot was already there). Hence the resync to the
  physical reading (section 3), not yet run on the camera.

Still open:

1. The 500 ms rest and the mode option (`dial n: MySetm load 0, gui 021d`, `mode .. dial now`),
   and whether setting the mode after a load keeps the Myset's settings.
2. Clear (Myset n -> Reset), the button function (SHORTCUT/RESTORE) and a busy refusal.
