"""SDK runtime, generated code and plugin parts in the GDB simulator (tests/sim/), against mock
firmware functions placed at their real firmware addresses. Every C test program exits 0 on success
(otherwise a failure mask or 1 + the failed check, see its source).

- api (test_api.c): crt0, .bss clearing, FOVEA_TASK and every generated firmware thunk, each called
  once against the mock of its ABI shape (mocks.S: one ARGS_ macro per argument pattern; the return
  kind and the CALL operands come from the declaration). A new firmware.toml function needs no new
  mock unless its argument pattern is new.
- event: the event layer (sdk/lib/event.c) through the SDK's appevent_post hook on the mock at its
  real address: handler order, edits, consume, inject, nested entries, add errors, remove, CPU1.
- key: the key layer (sdk/lib/key.c) over the event layer, on a recording appevent_post mock:
  claim, SHORT, LONG, the long_stock replay, the tick and its hand-off, timer wrap, dials, busy.
- main_fmt: the main plugin's distance formatter (sdk/projects/main/main_fmt.c): fixed cases at
  every unit bound and rounding carry, and a sweep checking digits, units, half-up rounding and the
  split into a number line of at most 4 characters over the unit line.
- hud_rle: the HUD library's fmt 0x03 bitmap encoder (sdk/lib/hud_rle.c), read back with a decoder
  written from the format: pixels, runs within rows, the stock size rule, the buffer bounds.
- main_dof: the main plugin's depth of field (sdk/projects/main/main_dof.c): fixed cases against
  ExifTool's Composite:DOF formula (kit lens distances, s = inf, far = inf), the f-number from Av,
  invalid inputs, and a sweep checking near <= s <= far and that stopping down deepens and zooming
  in shallows the depth.
- main_batt: the main plugin's battery model (sdk/projects/main/main_batt.c): the open-circuit
  curve at its points, between them and clamped outside, the counts-to-mV scale, no flicker with
  noisy reads or AF dips, and a slow discharge stepping down 1 % at a time.
- feat_focus: the main plugin's focus show/hide and outlier rules
  (sdk/projects/main/feat_focus_filter.c) over a sequence of reads.
- main_fmeter: the main plugin's focus meter (sdk/projects/main/main_fmeter.c): area choice
  (single target, centre fallback, all-target maximum), the fixed-point log2, the absolute scale's
  cell boundaries and the half-height pattern offset, the peak cell, the hold, MF.
- main_rbswap: the main plugin's R/B swap hook (sdk/projects/main/main_rbswap_hook.c) on img_exec's
  real entry bytes: option off, P x M on live view and stills, the class and identity filters, the
  restore and a matrix kept when it changed during the pass, no IMG_PARAM, the counters.
- main_rbswap_base: the main plugin's E-M10 II R/B swap registry work
  (sdk/projects/main/main_rbswap_base.c) on a fake property registry: first store under the
  interrupt mask, no store while the copy holds, a rebuilt registry, a stock changed in place, a slot
  moved to the override table (also one holding the copy), invalid objects and entries refused, the
  restore.
- main_peak_mark: the main plugin's peaking mark (sdk/projects/main/main_peak_mark.c) against a
  per-pixel neighbour count: random images over widths and thresholds, patterns, the cap.
- main_curve_px: the main plugin's look tone curve (sdk/projects/main/main_curve_px.c): identity at
  0/0, Highlight and Shadow steps of 3 % at 2/3 and 1/3 of the full scale both ways, ends fixed and
  never decreasing at the extremes, composing with a camera curve, tenths of a step.
- main_rgb_px: the main plugin's RGB curves (sdk/projects/main/main_rgb_px.c): the firmware's
  10-bit field layout, inverting one field or all three, values above 10 bits masked, the Color
  Chrome lift, packing through it, and end to end with the brightness curve's input map
  (main_curve_px.c): greys kept, saturated red and blue darker.
- main_rgb_map: the main plugin's fitted-look maps (sdk/projects/main/main_rgb_px.c): identity,
  linear between points, rising and clamped, packed after the lift and the toning, lifted blacks.
- main_exif_px: the main plugin's EXIF values (sdk/projects/main/main_exif_px.c): 256 x APEX of
  f-numbers, little-endian rationals, padded text, the manual lens's and the film look's names.
- main_grain_px: the main plugin's grain pixel work (sdk/projects/main/main_grain_px.c): no change
  at amplitude 0, YUYV chroma untouched, fine and coarse grain statistics on mid grey, the LUT's
  shape, determinism and the seed, row padding untouched, the layout probe.
- main_grain_raw: the main plugin's raw grain (sdk/projects/main/main_grain_raw.c): the packing and
  width probe (L12, B12, L16, flat), no change at k 0, the grain's mean and sigma, neutral quads,
  black and white kept, row padding untouched, the seed's texture placement, the L12X16 layout,
  and every pixel of random images in all four packings against the formula.
- main_halation_raw: the main plugin's raw halation (sdk/projects/main/main_halation_raw.c): the
  source curve and the kernels, nothing done without a halo, every pixel of scenes in all four
  packings and both R places against the whole-image computation (the ring wrapping, cells cut by
  the edges), R/G/B and the fall-off around a light, white kept, padding and zero bytes untouched.
- main_grain_cpu1: the main plugin's grain worker for CPU1 (sdk/projects/main/main_grain_cpu1.c),
  with the test as CPU0 in the OlyTaskSleep mock: a request older than the worker left alone, a
  request done between two D-cache purges and, with CPU0's rows, equal to the one-core result, a
  cancelled request abandoned, the return on the stop flag.
- shot: the screenshot library's pixel work (sdk/lib/shot_pix.c): YCbCr to RGB against a BT.601
  reference, palettes, live view placement, alpha blending, 4-bpp nibble order, layer order, the
  face/AF frame layer (scaling, transparent indices, stacking), the 16:9 stretch, the PPM header and
  the E-PL3's lent RECFILE layout.
- afc_sm: the contrast client's attach/detach state machine (sdk/lib/afc_sm.c): boot delay, settle
  and cooldown, the stop on a gate, the callback's stop, a stop pending while live view is off, and
  every error path ending passive.
- ui: the E-PL3 settings page (sdk/lib/ui_core_epl3.c) over fake option tables: the flat list (more than 20
  options rejected), the stock list slot 0xF for 1, 7, 8 and 20 rows, cursor wrap and page flips,
  BOOL/ENUM/INT editing with the value text, the "not saved" header with the real cfg library
  saving to a mock card, and the borrowed lang ids on a fake language table, given back on every
  way out of the page.
- cpu1: the API contract of the CPU1 worker runtime (sdk/arch/epl3/cpu1.c): start, stop and
  its timeout, restart, refusals; against a fake TCB and mocks of OlyTaskStart/Stop/Sleep.
- usb: a boot started by the USB cable skips plugin_main unless plugin.toml sets run_on_usb.
- hooks: the hook generator and runtime, plus a synthetic stack-argument hook target.
- hooks_em10ii: the E-M10 II hook runtime (sdk/arch/em10ii/hooks.c) on the real appevent_post and
  cw_updateDisplay spans: install, calls through stub and trampoline, remove, EBYTES and the
  bounded I-cache wait (stuck ICBUSY -> EICACHE, stock bytes back), and a one-byte code patch.
- slots: callbacks and slots, plus synthetic callback shapes.
- fnfunc_em10ii: the Button Function entries (sdk/lib/fnfunc_em10ii.c) on the stock image's tables
  (skipped without it), over the event layer and the E-M10 II hook runtime: the stock checks and
  the argument refusals, the install with consistent tables at every swap and its rollback, lists
  and labels for the five buttons, the lazy event install and the press callbacks.
- shot_em10ii: the screenshot on the E-M10 II body (sdk/lib/shot_pix.c): the EVF's 640 x 480 OSD
  scaled 1.6x by nearest pixel and the LCD's 1:1, RGB palettes with alpha 0..32 and the global
  alpha, blending, the start and abort rules, the LCD and EVF layouts in PRIM block 0.
- shot_em10ii run: the E-M10 II screenshot (sdk/lib/shot.c) on a fake LCD display against mocks
  of the image pool and the file server: the body's lend of PRIM block 0 (another block given
  back, a refused alloc), the start rules (a PRIM frame in flight, prop 0xE951, a pool over block
  0, movie, playback), a whole shot with the raw pieces while a still takes block 1, and aborts
  during the PPM (block 0 back first, the partial PPM removed) and during the raw pieces (the PPM
  kept).
- ui_em10ii: the E-M10 II settings tab (sdk/lib/ui_core_em10ii.c, ui_em10ii.c) on the stock
  image's bytes of every table it checks or rewires: the option limits, the waits and stock
  refusals, the install with a consistency check at every flush, the rows, labels and styles, the
  pickers through the words the firmware calls, cfg sets, the value-column refresh, a late install,
  the rollback and the tab icon's image records.
- main_grain_raw_em10ii: main_grain_raw.c built for the E-M10 II (rows up to 6144 pixels): an
  E-M10 II-wide L12 image probed and grained exactly.
- main_film_px: the main plugin's E-M10 II film look arithmetic (sdk/projects/main/main_film_px.c)
  with the generated looks and the E-M10 II's stock colour-matrix bases: the strength blend (row
  sums, ends, mono rows), the tint gains, L = P x F x D, and L x B (row sums, a permutation and the
  identity exact, hand-computed entries).
"""

