# IMG_PARAM and the finish stage (E-PL3 v1.6): research notes

What an `img_exec` hook can reach of a pass's processing parameters, for looks beyond the colour
matrix (tone curves, Color Chrome-like effects). Static analysis of `main-code-01` unless marked
[camera]. Addresses are runtime addresses; strings sit at file offset + 0x6E601420.

## IMG_PARAM layout

From the firmware's own dumps: `rec_dbg.c` (field names in order, around 0x6E8E78D5) and the
`pImgParam->` printer 0x6E8AE79C (offsets from its loads).

| Offset | Field | Notes |
|---|---|---|
| +0x00 | pExifParam | |
| +0x04 | piFinishPrm | **0 in every pass logged** [camera: stills 00/01/03, live view 07] |
| +0x08 | pImgLiveGuide | iAuto Live Guide: shColorSat, shColorImgage, shColorBBright, shColorBDark |
| +0x0C | pSatParam | 0 for stills, set for live view [camera] |
| +0x10 | ulAddr | |
| +0x14 | ulFlag | bit 0x20000 forces contrast and saturation to 0 in the tone reader |
| +0x18 | ashMat[9] | s16, used by the colour look (main_rbswap_hook.c) |
| +0x2A..+0x30 | usRgain, usGrgain, usGbgain, usBgain | |
| +0x32, +0x34 | usRgain5300K, usBgain5300K | |
| +0x36..+0x3C | usObr, usObgr, usObgb, usObb | |
| +0x3E, +0x42 | shSv, shBv | |
| +0x4C | chSharp | s8, menu value [camera] |
| +0x4D | chContrast | s8, menu value [camera] |
| +0x4E | chTone | gradation; Normal = 0 [camera], others unmeasured |
| +0x4F | ucExpose | |
| +0x50 | chSaturation | s8, menu value [camera] |
| +0x51 | chNf | noise filter; Off = -2 [camera], others unmeasured |
| +0x52 | ucRGB | |
| +0x53 | ucColor | picture mode: 2 Natural, 4 Portrait [camera] |
| +0x54, +0x55 | ucMonoFilter, ucMonoColor | |
| +0x57 | ucTcp | tone curve pattern? |
| +0x58, +0x59 | ucArtTcp, ucArtLpf | art filters |

## How the pass reads it

`img_exec` 0x6E740EE3 -> `img_ctx_build` 0x6E749BCD -> (0x6E749BF4) dispatcher 0x6E75AF37 -> the
handler for IMG_CTRL ucMode from table 0x6E96AAAC (stills 0/1/2/4: 0x6E75B01F; live view 7/8:
0x6E75B321). The still handler:

1. 0x6E7628E9 fills a local block (sp+20);
2. 0x6E75BEFB builds 1948 bytes at 0x60569438 through per-block setup calls 0x6E7639F7..0x6E764020,
   copied into the pass context at +572 (487 words);
3. 0x6E762D3D copies the tone fields (+0x3E, +0x4C..+0x5C) into a calc-input block at +0xA8..+0xB7.

So the tone settings are read during the pass: patching them in the hook works (the plugin does).
No reader of IMG_PARAM +0x04 was found on this path; the only load of it after an IMG_PARAM load
is the debug printer 0x6E8AD00C ("MOV img_exec gamma").

## White balance by colour temperature

A pass's white balance is its R and B gains at +0x2A and +0x30 (G fixed at 0x80); +0x32 and +0x34
(usRgain5300K, usBgain5300K) hold the body's 5300 K gains whatever the WB setting [camera,
2026-11-09..18: 0x106 / 0xBD in every logged pass of ucMode 00, 01, 03, 07 and 0A]. A look's fixed
white balance (built 2026-12-21, not yet run on the camera) puts those 5300 K gains times the
body's factors at the look's colour temperature in place of the pass's gains (`fovea_img_wb`,
`main_rbswap_hook.c`), mixed in by the strength, and its tint on top.

