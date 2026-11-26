# Image stabilizer (E-PL3)

Status: static analysis of the E-PL3 v1.6 image (2026-11-25), plus the traffic the passive watch
build (`projects/iswatch`, section 7) logged on the camera on 2026-11-25 (two boots, 93 TX and 46 RX
frames, none lost, no CPU1 call, no crash; section 5). The watch's capture ring is
simulator-tested (`tests/sim/iswatch/`). The shift experiment (7.1) then moved the stage on the
camera: one step is about 0.92 px (7.3), and the stage moves only with the IS power on (7.2).
Evidence tags: [static] read in a disassembly, [camera] seen on the camera.

Goal behind this: pixel-shift capture (several exposures with the sensor moved by a known step
between them, merged on a PC). Nothing in the SDK moves the stage; section 6 lists what is safe
to try first.

## 1. Hardware

- The stabilizer has its own MCU. Its firmware is block 4 of the stock image (`04.ibis-code-01.bin`
  after `fovea unpack`, 64 KiB, type `OM`), a Renesas H8S-family core, big-endian: vector table
  0x000..0x13F, reset 0x56E (`mov.l #0x400934,er7`), code from 0x200, RAM 0x400000.., the
  stabilizer's own peripherals at 0xFF3F20xx (written through a busy flag at 0xFF3F20FF), a 10-bit
  ADC at 0xFF3F1000 (results 0xFF3F1010..16), the link's serial unit at 0xFF40D0xx [static].
  Disassemble it with a binutils `h8300-elf` objdump, `-b binary -m h8300s` (any binutils source
  tree; `--target=h8300-elf`, `make all-binutils`).
- **The stage is step-driven and open loop** [static]: each axis is a pulse and direction channel
  (10 MHz time base divided per step rate, acceleration ramp from a speed table at 0x400390 with
  steps per speed at 0x4003A0), with backlash compensation and a home sensor per axis
  (0xFF3F20EE bit 1). The position is a step counter (u16 0x400580 axis 1, 0x400582 axis 2), not a
  measurement. The ADC reads the two gyros (channels 1 and 2) and two monitor inputs (0 and 3);
  0xFF3F20E4/E6 are the gyros' offset DACs (8-bit, 0x80 at reset).
- **The link** [static]: SIO channel 4 of the main CPU, full duplex, 100 kbit/s, plus GPIO lines
  RST 88, CS 89, RQ 90 (MCU has a message), RDY 91 and TRG 224. TRG is only driven by the console
  command `bc trg` (0x6E737FF2); normal shooting never touches it.

## 2. The main CPU's driver (`bc_*.c`, "Blurring Correction")

Modules in address order [static]: `bc_adj` 0x6E7369xx, `bc_debug` (console `bc ...`)
0x6E737Exx, `bc_ext`, `bc_info`, `bc_main` 0x6E73A1xx, `bc_param`, `bc_scpu` 0x6E73A7xx..B6xx,
`bc_ssc`, `bc_ssc_low` 0x6E73BAxx..C2xx, `bc_stab` 0x6E73C5xx, `bc_stage` 0x6E73D8xx,
`bc_stagelife`, `bc_ts_data`, `bc_firmup` 0x6E73E7xx.

- **Clients** call the request entry 0x6E739966 (A0 = request, u16 op 2..31 at +0, done callback
  at +4; a jump table sends each op to `bc_stab` 0x6E73CB3D, `bc_stage` 0x6E73DA15 and others).
  Callers outside the module: 0x6E71ABC5, 0x6E78B8BA, 0x6E78B988, 0x6E79178F, 0x6E792BBE,
  0x6E793C46. Its entry has a branch at +4, so it cannot be hooked.
- **`bc_ssc_low`** turns requests into frames: state 5 (0x6E73BBF3) builds a TX frame
  `[N][N payload bytes]`, N <= 15, at 0x6055F9F8; state 7 (0x6E73BD6F) reads a reply of at most 16
  bytes into 0x6055FA08; state 8 (0x6E73BDF1) checks its first byte against the length it expected
  and reads the rest if the reply is longer than one chunk.
- **`bc_scpu`** moves bytes: `bc_sio_xfer` 0x6E73B1E8 (A0 = `{u8 dir (1 TX, else RX), +4 data,
  +8 len, +12 done cb, +16 arg}`) sets `bc_sio_ptr`/`bc_sio_left` (`firmware.toml` data) and calls
  **`bc_sio_tx`** 0x6E73B20F or **`bc_sio_rx`** 0x6E73B29F, which start one chunk of at most 16
  bytes. Their completion handlers (0x6E73B307, 0x6E73B342) run as deferred calls and call them
  again for the next chunk. These two are the only code in the driver that starts a transfer:
  every frame in either direction passes through them (both are hookable, `firmware.toml`).
- **Deferred calls** (0x6E635F64: queue `{fn, arg}` at 0x6043E54C, write 1 to 0x9A1000F4) run in
  the handler of interrupt 23, level 5 (registered at 0x6E635F18). Code hooked in the BC driver
  therefore runs in interrupt context, on the stack of whatever task was interrupted.
- The debug flag u32 0x603495EC makes `bc_scpu` print every byte on the console. The watch does
  not use it: printing a line per byte on the UART would change the link's timing.