import re
from pathlib import Path

import pytest
from conftest import (
    DRAM_ALIAS,
    EPL3,
    POWERON,
    SIM,
    assert_exit,
    needs_toolchain,
    region,
    run_in_simulator,
    stock_image,
)

from fovea import fwapi, sdk
from fovea.assets import common_resource
from fovea.firmware import TARGETS, unpack_firmware

pytestmark = needs_toolchain

PROJECTS = sdk.SDK / "projects"
FUNCTIONS = [f.name for f in fwapi.load(EPL3.dir / "firmware.toml").functions]
# DRAM with the mocks (up to the USB driver text at 0x6F34xxxx) and the payload.
DRAM = region("0x6e600000,0xe00000")
# The timer block (timer_now 0x98900074); the core id 0x8050 is in the simulator's default memory.
TIMER = region("0x98900000,0x100")
# The GUI state machine's super/state bytes (0x60702278); a 0x100 region left them unmapped.
GUI_SM = region("0x60702000,0x1000")
SUPPORT = [
    "dcache_purge_all_irqsafe", "psw_get", "irq_disable_all", "irq_mask_restore",
    "cache_invalidate", "cache_enable", "cache_busy",
]  # fmt: skip
TCB_TABLE = 0x6E690A50
EM10II = sdk.target("em10ii")
# E-M10 II DRAM up to the GUI and menu data with its uncached alias (the mock bodies are apart).
EM10II_DRAM = ("--memory-alias", "0x60000000,0x2000000,0xa0000000")
# tests/sim/log/fw.S, cfg/fw.S and ui/fw.S
UI_MOCKED = [
    "psw_get", "irq_disable_all", "irq_mask_restore", "ui_key_get_state", "sprintf",
    "rpc_fopen", "rpc_fclose", "rpc_fread", "rpc_fwrite", "rpc_fremove", "malloc", "free",
    "OlyTaskSleep", "dcache_purge_all_irqsafe", "gui_data_set",
]  # fmt: skip