The factors come from the body's own table, which is not in the firmware: every ORF carries it in
its maker notes (Olympus ImageProcessing WB_RBLevels3000K..7500K, `exiftool -WB_RBLevels*`), and
its levels are twice the pass's gains [camera: Tungsten 3000 K 308 / 634 = 0x9A / 0x13D, Daylight
5300 K 524 / 378 = 0x106 / 0xBD]. No block of the v1.6 image holds anything proportional to it
(u16 or u32, R and B apart or interleaved, any scale), nor does the E-M10 Mark I's v1.4 image hold
its own: per-unit adjustment data. The test body (32 ORFs alike):

| K | 3000 | 3300 | 3600 | 3900 | 4000 F | 4300 | 4500 F | 4800 | 5300 | 6000 | 6600 F | 7500 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| R | 308 | 372 | 400 | 424 | 512 | 458 | 530 | 492 | 524 | 568 | 640 | 624 |
| B | 634 | 518 | 482 | 452 | 502 | 432 | 458 | 402 | 378 | 348 | 376 | 302 |

F: the Fluorescent presets, R and B both above the line through their neighbours (magenta added),
left out of `fovea_img_wb`. It interpolates the others mired-linearly and clamps to 3000..7500 K:
Cinestill's 3200 K is R x0.672, B x1.467 of the 5300 K gains (0xB0 / 0x115 on this body);
3800 K, its first value, R x0.795, B x1.221 (0xD0 / 0xE7). 3800 K came out warmer than the
camera's auto WB in a 3300-3600 K room on macula's E-M10 (camera 2026-12-21), so Cinestill uses
the film's own 3200 K. The custom WB
offers 2000..14000 K (56 values, a list at 0x6EA16E9A); how the firmware computes its gains
between and beyond the table's points was not traced (`wb_param.c`, code around 0x6E776567). The
E-M10 Mark II has no img_exec hook; its table would come from one of its ORFs the same way.

## The finish stage (img_iFINISH.c)

`piFinishPrm` layout (the printer 0x6E8AEE3B..0x6E8AF1A2):

| Offset | Field |
|---|---|
| +0x00 | rgbgamma: u16[256] (printed every 16th entry) |
| +0x04 | ygamma: u16[256] |
| +0x08, +0x0C | nv, spc (tables) |
| +0x10..+0x1C | rgbgamma_counter, ygamma_counter, nv_counter, spc_counter (u32) |
| +0x20, +0x22 | cb_gain, cr_gain (u16) |
| +0x24, +0x30, +0x36 | nr_coring_th_y (u16), nr_gain_nr_y, nr_gain_org_y (u8) |
| +0x3C | kedge |
| +0x3D, +0x4D, +0x5D | cknee_cb_x, _y, _a: 16-point chroma knee for Cb |
| +0x6E, +0x7E, +0x8E | cknee_cr_x, _y, _a: the same for Cr |

The finish parameters are computed in software: 0x6E74DD6E (A0 calc input, A1 output; clears 429
words, tables at output +0, +512, +1024, +1536), its work buffer one 16 KiB pool block (0x6E74DD44,
img_iFINISH.c line 536). Wrappers 0x6E751ACE / 0x6E751DDF (via 0x6E75AFDA / 0x6E75AFFB, hysteresis
"IMG_IFINISH_HYSTERESIS") are called from the movie module (0x6E8ACDEA) and from the still
recording module (0x6E8E86B1 in 0x6E8E84E2, which fills IMG_IFINISH_CALC_IN from its own state).
Art filters supply their own curves ("[MOV_ART] ToyPhoto RGBGAMMA").

## Tone curves [camera 2026-11-17]

Dumps of the pass blocks after stills and live-view passes (main_fdump.c; Natural, Contrast -2,
Contrast +2, Gradation High Key; files kept in olympus/lab/runs/fdump-20261117/) against each other:

