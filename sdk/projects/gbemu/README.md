# gbemu: a Game Boy emulator plugin (E-PL3)

An original emulator of the Game Boy (DMG) that runs a cartridge image from the SD card on the
camera's screen. It contains no game, no boot ROM and no game-specific code: the image is a file
the user dumps from a cartridge they own and copies to the card root. Execution starts at 0x100
with the register state the boot ROM leaves.

**Status.** The core and the plugin shell pass their tests in the GDB simulator, and the plugin
**runs on the camera** (2026-11-12, one cartridge image of 32 KiB without a mapper): the image
loads, Fn starts and pauses, the keys work, the picture is right and the log reports 96 to 100 %
of full speed. Seen there: 8 to 11 ms of emulation per frame for a game that polls for VBlank,
17 to 34 ms for drawing a whole picture into one layer buffer, and the GUI flipping the layer's
buffers 5 to 40 times in ten seconds, mostly after key presses. Not run on the camera: images
with a mapper, images above 256 KiB (the lent buffer), the drawing into both buffers described
below (written after that run).

## Use

```sh
uv run fenykl plugin build sdk/projects/gbemu     # -> sdk/projects/gbemu/build/epl3/FENYKL.BIN
```

Copy `FENYKL.BIN` and the image to the card root. The image is named **`GAME.GB`** or
**`GAME.ROM`** (the first one found is used). The camera boots as stock. In live view a short
**Fn** press starts the game and another one pauses it and gives all keys back to the camera; the
game also stops while the camera shows anything but live view (MENU still opens the menu).

| camera | Game Boy |
|---|---|
| arrow pad | direction keys |
| OK | A |
| INFO | B |
| PLAY | START |
| DEL | SELECT |
| Fn | start / pause the emulator |

`C:\FENYKL.LOG` says what happened: the name the image opened under and which spellings open,
the cartridge type and whether the header's checksums hold, where it draws, and after 120 frames
and then every 600 the time per emulated frame, per blit, and the speed in percent of a Game Boy.

**File names.** The firmware takes the last three characters of a dotted name as its extension
(`sdk/README.md`, "Getting output"), so a plain `C:\GAME.GB` is looked up as `GAM.EGB` and never
opens. The plugin opens `GAME.GB` spelled with a trailing space, which the same parser turns into
the directory entry a PC writes for `GAME.GB`; `GAME.ROM` needs no such help and is the fallback.

## Parts

| file | what |
|---|---|
| `gb.h`, `gb_cpu.c`, `gb_mem.c`, `gb_ppu.c` | the core, portable C without firmware calls: LR35902 (all opcodes, flags, cycle counts), interrupts with the EI delay, HALT, timer, joypad, a serial port with nothing connected, OAM DMA, PPU line timing with STAT/LYC/VBlank interrupts, a line renderer (background, window, 8x8 and 8x16 sprites with the DMG priority rules and the ten-per-line limit), cartridges without a mapper and with MBC1, MBC3 (no clock) and MBC5 |
| `gb_blit.h`, `gb_blit.c` | scales the 160 x 144 frame to 400 x 432 (2.5 x 3, about square on the 16:9 panel) into an 8-bit surface, skipping rows that did not change |
| `gb_opt.h` | builds those files at `-O2` (the SDK default is `-Os`) |
| `gbemu.c` | the plugin: reads the image (up to 256 KiB into the plugin's own memory, larger images up to 2 MiB into a buffer lent from the firmware's RECFILE area), draws into both buffers of OSD layer 1 with the live-view palette's white, two greys and black, maps the keys through the key layer (one handler per key), paces to 59.7 frames/s and skips drawing when it is behind |

The GUI flips between the two buffers of the layer whenever it redraws. A picture drawn only into
the buffer on screen left the other one seconds old, and every flip showed that old picture until
a full redraw was through (seen on the camera). So both buffers are kept current: the one on
screen every frame, the other one when the frame has 4 ms to spare or after eight frames without,
changed rows only. Two rows of each buffer are drawn again every frame whatever they hold, which
repairs within 72 frames what the GUI painted over the picture.

