"""py/fovea/looks.py: the film look bank of the main plugin's FOVEA.BIN, read from a real build and
written back with other looks."""

import importlib.util
import re
import struct
import subprocess
import sys

import pytest
from conftest import EPL3, needs_toolchain

from fovea import looks, plugin, sdk
from fovea.payload import HEADER_SIZE, check_image

MAIN = sdk.SDK / "projects" / "main"
FILM_LOOKS = MAIN / "tools" / "film_looks.py"


def fit_look(id="Lut", label="My LUT", tag="LUT", lift=40):
    """A look as from_fit makes it from a lut_fit.py fit."""
    k = [round(1023 * i / 16) for i in range(17)]
    fit = {"matrix": [[1.05, -0.03, -0.02], [0.01, 0.98, 0.01], [-0.02, 0.04, 0.98]],
           "knots": {"r": [lift + v * 9 // 10 for v in k], "g": k, "b": [-30] + k[1:], "y": k}}
    return looks.from_fit(fit, id, label, tag)


def test_q12_rows_sum_exactly():
    q = looks.q12([[0.33333, 0.33333, 0.33334], [1.2, -0.1, -0.1], [0.0, 0.0, 1.0]])
    assert [sum(q[3 * r : 3 * r + 3]) for r in range(3)] == [4096] * 3
    assert q[3:] == (4916, -410, -410, 0, 0, 4096)


def test_from_fit_sets_the_fit_camera_model():
    look = fit_look()
    assert look.fitted and look.tones == (0, 0, 0, looks.KEEP) and look.maps[2][0] == -30
    with pytest.raises(looks.LookError, match="knots"):
        looks.from_fit({"matrix": [[1, 0, 0], [0, 1, 0], [0, 0, 1]], "maps": {}}, "A", "A", "A")


@pytest.mark.parametrize("change, message", [
    ({"id": "has space"}, "id"),
    ({"id": "a=b"}, "id"),
    ({"label": "a label far too long"}, "label"),
    ({"tag": "TOOLONG"}, "tag"),
    ({"mat": (4096, 1, 0, 0, 4096, 0, 0, 0, 4096)}, "sum"),
    ({"grain": 4}, "grain"),
    ({"tones": (3, 0, 0, 0)}, "tones"),
    ({"wb": 1999}, "white balance"),
    ({"wb": 14001}, "white balance"),
])
def test_look_check(change, message):
    look = looks.Look(**{**looks.Look("A", "A", "A").to_dict(), **change})
    with pytest.raises(looks.LookError, match=message):
        look.check()


def test_look_white_balance():
    looks.Look("A", "A", "A", wb=3800).check()
    # look files from before the field (the manager's) keep the camera's white balance
    assert looks.Look.from_dict({"id": "A", "label": "A", "tag": "A"}).wb == 0
    assert looks.Look.from_dict(looks.Look("A", "A", "A", wb=2000).to_dict()).wb == 2000


@pytest.fixture(scope="module")
def build(tmp_path_factory):
    out = tmp_path_factory.mktemp("main")
    image = plugin.build(MAIN, out, EPL3).read_bytes()
    nm = subprocess.run([EPL3.tool("nm"), str(out / "plugin.elf")], capture_output=True,
                        text=True, check=True).stdout
    symbols = {name: int(addr, 16) for addr, _, name in (line.split() for line in nm.splitlines()
                                                         if len(line.split()) == 3)}
    return image, symbols


def header_ids():
    text = (MAIN / "main_film_looks.h").read_text()
    return re.findall(r'^\t\t\{ "([^"]+)", "([^"]*)", "([^"]*)",', text, re.MULTILINE)


@needs_toolchain
def test_bank_holds_the_build_looks(build):
    image, symbols = build
    bank = looks.read_bank(image)
    assert bank.address == symbols["_main_film_bank"]
    # the option's descriptor: name, label, group, value, def, min, then max
    assert bank.cfg_max == symbols["_fovea_cfg_main_film_id"] + 24
    assert [(lk.id, lk.label, lk.tag) for lk in bank.looks] == header_ids()
    assert bank.looks[0] == looks.OFF
    assert struct.unpack_from("<i", image, bank.cfg_max - bank.load)[0] == len(bank.looks) - 1
    assert sum(lk.fitted for lk in bank.looks) == 4
    rose = next(lk for lk in bank.looks if lk.id == "RoseMatte")
    assert rose.tones[:3] == (-1, 0, 0) and len(rose.maps[0]) == bank.knots
    cine = next(lk for lk in bank.looks if lk.id == "Cinestill")
    assert (cine.wb, cine.tint, cine.halation) == (3200, (-2, 0), 2)
    assert cine.toning == (-15, 5, 15, 5, -1, -10) and cine.curves == (-35, -5)
    assert all(lk.wb == 0 for lk in bank.looks if lk.id != "Cinestill")


@needs_toolchain
def test_write_bank_round_trip(build):
    image, _ = build
    bank = looks.read_bank(image)
    chosen = [bank.looks[0], bank.looks[5], fit_look(), bank.looks[17], fit_look("Lut2", lift=9),
              looks.Look("Warm", "Warm", "WRM", wb=3200, tint=(1, -1))]
    out = looks.write_bank(image, chosen)
    assert check_image(out) is None and len(out) == len(image)
    again = looks.read_bank(out)
    assert again.looks == chosen
    cfg = bank.cfg_max - bank.load
    assert struct.unpack_from("<i", out, cfg)[0] == len(chosen) - 1
    # nothing else changed: the bank, the option's max and the header's word sum
    changed = [i for i in range(len(image)) if image[i] != out[i]]
    allowed = set(range(bank.offset, bank.offset + bank.size())) | set(range(cfg, cfg + 4))
    allowed |= set(range(0x10, 0x14))
    assert set(changed) <= allowed
    assert looks.write_bank(out, bank.looks) == image


@needs_toolchain
@pytest.mark.parametrize("pick, message", [
    (lambda b: b.looks[1:], "first look must be Off"),
    (lambda b: b.looks[:1] + [fit_look(f"F{i}") for i in range(b.map_cap + 1)], "fitted"),
    (lambda b: b.looks + [b.looks[3]], "twice"),
    (lambda b: b.looks + [looks.Look(f"X{i}", "X", "X") for i in range(b.cap)], "room for"),
])
def test_write_bank_refuses(build, pick, message):
    image, _ = build
    with pytest.raises(looks.LookError, match=message):
        looks.write_bank(image, pick(looks.read_bank(image)))


def test_read_bank_needs_a_bank():
    image = bytearray(HEADER_SIZE + 64)
    with pytest.raises(looks.LookError, match="no single look bank"):
        looks.read_bank(bytes(image))
    image[HEADER_SIZE : HEADER_SIZE + 8] = b"FOVLOOK1"     # 72-byte looks, no white balance
    with pytest.raises(looks.LookError, match="older look bank"):
        looks.read_bank(bytes(image))


def test_look_layout_matches_the_c_struct():
    """main_film_bank.h's struct main_film_look and its magic, as looks.py packs them."""
    text = (MAIN / "main_film_bank.h").read_text()
    size = int(re.search(r"sizeof\(struct main_film_look\) == (\d+)", text).group(1))
    wb_at = int(re.search(r"main_film_look, wb\) == (\d+)", text).group(1))
    assert looks.LOOK.size == size == wb_at + 2 + 18
    assert f'"{looks.MAGIC.decode()}"' in text
    assert re.search(rf"MAIN_FILM_WB_MIN {looks.WB_MIN}\b", text)
    assert re.search(rf"MAIN_FILM_WB_MAX {looks.WB_MAX}\b", text)


def test_generator_makes_the_header(tmp_path):
    """film_looks.py writes main_film_looks.h as it is in the tree."""
    pytest.importorskip("numpy")
    out = tmp_path / "main_film_looks.h"
    subprocess.run([sys.executable, "-I", str(FILM_LOOKS), str(out)], check=True,
                   capture_output=True)
    assert out.read_text() == (MAIN / "main_film_looks.h").read_text()


def test_generator_white_balance_and_toning():
    """Cinestill's fixed white balance and its toning, as records() hands them to the bank;
    every toning keeps greys' brightness (BT.601 luminance about 0)."""
    np = pytest.importorskip("numpy")
    spec = importlib.util.spec_from_file_location("film_looks", FILM_LOOKS)
    fl = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fl)
    recs = {r["id"]: r for r in fl.records()}
    cine = recs["Cinestill"]
    assert (cine["wb"], cine["tint"], cine["halation"]) == (3200, [-2, 0], 2)
    assert cine["toning"] == [-15, 5, 15, 5, -1, -10] and cine["curves"] == [-35, -5]
    assert [i for i, r in recs.items() if r["wb"]] == ["Cinestill"]
    for r in recs.values():
        for part in (r["toning"][:3], r["toning"][3:]):
            assert abs(np.dot(fl.Y601, part)) <= 1
    for r in recs.values():
        looks.Look(r["id"], r["label"], r["tag"], wb=r["wb"]).check()