- No curve table lives in the blocks. The pass takes a **pointer** to one of 25 fixed tables in the
  firmware image, 0x6E949CEC..0x6E94CEEB, 0x200 bytes apart: each 256 x u16, rising from 0 to
  0x3FF (8-bit index, 10-bit output). Contrast -2 selected table #12 (0x6E94B4EC), Contrast +2
  #15 (0x6E94BAEC), High Key contrast 0 #21 (0x6E94C6EC); several tables are identical (#3 = #14,
  #4 = #13, #1 = #5 = #9). The selector 0x6E766467 picks the set base (0x6E9498EC, 0x6E949AEC or
  0x6E949CEC) the index is added to.
- The same pointer sits at 0x60571860 and 0x60571864 and in the block copied into the pass
  (0x605697A8, block offset 0x370). 0x60571860 is a finish block (initialised by 0x6E762AE6 from
  the reset code 0x6E75AE1D, passed to 0x6E75BEFB by the still handlers; live view passes its own,
  below): +0x00 rgbgamma and +0x04 ygamma both point at the selected table, +0x08 nv is 0.
- The L dumps' 0x60569438 is the last still's block, not live view's (an earlier version of this
  note read it as "live view selects the same table as the still"): the live-view handler builds
  its own ("Live view's blocks").
- The firmware also derives curves: 0x6E766456 composes two tables (out[i] = b[a[i]]), 0x6E7664A0
  rescales one into the video range ((v * 880 >> 10) + 64) and stores it as ygamma (+4).
- Gradation is IMG_PARAM +0x4E: High Key = 1.

So a look can change the tone curve by either writing a selected table in place (it is RAM: the
firmware image is loaded into DRAM; write through the uncached alias, restore on leaving the
look) or by pointing rgbgamma / ygamma at its own tables after 0x6E75BEFB has run (a hook on it,
calling the original first) before the handler copies the block into the pass. Separate rgbgamma
and ygamma curves are what a Color Chrome-like effect needs.

## Curve test [camera 2026-11-17]

