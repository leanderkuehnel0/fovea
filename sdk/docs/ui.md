# Settings library (`sdk/lib/ui_core_<camera>.c`, `ui_<camera>.c`)

The cfg options (`include/cfg.h`) in the camera's own menu, in two models:

- **E-PL3: a page** (part A). The last row of Custom menu tab J becomes "Fovea" and opens a page
  that edits every option in one scrolling list, drawn by the stock menu list view. The library
  handles the rows, keys and pages itself: option core `ui_core_epl3.c` (list, keys, value text,
  cfg calls, the page lifecycle), the camera's part `ui_epl3.c`, internals `ui_int_epl3.h`.
- **E-M10 II: a native tab** (part B). The Custom menu gets a tab "L. Fovea" whose rows, value
  column and option lists the camera's menu code draws and edits: option core `ui_core_em10ii.c`
  (the option list and its limits, the values, cfg calls), the camera's part `ui_em10ii.c`,
  internals `ui_int_em10ii.h`. Ported from fenykl (2026-11-20); it replaced the E-M10 II's earlier
  page from the Eye-Fi row of tab K.

`include/ui.h` is the API of both (`FOVEA_UI_OPTS_MAX`, the counters and the E-M10 II's
`fovea_ui_install_opts` and `fovea_ui_remove` differ per camera). Used by `projects/main` and
`projects/devmon1`. Built for targets with the `ui` capability; a plugin that does not call it gets
no byte of it (`--gc-sections`).

## A. E-PL3 page

Status (E-PL3): camera-tested: the stock list view draws slot 0xF in super 0x0D,
borrowed titles show and are given back (`stray 0`), and `fovea_cfg_set` from GUI actions saves
(58 sets, 214 publishes, 0 failures). Simulator tests in `tests/test_sim.py` (program `ui`). Used by
`projects/main`. Linked into every plugin, like all of `sdk/lib/`; a plugin that does not call it
gets no byte of it (`--gc-sections`).

### A1. What it does

The last row of Custom menu tab J (Eye-Fi) becomes **Fovea**. OK or RIGHT on it opens the settings
page: **one scrolling list of all options**, looking exactly like a stock menu list because the
stock view draws it. The plugin draws no pixel and uses no camera asset. Options are listed by
`fovea_cfg_group` (sorted by `order`, equal orders in link order), each group's options in link
order; options without a group are not shown. At most 20 options (`FOVEA_UI_OPTS_MAX`, the rows of
the stock list slot); more is refused at install (`EOPTS`). The plugin passes nothing: the option
table is the cfg library's.

```
          Fovea                          header (stock widget)
  [H]  | Peaking                 Off      7 rows per screen, gold bar, values right-aligned
  [I]  |[Peak colour             red ]    selection frame (stock image)
  [J]  | Level                 ◀55▶       INT in edit mode: arrow icons around the value
       | ...                          ▮   stock scrollbar when there is a second screen
  Back MENU                    Set OK     stock footer
```

How:

- The page stays on the panel of the Custom list. Entry, every key that changes something, and
  nothing else: the library builds the item list `struct fui_slot` (`ui_int.h`, 0x2D8 bytes, the
  layout `custom_menu_build` writes) and publishes it with `fw_gui_data_set(&slot, 0xF, 0x2D8, 1)`.
  The view redraws when it handles the posted event 0x1900 in the GUI loop. `count` = options,
  `page` = cursor / 7, `visible` = min(7, count - 7 page); each row: state 1, the cursor row 2,
  value kind 9 (a UTF-16 string of at most 14 characters), title = a borrowed lang id, help ids as
  the stock J list (0x455, 0x45B on the cursor row).
- **Borrowed lang ids:** the view takes titles by lang id. Row k's title is the title id of
  `custom_menu_items[k]` (Custom tabs A..C, never on screen with the page); entry points those 20
  entries of the language array at UTF-16 copies of the option labels, every way out puts the
  stock pointers back (MENU, a system event, the exit action of super 0x0D; and the task tick if
  the GUI has been outside 0x0D for 3 ticks with ids still lent, logged as an error). Item 20's
  title (tab D) carries the header "Fovea: not saved". All 21 ids are checked against the
  firmware's item table at install.
