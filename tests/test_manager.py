"""py/fovea/manager: the card, firmware and look work of core.py, and the window (offscreen, when
PySide6 is installed: uv run --extra manager pytest tests/test_manager.py)."""

import json
import os
from pathlib import Path

import pytest
from conftest import EPL3, needs_toolchain, stock_image

from fovea import looks, plugin, sdk
from fovea.firmware import TARGETS, unpack_firmware
from fovea.manager import core


@pytest.fixture(autouse=True)
def data(tmp_path, monkeypatch):
    """Keeps the manager's settings and looks out of the home folder."""
    monkeypatch.setenv("FOVEA_MANAGER_DATA", str(tmp_path / "data"))
    return tmp_path / "data"


@pytest.fixture(scope="module")
def image(tmp_path_factory):
    out = tmp_path_factory.mktemp("main")
    return plugin.build(sdk.SDK / "projects" / "main", out, EPL3)


def test_load_stock_checks_the_hash(tmp_path):
    bad = tmp_path / "OLY_E_086_1600_0000_0000.BIN"
    bad.write_bytes(b"not firmware")
    with pytest.raises(core.ManagerError, match="not the E-PL3 body firmware"):
        core.load_stock(bad)


def test_patched_firmware(tmp_path):
    path = tmp_path / "stock.BIN"
    path.write_bytes(stock_image())
    stock = core.load_stock(path)
    out = core.patched_firmware(stock)
    assert len(out) == TARGETS["epl3"].size and out != stock.data
    unpack_firmware(out)    # the block checksums hold
    assert len(stock.main_code) == 14155712


def test_card_files(tmp_path):
    card = tmp_path / "card"
    (card / "DCIM").mkdir(parents=True)
    assert core.card_at(card).camera and not core.pending_update(card)
    (card / "DCOLYMP").mkdir()
    (card / "DCOLYMP" / "E0861234.BIN").write_bytes(b"old")
    (card / "DCOLYMP" / "notes.txt").write_text("keep")
    with pytest.raises(core.ManagerError, match="E0861234.BIN"):
        core.write_firmware(card, b"new")
    out = core.write_firmware(card, b"new", remove_others=True)
    assert out == card / "DCOLYMP" / "E0869999.BIN" and out.read_bytes() == b"new"
    assert not (card / "DCOLYMP" / "E0861234.BIN").exists() and core.pending_update(card)
    core.remove_updates(card)
    assert not core.pending_update(card) and (card / "DCOLYMP" / "notes.txt").exists()
    (card / "DCOLYMP" / "notes.txt").unlink()
    core.write_firmware(card, b"new")
    core.remove_updates(card)
    assert not (card / "DCOLYMP").exists()
    assert core.write_plugin(card, b"plugin").read_bytes() == b"plugin"
    assert not list(card.glob("*.part"))


def test_match_pairs():
    cam = [Path("a/P101.JPG"), Path("a/P102.jpg"), Path("a/P103.jpg"), Path("a/P1.jpg")]
    out = [Path("b/P101_t.jpg"), Path("b/P102-Edit.tif"), Path("b/P1031.jpg"), Path("b/P1.jpg")]
    pairs, missing = core.match_pairs(cam, out)
    assert pairs == [(cam[0], out[0]), (cam[1], out[1]), (cam[3], out[3])]
    assert missing == [cam[2]]


def test_settings(data):
    s = core.Settings()
    s.setValue("card", "/Volumes/X")
    assert core.Settings().value("card") == "/Volumes/X"
    assert json.loads((data / "settings.json").read_text()) == {"card": "/Volumes/X"}


def test_catalog_needs_a_build(tmp_path):
    with pytest.raises(core.ManagerError, match="build the main plugin"):
        core.Catalog(tmp_path / "missing.BIN")


def user_look(ident="MyLut"):
    k = [round(1023 * i / 16) for i in range(17)]
    fit = {"matrix": [[1, 0, 0], [0, 1, 0], [0, 0, 1]], "knots": dict.fromkeys("rgby", k)}
    return looks.from_fit(fit, ident, "My LUT", "MINE", source="LUT my.cube")


@needs_toolchain
def test_catalog(image, data):
    cat = core.Catalog(image)
    assert cat.store == data / "looks" and len(cat.looks()) == len(cat.built_in)
    assert cat.unique_id("Portra 400") == "Portra4002" and cat.unique_id("My LUT") == "MyLUT"
    cat.add(user_look())
    with pytest.raises(core.ManagerError, match="exists"):
        cat.add(user_look())
    assert cat.is_user("MyLut") and not cat.is_user("Portra400")
    assert cat.looks()[-1] == user_look()
    built = looks.read_bank(cat.build([cat.built_in[2], user_look()]))
    assert [lk.id for lk in built.looks] == ["Off", cat.built_in[2].id, "MyLut"]
    cat.save_selection(["Off", "MyLut"])
    assert cat.load_selection() == ["Off", "MyLut"]
    cat.remove("Portra400")     # built-in looks stay
    cat.remove("MyLut")
    assert not cat.is_user("MyLut") and len(cat.looks()) == len(cat.built_in)


def test_convert_lut(tmp_path):
    pytest.importorskip("numpy")
    pytest.importorskip("scipy")
    pytest.importorskip("PIL")
    path = tmp_path / "stock.BIN"
    path.write_bytes(stock_image())
    stock = core.load_stock(path)
    cube = tmp_path / "warm.cube"
    n = 9
    s = n - 1
    rows = [f"{min(1, r / s * 1.06):.5f} {g / s:.5f} {b / s * 0.9:.5f}" for b in range(n)
            for g in range(n) for r in range(n)]
    cube.write_text(f"# Input: Cineon Log\nLUT_3D_SIZE {n}\n" + "\n".join(rows) + "\n")
    assert core.guess_input(cube) == "cineon"
    r = core.convert_lut(stock, cube, "srgb", [], "Warm", "Warm", "WARM", grain=2)
    assert r.look.id == "Warm" and r.look.grain == 2 and r.look.fitted
    assert r.error < r.untouched and len(r.panels) == 3


@needs_toolchain
def test_window(image, data, monkeypatch):
    pytest.importorskip("PySide6")
    monkeypatch.setenv("QT_QPA_PLATFORM", "offscreen")
    monkeypatch.setattr(core, "PLUGIN", image)
    from fovea.manager import app as manager_app

    qa = manager_app.QApplication.instance() or manager_app.QApplication([])
    win = manager_app.Window()
    assert win.state.catalog and not win.looks.problem()
    chosen = win.looks.chosen()
    assert chosen[0] == looks.OFF and len(chosen) == len(win.state.catalog.built_in)
    win.looks.tree.topLevelItem(1).setCheckState(0, manager_app.Qt.CheckState.Unchecked)
    assert len(win.looks.chosen()) == len(chosen) - 1
    assert json.loads((data / "selection.json").read_text())[0] == "Off"
    win.close()
    qa.processEvents()
    assert os.environ["FOVEA_MANAGER_DATA"] == str(data)