MOCKS = SIM / "mocks.S"
# Functions with a hand mock in mocks.S; test_api.c checks them itself.
HAND_MOCKED = re.findall(r"^\tFW\t(\w+)$", MOCKS.read_text(), re.MULTILINE)
API_FIRST = 10  # test_api.c
VARIADIC_WORDS = 8  # ARGS_aa_va in mocks.S


def _api_checks() -> list[tuple[int, fwapi.Function]]:
    funcs = fwapi.load(EPL3.dir / "firmware.toml").functions
    return list(enumerate((f for f in funcs if f.name not in HAND_MOCKED), API_FIRST))


def _shape(func: fwapi.Function) -> str:
    """The argument pattern of func, the ARGS_ macro of its mock in mocks.S."""
    pattern = "".join(a.cls for a in func.args) or "none"
    return f"{pattern}_va" if func.variadic else pattern


def _return_kind(func: fwapi.Function) -> str:
    if func.returns == "void":
        return "v"
    return "a" if func.returns.endswith("*") else "d"


def _api_mocks(workdir: Path) -> Path:
    """mocks.S with a shape mock for every firmware function without a hand mock."""
    lines = [f'#include "{MOCKS}"']
    for check, f in _api_checks():
        operands = [
            f.name,
            _shape(f),
            _return_kind(f),
            str(check),
            str(f.frame),
            *f.saves,
        ]
        lines.append(f"\tMOCK\t{', '.join(operands)}")
    path = workdir / "mocks.S"
    path.write_text("\n".join(lines) + "\n")
    return path


def _api_calls(workdir: Path) -> Path:
    """test_api.c with api_calls(): every thunk called once with distinct argument words."""
    body = []
    for check, f in _api_checks():
        n = len(f.args) + (VARIADIC_WORDS if f.variadic else 0)
        words = [f"0x{0xA5000000 | check << 8 | i:08x}u" for i in range(n)]
        args = [f"({a.ctype}){w}" for a, w in zip(f.args, words)] + words[len(f.args) :]
        call = f"fw_{f.name}({', '.join(args)})"
        returns = _return_kind(f) != "v"
        body.append(
            f"\tPRESERVED({check}, {'r = (uint32_t)' if returns else ''}{call});"
        )
        body.append(f"\tCALLED({check});")
        if words:
            body.append(f"\tEXPECT({check}, {', '.join(words)});")
        if returns:
            body.append(f"\tRESULT({check}, r);")
    path = workdir / "api.c"
    path.write_text(
        f'#include "{SIM / "test_api.c"}"\n\n'
        "static void api_calls(void)\n{\n\tuint32_t r;\n\n" + "\n".join(body) + "\n}\n"
    )
    return path


def test_every_thunk_against_its_shape_mock(tmp_path):
    sources = [_api_calls(tmp_path), SIM / "sim_start.S", _api_mocks(tmp_path)]
    result = run_in_simulator(
        tmp_path, "apisim", sources, [DRAM, POWERON], mocked=FUNCTIONS
    )
    assert_exit(result, 0, f"tests/sim/test_api.c, {tmp_path / 'api.c'}")