- **Header:** lang id 0x122 ("Fovea", the overridden Eye-Fi title), or "Fovea: not saved"
  while a change is dirty and the card gate is closed (after a USB cable: until power-off) or a
  save failed since the page opened. The
  header follows at the next key (the slot is published only from GUI actions).
- **Tab column and footer** stay as the stock J list wrote them (tabs H, I, J; "Back MENU",
  "Set OK").
- **View check:** OK/RIGHT on the Fovea row opens the page only when the panel object on screen
  has the menu list view's class vtable (0x6F150894) and the language table is sane; otherwise it
  logs `NOT opened: panel P vtable V ...`, counts `refused` and stays in the stock list.

### A2. API

Header `sdk/include/ui.h` (the reference). Errors are `FOVEA_UI_E*` (negative).

| Call | Context | Does |
| --- | --- | --- |
| `fovea_ui_install()` | CPU0 task, after `fovea_cfg_init` | `EBUSY` once installed; collects the list (`EOPTS`, logged); `EAGAIN` until the GUI is in live view or playback with its language; checks 31 stock words and the 21 borrowed ids (`ESTOCK`, each mismatch logged) and installs; all or nothing |
| `fovea_ui_tick()` | CPU0 task, ~100 ms | re-applies the row's strings after a language change; computes the "not saved" state (logged when it starts); gives back lang ids left lent outside the page |
| `fovea_ui_get_stats(st)` | any | counters (`struct fovea_ui_stats`) |
| `fovea_ui_log` | any | the log module `ui`: INFO logs install, open, entry, exit, sets, system events; DEBUG adds every key and ignored event |

No hook. Startup: `fovea_log_init` -> `fovea_cfg_init` -> `fovea_cfg_task_start` ->
`fovea_ui_install` every 100 ms while `EAGAIN` -> task loop with `fovea_ui_tick`. A plugin only
declares its options and calls install and tick. `projects/main` is the
reference user.

### A3. Keys

| key | BOOL row | ENUM row | INT row | INT in edit mode |
| --- | --- | --- | --- | --- |
| UP / DOWN | cursor (wraps last <-> first) | | | ignored |
| OK | toggle | next name (wraps) | enter edit mode | leave, `cfg_set` |
| RIGHT | toggle | next name (wraps) | enter edit mode | + `step`, clamped to min..max |
| LEFT | toggle | previous name (wraps) | - | - `step`, clamped |
| dials 0x9031 / 0x9032, n steps | cursor by n (wraps) | cursor | cursor | + n x 10 x `step`, clamped |
| MENU | back to the Custom list | back | back | cancel the edit |

- No pop-ups, no help text, no confirmations, no Defaults row: every value is edited in place.
- The cursor is kept when the page is closed and opened again.
- BOOL shows `On`/`Off`, ENUM the name from `names[]` (the file identifiers), INT the decimal, in
  edit mode with the camera font's arrow icons U+A05F / U+A029 around it. Text longer than 14
  characters is cut. The value is stored only by OK in edit mode, so the INT's `on_change` runs
  once; MENU and any other way out of the page drop the edit.
- Dial direction: the rear wheel posts 0x9032 (EVT_ST_CHANGE_CTRL_RING) for both directions;
  0x9031 (EVT_ST_CHANGE_JOG_DIAL) was never seen on the camera. The direction is the sign of the
  event's step count, the low 16 bits of the action's `p2` (the stock menu actions read it with
  `exth`, e.g. StListMenu at 0x6F081D5D). The page negates it, so that the wheel turns the same way
  as in the stock menus (checked on the camera): step n > 0 moves down and increases. The user
  setting 0x1BC = 1, which reverses the stock menus, is not read. The page logs each step as
  `dial 9032 p2 <raw> step <n> -> cursor <c>` (or `value`).
- The cfg library has no string type (`config.md` 1, "no strings or lists"), so there is nothing to
  edit or show.

### A4. Persistence and context

Every change calls `fovea_cfg_set` from the GUI action, in the GUI task on CPU0: the row
shows the stored value and an error is logged at once (`set ... failed`). The settings page is the only writer while it is open; the cfg library has no locks.
**`on_change` handlers therefore run in the GUI task**: they must be cheap and must not render. The
cfg saver task writes 2 s after the last change; `fovea_ui_tick` computes the "not saved" header
state from `fovea_cfg_dirty()`, the card gate and the save counters.