Two things keep the cost down without changing what is emulated (`gb.h`):

- **Waiting loops.** Many games do not halt between frames but poll a flag in a short loop. When
  such a loop only reads and its registers repeat, its further iterations are identical: their
  cycles are added without running them, up to the next event. The machine state is the same as
  if they had run (tested against the plain interpreter, `test_sys.c`).
- **Unchanged rows.** A row is drawn again only if VRAM, OAM, the registers of that line or its
  window line differ from what it was last drawn from, and the plugin does not blit a frame in
  which no row was drawn.

Not implemented: sound, saving cartridge RAM to the card (battery saves are lost at power-off),
the MBC3 clock, MBC2 and other mappers, Game Boy Color, the link cable. Timing is exact per
instruction, not per cycle: an instruction's bus accesses all see the clock of its first cycle, a
line is drawn as a whole at the end of a fixed 172-cycle mode 3, so effects that change registers
in the middle of a line are not reproduced.

## Speed (simulator)

`uv run python tests/sim/gbemu/bench.py` counts the host instructions per emulated frame from the
simulator's instruction trace (`bench.c`: programs and scenes written for it). Measured:

| work per frame | host instructions |
|---|---|
| line timing, timer, interrupts with the CPU halted | 56,000 |
| a program that polls a flag for VBlank and does 1,000 instructions of work | 257,000 in all (703,000 without the waiting-loop shortcut) |
| a program that never waits (10,700 Game Boy instructions, about 64 host instructions each) | 745,000 in all |
| drawing every row: scrolled background, window bar, 40 sprites | 359,000 |
| a drawn frame in which no row changed | 14,000 |
| scaling a frame, every row | 427,000 |
| scaling a frame, no row changed (not even called when the core drew no row) | 62,000 |

The camera was taken to run very roughly 45 million simple instructions per second on one core,
754,000 per Game Boy frame. The camera run suggests about half of that for this code (some
210,000 to 250,000 instructions of emulation took 8 to 11 ms, with the live view running), so the
following is optimistic by up to a factor of two:

- A game that waits for VBlank (by HALT or by polling) and whose picture mostly stands still:
  around 270,000 a frame, about a third of the budget; full speed with every frame shown. A
  frame in which everything is redrawn costs about 1,040,000, so it takes longer than its
  1/60 s and the next one is not drawn.
- A game that scrolls redraws and rescales every row every frame: 786,000 per drawn frame on
  top of the emulation, so full speed with every second or third frame shown.
- A game whose code never waits does not reach full speed even undrawn.

The plugin skips up to five frames in a row and falls into slow motion beyond that. Cache misses
and the uncached OSD memory are not in these numbers; the log's times are the real measurement.

Ideas not tried: drawing and scaling on CPU1, the display's hardware-scaled overlay layer instead
of scaling in software, an assembly interpreter loop, a faster tile loop (56 host instructions a
tile now) and a per-line sprite list (the 40 OAM entries are scanned on every drawn line).

## Tests

`tests/test_sim.py` runs, from `tests/sim/gbemu/`:

- `test_cpu.c`: every accumulator, increment, rotate, 0xCB and 16-bit operation against a
  reference written from the definitions; DAA against decimal arithmetic; fixed programs with
  their cycle counts, conditional jumps, calls and returns taken and not.
- `test_sys.c`: timer rates and interrupts, EI delay and priorities, HALT, joypad, banking, PPU
  timing (STAT modes, LYC, interrupt counts per frame), OAM DMA, serial, and the waiting-loop
  shortcut against the plain interpreter over eleven loop shapes.
- `test_ppu.c`: frames of random scenes against a per-pixel reference, a program that draws,
  LCD off, frame skip, the skipping of unchanged rows, the scaler.
- `test_shell.c`: the plugin itself (`gbemu.c`) with the real key, event and log libraries
  against mocks at the firmware's addresses, with a card that looks names up as the firmware
  does: reading the image into the pool and into the lent buffer, Fn start and pause, keys held
  together, frames in the shown layer buffer, GUI flips, frame skipping, the menu, the erase.

The test programs are byte arrays in those files; no test needs a cartridge image.
