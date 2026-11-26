"""Host instructions the gbemu core spends per emulated frame, from the simulator's instruction
trace of bench.c (uv run python tests/sim/gbemu/bench.py). Prints, per workload, the instructions
per frame and the functions they went to, mode 0 (setup) subtracted."""

import bisect
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from conftest import EPL3, POWERON, SIM, region, run_in_simulator  # noqa: E402

from fenykl import sdk  # noqa: E402

GBEMU = sdk.SDK / "projects" / "gbemu"
FRAMES = 4  # BENCH_FRAMES in bench.c
MEMORY = [region("0x6e600000,0xe00000"), POWERON]
MODES = {
    1: "CPU never halts, not drawn",
    7: "polls a flag for VBlank, 1000 instructions of work, not drawn",
    8: "the same without the waiting-loop shortcut",
    2: "CPU halted, not drawn",
    3: "CPU halted, every row drawn (background, window, 40 sprites)",
    6: "CPU halted, drawn, nothing changed",
    4: "scaler, every row",
    5: "scaler, nothing changed",
}


def profile(mode: int) -> Counter:
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        run_in_simulator(
            work,
            "bench",
            [SIM / "gbemu" / "bench.c", *sorted(GBEMU.glob("gb_*.c")), SIM / "hooks" / "sim_start.S"],
            MEMORY,
            ldflags=[f"-Wl,--defsym=_bench_mode={0x100 + mode}"],
        )
        elf = work / "bench.elf"
        nm = subprocess.run([EPL3.tool("nm"), "-n", str(elf)], check=True, capture_output=True, text=True)
        symbols = [
            (int(a, 16), n) for a, t, n in (line.split() for line in nm.stdout.splitlines() if len(line.split()) == 3) if t in "tT" and not n.startswith(".L")
        ]
        starts = [a for a, _ in symbols]
        run = subprocess.Popen(
            [EPL3.tool("run"), "--trace-insn=on", *(x for r in MEMORY for x in r), str(elf)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            text=True,
        )
        counts: Counter = Counter()
        for line in run.stderr:
            if line.startswith("insn:"):
                counts[int(line.split()[2], 16)] += 1
        run.wait()
    by_function: Counter = Counter()
    for pc, n in counts.items():
        by_function[symbols[bisect.bisect_right(starts, pc) - 1][1]] += n
    return by_function


def main() -> None:
    base = profile(0)
    for mode, title in MODES.items():
        delta = profile(mode)
        delta.subtract(base)
        total = sum(delta.values())
        print(f"{title}: {total // FRAMES} instructions per frame")
        for name, n in delta.most_common(8):
            if n > 0:
                print(f"    {n // FRAMES:>9}  {name}")


if __name__ == "__main__":
    main()