### A5. Counters and log

`struct fovea_ui_stats`: `wrap_in`/`wrap_pass`/`refused` (OK/RIGHT on the Fovea row / elsewhere
in the menu / on the row but the view check failed), `entries`, `exits`, `keys`, `backs`, `sys`,
`ignored`, `sets`, `set_fail`, `publishes`/`publish_fail` (`gui_data_set` calls / returned 0),
`lends`, `returns`, `lang_stray` (ids given back by the tick), `lang_reapply`, `lang_unstable`,
`flag_missing` (the menu flags object was absent on a way back) and `cpu1_actions`, which must stay
0. With the page closed, `lends == returns`.

### A6. Limits and open points

- Firmware v1.6 addresses are in the library; a firmware change needs them checked.
- At most 20 options, labels up to 15 characters (the cfg limit), values up to 14.
- Not proven on the camera: the arrow icons around an INT value in edit mode (main has no INT
  option).
- If the camera resets while the page is open nothing persists: the language array is a RAM copy
  loaded at boot. If the GUI left the page without any exit path the library sees, tabs A..C show
  option labels until the tick gives the ids back (~300 ms, logged).

## B. E-M10 II tab

### B1. What it does

The Custom menu gets a 12th tab, **L. Fovea**, next to A..K. It is a native tab: the camera's own
menu code draws its rows, value column, option lists, help pop-ups and scrolling (7 rows per page),
and edits the values. The plugin draws no pixel and uses no camera asset; labels are inline ASCII
or stock strings.

- Row 1, **Fovea** with the value **Loaded**: an info row (help "The Fovea plugin is running.").
  RIGHT and OK do nothing on it.
- One row per cfg option with a group: title = the option's `label`, value column = its current
  value, help pop-up = the group's label. Options are listed by `fovea_cfg_group` (sorted by
  `order`, equal orders in link order), each group's options in link order; options without a
  group are not shown.

The plugin passes nothing: the option table is the cfg library's.

### B2. Limits

Checked at install; any violation refuses the whole install (`EOPTS`, each reason logged):

- 1 to 40 options with a group (`FOVEA_UI_OPTS_MAX`): 41 rows, 6 pages, the most run on the camera
  (stock tabs show 4). All option rows share one row-style entry (section 7).
- Types: BOOL and ENUM only. **INT is refused**: an option list of numbers would need more entries
  than the borrowed picker has.
- An ENUM has at most 26 names (`FOVEA_UI_VALUES_MAX`, the most a stock vertical list holds),
  and all options together at most 128 values (`FOVEA_UI_CELLS_MAX`, BOOL 2).
- Labels, ENUM names and group labels have at most 32 characters (the stock inline text cells).
  The cfg library limits labels to 15.

### B3. API

Header `sdk/include/ui.h` (the reference). Errors are `FOVEA_UI_E*` (negative).

| Call | Context | Does |
| --- | --- | --- |
| `fovea_ui_install()` | CPU0 task, after `fovea_cfg_init` | `EBUSY` once installed; collects the list (`EOPTS`, logged); `EAGAIN` until the menu code is loaded or while the menu is open; checks the stock words (`ESTOCK`, each mismatch logged) and installs; all or nothing |
| `fovea_ui_install_opts(begin, end)` | as `fovea_ui_install` | the same with the caller's option table instead of the cfg library's: a set stores the value and calls `on_change`, nothing is saved (tests, experiments) |
| `fovea_ui_remove()` | CPU0 task, menu closed | `ENOTINST`, `EAGAIN` (menu open); puts every stock word back, last installed first; `ESTOCK` when a word no longer held ours (left, logged). The tables stay resident: a page actuator built while installed still points at them |
| `fovea_ui_tick()` | CPU0 task, ~100 ms | rewrites value cells that changed outside the option lists (a late cfg load); computes the "not saved" state (logged when it starts) |
| `fovea_ui_get_stats(st)` | any | counters (`struct fovea_ui_stats`) |
| `fovea_ui_log` | any | the log module `ui`: INFO logs the install, option lists, sets and MENU in a list; DEBUG adds every picker event |

