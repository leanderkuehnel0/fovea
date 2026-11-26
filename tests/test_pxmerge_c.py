"""The C pixel-shift merger (sdk/projects/iswatch/tools/pxmerge.c), built with the host compiler.

Its --selftest makes frames from a synthetic image at known offsets (plans pixel4 and grid5), runs
the registration and the merge in memory and checks every shift (within 0.05 px) and the merge (RMS
against the ideal 2x image below 0.75 of the bicubic's), drizzles grid5 at 3x and 4x (RMS at the 2x
positions below 0.6 of the bicubic's), registers a band-limited image shifted by a non-grid
(5.63, -6.47) px (within 0.02 px: the 0.01 px refinement step) and round-trips the streaming PNG and
PPM writers through stb_image."""
import shutil
import subprocess
from pathlib import Path

import pytest

SOURCE = Path(__file__).resolve().parent.parent / "sdk" / "projects" / "iswatch" / "tools" / "pxmerge.c"
CFLAGS = ["-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]


@pytest.fixture(scope="module")
def pxmerge(tmp_path_factory) -> Path:
    cc = shutil.which("cc")
    if not cc:
        pytest.skip("no host C compiler (cc)")
    exe = tmp_path_factory.mktemp("pxmerge") / "pxmerge"
    r = subprocess.run([cc, *CFLAGS, "-o", str(exe), str(SOURCE), "-lm", "-lpthread", "-lz"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return exe


def test_selftest_passes(pxmerge: Path):
    r = subprocess.run([str(pxmerge), "--selftest"], capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stdout + r.stderr
    for line in ("selftest pixel4: 4 frames", "selftest grid5: 16 frames", "selftest grid5 at 3x",
                 "selftest grid5 at 4x", "selftest sub-pixel:", "selftest row writers:"):
        assert line in r.stdout
    assert r.stdout.rstrip().endswith("selftest passed")


def test_refuses_a_shot_count_without_a_plan(pxmerge: Path, tmp_path: Path):
    r = subprocess.run([str(pxmerge), "a.jpg", "b.jpg", "c.jpg"], capture_output=True, text=True,
                       cwd=tmp_path, timeout=30)
    assert r.returncode == 2
    assert "3 shots: no plan of that size ([4, 8, 16])" in r.stderr


@pytest.mark.parametrize(("args", "message"), [
    (["--plan", "grid3"], "4 shots but plan grid3 has 16"),
    (["--plan", "grid9"], "--plan grid9: no such plan"),
    (["--steps", "0,0 1,0"], "4 shots but 2 offsets"),
    (["--scale", "5"], "--scale 5: 2 .. 4"),
    (["--pixfrac", "0"], "--pixfrac 0: above 0, at most 1"),
])
def test_refuses_a_plan_that_does_not_fit(pxmerge: Path, tmp_path: Path, args, message):
    r = subprocess.run([str(pxmerge), *args, "a.jpg", "b.jpg", "c.jpg", "d.jpg"], capture_output=True,
                       text=True, cwd=tmp_path, timeout=30)
    assert r.returncode == 2
    assert message in r.stderr
