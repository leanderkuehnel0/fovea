"""sdk/projects/main/tools/lut_fit.py: the .cube reader and a fit that recovers a look from its
own LUT. Needs numpy, scipy and Pillow, which the project does not depend on:
    uv run --with numpy --with scipy --with pillow pytest tests/test_lut_fit.py
"""
import importlib.util
import json
import sys
from pathlib import Path

import pytest

np = pytest.importorskip("numpy")
pytest.importorskip("scipy")
pytest.importorskip("PIL")

TOOLS = Path(__file__).resolve().parents[1] / "sdk/projects/main/tools"


def _load():
    spec = importlib.util.spec_from_file_location("lut_fit", TOOLS / "lut_fit.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


lut_fit = _load()
lr = lut_fit.lr


def write_cube(path, f, n, header="", lut1=None):
    """A 3D .cube of f on an n^3 grid, red fastest; lut1 (rows) goes first as Resolve's shaper."""
    g = np.linspace(0, 1, n)
    b, gg, r = np.meshgrid(g, g, g, indexing="ij")
    rows = f(np.stack([r, gg, b], -1).reshape(-1, 3))
    lines = [header] if header else []
    if lut1 is not None:
        lines.append(f"LUT_1D_SIZE {len(lut1)}")
    lines.append(f"LUT_3D_SIZE {n}")
    lines += [" ".join(f"{v:.6f}" for v in row) for row in (lut1 if lut1 is not None else [])]
    lines += [" ".join(f"{v:.6f}" for v in row) for row in rows]
    path.write_text("\n".join(lines) + "\n")
    return path


def affine(x):
    """A colour transform trilinear interpolation reproduces exactly."""
    m = np.array([[0.7, 0.2, 0.1], [0.1, 0.6, 0.3], [0.05, 0.15, 0.8]])
    return x @ m.T * 0.9 + 0.05


def test_cube_3d_order_and_interpolation(tmp_path):
    header = '# a comment\nTITLE "Affine #1"\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1'
    cube = lut_fit.Cube(write_cube(tmp_path / "a.cube", affine, 5, header))
    assert cube.title == "Affine #1" and cube.size == "5^3"
    x = np.random.default_rng(0).random((200, 3))
    assert np.allclose(cube(x), affine(x), atol=1e-5)


def test_cube_domain(tmp_path):
    path = write_cube(tmp_path / "d.cube", affine, 3, "DOMAIN_MIN 0 0 0\nDOMAIN_MAX 2 2 2")
    x = np.random.default_rng(1).random((50, 3))
    assert np.allclose(lut_fit.Cube(path)(2 * x), affine(x), atol=1e-5)


def test_cube_1d_and_shaper(tmp_path):
    k = np.linspace(0, 1, 9)
    sq = np.stack([k ** 2] * 3, -1)
    one = tmp_path / "one.cube"
    one.write_text("LUT_1D_SIZE 9\n" + "\n".join(" ".join(map(str, r)) for r in sq) + "\n")
    x = np.array([[0.5, 0.25, 1.0]])
    assert np.allclose(lut_fit.Cube(one)(x), [[0.25, 0.0625, 1.0]], atol=0.01)
    both = lut_fit.Cube(write_cube(tmp_path / "both.cube", lambda d: d[:, ::-1], 2, lut1=sq))
    assert both.size == "9 1D + 2^3"
    assert np.allclose(both(x), [[1.0, 0.0625, 0.25]], atol=0.01)


@pytest.mark.parametrize("text, message", [
    ("LUT_3D_SIZE 2\n0 0 0\n", "rows"),
    ("LUT_3D_SIZE 2\nLUT_IN_VIDEO_RANGE\n", "video-range"),
    ("LUT_3D_SIZE 2\n0 0\n", "3 values"),
    ("FOO 1\n", "unknown keyword"),
    ("0 0 0\n", "no LUT_1D_SIZE"),
])
def test_cube_errors(tmp_path, text, message):
    (tmp_path / "bad.cube").write_text(text)
    with pytest.raises(lut_fit.CubeError, match=message):
        lut_fit.Cube(tmp_path / "bad.cube")


def test_cineon_anchors():
    code = lut_fit.cineon(np.array([0.0, 1.0])) * 1023
    assert np.allclose(code, [95, 685], atol=0.01)


def fake_firmware(path):
    """A main code image with made-up R, G, B and brightness curves at the firmware's addresses."""
    i = np.arange(256) / 255
    blob = bytearray(lr.Y_CURVE - lr.FW_BASE + 512)
    for addr, curve in ((lr.RGB_CURVE, i ** (1 / 2.2)), (lr.Y_CURVE, i)):
        o = addr - lr.FW_BASE
        blob[o:o + 512] = np.round(curve * 1023).astype("<u2").tobytes()
    path.write_bytes(bytes(blob))
    return path


def test_fit_recovers_a_look(tmp_path, monkeypatch):
    fw = fake_firmware(tmp_path / "main.bin")
    cam = lr.Camera(fw)
    L = np.array([[1.08, -0.05, -0.03], [0.02, 0.95, 0.03], [-0.04, 0.06, 0.98]])
    maps = {"r": 0.05 + 0.92 * lr.KN, "g": lr.KN ** 1.1, "b": 0.08 + 0.85 * lr.KN, "y": lr.KN}
    lut = write_cube(tmp_path / "look.cube", lambda d: cam.still(cam.linear(d), L, maps), 33)
    out = tmp_path / "look.json"
    monkeypatch.setattr(sys, "argv", ["lut_fit.py", str(fw), str(lut), "test_look", "-o", str(out)])
    lut_fit.main()
    d = json.loads(out.read_text())
    assert d["fit"]["grid"]["mean"] < 0.5 < d["fit"]["grid"]["untouched_mean"]
    assert np.allclose(np.sum(d["matrix"], 1), 1.0, atol=1e-4)
    for c in "rgby":    # what film_looks.py accepts
        m = d["maps"][c]
        assert len(m) == 65 and all(0 <= v <= 1023 for v in m) and m == sorted(m)


def test_suggestion():
    line = lut_fit.suggestion("kodak_5205")
    assert '("Kodak5205", "Kodak 5205", "K520", "map:kodak_5205"' in line