main_curve.c hooks img_finish_build (0x6E75BEFB) and, after the original, points one pointer at
an inverted curve (photos P1016443..47, Gradation High Key so the stock pointer was table #21):

| Pointer replaced | Stills | Live view |
|---|---|---|
| finish state +0 (rgbgamma) | unchanged | unchanged |
| finish state +4 (ygamma) | unchanged | unchanged |
| block +0x370 (the copy) | **brightness inverted, hues kept** | unchanged |

- The still pass loads its tone curve from the block the handler copies into it (+0x370); the
  finish state's pointers are not read after the build. The curve acts on brightness: blue sky
  stayed blue, brown land turned light peach (a per-channel curve would have swapped them).
- img_finish_build ran 27 times in about 150 s: about 3 per still, and at live-view starts. Live
  view does not rebuild per frame; replacing pointers after its build changes nothing, so it
  takes its curve during the build (or keeps a LUT loaded then).
- The block holds no second curve: +0x374..+0x398 are 10 pointers to other tables
  (0x6E9553A4.., not curves: signed pairs, filter coefficients by the look of them).

## Table upload into the image processor

The pass start 0x6E749C37 calls the loader 0x6E74C767 when pass-context word 0 has bit 0x40. It
copies tables, one u32 per entry, into a window at 0x9C000000 (CPU0; 0x9E000000 on CPU1). Each copy
is gated by a per-core dirty byte, which the loader clears after the copy (0x6E75AF57, 0x6E75AF91,
0x6E75AFCB). The context holds the block at +0x23C, so block +X is context +0x23C + X.

| Window | Entries | Source | Dirty byte |
|---|---|---|---|
| +0x5C00 | 256 x u32 | block +0x39C, inline: the RGB gamma (next section) | 0x60573400 + core |
| +0x5400 | 256, u16 widened | *(block +0x370): the Y curve [camera] | 0x60573404 + core |
| +0x6400..+0x7600 | 10 x 96 | *(block +0x374..+0x398) | 0x60573408 + core |

`img_finish_build` sets these bytes when the setup reports a change (0x6E75C01D, 0x6E75C07C,
0x6E75C05A). Handler 13 (0x6E75BA41) sets all three after 0x6E76409A has filled the context
directly. There are no other writers.

A second loader, 0x6E74C8DC (context bit 0x100000), handles the second block type: 1672 bytes,
built by 0x6E75C09F and copied to context +0xF40, used by the live-view handler. It sends the Y
curve from context +0x11C4 to +0x8400 and the RGB gamma from context +0x11C8 to +0x8C00, with
dirty bytes +2 and +6.

## The RGB gamma: a per-channel curve stage

Static analysis unless marked [camera]. Proven on stills by the RGB test below.

**Block +0x39C holds three channel curves.** 0x6E7659A2 (called by setup 0x6E763D43 when work
bit 0x10 is set) packs three u16[256] tables into 10-bit fields:

    entry[i] = (t1C[i] & 0x3FF) << 20 | (t18[i] & 0x3FF) << 10 | (t14[i] & 0x3FF)

t14, t18 and t1C are the tables the **gamma state** (D1 of img_finish_build) points at, at +0x14,
+0x18 and +0x1C: the R, G and B curves [camera 2026-11-18, "RGB test"]. Then:

- After building the table, the setup sets block +0x38 bit 0x1000 (the unit is on) and returns 1;
  `img_finish_build` then sets the dirty byte.
- It skips, returning 0 with the block untouched, when all of these hold: state2 (stack 1) +0 has
  bit 0x10, state2 +0xB4 equals ucMode (IMG_CTRL +0xC4), and the gamma state's counter (+0)
  equals state2 +0x90.
- When the mode class (0x6E762F48) is not 0 or 1, or work bit 0x10 is clear, 0x6E76598E clears
  bit 0x1000 (the unit is off).

Stock stills [camera 2026-11-17 dumps]: all three pointers are 0x6E9409B8, so the three fields are
equal (index 1 = 35/35/35, last entry 0x3FFFFFFF), and block +0x38 = 0x30001100. The block is the
same for Contrast -2, +2 and High Key.

Gamma state: 0x6056C7F0 for the still handlers, 0x6056E6E0 + core x 0x630 for live view. Init is
0x6E7629AD, copy is 0x6E7629DE.

| Offset | Field |
|---|---|
| +0x000 | counter, incremented when the pointers change |
| +0x008, +0x00C, +0x010 | the three table pointers (a second copy) |
| +0x014, +0x018, +0x01C | the three table pointers |
| +0x020, +0x220, +0x420 | three u16[256] buffers for computed tables (zero in the dumps) |
| +0x620 | six u16 |
| +0x62C, +0x62D | two bytes |

0x6E763520 fills the pointers from the handler's fill step 0x6E7628E9, before `img_finish_build`:

- **IMG_PARAM ulFlag bit 0x10000:** all three channels take piFinishPrm->rgbgamma, the iFINISH
  output. The still recording module sets this bit (0x6E8EADFD, and 0x6E8EAEB3 when a mode word is
  9); it was clear in every logged still (ulFlag 1).
- **Otherwise:** 0x6E763E02 picks three pointers out of a set of 8, chosen by IMG_PARAM +0x4F (the
  exposure mode, below):

  | +0x4F | Set |
  |---|---|
  | 0x47/0x50 (Pale & Light Color) | 0x6E96B85C |
  | 0x48/0x51 (Light Tone) | 0x6E96B87C |
  | **0x55/0x57 (Cross Process)** | **three different sets:** 0x6E96B89C to +0x14, 0x6E96B8BC to +0x18, 0x6E96B8DC to +0x1C |
  | 0x66/0x67 | 0x6E96B8FC |
  | others, +0x57 (ucTcp) non-zero | 0x6E96B83C |
  | others, +0x57 zero | 0x6E96B81C |
  | any, ulFlag bit 0x800 | 0x6E96B91C |

  The entry within the set (0x6E763DA4) comes from IMG_PARAM +0x5C and ulFlag bit 0.
- **Without ulFlag bit 0x800,** each channel then passes through 0x6E76BDD4, which may compute a
  modified table into the state's buffers instead of the firmware table. This may be Gradation
  Auto (not checked).

The tables are 72 x u16[256] (0..0x3FF), 0x200 apart, at 0x6E9407B8..0x6E9497B7.

- Stills [camera dumps: ulFlag 1, +0x4F 0x06, +0x57 0, +0x5C 0] use set 0x6E96B81C entry 1,
  0x6E9409B8: 0, 35, 65, 94, ..., 371 at index 16, 581 at 32, 957 at 128. This is a
  linear-to-display curve, so the stage probably works on linear RGB, after white balance and the
  matrix (inferred).
- Cross Process entry 0 is 0x6E9417B8 / 0x6E9419B8 / 0x6E941BB8: 231 / 450 / 244 at index 32,
  658 / 781 / 724 at 64. These are three different S-curves, so a stock still filter uses the stage
  with different channels.

So the `img_finish_build` hook could set three channel curves on a still. After the original it
would write block +0x39C (inline: there is no pointer to swap) and set the dirty byte 0x60573400 +
core. Only the still handlers (ucMode 0..5) use 0x60569438, and each rebuilds it just before
copying it, so the hook sees every use. A still's table stays in the window until the next upload,
so whatever writes it must also set the dirty byte on the next build after it, or a pass that
skips its own upload (live view?) keeps the still's table.

### RGB test [camera 2026-11-18]

The test ran as `main_rgbtest.c`, a diagnostic with raw addresses. It is now part of `main_rgb.c`,
built in only with `MAIN_RGBTEST` 1 (option "RGB test": Off / R / G / B inverted). From the
`img_finish_build` hook, after the look's curve, option "RGB test" (System page, then Off /
Field 0 / Field 1 / Field 2) worked on still builds (ucMode 0..5) whose RGB unit is on:

- It packs the camera's three tables with one field inverted (`main_rgb_px.c`; field 0 is bits
  9..0, from +0x14).
- It writes them over block +0x39C and sets dirty byte 0x60573400.
- With the option Off, the next still build packs the block again from the camera's tables.
- The first build of any other pass after a test still sets the dirty byte once, so that pass
  loads its own table.

Every still also logs the three table pointers and IMG_PARAM +0x4F when they change.

**Result: the stage works on stills, and field 0 is R, field 1 G, field 2 B.** The gamma state's
+0x14 is the R curve, +0x18 G and +0x1C B.

Photos P1016450..54 (Natural, all 0, Auto WB): Off, Field 0, Field 1, Field 2, Off. The log has
three applied builds per test still and pointers 0x6E9409B8 x 3 with exposure mode 0x06. Mean
JPEG R/G/B per region:

| Region | Off | Field 0 | Field 1 | Field 2 | Off again |
|---|---|---|---|---|---|
| dark background | 15/8/7 | **244**/6/8 | 13/**248**/6 | 18/7/**244** | 15/8/7 |
| blue cube face | 9/15/27 | **248**/13/30 | 6/**242**/25 | 12/12/**237** | 9/15/27 |
| white paper | 140/153/170 | **94**/158/173 | 151/**91**/182 | 136/150/**89** | 144/160/179 |

- Only the targeted channel changes. The colour matrix therefore comes before the stage: its
  -27 % off-diagonals would have taken about 60 off the blue face's G when its R went from 9 to
  248, and G moved by 2.
- The second Off shot matches the first, so the block was restored.
- Live view does not rebuild path A. Its passes ran through img_exec at frame rate (class-0
  passes 1388 -> 3312 in 33 s) while img_finish_build stayed at 13 calls (3 per still). After a
  test still, no build came before the next still ("reloads" 0), so live view takes its tables
  from elsewhere: path B (+0x8C00), going by the earlier Y-curve test.

### Color Chrome Effect (built 2026-11-18, not yet run on the camera)

A look's Color Chrome Effect (Fuji: saturated colours darker) uses the stage on stills, while
option "Film tone" is "Look", scaled by "Film strength". The body layer is `body.h`
`fovea_img_*`; the code is `main_curve.c` (binder), `main_rgb.c` and `main_rgb_px.c`.

- **R, G and B curves:** the camera's three curves all go through the same lift,
  `adj(x) = x + k x (1-x)^2` (x 0..1; slope 1 + k at black, 1 at white, at least 1 - k/3).
  Weak is k 0.25, Strong k 0.5 (first estimates).
- **Brightness curve:** it reads the camera's curve at the lift's inverse (`main_curve_in`), so
  a grey (three equal channels) comes out at its old value.
- **Saturated colours:** their luminance comes out lower, because the lift is concave where most
  of their channels lie. Estimated at Strong on display values:

  | Colour | Luminance | Chroma |
  |---|---|---|
  | saturated red | -10 % | |
  | deep blue | -6 % | |
  | dark red | -10 % | |
  | skin and pastels | about 0 | skin x0.86 |
- **FX Blue** is not done here. Different channel curves would tint greys, so the look generator
  puts it into the matrix (the fitted sky's luminance: Weak 0.94, Strong 0.84).
- **Looks:** Reggie Portra (CCE Strong, FX Blue Weak), Reggie Superia (Strong, Strong), Vision3
  250D (Strong, Off), CineStill 800T (Strong, Weak), Kodachrome 64, Velvia 50 and Ektar 100
  (Strong) and Ektachrome (Weak); the last four darken skies through the matrix's `blue_dark`.
- **Toning** (built 2026-11-22, not yet run on the camera) uses the same curves for a deliberate
  tint. After the lift, each channel gets offsets in the shadows and highlights (bumps peaking at
  1/3 and 2/3 of the full scale; black and white stay neutral). The generator takes each tint's
  BT.601 luminance out, so greys change hue, not brightness, and nothing compensates it in the
  brightness curve. Kodachrome has warm highlights (R +8, G -1, B -15 per mille), Velvia magenta
  shadows (+15, -11, +15), Ektachrome cool shadows (-8, +2, +12) and CineStill 800T cyan
  shadows (-15, +5, +15) with warm highlights (+5, -1, -10).

The hook writes the R, G and B curves only when it could also write the compensated brightness
curve, and logs one line per still: the camera curve, Highlight, Shadow and k.

### Chroma gains after the curves (estimate from the RGB test)

The RGB test's white paper (P1016450..54) moved further than an inverted channel alone explains:
with R inverted it went 140/153/170 -> 94/158/173, where a plain inversion gives about 115/153/170.
Running the photos back through YCbCr (BT.601) fits gains on the chroma after the curves: about
x1.12 on Cb and x1.49 on Cr for small chroma (the paper: within 6 per channel), and about x1 for
the near full-scale chroma of the dark and blue regions. So small casts put into the R, G and B
curves come out roughly 1.5x as strong on the red-cyan axis. Unmeasured: whether this is the
picture mode's saturation or the chroma knees, and how it changes with Saturation.
`tools/lr_fit.py` models it as gains fading to x1 above about 0.12 of the full scale.

### Fitted looks (built 2026-12-05, not yet run on the camera)

A look fitted to a Lightroom preset (`tools/lr_fit.py`, from camera JPEGs and the same files
exported by Lightroom Classic) has maps instead of a lift and toning: after the camera's R, G and
B curves, each channel through its own 65-point map (x = 16 i, 10-bit), and the brightness curve's
output through a fourth (`main_rgb_map`, `main_film_maps`). The maps lift black (R 70, G 0, B 58
and brightness 124 for Rose Matte), which no stock still curve does.

The fit keeps the look matrix composed with the camera's within 0xFE (Q7), the range the
hand-made looks already use. Coral Haze would take about 0x180 unbounded, for about 0.2 less
Oklab error (x100); whether the image pipeline takes coefficients that large is untested.

The training photos decide which scenes a fitted look gets right: R, G and B maps cannot give
grey-blue and warm grey of the same brightness different casts where the preset does. Coral Haze
fitted to 6 warm indoor photos missed a held-out overcast street by 4.17 (sky 5.75); with 6
outdoor dusk and night photos added, 3.25 (sky 4.87), the indoor ones unchanged.

A preset with image-adaptive tools (Dehaze, Highlights/Shadows) gives each photo its own brightness
response, which one curve cannot follow. Nineties (a "90s" preset with Dehaze -25): at the default
chart weight 0.7 the six dark photos came out 3.6 lighter (Oklab L x100) than Lightroom's, worse
than untouched; at 0.3 (`lr_fit.py ... nineties 0.3`) the photos fit 2.59 (untouched 5.02), the dark
six 3.15, the chart 4.84 (11.76), and the held-out street 1.57 (6.43). Cold Static ("OK Computer", Dehaze
-8) at 0.3 too: photos 1.45 (6.14), chart 3.00 (13.29), the held-out street 1.77 (6.41); at 0.7 the
street was 2.49.

### Looks from LUTs (built 2026-12-12, not yet run on the camera)

`tools/lut_fit.py` fits the same matrix and maps to a `.cube` LUT. A LUT is a fixed colour
transform, so it needs no Lightroom export: the targets are the LUT applied to camera JPEG colours,
from a 17^3 grid over the RGB cube and, optionally, camera photos. The grid is weighted toward
near-greys (exp(-(C/0.05)^2) + 0.005, C the Oklab chroma): with a uniform grid the saturated
colours, which one matrix follows least, pulled the greys off. On four film LUTs (Premiere's
Kodak 5205/Fuji 3510 and Eterna 250D/Kodak 2395, Resolve's Kodak 2383 and Fuji 3513DI print LUTs
through Cineon), the held-out photos of lab run lrcal4 fit 0.96..1.30 (Oklab x100) from the grid
alone (uniform grid 1.93..4.48, untouched 3.33..6.31), and 0.87..1.07 with 8 photos added at 0.7
against the grid's 0.3. Print LUTs take Cineon log (`--input cineon`): the JPEG decoded as sRGB
stands in for scene linear.

### Exposure modes (IMG_PARAM +0x4F)

Records {id, class, flags, name} at 0x6E9E719C. The record layout is inferred: the still/movie
pairs match the selector's cases. +0x4F holds the id's low byte; non-art stills had 0x06.

| Mode | Still | Movie |
|---|---|---|
| Pop Art | 0x46 | 0x4F |
| Soft Focus (FANTASIC_FOCUS) | 0x245 | 0x24E |
| Pale & Light Color (DAYDREAM) | 0x47 | 0x50 |
| Light Tone | 0x48 | 0x51 |
| Grainy Film (ROUGH_MONOCHROME) | 0x1014A | 0x10253 |
| Pin Hole (TOY_PHOTO) | 0x249 | 0x1000252 |
| Diorama (MINIATURE) | 0x256 | 0x258 |
| Cross Process | 0x155 | 0x157 |
| Gentle Sepia | 0x2025B | 0x2025D |
| Dramatic Tone | 0x260 | 0x261 |
| FISH_EYE | 0x4B | |
| DRAWING | 0x54 | |
| TENDER_LIGHT | 0x91 | 0x92 |

The still handlers clear work bit 0x80 (the 96-entry tables) for 0x60, Dramatic Tone.

## The block's setups

The per-unit setups `img_finish_build` calls, in order. "Work" is the handler's word at sp+20:
0x77B, plus 0x80 unless +0x4F is 0x60.

| Setup | Condition | Block offsets | Callee | Unit |
|---|---|---|---|---|
| 0x6E75C231 | | +0x38 low bits | | pass class from ucMode (table 0x6E96AB28) |
| 0x6E763CC0 | ctrl +0x54 bit 0x200000, IMG_PARAM +0x58 != 0 | +0x224, +0x38 | 0x6E765201 | art (ucArtTcp, +0x4F) |
| 0x6E763C6B | as above, +0x58 == 0; work bit 0x4 | +0x184, +0x38 | 0x6E764FE8 | |
| 0x6E7639F7 | | +0x3C, +0x94 | 0x6E764249 | |
| 0x6E763A41 | | +0x88 | 0x6E764279 | |
| 0x6E763A73 | work 0x1 | +0xD4, +0x104..+0x110, +0x164..+0x16C (constants) | 0x6E764366, 0x6E764454 | |
| 0x6E763B8C | | +0x98 | 0x6E76477F | |
| 0x6E763BDE | work 0x2 | +0xA0, +0x38 | 0x6E764B6A | |
| 0x6E763CF4 | work 0x8 | +0xB4 | 0x6E76532E | |
| 0x6E763D43 | work 0x10 | +0x39C, +0x38 bit 0x1000 | 0x6E7659A2 | **RGB gamma** |
| 0x6E763EBC | work 0x20 | +0xCC | 0x6E765B6C | |
| 0x6E763F0D | work 0x40 | +0x84 | 0x6E765D1E | |
| 0x6E763F50 | work 0x80 | +0x358, +0x374..+0x398 | 0x6E766024 -> 0x6E765D47 | 96-entry tables |
| 0x6E763F6D | work 0x100 | +0x370 | 0x6E7664BC | Y curve [camera] |
| 0x6E763FCA | work 0x200 | +0x44 | 0x6E766BF3 | |
| 0x6E764020 | work 0x400 | +0x7C, +0xD0 | 0x6E766EF3 | |

The ten 96-entry tables (+0x374..+0x398, firmware tables at 0x6E9553A4..) are uploaded as u32 for
+0x374, +0x378, +0x37C and +0x384, and as u16 for the others. Each is six groups of 16 entries
with tent-shaped ramps (0 up to 0x3F00 and down). That may be a colour corrector by hue sector;
this is a guess.

The rising runs `fdump_scan.py` reported are zero padding: 0x6056B194, 0x6056BAE0, 0x6056BD68,
0x6056C810, 0x60571000, 0x6057122E and 0x60571868 each have at most 7 non-zero entries.
0x6056C810 is the still gamma state's buffers (+0x20); 0x60571868 is the finish state's +0x08.

## Live view's blocks

The live-view handler 0x6E75B321 (ucMode 7/8) does not use the still's blocks. Per core it uses:

| Block | Address |
|---|---|
| block | 0x60569BD4 + core x 1948 |
| gamma state | 0x6056E6E0 + core x 0x630 |
| finish state | 0x60572300 + core x 0x220 |
| state2 | 0x6056C230 + core x 0xB8 |

With context bit 0x100000 it also builds the second block type, at 0x6056AB0C + core x 1672.

In all six 2026-11-17 dumps (stills and live view; Contrast -2, +2, High Key), its CPU0 block
0x60569BD4 held:

- Y curve #1 (0x6E949EEC), whatever the contrast;
- an RGB gamma different from the still's (0, 15, 28, 41, ... instead of 0, 35, 65, 94).

## Open

- Whether live view's passes use path B only (they do not rebuild path A; whether a test still's
  table showed in live view was not reported).
- Whether the Cross Process sets put different curves on R, G and B as statically read (one
  Cross Process still with the RGB test Off logs its three pointers).
- What the 96-entry unit does; exposure modes 0x66/0x67.
- How live view takes its curve (the table contents at build time?): replacing the selected
  table in place would show it.
- Whether a non-zero IMG_PARAM +0x04 is honoured on the still/live-view path at all (statically:
  only with ulFlag bit 0x10000, for the RGB gamma).
- Gradation Low Key and Auto, and the noise filter's Low/Standard/High values.
- Whether a look's fixed white balance gives what the camera's own does: a still with CineStill
  800T ("Film WB" Look, strength 100 %) should log gains R 0x0B0 B 0x115 (5300 K 0x106 / 0x0BD),
  and look like one with the look's WB on Camera and the camera's custom WB at 3200 K.