No hook, no slot. Startup: `fovea_log_init` -> `fovea_cfg_init` -> `fovea_cfg_task_start` ->
`fovea_ui_install` (retried every 100 ms while `EAGAIN`) -> task loop with `fovea_ui_tick`.
**Install before the first MENU** (section 7): at boot, the plugin starts before the menu code is
loaded, so the retry ends within ~100 ms of it, long before the user can press MENU. Do not wait
for live view first. `projects/main` is the reference user.

### B4. Keys

All stock: the tab behaves as any Custom tab.

- Main menu: Custom page, letter row **L** (below K), RIGHT or OK: the tab. In a tab, DOWN from
  K's last row also continues into L.
- UP / DOWN: rows; the list pages by 7 rows with the stock scroll bar.
- OK or RIGHT on an option row: its option list (BOOL: Off / On, ENUM: the names), the cursor on
  the current value. UP / DOWN, then OK stores it (`fovea_cfg_set`); MENU leaves the list without
  a change.
- RIGHT and OK on the info row: nothing. LEFT: the tab column; MENU: back.
- BOOL shows the stock `Off` / `On`, ENUM the name from `names[]` (the file identifiers).

### B5. Persistence and context

OK in an option list calls `fovea_cfg_set` in the GUI task on CPU0: the row shows the stored value,
an error is logged at once (`set ... failed`). **`on_change` handlers therefore run in the GUI
task**: they must be cheap and must not render. The cfg saver task writes 2 s after the last change.
A value changed elsewhere (the saver task's late load when the card mounts after the install) reaches
the value column at the next `fovea_ui_tick`.

### B6. Counters and log

`struct fovea_ui_stats`: `opens` (option lists opened), `sets`, `set_fail`, `refused` (a picker
left stock or not filled, an OK on a picker that is not ours), `refreshes` (value cells rewritten
by the tick), `late` (1: installed after the first MENU), `reallocs` (picker arrays replaced for
an ENUM above 5 names), `cpu1_actions` (callbacks on another core, must stay 0).

### B7. E-M10 II (`ui_em10ii.c`)

Firmware v1.4 addresses are in `firmware.toml` (the Custom menu tab L section) and the library. All
are data writes into tables the menu code reads; no code is patched.

- **The tab.** It borrows tab id 0x8F1, the Accessory Port menu's tab C, whose main-menu page this
  body never shows. That id already has an entry in every fixed-count by-id table a tab needs (tab
  record, tab -> config 0x40, icons, row-id list 0x4D). An id without a ModeCheck rule and a
  setting-rule record is enabled, so nothing grays the tab or the rows.
- **Install** (with a check of every stock word first, nothing written on a mismatch), one checked
  word store per pointer or count, pointer before count, so no count ever exceeds the table behind
  its pointer:
  1. re-keys row-style entry 79 (a second 0x28C, which entry 60 always matches first) to {first
     option row id, style 1, the vertical option list};
  2. config 0x40: our L1 table (one record per option row) and our RIGHT / OK tables (the info
     row's record);
  3. row-id list 0x4D: our ids;
  4. the tab record: our rows, title "L. Fovea";
  5. the tab column's green row mark;
  6. the letter list's Custom page record: 12 titles and helps (L: "Fovea", "Fovea plugin
     settings.");
  7. the letter list's RIGHT / OK records: 12, L opening the tab like A..K;
  8. the image-table words of images 2043 and 2040: our icon records (see Icons);
  9. the Custom tab list: 12 ids, last, so that the tab appears only with everything behind it in
     place.

  A store that finds a changed word rolls the install back. The tab stays installed for the boot;
  the tables live in the plugin's static RAM. `fovea_ui_remove` unwinds it: entry 79 back to
  0x0001028C from whichever row key it holds.
- **Row ids** 0xF40 (info) and 0xF41.. (options): fresh, no table of the firmware holds them, and
  the controller reads 0 for them. So each row has one value cell for 0, whose label the plugin
  rewrites (BOOL the lang id word, ENUM the text pointer word).
- **Option list.** The option row's L1 record has a callback, which the stock code calls instead of
  creating the level-2 picker; level 2 follows whatever the callback does. The style table's only
  reader (0x609F9558) looks a row's style up once, when level 2 builds the option view, so the
  callback first re-keys entry 79 to its own row id (one shared entry for every row). It then
  creates the stock option picker of Warning Level (0x115, 5 entries, plain stock init), checks
  that it looks stock, replaces its two arrays by `fw_malloc` blocks of n entries when the option
  has more than 5 values (the picker's destructor frees them with the same allocator; no memory:
  refused), clears its wrap and dial flags,
  installs our init (+0x2C: our values, nothing selectable grayed, the cursor on the current value)
  and our handler (+0x48: OK calls `fovea_cfg_set`, every other event goes to the stock handler),
  and hands it to the tab's sub-actuator. No setting of the camera is written. A picker that does
  not look stock is refused (logged, counted): with the stock handler in +0x48 it gets a handler
  that cancels every event, so its OK never sets Warning Level; with another handler it is left as
  it is.
- **Install timing.** The main menu's page actuator copies the letter list's open records once,
  when the first MENU of a boot builds the menu tree, and keeps them for the boot. Installed before
  that, letter row L opens the tab with RIGHT or OK. Installed later (`late` = 1, a warning in the
  log), letter row L is listed but RIGHT and OK on it do nothing until LEFT to the top tab column
  and RIGHT rebuild that actuator. The submenu's tab column also keeps the tab list of its last
  build: L shows there (and DOWN from tab K's last row reaches it) only after LEFT to the letter list
  and RIGHT into a tab.
- **Menu left on tab L, next boot without the plugin.** The camera saves the menu position at a
  soft power-off, and the submenu restore (0x609F3235) reads the saved tab back at the next MENU.
  Without the plugin there is no tab L. Seen on the camera (2026-11-20, menu left inside tab L,
  power switch off and on, a boot without tab L): MENU opens on Shooting Menu 1, cursor on the tab
  column, with no error. The saved position is kept: the next boot with the plugin opens MENU
  inside tab L again.
- **Icons.** The tab has its own icon, a fennel bulb with fronds and an "L" on the Custom tabs'
  plate (38 x 40, the menu's GUI palette). The stock image widgets draw it: the borrowed id's icon
  entry {0xE, 0x1C} selects images 2043 (bright) and 2040 (dim) of the common resource, and the
  install re-points those two image-table words (0xA2BD861C, 0xA2BD8610) from the stock records
  (an Accessory Port glyph with a small "C") to ours, uncached like the stock ones. The tab column
  and the letter list are those images' only users (a scan of every image-list record of the
  menu's widgets; no code operand names them), so both show the icon and nothing else changes.
  The pixels are an index grid (`lib/ui_icon_em10ii.txt`); `python3 -m fovea.icon` encodes it,
  bright and a dim remap, into the 8-bpp run-length format of the stock images
  (`lib/ui_icon_em10ii.h`, committed; a test checks that it is up to date and that it decodes back
  to the grid). The encoder reproduces every 8-bpp stock image byte for byte. Seen on the camera
  (2026-11-20): bright in the open tab and its letter row, dim otherwise, index 0 transparent.
- **Eye-Fi**: untouched, tab K is stock.
- Status: the mechanism ran on the camera in a probe plugin (2026-11-19, installed before and after
  the first MENU): tab and letter row L, kind-5 titles and helps, two option rows (an On/Off and a
  3-way list) with patched stock pickers, a row with RIGHT/OK records swallowed, no camera setting
  written. This library ran on the camera with the main plugin's options (2026-11-20: sets through
  the picker saved by the cfg library and kept over a reboot) and with a 40-option RAM table
  (2026-11-20, `fovea_ui_install_opts`): 41 rows on 6 pages with the stock scroll bar, ENUMs with
  5, 12 and 26 names (12 and 26 on reallocated pickers, with option-list pages and wrap), entry 79
  re-keyed at every open, MENU out of a list without a set, the removal (entry 79 back to stock, no
  L in the letter list), Warning Level never written, no warning or error logged.
  Simulator: `tests/test_sim.py`, `test_em10ii_ui_runs_in_the_simulator`.