- **Sending a command**: `bc_command` 0x6E73A8F5 (`firmware.toml`), the call all 39 senders use
  (`bc_stab`, `bc_stage`, the console's `bc com`). It looks the command up in a descriptor table
  (0x6E9399D0 for 0x00..0x26, 0x6E939BA4 for 0x40..0x45; 12 bytes per command: u16 type 1 send,
  2 send and read the reply, 3 send and wait for the done message; a builder that packs the
  request's arguments; a done handler), sends it and waits. Its entries match the MCU's command
  table: commands without an MCU handler have type 0 and are refused (0x8226). 0x1C is type 1, its
  builder sends `[2][1C][u8 at req +12]`. Type 3 commands (0x01, 0x04, 0x05, 0x17, 0x1D, 0x1E, 0x1F) sit in a two-slot wait list
  (`data.bc_ssc_wait`) until the message of their type arrives through the standing 0x21 request
  (RQ). The wait is one global event flag (0x6E69195A) with no timeout: two callers at once would
  wake each other, so a plugin sends only while `bc_ssc_active` and both wait slots are 0.
  Messages of type < 0x27 are also published as the u16 property 0x2122 (`type << 8 | status`).

## 3. The MCU's command protocol [static]

A frame is `[N][cmd][N-1 argument bytes]`; the receive interrupt (vector 18, 0xD228, on CS)
stores it at 0x4003C0, rejects `cmd >= 0x46` and calls the handler from the u32 table at 0xE898
(70 slots; 41 point at 0x122A, which does nothing). 16-bit arguments are little-endian. Replies
use the same shape (`[N][...]`, sent by 0xD376); messages the MCU starts itself are queued by
0xD1DA/0xD206 and announced on RQ.

| cmd | handler | what |
|---|---|---|
| 0x00 | 0x5C2 | firmware version: reply `[3][01 35 00]` from ROM 0xF210 [camera] |
| **0x01** | 0x5DA | **relative move**: `[5][01][steps lo][steps hi][axis][dir]`, axis 0 = 1, 1 = 2, else both; dir 0 = +, else -. Backlash compensation is off during the move; done message `[2,1,0]` |
| 0x04 | 0x6E4 | home each axis (the position counter is 0 at the home sensor, 0x910E), then move to the centre (0x9656); done message `[2,4,status]` |
| 0x1D | 0x8DC | home only (0x8D3A: no move to the centre) |
| **0x05** | 0x714 | **move both axes to the centre** (0x95A6: 0x9656 and its axis-2 twin 0x9804, approached from one side); done message `[2,5,0]`. The camera sends it after every stabilized shot [camera] |
| 0x1E | 0x90C | a further homing / moving path (0x8D3A or 0x99D2; not traced) |
| 0x08 / 0x09 | 0x740 / 0x748 | start / stop the detection loop (timer callback 0x1356: gyros sampled, no correction) |
| 0x0C | 0x760 | sets the gain 0x400494 from its u16 argument (as tag 0x13) and replies four u16 (0x400442, 0x400444, 0x4004DC, 0x4004DE; not traced) |
| **0x16** | 0x7D6 | **start correction**: latch the offset (0xA0EE), then the loop 0x14E6 after a settling delay |
| **0x17** | 0x800 | **stop correction** (0x200E: the drives ramped down by 0xB5A2), back to detection; message `[2,0x17,status]`. Whether the stage is re-centred then is not traced |
| 0x18 | 0x81C | set or clear bit 0 of the stabilizer register 0xFF3F20EC (not traced) |
| 0x1C | 0x896 | set or clear bit 0 of 0xFF3F20F0: `[2][1C][00]` when IS is turned off or the camera sleeps, `[2][1C][01]` when IS is turned on or it wakes [camera]. With it off the stage does not move (7.2): probably the drive's supply, possibly the gyros' as well |
| **0x21** | 0xE6E | **fetch the next message** (a ring of four 16-byte messages at 0x4003D0, 0xD184; RQ stays up while more are queued) [camera] |
| 0x1A | 0x874 | u16 setter 0x2090 (not traced) |
| 0x1F | 0x99E | move one axis (`buf[3]`) by `buf[2]` steps (u8), dir `buf[4]`, at the fixed step rate 0x3E8 |
| **0x23 / 0x24** | 0xE72 / 0xF04 | **set / get parameters**: (tag, u16) triples; setters at 0xE9B0 (tags < 0x40) and 0xEAB0, getters at 0xED80 and 0xEE80 |
| 0x25 / 0x26 | 0xFB2 / 0x1010 | write / read memory (32-bit address, at most 9 / 15 bytes per frame) |
| **0x40..0x45** | 0x10DE.. | **erase, write and read the MCU's data flash 0x100000..0x101FFF: persistent, never send** |

Selected tags (`tag: what`, getter / setter RAM):

| tag | what |
|---|---|
| 0x01, 0x02 | backlash compensation steps per axis (0x40061C / 0x40061D) |
| 0x07, 0x08 | **centre** of each axis in steps from home (0x40057C / 0x40057E); also sets the travel limits to centre +- 0x4005AE / 0x4005B0 (default +-0x86 = 134 steps) |
| 0x0E, 0x0F | the position counter (0x400580 / 0x400582); setting it moves nothing |
| 0x14, 0x15 | gyro offset DACs |
| 0x16, 0x17 | sums of five gyro ADC reads (getters only) |
| 0x18, 0x19 | per-axis stabilization gain (0x400496 / 0x400498) |
| 0x1A, 0x1B | gyro zero (0x400470 / 0x400472) |
| 0x13 | gain 0x400494 (also set by 0x0C); 0x0300 before every stabilized shot [camera] |
| 0x20, 0x21 | flag words, cleared by the read (0x400446 / 0x400448) |
| 0x22, 0x23 | the offset latched when correction started (0x400594 / 0x400596) |
| 0x24, 0x25 | axis 1's correction minimum / maximum during the last correction, in steps (0x40048C / 0x400488, reset at the start, 0x49AA) |
| 0x26, 0x27 | axis 2's minimum / maximum (0x40048E / 0x40048A) |
| 0x2E, 0x2F | filter coefficients (0x400490 / 0x400492): 0 / 0 before a 1/60 s shot, -66 / -33 before a 1 s one [camera] |

The setters examined are plain RAM stores; what the MCU keeps across power-off lives in its data
flash, written only by 0x40..0x45.

## 4. The stage model [static]

- The correction loop (started by 0x16, timer callback 0x14E6 every 0x190 or 0x1F4 ticks)
  integrates gyro minus zero per axis (0x4B52, clamped at +-0x800000), filters it, scales it by
  the gains and drives the axis toward `correction + offset`. The offset (0x400594 / 0x400596) is
  the position when the loop started (0xA0EE): the correction is relative to where the stage was.
  With flag 0x4005E0 set it stops itself after 25000 periods (0x16F2).
- Homing (0x04) ends with the move to the centre (0x9656), approached from one side: moving down,
  it goes 10 steps past and comes back up.
- A step is about 0.92 px of the 4032-px image (about 3.9 um), on both axes; repeatable within
  0.02 px at the same count reached through the one-sided approach. With IS off (`1C 00`) a move
  changes the position counter but not the sensor [camera, 7.2, 7.3].

## 5. What the camera sends [camera 2026-11-25]

From the watch log (`olympus/lab/logs/FENYKL-iswatch-20261125-181910.LOG`), body on a table, single shots
and a sequential burst. Frames as `[N][cmd][args]`, 16-bit values little-endian.

- **IS turned off, or going to sleep:** `00` (version), `09` (stop detection), `24 1A 1B 1C 1D`
  (read the gyro zeros), `1C 00`. **IS turned on, or waking:** `00`, `1C 01`, `23` writing the four
  values read before back, `08` (start detection).
- **A shot with IS off:** at the full press a memory write `25` of 0x0002 to the stabilizer
  register 0xFF3F2088 (big-endian, 0 after reset; meaning unknown), after the shot `00` and the
  same write of 0x0000. **Nothing moves the stage.**
- **A shot with IS on** (I.S.1), in order:
  1. full press: the 0xFF3F2088 write of 0x0002;
  2. `23`: tag 0x13 = 0x0300, 0x96 = 0x5208 (0 for 1 s), 0x6F = 3, 0x2E = 0 (-66 for 1 s); then
     `23` 0x2F = 0 (-33 for 1 s);
  3. `16` (start correction) at the exposure, `17` (stop) after it: 45 ms apart at 1/60 s,
     1.02 s at 1 s;
  4. `21` fetches the message `[2,17,00]`;
  5. `24` reads tags 0x20, 0x21, the gyro zeros, 0x0E (position axis 1), then 0x0F (axis 2), 0x6F;
     `23` writes 0x6F = 3 back;
  6. `05` (to the centre), `21` fetches `[2,05,00]`;
  7. `24` reads 0x80, 0x13, 0x18, 0x19, 0x07, 0x08 (centres), 0x01..0x04, 0x22..0x27, 0x69, 0x6A
     (statistics);
  8. `00`, the 0xFF3F2088 write of 0x0000.
  A sequential burst (4.3 frames/s) runs 2..7 for every frame: the stage is re-centred between
  frames.
- **This camera:** centre axis 1 = 51 steps, axis 2 = 58 (tags 0x07/0x08); backlash compensation
  0 on both axes (tags 0x01/0x02). After a 1/60 s shot the position was 49..53 (axis 1) and
  55..67 (axis 2); the 1 s shot's correction ranged -4..+20 (axis 1) and -18..+16 (axis 2) steps.
- Not seen: the start-up traffic (the plugin loads after it), homing (0x04 / 0x1D), moves (0x01,
  0x1F).

## 6. Rules for experiments

- Watch before you send: run `projects/iswatch` first and read what the stock firmware sends.
- Send only through `bc_command`, only while the driver is idle (section 2), and prefer the
  commands the camera itself sends (0x05, 0x23, 0x24) over ones it never sent in the watch log.
- Never send 0x40..0x45 (data flash), never call `bc_firmup`, never write the camera's
  adjustment data (`STAB_FLASH`, `BC_*` entries of the adjustment files).
- Setters (0x23) and memory writes (0x25) change MCU RAM only and are lost at power-off. Keep
  moves small and inside the travel limits: the stage has end stops.
- Expect the main CPU to re-centre or re-home the stage on its own (shots, standby); find out from
  the watch log when it does before relying on a position.

## 7. The watch build (`projects/iswatch`)

A plugin that only watches: hooks on `bc_sio_tx` and `bc_sio_rx` copy each chunk into a ring of
64 frames (`iswatch_cap.c`) with interrupts masked and call the original; the plugin task logs
the frames every 10 ms. TX bytes are copied when the chunk starts; RX bytes once the chunk is done
(at the next chunk, or 20 ms after its start). Calls on CPU1 are passed through and counted. Cost
on the driver's interrupt path: about 115 bytes of stack while a frame is copied, about 64 while
the original runs.

```sh
uv run fovea plugin build sdk/projects/iswatch     # -> sdk/projects/iswatch/build/epl3/FOVEA.BIN
```

Copy `FOVEA.BIN` to the card root in place of the main plugin (its features are absent meanwhile).
Lines in `C:\FOVEA.LOG` (module `iswatch`):

| line | meaning |
|---|---|
| `iswatch: passive IS link watch; log 0/0, hooks tx 0 rx 0` | start; non-zero hook results mean nothing is watched |
| `tx +<us> <w0> <w1>` | a frame to the MCU: bytes in wire order, 4 per word (`w0` = N, cmd, ...); `+<us>` since the previous frame |
| `rx +<us> <w0> <w1>` | a frame from the MCU (a reply or a message) |
| `          <w2> <w3>` | bytes 8..15 of the frame above, when it has more than 8 |
| `tx +<us> n=<n>: data not in DRAM` | a chunk whose pointer was not in DRAM: nothing copied |
| `trigger <xx>` | the shutter button snapshot changed (`data.trg_snapshot`: 03 released, 02 half) |
| `status: tx <n> rx <n>, frames lost <n>` | every 30 s; lost frames mean the ring was full |
| `hook calls on CPU1: <n> (passed through)` | with the status, if any |

Bytes past a frame's length print as 0; the first byte gives the length. The line's timestamp is
when the task logged it (up to 10 ms late); `+<us>` is exact. The plugin loads a second or two
after power-on, so the MCU's own start-up traffic may be over by then.

### 7.1 The shift experiment (`iswatch_shift.c`, `iswatch_plan.c`)

Off unless `C:\ISSHIFT.TXT` (any content) is on the card; then the watch also measures the stage
step. Run 1 (IS off, no power) moved the counters but not the stage (7.2), so it now powers the
IS first; run 2 measured the step (7.3). It sends only what the camera itself sends when IS is turned on or off and after every
stabilized shot, through `bc_command`, from a worker task (`ISSHIFT`, priority 13):

1. **Start** (3 s after the plugin started, link quiet): getprm 0x6F, 0x07, 0x08, 0x0E, 0x0F.
   It stops unless both axes are enabled (0x6F = 3) and both centres are within 20..120. Then
   `1C 01` (IS power on, as when IS is turned on), 100 ms, then both centres 10 steps down and
   back up (setprm, 0x05, twice: the first shot's position is then reached the way every later
   one is, 7.3; added after run 2) and the positions.
2. **After each test shot** (the camera's end-of-shot frame, then 1.5 s of quiet link with the
   button up, and no shot started since: the full press sends the 0x0002 twin of the end-of-shot
   write, so a self-timer countdown blocks the move) one move of the plan: setprm of one centre tag, 0x05, getprm 0x0E/0x0F. The plan
   for stock centres c1/c2 (`ISW_SHIFT` = 10 steps): 0x07 = c1+10, c1, c1-10, c1, then
   0x08 = c2+10, c2, c2-10, c2. The last move puts the stock centres back and ends with `1C 00`
   (power off, as when IS is turned off); 8 test shots, a 9th at the stock centres is optional.
3. **Every command** waits until no BC command is in flight and the button is up (at most 2 s,
   else the step fails). A failed move stops the plan, puts the stock centres back with 0x05 and
   powers off. A correction start (0x16: IS is on) or a 0x1C the camera sent itself (IS turned on
   or off, sleep) also stops it and restores the centres, but leaves the power to the camera.

The centres and the power bit are MCU state: the camera sets them again at power-on. If a restore
or the power off fails (`restore failed`, `power off failed`), power the camera off and on before
using IS.

Shot list: tripod or a firm table, **IS off**, M mode with a fixed exposure, MF, RAW + JPEG, a
static subject with fine detail (printed text) about 1 m away, the 2 s self-timer. Power on, wait
5 s, take the 8 shots (9 if you like) about 5 s apart. Compare the stills by sub-pixel registration: shot 2 vs 1
gives +10 steps of axis 1, 4 vs 1 -10 steps, 3 and 5 vs 1 the repeatability at the centre (reached
from above and below), 6..9 the same for axis 2.

Lines (module `isshift`):

| line | meaning |
|---|---|
| `shift experiment on (C:\ISSHIFT.TXT): IS must be off; 8 moves of 10 steps, IS power on` | the file was found |
| `IS power on (1C 01): status 0` / `IS power off (1C 00): status 0` | the power bit, after the start's checks and after move 8 or a restore |
| `IS power left to the camera` | a stop after the camera's IS was seen: no power off |
| `camera sent 1C 01 (IS turned on or off, or sleep)` | the camera switched the power itself (then the stop below) |
| `axes 3, centres 51/58` / `positions 51/58` | the start's readout |
| `settled (down 10 and back): positions 51/58 (status 0)` / `ready: take shot 1 of 9` | ready |
| `shot <n> ended` | the camera's end-of-shot frame |
| `move <i>: tag 07 = 61, positions 61` / `   axis 2 position 58 (status 0)` | move i done |
| `take shot <n> of <m>` | the next shot |
| `plan done (stock centres back): take the last shot, 9 (optional)` | the end |
| `camera's IS active (correction or 1C seen): experiment stopped, restoring` | IS was on, or the camera switched the power |
| `centres restored to 51/58, positions 51/58` | after a stop |
| `BC driver busy or shutter pressed for 2000 ms: command 05 not sent` | the step failed (then a stop) |

### 7.2 Result: IS off, the stage does not move [camera 2026-11-25]

Run 1 (`olympus/lab/runs/isshift-20261125/`: the log and shots 1..8, P1016657..664; IS off, adapted
manual lens, 1/50 s, ISO 200, JPEG only; shot 9 skipped, it only repeats shot 1's position). Every
step went as planned: 8 moves, MCU status 0, and the read-back positions matched each target
(61, 51, 41, 51 on axis 1, then 68, 58, 48, 58 on axis 2), with no "busy" or failed step.

The stills did not move. Measured by phase correlation (green channel, whole frame and a 3x3 tile
grid, against shot 1), nothing follows the plan's +10 / 0 / -10 / 0 pattern on either axis. The
only movement is a slow drift of up to 1 px downward over the 60 s run, uneven across the frame (0
to 1 px by tile), so it comes from the setup, not the sensor. A 10-step move would therefore be
under about 0.05 px, far too small for a stage with +-134 steps of travel. **With IS off, the MCU
runs the moves and counts the steps, but the stage does not move.**

The likely cause [static]: the camera sends `1C 00` when IS is turned off (section 5), and 0x1C
is the only code that touches bit 0 of 0xFF3F20F0. The moves themselves only switch bit 0 of
0xFF3F20EC, on at the start and off at the end (0x8E1A, 0x950A / 0x9566). So the 0x1C bit (or
something the main CPU switches along with IS) powers the drive, not only the gyros. Unproven: the
next run sends `1C 01` before the moves and `1C 00` after them, both things the camera itself sends
when IS is turned on or off.

### 7.3 Result: with the IS power on, the stage moves [camera 2026-11-26]

Run 2 (`olympus/lab/runs/isshift-run2-20261126-000323/`: log, shots 1..9 = P1016665..673; IS off, 1/50 s, ISO 200, JPEG): the build
of 7.1 with `1C 01` before the start and `1C 00` after move 8, every status 0. Shift measured in
the two in-focus regions (box print, cables; Hann-windowed phase correlation, green channel), in
pixels against shot 1 (+x right, +y down); the regions agree within about 0.1 px, so the image
moved as a whole. Out-of-focus tiles read about 0: they lock onto the sensor's fixed pattern,
so measure on sharp detail only.

| shot | axis 1 | axis 2 | box dx, dy | cables dx, dy |
|---|---|---|---|---|
| 1 | 51 | 58 | 0, 0 | 0, 0 |
| 2 | 61 | 58 | -8.94, -0.16 | -8.95, -0.23 |
| 3 | 51 | 58 | +0.25, -0.03 | +0.16, -0.12 |
| 4 | 41 | 58 | +9.30, -1.03 | +9.20, -1.08 |
| 5 | 51 | 58 | +0.28, -0.95 | +0.18, -1.11 |
| 6 | 51 | 68 | +0.17, -10.22 | +0.06, -10.38 |
| 7 | 51 | 58 | +0.30, -2.13 | +0.17, -2.24 |
| 8 | 51 | 48 | +0.45, +7.04 | +0.32, +6.91 |
| 9 | 51 | 58 | +0.30, -2.35 | +0.17, -2.49 |

- **Step:** axis 1 moves the image along x, axis 2 along y; a higher count moves the image left
  or up. 10 steps = 9.0..9.2 px on axis 1 and 9.3..9.4 px on axis 2, so **one step is about
  0.92 px, about 3.9 um** at the 4.29 um pitch of the 4032-px JPEG. Travel +-134 steps is then
  about +-0.5 mm.
- **Repeatability:** axis 1 back at 51 (shots 3 and 5, reached from above and from below through
  the one-sided approach) within 0.02 px. Axis 2 at 58 (shots 7, 9) within 0.25 px, but y also
  crept by up to 1 px over a minute in run 1, when nothing moved: that is the setup, not the stage.
- **The start position is not where the counter says:** shot 1 sits 0.2 px (x) and about 1.2 px
  (y) off the position the same counts gave later. Before power-on the counter and the stage
  disagree (run 1's counted moves never happened, nor may the start-up homing), so a capture
  sequence has to move each axis once before its first frame.
- **Not tested:** single steps and their linearity, the other halves of the travel, and whether
  the stage holds still during longer exposures.

### 7.4 The 4-shot pixel-shift capture

With `C:\ISPIXEL.TXT` on the card (it wins over `ISSHIFT.TXT`) the same machinery runs the
capture plan instead (`isw_plan_pixel`): the start of 7.1 (power on, settle), then after each shot
one axis moves, so the 4 shots sit at stage offsets (0,0), (+6,0), (+6,+7), (0,+7) steps. From
7.3 that is about 5.5 px on x and 6.5 px on y: half a pixel each, plus whole pixels the merge
aligns away. After shot 4 axis 2 goes back, the stock centres are restored and the power goes off
(`capture done: 4 shots, stock centres back`). Run once with the user's shots (7.5).

**The plugin takes the shots itself** (since run 3 showed that pressing the button moves the camera
by tenths of a pixel, 7.5): 10 s after `ready` it fires shot 1, and every later shot 1 s after its
move (and 1.5 s of quiet link; 0.2 s since 7.9). A shot is the shutter keys injected into the firmware's key ring
with `ui_key_inject_level` (`firmware.toml`; the E-M10 II's function of the same name, same
design, camera-proven there by pre-capture): half press (0x100, level 0), 500 ms, full press
(0x101, level 0), 200 ms, full release, half release. The key task takes the ring records like a
real button's and posts the same HALF/FULL events. Rules: only into an empty ring (a push into a
full one loses every pending record), only while the real button is up (`trg_shadow`, the trigger
producer's copy of the inputs, and `trg_snapshot` both 0x03), each level checked in `trg_snapshot`
within 300 ms, and always released again (a bit the real button holds is left to it). A fired shot
whose end-of-shot frame does not come within 20 s stops the plan. Not run on the camera yet.

Shot list: IS off, tripod, M mode with a fixed exposure, MF, **single-frame drive** (the 200 ms
full press would make a short burst in sequential mode; the self-timers work too), a static
subject in focus (stop down so most of the frame is sharp: the registration needs detail). Power
on and let go of the camera: the 4 shots follow by themselves (about 25 s), `capture done` ends it.
If the log says `shutter keys not released`, press and release the shutter button once.

Merge on the PC (`tools/pxmerge.py`, its own dependencies through `uv`):

```sh
uv run sdk/projects/iswatch/tools/pxmerge.py P1.JPG P2.JPG P3.JPG P4.JPG -o merged.png
```

It registers each frame against the first on 256 px tiles of the green channel (every 128 px),
each tile cut at the shift the plan predicts, Hann-windowed phase correlation. The frame's shift is
the dominant cluster of tile shifts within 3 px of the prediction (tiles reading about 0 are blurry
ones locked onto the sensor's fixed pattern and do not count), and spreads every frame's pixels
onto a grid of twice the size at their positions (bilinear weights) and normalizes. With `--field`
(shots pressed by hand, where the camera moves between shots, 7.5) it uses a shift field instead:
each sharp tile's own shift within 1 px of the frame's, holes filled from neighbours, 5x5 median,
interpolated per pixel. For shots the plugin fired the field only adds the tiles' scatter (7.6). Output:
the merged image (8064x6048), `-bicubic.png` (frame 1 at 2x on the same grid) and `-crop.png`
(the sharpest 512 px square, merged left, bicubic right). Checked on four frames made from one
camera image with known half-pixel offsets: shifts within 0.01 px, and the merged image's error
against the ideal 2x image half the bicubic's (0.70 against 1.28 levels). The camera's JPEGs are
demosaiced, sharpened and denoised and the sensor has an anti-aliasing filter, so even at ideal
phases expect finer detail and less aliasing than one frame, not 4x the resolution.

### 7.5 Result: the first capture [camera 2026-11-26]

Run 3 (`olympus/lab/runs/pxshift-20261126-002027/`: log, P1016678..681, merge outputs; IS off, 0.5 s, ISO 400, the 2 s
self-timer for every shot, scene mostly in focus). The plugin side worked: settle, 4 moves, power
off, every status 0, shot 1 exposed 0.2 s after the settle's last move. Measured shifts (the
dominant tile cluster, 337..418 tiles per frame):

| shot | stage (axis 1/2) | shift x, y (px) | sub-pixel phase | planned |
|---|---|---|---|---|
| 1 | 51 / 58 | 0, 0 | 0, 0 | 0, 0 |
| 2 | 57 / 58 | -5.22, +0.21 | 0.22, 0.79 | 0.46, 0 |
| 3 | 57 / 65 | -5.03, -5.08 | 0.03, 0.08 | 0.46, 0.51 |
| 4 | 51 / 65 | +0.76, -4.96 | 0.24, 0.96 | 0, 0.51 |

- **Axis 2's 7 steps moved 5.25 px, not 6.5** (0.75 px/step against 0.93 for every 10-step move
  in run 2). 65 is the first odd count axis 2 stopped at (run 2 used 48, 58, 68); axis 1's counts
  (41, 51, 57, 61) are all odd and agree with each other better (6 steps 5.22 px, 10 steps 9.0..9.2).
  Hypothesis then: a half-stepping drive whose odd counts are half-step positions. **Not borne
  out by run 4** (7.6): with no hand on the camera the same 7 steps moved 6.1..6.4 px, so most of
  this shortfall was the camera moving.
- **The camera moved between shots** although the self-timer was used: frame 2 shifted as a
  whole (field range 0.14 px), frames 3 and 4 by 0.4 px more on near objects (chair, box) than on
  far ones (shelf, monitors): parallax, so the body translated, not only the sensor. Frame 4 is
  0.76 px right of frame 1 at the same axis-1 count. Pressing the button on a tripod moves the
  camera by tenths of a pixel; the shift field absorbs that in the merge, but it spoils any stage
  calibration taken by hand.
- **Merge:** no ghosting (the shift field), cleaner than bicubic (4 frames averaged), slightly
  finer lettering; but no frame sampled near a half pixel (phases above), so this is not a
  resolution gain. The first version of the merge took a 1 px tolerance around the prediction and
  so measured frames 3 and 4 from a few stray tiles (-6.7 instead of -5.0 px); fixed with the
  dominant-cluster search.

### 7.6 Result: the plugin fires the shots [camera 2026-11-26]

Run 4 (`olympus/lab/runs/pxshift-auto-20261126-003830/`: log, P1016682..685, merge outputs, `compare-box.png` and
`compare-detail.png`; IS off, 0.5 s, ISO 400, single frame, nobody touching the camera). The
first run of the shutter injection (7.4): 10 s after `ready` the plugin fired shot 1, then each
shot 1.5 s after its move; every injected level showed in `trg_snapshot` (02 half, 00 full, 02,
03), each shot's end-of-shot frame came 0.7 s after the full press, 4 shots in 14 s, then the
restore and the power off, every status 0, no error line.

| shot | stage (axis 1/2) | shift x, y (px) | sub-pixel phase | planned |
|---|---|---|---|---|
| 1 | 51 / 58 | 0, 0 | 0, 0 | 0, 0 |
| 2 | 57 / 58 | -5.50, -0.28 | 0.50, 0.28 | 0.46, 0 |
| 3 | 57 / 65 | -5.68, -6.10 | 0.68, 0.10 | 0.46, 0.51 |
| 4 | 51 / 65 | -0.23, -6.39 | 0.23, 0.39 | 0, 0.51 |

- **Axis 1:** 6 steps = 5.50 px (0.92 px/step), as planned. **Axis 2:** 7 steps = 5.8..6.1 px
  (0.83..0.87 px/step), short of the 6.5 planned. y also changed by -0.28 px at each axis-1 move
  (shots 2 and 4), in either direction: a drift of the order run 1 showed with nothing moving.
  Shots 3 and 4 differ by 0.29 px in y at the same axis-2 count.
- **No camera motion:** the tiles' shifts scatter by 0.4..0.8 px, but the scatter falls to
  0.1..0.2 px on the sharpest tiles, the frame's median does not change with the threshold, and
  no linear (rotation) term fits (< 0.1 px per 1000 px). The scatter is measurement noise (0.5 s,
  ISO 400) and edge-dominated tiles, which pin one axis only. So `pxmerge.py` now uses one shift
  per frame by default (`--field` for hand-pressed shots).
- **The merge** (8064x6048): against frame 1 shown at 2x, lower noise, smoother edges and slightly
  crisper small print on the box (`compare-detail.png`, 4x). Phases are better than run 3 but only
  frame 2 sits at a half pixel in x, and none in y, so the gain is modest. Next: more frames (the
  phases need not be exact; the merge measures them) or offsets from a step map.

### 7.7 The 16-shot capture

With `C:\ISPIX16.TXT` on the card (it wins over `ISPIXEL.TXT` and `ISSHIFT.TXT`) the plugin runs
`isw_plan_pixel16`: 16 shots on the grid {0, 3, 6, 9} x {0, 3, 6, 9} steps (`ISW_GRID`), in a
snake so that each move changes one axis (axis 1 0..9 at axis 2 = 0, 9..0 at 3, 0..9 at 6, 9..0 at
9), then axis 2 back to the stock centre and the power off. At 0.917 px per step on axis 1 (7.6)
the four columns sample at phases 0, 0.75, 0.5, 0.25; axis 2's step is less sure (0.83..0.93), and
the drift adds its own spread. The phases need not be exact: the merge measures every frame.
Everything else as 7.4: settle, the plugin fires every shot, about 4.5 s per shot, so about 85 s
from power-on to `capture done: 16 shots, stock centres back`. Simulator test: `iswatch_plan` bit
32 (16 moves and shots, every grid offset exactly once, one axis per move). Not run on the camera
yet.

`pxmerge.py` takes the plan from the number of frames (4 or 16), loads one frame at a time, and
carries each frame's error against the plan over to the next prediction (drift). It prints how many
frames sample each quarter of the 2x grid (phase near 0 or 0.5 per axis). Checked on 16 frames made
from one camera image at the plan's offsets: every shift within 0.02 px, 4 frames per quarter.

Shot list: as 7.4 (IS off, tripod, M, MF, single frame, a sharp static scene); power on, let go,
about 85 s. The sleep timer does not interfere: the injected presses count as use.

### 7.8 Result: the 16-shot capture [camera 2026-11-26]

Run 5 (`olympus/lab/runs/pxshift16-20261126-005350/`: log, P1016686..701, `merged.png`, `compare-box.png`,
`compare-detail.png` with one frame, the 4-shot merge of run 4 and this one; IS off, 0.5 s, ISO
400, single frame, camera re-aimed by about 580 px since run 4, untouched during the run). All 16
shots fired, every move as planned, power off, `capture done` at 85 s after power-on, every
status 0.

- **Registration:** 267..373 tiles agree per frame. Every quarter of the 2x grid got samples
  (frames per quarter, x 0 / 0.5 by y 0 / 0.5: 4, 7 / 4, 1), all grid cells reached; the Python
  merge took 40 s.
- **Drift while the IS is powered:** at the same count the image keeps moving, y by -0.33 px per
  shot over the first four shots (-0.45, -0.73, -0.99) and -0.13 per shot over the last four, x by
  -0.08 per shot (-1.28 px at shot 16, back at axis 1's start). It slows down over the run, five
  times the drift run 1 showed with the drive unpowered: a creep after power-on and the settle
  (the sensor sagging under gravity would fit the sign of y) [inferred]. It spreads the phases,
  which helps here, but a fixed grid cannot rely on its phases.
- **Steps:** 3 steps of axis 1 = 2.8..3.0 px, of axis 2 = 2.3..2.4 px after removing the drift:
  axis 2 moves less per step on short moves (0.93 px/step over 10 steps in run 2).
- **Image:** clearly crisper small print and less grain than one frame and than the 4-shot merge of
  run 4 (`compare-detail.png`; the box sat elsewhere in the frame in run 4).

### 7.9 The faster 16-shot capture (grid5) and the C merger

**Timing** (plans with fire; the step experiment keeps 1.5 s): the move after a shot waits for 0.2 s
of quiet link instead of 1.5 s (with IS off the camera sends nothing after its end-of-shot frame;
every command still waits for an idle driver and a released button), the shot 0.2 s after the move
(the stage settles) instead of 1.5 s, the half press is held 150 ms (was 500) and the full press
100 ms (was 200). About 0.2 + 0.08 + 0.2 + 0.25 s plus the shot itself (0.7 s at 0.5 s exposure):
about 1.5 s per shot, 16 shots in about 25 s after the first. A full press the camera does not take
leaves no end-of-shot frame: the plan stops after 20 s and restores. Single-frame drive is required
(a self-timer would delay the shot past the move).

**grid5** (`isw_plan_pixel16`, `ISW_GRID1` 5, `ISW_GRID2` 3): axis 1 at -5, 0, 5, 10 steps, axis 2
at 0, 3, 6, 9, one axis per move, starting and ending at axis 1 = 0 (rows 0, 5, 10, -5 / -5, 0, 5,
10 / 10, 5, 0, -5 / -5, 10, 5, 0), then axis 2 back. 3-step moves of axis 1 (2.8..3.0 px, 7.8)
keep landing near whole pixels; 5 steps at 0.92..0.95 px give phases of about 0.3, 0, 0.7, 0.35.
The lowest count is c1 - 15 on the way down (the settle already goes to c - 20). Simulator test:
`iswatch_plan` bit 32 (every pair once, one axis per move). Not run on the camera yet.

**Plans in the merge:** `pxmerge.py` and `pxmerge.c` take `--plan pixel4|grid3|grid5`, by default
pixel4 for 4 shots and grid5 for 16; **run 5's frames need `--plan grid3`**. A frame more than
1.2 px off its plan step from the previous frame prints a warning (a wrong plan, or the camera
moved): on run 5 with grid5, 7 warnings; with grid3, none.

**`tools/pxmerge.c`**, a C port of the default path (no `--field`):
`cc -std=c11 -O2 -o sdk/projects/iswatch/tools/build/pxmerge sdk/projects/iswatch/tools/pxmerge.c -lm -lpthread -lz`,
same arguments plus `--threads`. JPEG decoding and PNG writing use the vendored stb headers
(`tools/stb/`, public domain); tiles are registered in parallel; the sub-pixel peak is refined on a
0.1 px then a 0.01 px grid within skimage's +-0.75 px window; Catmull-Rom instead of scipy's cubic
B-spline for the bicubic fill. On run 4 it gives the Python's shifts within 0.01 px (identical on
identically decoded frames) in 8 s against 14 s, 1.7 s with `.ppm` output. `--selftest`
(`tests/test_pxmerge_c.py`) checks pixel4 and grid5 frames made from a synthetic image (shifts
within 0.05 px, merged RMS a tenth of the bicubic's) and a sub-pixel shift of a band-limited image.

### 7.10 Result: the fast grid5 capture, merged in C [camera 2026-11-26]

Run 6 (`olympus/lab/runs/pxshift16fast-20261126-011120/`: log, P1016718..733, `merged.png` from `pxmerge.c`, `compare-box.png`,
`compare-detail.png`; IS off, 1/15 s, ISO 800, single frame, untouched). All 16 shots fired and
taken, no error line, `capture done` 35.3 s after power-on: 20 s from the first shot to the last,
1.19..1.46 s between shots (was 4.5 s).

- **Coverage:** frames per quarter of the 2x grid 5, 3 / 3, 5 (run 5: 4, 7 / 4, 1), all cells
  reached, 314..385 tiles agree per frame. The C merge took 13.5 s (53 s CPU on 4 cores).
- **Drift** is small at this pace: y -0.02..-0.14 px over the first four shots, x -0.06 px per
  shot (-0.94 px at shot 16, back at axis 1 = 0).
- **Steps:** axis 1 +5 = -4.7..-5.0 px, +10 = -9.9..-10.4 px, but -5 = +3.8..+3.9 px (moving
  down, through the overshoot): about 1 px less than the way up. Axis 2 3 steps = 2.4..2.5 px.
- **Image:** cleaner and crisper than one frame or its bicubic 2x: smooth letter edges, round dots,
  less grain (`compare-detail.png`). The single frame at 1/15 s ISO 800 is sharper than the
  earlier 0.5 s ones, so the gain over it is smaller than in run 5.

### 7.11 Higher scales, RAW, sharpening [2026-11-26]

**`pxmerge.c --scale S`** (2..4) merges onto a grid S times the frame's size (output (X, Y) at
frame 1's (X/S, Y/S)). S = 2 keeps the bilinear splat (byte-identical output); S >= 3 or
`--pixfrac P` drizzles: each input pixel is a square of side P*S output pixels (default P = 0.7) at
X = S*(u - dx), weighted by its overlap with each cell; the fill and comparison image is frame 1's
Catmull-Rom at S. Outputs are streamed row by row (zlib PNG, hence `-lz`): 4x of 16 frames of
4032x3024 took 20 s and peaked at 3.4 GB. `--selftest` checks 3x and 4x against the ideal 2x image.

**Run 7** (`olympus/lab/runs/pxshift16raw-20261126-013948/`): the fast grid5 capture in RAW only
(P1016734..749 ORF, 1/60 s, ISO 800; the laptop screen), 16 shots, 1.2..1.4 s apart, no error.
Two RAW pipelines, both with one tone curve (`raw_render.py`, `raw_bayer_merge.py`, kept in that
folder):
- **Developed frames:** LibRaw (rawpy) AHD, camera white balance, no noise reduction or sharpening,
  linear sRGB, one exposure scale from frame 1 and the sRGB curve, 8-bit PPM; then `pxmerge.c` at
  2x, 3x, 4x (166..179 tiles agree per frame; quarters 4, 3, 7, 2).
- **Bayer merge:** each frame's R, G, B photosites (RGGB, black 64, white 4095) go onto the fine
  grid per colour at the shift `pxmerge.c` measured (bilinear at 2x, a tent of one photosite at 3x
  and 4x), gaps filled by normalized convolution, then LibRaw's colour matrix and the same tone
  curve. Green reached every 2x cell, red and blue 56%; brightness within 3% of LibRaw's.

**Comparison** (published page "E-PL3 Pixel Shift"; local copy `olympus/lab/runs/pxshift-compare/`): the
same patch of each scene from every result, plain and sharpened (one unsharp mask, radius 0.7
frame pixels, amount 1.0). Every merge has less grain than one frame and removes the screen's
sub-pixel moiré; sharpening makes a single frame grainy but leaves the merges clean; 3x and 4x hold
the same detail as 2x at more pixels; the Bayer merge is as sharp as merging developed frames, with
slight colour speckle where red and blue samples were sparse.

### 7.12 The burst capture (IS on)

**Why IS on.** In the IS-on burst of the watch log (about 4 frames/s) the camera runs, between
every two frames: `17` (stop correction), `21` (its message), `24` positions, `23` 0x6F, **`05`
(back to the centres)**, `21` (done, 50..70 ms later), `24` statistics (it reads 0x07/0x08 too),
`23` the next frame's parameters, then about 100 ms until the next `16`. The shot frames (`25` to
0xFF3F2088) come only at the start and the end of the whole burst, so with IS off a burst most
likely sends nothing per frame [inferred]: no frame boundary to move at.

**How.** With `C:\ISBURST.TXT` (it wins over the other plan files) the plugin hooks `bc_command`
(`[bc_command.hook]` in `firmware.toml`: `mov imm32,d0`, 6 bytes, nothing branches into them).
While a burst is armed, each `bc_command` call of the camera's with cmd 0x05 first gets one setprm
of the next grid5 move (`isw_burst_next`), sent through the original in the camera's own task, so
it never overlaps a command; the camera's re-centre then moves the stage there. Frame 1 is shot at
the stock centres (after the start's settle), move k is set after frame k + 1, and the 16th move
puts the stock centres back. The worker injects the half press, then the full press and holds it
until 16 moves are set, and releases (the camera may finish one more frame, at the stock centres).
No re-centre within 3 s of the press (IS off, single-frame drive) or none for 2 s (the burst
stopped) releases and restores. Afterwards the usual restore (setprm, 0x05) runs once the link is
quiet. The plugin sends no 0x1C in this plan: with IS on the power is the camera's; a 0x1C of the
camera's (IS turned off, sleep) still stops it.

**Settings:** IS on (I.S.1), sequential drive, tripod, M mode, MF, a sharp still scene. The
correction runs during every exposure, relative to the position the frame started at (0xA0EE), so
the offset holds but a tripod adds some gyro jitter; keep exposures short. The burst length is the
camera's buffer's (fine for JPEG). Merge the first 16 frames with `--plan grid5` (the default).

**Log lines** (module `isshift`): `burst capture on (C:\ISBURST.TXT) ...`, `ready: the plugin
starts a burst of 16 frames in 10 s ...`, `burst released: 16 of 16 moves set, 0 setprm failed, 0
CPU1 calls`, `burst capture done: N frames exposed, 16 moves set; merge the first 16`; errors: `no
re-centre 3 s after the full press: IS must be on (I.S.1), the drive sequential`, `burst stopped
after k of 16 moves`. Simulator test: `iswatch_plan` bit 64 (the plan, `isw_burst_next`). Not run
on the camera yet.

### 7.12.1 Result: the 16-frame burst [camera 2026-11-26]

Run 8 (`olympus/lab/runs/pxburst-20261126-125403/`: log, P1016759..774 ORF, IS on, 1/125 s, ISO 800, sequential;
`raw-merged2.png`, `raw-bayer2.png`, `compare-burst.png`). The hook set 16 of 16 moves, no setprm
failed, no CPU1 call; 16 frames exposed; the stock centres restored after. Frames 1..8 came 0.22..0.25 s
apart (4.3 frames/s), frames 9..16 1.26..1.40 s apart: the camera's RAW buffer holds 8 frames.
Registration: 110..177 tiles agree per frame; quarters of the 2x grid 5, 6 / 4, 1, every cell
reached. Axis 2 moves as planned (3 steps = 2.5 px); along x the image **creeps about -0.4 px per
frame** with IS on (-5.8 px by frame 16; 0.06 px per shot with IS off, 7.10), which spreads the x
phases. The Bayer merge reached 87% of the red and blue 2x cells (56% in run 7), but shows a faint
regular cross-hatch on flat areas (uneven sample weights). The scene's focus lay away from the
print, so the comparison shows the noise gain (16 frames at ISO 800), not resolution.

### 7.13 The retail mode

With `C:\ISRETAIL.TXT` (it wins over every other plan file) the plugin waits for Fn: a short Fn
press in live view (the key layer, `docs/key.md`; a long press keeps the stock Fn function) settles
the stage (down 10 and back), waits 2 s from the press for the camera to calm down, fires an
8-frame burst (`isw_plan_burst8`, the camera's RAW buffer) through the `bc_command` hook of 7.12,
restores the stock centres and waits for the next press: any number of captures per boot. It keeps
running through sleep and wake and IS changes (a burst with IS off just fails after 3 s with its
log line, and the next press tries again); presses during a capture are ignored and logged. The
watch logs no line per IS frame in this mode (the log would compete with the camera's card writes).

**burst8**: axis 1 at 0, 5, 10, -5 steps, axis 2 at 0 and 3, rows taken alternately (frames at
(0,0), (5,3), (10,0), (-5,3), (5,0), (0,3), (-5,0), (10,3)) so that the x creep of 7.12.1 gives both
rows early and late phases; the burst's first 8 frames in 7.12.1, rows in blocks, gave quarters
1, 3 / 4, 0. Both merge tools default to it for 8 frames. Each move sets both centres (one setprm
of tags 0x07 and 0x08 from `isw_plan_centres`). Simulator test: `iswatch_plan` bit 128.

Settings: IS on (I.S.1), sequential drive, RAW (or RAW+JPEG), tripod. Log lines: `pixel-shift
retail mode on ...`, `ready: short-press Fn in live view for a 8-frame pixel-shift burst`, `Fn:
capture N starts in 2 s`, `burst released: 8 of 8 moves set ...`, `burst capture N done: ...`,
`Fn ignored: a capture is running`. No on-screen feedback yet.

**Run 9 [camera 2026-11-26]** (`olympus/lab/runs/pxretail-20261126-131344/FENYKL.LOG`): three captures by Fn in one boot, each:
settle within 0.2 s of the press, the burst 2 s after it, 8 of 8 moves set, 0 setprm failed, 0
CPU1 calls, 8 frames exposed, the stock centres restored, ready again; no error line. The frames
stayed on the card (not merged yet).