PROGRAMS = {
    "event": {
        "sources": [
            SIM / "event" / "test_event.c",
            SIM / "hooks" / "appevent.S",
            SIM / "hooks" / "sim_start.S",
            SIM / "hooks" / "support.S",
        ],
        "memory": [DRAM_ALIAS, POWERON],
        "mocked": ["appevent_post", *SUPPORT],
    },
    "key": {
        "sources": [
            SIM / "key" / "test_key.c",
            SIM / "key" / "appevent.S",
            SIM / "hooks" / "sim_start.S",
            SIM / "hooks" / "support.S",
        ],
        "memory": [DRAM_ALIAS, TIMER, GUI_SM, POWERON],
        "mocked": ["appevent_post", *SUPPORT],
    },
    "main_fmt": {
        "sources": [
            SIM / "main" / "test_main_fmt.c",
            PROJECTS / "main" / "main_fmt.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "hud_rle": {
        "sources": [
            SIM / "hud" / "test_hud_rle.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_dof": {
        "sources": [
            SIM / "main" / "test_main_dof.c",
            PROJECTS / "main" / "main_dof.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_batt": {
        "sources": [
            SIM / "main" / "test_main_batt.c",
            PROJECTS / "main" / "main_batt.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "feat_focus": {
        "sources": [
            SIM / "main" / "test_feat_focus.c",
            PROJECTS / "main" / "feat_focus_filter.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_fmeter": {
        "sources": [
            SIM / "main" / "test_main_fmeter.c",
            PROJECTS / "main" / "main_fmeter.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_rbswap": {
        "sources": [
            SIM / "main" / "test_main_rbswap.c",
            PROJECTS / "main" / "main_rbswap_hook.c",
            SIM / "hooks" / "sim_start.S",
            SIM / "main" / "img_exec.S",
            SIM / "hooks" / "support.S",
        ],
        "memory": [DRAM_ALIAS, POWERON],
        "mocked": ["img_exec", *SUPPORT],
        "hooks": ["img_exec"],
        "cpu1_unproven": ["img_exec"],
    },
    "main_rbswap_base": {
        "sources": [
            SIM / "main" / "test_main_rbswap_base.c",
            PROJECTS / "main" / "main_rbswap_base.c",
            PROJECTS / "main" / "main_film_px.c",
            SIM / "main" / "rbswap_fw.S",
            SIM / "hooks_em10ii" / "sim_start.S",
        ],
        "memory": [EM10II_DRAM, region("0x6eb00000,0x10000")],
        "mocked": ["psw_get", "irq_disable_all", "irq_mask_restore"],
        "target": EM10II,
    },
    "main_peak_mark": {
        "sources": [
            SIM / "main" / "test_main_peak_mark.c",
            PROJECTS / "main" / "main_peak_mark.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_curve_px": {
        "sources": [
            SIM / "main" / "test_main_curve_px.c",
            PROJECTS / "main" / "main_curve_px.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_rgb_px": {
        "sources": [
            SIM / "main" / "test_main_rgb_px.c",
            PROJECTS / "main" / "main_rgb_px.c",
            PROJECTS / "main" / "main_curve_px.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_rgb_map": {
        "sources": [
            SIM / "main" / "test_main_rgb_map.c",
            PROJECTS / "main" / "main_rgb_px.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_exif_px": {
        "sources": [
            SIM / "main" / "test_main_exif_px.c",
            PROJECTS / "main" / "main_exif_px.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_grain_px": {
        "sources": [
            SIM / "main" / "test_main_grain_px.c",
            PROJECTS / "main" / "main_grain_px.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_grain_raw": {
        "sources": [
            SIM / "main" / "test_main_grain_raw.c",
            PROJECTS / "main" / "main_grain_raw.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_grain_raw_em10ii": {
        "sources": [
            SIM / "main" / "test_main_grain_raw_em10ii.c",
            PROJECTS / "main" / "main_grain_raw.c",
            SIM / "hooks_em10ii" / "sim_start.S",
        ],
        "memory": [EM10II_DRAM, region("0x6eb00000,0x10000")],
        "target": EM10II,
    },
    "main_film_px": {
        "sources": [
            SIM / "main" / "test_main_film_px.c",
            PROJECTS / "main" / "main_film_px.c",
            SIM / "hooks_em10ii" / "sim_start.S",
        ],
        "memory": [EM10II_DRAM, region("0x6eb00000,0x10000")],
        "target": EM10II,
    },
    "main_halation_raw": {
        "sources": [
            SIM / "main" / "test_main_halation_raw.c",
            PROJECTS / "main" / "main_halation_raw.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "main_grain_cpu1": {
        "sources": [
            SIM / "main" / "test_main_grain_cpu1.c",
            PROJECTS / "main" / "main_grain_cpu1.c",
            PROJECTS / "main" / "main_grain_raw.c",
            SIM / "main" / "grain_cpu1_fw.S",
            SIM / "hooks" / "sim_start.S",
        ],
        "cpu1_sources": [PROJECTS / "main" / "main_grain_cpu1.c"],
        "memory": [DRAM_ALIAS, TIMER, POWERON],
        "mocked": ["OlyTaskSleep", "dcache_purge_all_irqsafe"],
    },
    "shot": {
        "sources": [
            SIM / "shot" / "test_shot.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "afc_sm": {
        "sources": [
            SIM / "afc" / "test_afc_sm.c",
            SIM / "hooks" / "sim_start.S",
        ],
        "memory": [DRAM, POWERON],
    },
    "ui": {
        "sources": [
            SIM / "ui" / "test_ui.c",
            SIM / "log" / "fw.S",
            SIM / "cfg" / "fw.S",
            SIM / "ui" / "fw.S",
            SIM / "hooks" / "sim_start.S",
        ],
        # DRAM, the timer, fat_mounted, the language table pointer, the GUI app pointer, the
        # current panel and menu flags, the GUI state, the super state descriptors, SS_MENU_MAIN's
        # tables (empty) and the Custom menu records, all zero.
        "memory": [
            DRAM_ALIAS,
            TIMER,
            POWERON,
            region("0x6059c000,0x1000"),
            region("0x605fc000,0x1000"),
            region("0x6034e000,0x1000"),
            region("0x60352000,0x2000"),
            region("0x60702000,0x1000"),
            region("0x6f1b9000,0x1000"),
            region("0x6f1c9000,0x1000"),
            region("0x6f1e8000,0x3000"),
        ],
        "mocked": UI_MOCKED,
    },
    "cpu1": {
        "sources": [
            SIM / "cpu1" / "test_cpu1.c",
            SIM / "cpu1" / "worker.c",
            SIM / "cpu1" / "fw.S",
            SIM / "hooks" / "sim_start.S",
        ],
        "cpu1_sources": [SIM / "cpu1" / "worker.c"],
        "memory": [DRAM_ALIAS, region("0xa07f0000,0x2000"), TIMER, POWERON],
        "mocked": [
            "OlyTaskStart",
            "OlyTaskStop",
            "OlyTaskSleep",
            "dcache_purge_all_irqsafe",
        ],
        "ldflags": [f"-Wl,--section-start=.fw.tcbtab=0x{TCB_TABLE:x}"],
    },
}

@pytest.mark.parametrize("name", list(PROGRAMS))
def test_program_in_the_simulator(name, tmp_path):
    program = PROGRAMS[name]
    result = run_in_simulator(tmp_path, f"{name}sim", **program)
    assert_exit(result, 0, program["sources"][0].relative_to(SIM.parent.parent))


POWERON_USB = 0x400
RAN = 0
SKIPPED = 7


@pytest.mark.parametrize(("run_on_usb", "expected"), [(False, SKIPPED), (True, RAN)])
def test_usb_boot_skips_plugin_main(tmp_path, run_on_usb, expected):
    usb = SIM / "usb"
    result = run_in_simulator(
        tmp_path,
        "usbsim",
        [usb / "test_usb.c", usb / "sim_start.S", _api_mocks(tmp_path)],
        [DRAM, POWERON],
        mocked=FUNCTIONS,
        ldflags=[f"-Wl,--defsym=_sim_poweron_factor=0x{POWERON_USB:x}"],
        run_on_usb=run_on_usb,
    )
    assert_exit(result, expected, "tests/sim/usb/sim_start.S")


STACKSUM_ADDR = 0x6E650000
# A synthetic stack-argument hook target.
STACKSUM_TOML = f"""
[stacksum]
address = 0x{STACKSUM_ADDR:08X}
saves = []
frame = 0x10
evidence = "high"
returns = "int"
args = ["d unsigned a", "d unsigned b", "d unsigned c", "d unsigned d"]
note = "synthetic test target: a + b + c + d, c/d on the stack"

[stacksum.hook]
entry = "call"
relocate = "42 08 46 0c f1 d0"
cpu1 = "cpu0-only"
cpu1_evidence = "synthetic simulator-only target"
note = "mov d0,(8,sp); mov d1,(12,sp); mov a0,d0: no interior branch target, no stored pointer"
"""


# A sim-only name for the appevent_post mock (tests/sim/hooks/fw.S): the SDK binds appevent_post itself
# (target.toml sdk_hooks), so the hook mechanism test hooks the same bytes under another name.
SIMEVENT_TOML = """
[simevent_post]
address = 0x6EA6D213
saves = []
frame = 0x20
evidence = "high"
returns = "int"
args = ["d unsigned event", "d unsigned param", "a unsigned flag"]
note = "sim-only alias of the appevent_post mock: 3*event + param + flag"

[simevent_post.hook]
entry = "call"
relocate = "42 08 46 0c f1 d0"
cpu1 = "cpu0-only"
cpu1_evidence = "synthetic simulator-only target"
note = "appevent_post's entry bytes"
"""


def _firmware_toml(tmp_path: Path, extra: str, target: sdk.SdkTarget = EPL3) -> Path:
    """The real firmware.toml plus sim-only declarations."""
    toml = tmp_path / "firmware.toml"
    toml.write_text((target.dir / "firmware.toml").read_text() + extra)
    return toml


def test_hooks_run_in_the_simulator(tmp_path):
    hooks = SIM / "hooks"
    hooked = ["simevent_post", "stacksum", "gpi_flush", "mov_yc_resize_pass"]
    result = run_in_simulator(
        tmp_path,
        "hooksim",
        [
            hooks / "test_hooks.c",
            hooks / "sim_start.S",
            hooks / "appevent.S",
            hooks / "fw.S",
            hooks / "support.S",
        ],
        # gpi_draw_buf/gpi_dirty and 0x6034CACC are read by the relocated entries of gpi_flush and
        # mov_yc_resize_pass.
        [DRAM_ALIAS, region("0x6034c000,0x2000"), POWERON],
        mocked=["appevent_post", *hooked[1:], *SUPPORT],
        firmware=_firmware_toml(tmp_path, STACKSUM_TOML + SIMEVENT_TOML),
        hooks=hooked,
        cpu1_unproven=["gpi_flush", "mov_yc_resize_pass"],
    )
    assert_exit(result, 0, "tests/sim/hooks/test_hooks.c")


# The E-M10 II appevent_post span under a sim-only name (as SIMEVENT_TOML for the E-PL3).
SIMEVENT_EM10II_TOML = """
[simevent_post]
address = 0x60042428
saves = ["d2", "d3", "a2"]
frame = 0x10
evidence = "high"
returns = "int"
args = ["d unsigned event", "d unsigned param", "a unsigned flag"]
note = "sim-only alias of the E-M10 II appevent_post mock"

[simevent_post.hook]
entry = "call"
relocate = "83 f1 e6 fc a9 da 84 c1 a1"
cpu1 = "cpu0-only"
cpu1_evidence = "synthetic simulator-only target"
note = "appevent_post's entry bytes"
"""


def test_em10ii_hooks_run_in_the_simulator(tmp_path):
    """E-M10 II hooks.c on the real appevent_post and cw_updateDisplay spans, incl. the I-cache path."""
    hooks = SIM / "hooks_em10ii"
    result = run_in_simulator(
        tmp_path,
        "hooksim_em10ii",
        [hooks / "test_hooks.c", hooks / "sim_start.S", hooks / "fw.S"],
        # DRAM (targets, payload, stack) with its uncached alias, the byte appevent_post's span
        # reads, the mock bodies. CHCTR 0x8070 is in the simulator's default memory.
        [
            ("--memory-alias", "0x60000000,0x1000000,0xa0000000"),
            region("0xa1c18000,0x1000"),
            region("0x6eb00000,0x10000"),
        ],
        mocked=[
            "appevent_post",
            "cw_updateDisplay",
            "irq_lock",
            "irq_unlock",
            "dcache_flush_all",
        ],
        firmware=_firmware_toml(tmp_path, SIMEVENT_EM10II_TOML, EM10II),
        target=EM10II,
        hooks=["simevent_post", "cw_updateDisplay"],
        cpu1_unproven=["cw_updateDisplay"],
    )
    assert_exit(result, 0, "tests/sim/hooks_em10ii/test_hooks.c")


# (run address, bytes) of every stock table lib/fnfunc_em10ii.c checks or copies.
FNFUNC_REGIONS = [
    (0x603AA9E0, 4 * 0x404),  # settings map {prop, element}
    (0x6038EEB4, 0x6038EFBA - 0x6038EEB4),  # Fn1, REC, Fn2, arrows, L-Fn value lists
    (0x6038FB40, 28 * 2),  # Fn3's value list
    (0x60390B7C, 0x60390BF4 - 0x60390B7C),  # Fn1, REC, Fn2, arrows, L-Fn store records
    (0x60392B5C, 0x14),  # Fn3's store record
    (0x60D70174, 38 * 12),  # row value cells
    (0x60D7243C, 8 * 0x24),  # Custom B button rows
    (0x60D3435C, 12 * 8),  # picker init entries
    (
        0x60D78A10,
        0x60D79058 - 0x60D78A10,
    ),  # names, icons, help, footer, the 15 key entries
]


def _fnfunc_image(workdir: Path) -> Path:
    """sim_image[]: the stock bytes of FNFUNC_REGIONS at their run addresses."""
    fw = unpack_firmware(stock_image("em10ii"))
    code = fw.blocks[fw.find_block("main-code-01")].body
    base = TARGETS["em10ii"].load_addresses["main-code-01"]
    arrays, entries = [], []
    for i, (address, size) in enumerate(FNFUNC_REGIONS):
        chunk = code[address - base : address - base + size]
        arrays.append(
            f"static const uint8_t r{i}[] = {{{', '.join(map(str, chunk))}}};"
        )
        entries.append(f"\t{{0x{address:x}u, {size}u, r{i}}},")
    path = workdir / "image.c"
    path.write_text(
        "#include <stdint.h>\n\n"
        "struct sim_region {\n\tuint32_t addr, len;\n\tconst uint8_t *bytes;\n};\n\n"
        + "\n".join(arrays)
        + "\n\nconst struct sim_region sim_image[] = {\n"
        + "\n".join(entries)
        + f"\n}};\nconst unsigned int sim_image_n = {len(FNFUNC_REGIONS)};\n"
    )
    return path


def test_em10ii_fnfunc_runs_in_the_simulator(tmp_path):
    """The Button Function entries on the stock tables, with presses through the patched
    appevent_post on a recording mock at its real address."""
    sim = SIM / "fnfunc_em10ii"
    result = run_in_simulator(
        tmp_path,
        "fnfuncsim",
        [
            sim / "test_fnfunc.c",
            _fnfunc_image(tmp_path),
            SIM / "hooks_em10ii" / "sim_start.S",
            sim / "fw.S",
        ],
        # DRAM with its uncached alias; the timer; the mock bodies.
        [EM10II_DRAM, TIMER, region("0x6eb00000,0x10000")],
        mocked=[
            "appevent_post",
            "psw_get",
            "irq_disable_all",
            "irq_mask_restore",
            "irq_lock",
            "irq_unlock",
            "dcache_flush_all",
            "OlyTaskSleep",
        ],
        target=EM10II,
    )
    assert_exit(result, 0, "tests/sim/fnfunc_em10ii/test_fnfunc.c")


# (run address, bytes) of every stock region the settings tab checks, copies or swaps.
UI_REGIONS = [
    (0x60D2E2AC, 0x60D2E4BC - 0x60D2E2AC),  # letter list RIGHT and OK records
    (0x60D2E81C, 0x60),  # config 0x40's RIGHT and OK records
    (0x60D31468, 0x60D31540 - 0x60D31468),  # configs 0x30 .. 0x40
    (0x60D33E9E, 0x60D34020 - 0x60D33E9E),  # tab ids, tab list, row-id lists
    (0x60D36A5C, 14 * 8),  # tab -> config
    (0x60D3C5B4, 0x60D3C8B4 - 0x60D3C5B4),  # tab records, icons, row styles
    (0x60D4F020, 0x60D4F9C4 - 0x60D4F020),  # letter titles, helps, page records
    (0x60B003FC, 0x220 * 12),  # ModeCheck rules
    (0x615F3FBC, 4),  # letter list object pointer (.data1)
    (0x615F4B14, 28),  # option picker handlers (.data1)
]
# The image table words [2040..2043] of the common resource (uncached DRAM, outside EM10II_DRAM).
UI_COMMON_REGIONS = [(0xA2BD8610, 16)]
# .data1 runs at DATA1 and sits at DATA1_FILE in the main code block.
DATA1, DATA1_FILE = 0x615DC540, 0x1AEFE0


def _ui_image_source(workdir: Path) -> Path:
    """sim_image[]: the stock bytes of UI_REGIONS and UI_COMMON_REGIONS at their run addresses."""
    stock = stock_image("em10ii")
    fw = unpack_firmware(stock)
    code = fw.blocks[fw.find_block("main-code-01")].body
    base = TARGETS["em10ii"].load_addresses["main-code-01"]
    common = common_resource(stock)
    chunks = []
    for address, size in UI_REGIONS:
        start = address - DATA1 + DATA1_FILE if address >= DATA1 else address - base
        chunks.append((address, code[start : start + size]))
    for address, size in UI_COMMON_REGIONS:
        start = common.off(address)
        chunks.append((address, common.data[start : start + size]))
    arrays, entries = [], []
    for i, (address, chunk) in enumerate(chunks):
        size = len(chunk)
        arrays.append(
            f"static const uint8_t r{i}[] = {{{', '.join(map(str, chunk))}}};"
        )
        entries.append(f"\t{{0x{address:x}u, {size}u, r{i}}},")
    path = workdir / "image.c"
    path.write_text(
        "#include <stdint.h>\n\n"
        "struct sim_region {\n\tuint32_t addr, len;\n\tconst uint8_t *bytes;\n};\n\n"
        + "\n".join(arrays)
        + "\n\nconst struct sim_region sim_image[] = {\n"
        + "\n".join(entries)
        + f"\n}};\nconst unsigned int sim_image_n = {len(chunks)};\n"
    )
    return path


def test_em10ii_ui_runs_in_the_simulator(tmp_path):
    """E-M10 II settings tab on the stock bytes of its tables, against mocks of the picker factory,
    the picker's stock handler (at its real address) and the card gate's USB and media reads, with
    the real cfg and log libraries."""
    stock_fn = (
        fwapi.load(EM10II.dir / "firmware.toml").data["menu_picker_stock_fn"].address
    )
    ui = SIM / "ui_em10ii"
    result = run_in_simulator(
        tmp_path,
        "uisim_em10ii",
        [
            ui / "test_ui.c",
            _ui_image_source(tmp_path),
            SIM / "hooks_em10ii" / "sim_start.S",
            ui / "fw.S",
        ],
        # DRAM up to the GUI and menu data with its uncached alias, the image table words, the
        # timer, the mock bodies.
        [
            EM10II_DRAM,
            region("0xa2bd8600,0x100"),
            TIMER,
            region("0x6eb00000,0x10000"),
        ],
        mocked=[
            "psw_get",
            "irq_disable_all",
            "irq_mask_restore",
            "irq_lock",
            "irq_unlock",
            "dcache_flush_all",
            "OlyTaskSleep",
            "menu_picker_create",
            "ui_key_get_state",
            "fileif_get_media_status",
            "malloc",
            "free",
        ],
        ldflags=[f"-Wl,--section-start=.fw.picker_stock=0x{stock_fn:x}"],
        target=EM10II,
    )
    assert_exit(result, 0, "tests/sim/ui_em10ii/test_ui.c")


def test_em10ii_shot_runs_in_the_simulator(tmp_path):
    """E-M10 II screenshot rules and pixel work: shot_pix.c built with the E-M10 II body."""
    result = run_in_simulator(
        tmp_path,
        "shotsim_em10ii",
        [SIM / "shot" / "test_shot_em10ii.c", SIM / "hooks_em10ii" / "sim_start.S"],
        # DRAM (payload, stack) with its uncached alias, the mock section.
        [
            ("--memory-alias", "0x60000000,0x1000000,0xa0000000"),
            region("0x6eb00000,0x10000"),
        ],
        target=EM10II,
    )
    assert_exit(result, 0, "tests/sim/shot/test_shot_em10ii.c")


def test_em10ii_shot_run_in_the_simulator(tmp_path):
    """E-M10 II screenshot (shot.c, the body's lend) on a fake LCD display against mocks of the
    image pool, the file server and the kernel."""
    run = SIM / "shot_em10ii"
    result = run_in_simulator(
        tmp_path,
        "shotrun_em10ii",
        [run / "test_shot_run.c", SIM / "hooks_em10ii" / "sim_start.S", run / "fw.S"],
        # DRAM up to the GUI, display and pool data with its uncached alias, PRIM block 0, the
        # live-view and OSD buffers with theirs, the display registers, the timer, the mock bodies.
        [
            ("--memory-alias", "0x60000000,0x2000000,0xa0000000"),
            ("--memory-alias", "0x63000000,0x2000000,0xa3000000"),
            ("--memory-alias", "0x7e000000,0x2000000,0xbe000000"),
            region("0x9c000000,0x2000"),
            TIMER,
            region("0x6eb00000,0x10000"),
        ],
        mocked=[
            "psw_get",
            "irq_disable_all",
            "irq_mask_restore",
            "irq_lock",
            "irq_unlock",
            "dcache_flush_all",
            "OlyTaskSleep",
            "sprintf",
            "ui_key_get_state",
            "fileif_get_media_status",
            "rpc_fopen",
            "rpc_fclose",
            "rpc_fwrite",
            "rpc_fremove",
            "imgbuff_alloc",
            "imgbuff_addr",
            "imgbuff_free",
        ],
        target=EM10II,
        timeout=300,
    )
    assert_exit(result, 0, "tests/sim/shot_em10ii/test_shot_run.c")


SLOTS_TOML = """
[callbacks.cbmix]
entry = "calls"
evidence = "high"
returns = "int"
args = ["d unsigned a", "a unsigned *p", "d unsigned b", "a unsigned *q", "d unsigned c", "a unsigned *r"]
note = "synthetic: a@D0 p@A0 b@D1 q@A1 c@(4,SP) r@(8,SP)"

[callbacks.cbptr]
entry = "calls"
evidence = "high"
returns = "unsigned *"
args = ["a unsigned *base", "d unsigned index"]
note = "synthetic: pointer result in A0"

[callbacks.cbcall]
entry = "call"
saves = ["d2", "a2"]
frame = 12
evidence = "high"
returns = "int"
args = ["d unsigned a", "d unsigned b", "d unsigned c"]
note = "synthetic: CALL-entered with [d2,a2],12, c@(4,SP)"
"""


def test_callbacks_and_slots_run_in_the_simulator(tmp_path):
    """The real slot declarations are used; the stock value of the change-callback slot is a mock
    placed at its real address. Synthetic callbacks add stack arguments, a pointer result and a CALL
    entry."""
    firmware = _firmware_toml(tmp_path, SLOTS_TOML)
    change_cb = fwapi.load(firmware).slots["usrset_change_cb"].expected
    slots = ["appevent_hook1", "usrset_change_cb"]
    result = run_in_simulator(
        tmp_path,
        "slotsim",
        [
            SIM / "slots" / "test_slots.c",
            SIM / "slots" / "fw.S",
            SIM / "hooks" / "sim_start.S",
            SIM / "hooks" / "support.S",
        ],
        # DRAM with the mocks and the payload, the RAM words of the hook-1 and change-callback
        # slots.
        [
            region("0x6e600000,0xa00000"),
            region("0x605fd000,0x1000"),
            region("0x6034c000,0x1000"),
            POWERON,
        ],
        mocked=SUPPORT[:4],
        ldflags=[f"-Wl,--section-start=.fw.change_cb=0x{change_cb:x}"],
        firmware=firmware,
        slots=slots,
        cpu1_unproven=slots,
    )
    assert_exit(result, 0, "tests/sim/slots/test_slots.c")
