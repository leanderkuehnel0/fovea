"""The manager's work without its window: the stock firmware, SD cards, the look catalog and the
look converters (sdk/projects/main/tools/lut_fit.py and lr_fit.py, which need numpy, scipy and
Pillow: the `manager` extra).
"""

import functools
import hashlib
import importlib.util
import json
import lzma
import os
import re
import string
import sys
from dataclasses import dataclass
from pathlib import Path

from .. import sdk
from ..firmware import TARGETS, unpack_firmware
from ..looks import OFF, Look, from_fit, read_bank, write_bank
from ..patching import PATCHES, apply_patches

TARGET = "epl3"
UPDATE_DIR = "DCOLYMP"
UPDATE_NAME = "E0869999.BIN"    # the E-PL3 takes the update from DCOLYMP/E086*.BIN (README.md)
PLUGIN_NAME = "FOVEA.BIN"
MAIN = sdk.SDK / "projects" / "main"
TOOLS = MAIN / "tools"
PLUGIN = MAIN / "build" / TARGET / PLUGIN_NAME
IMAGES = (".jpg", ".jpeg", ".tif", ".tiff", ".png")


class ManagerError(Exception):
    pass


def data_dir() -> Path:
    """Where the manager keeps its settings, the looks it made and the chosen ones:
    $FOVEA_MANAGER_DATA, else the platform's place for app data."""
    if os.environ.get("FOVEA_MANAGER_DATA"):
        return Path(os.environ["FOVEA_MANAGER_DATA"])
    if sys.platform == "darwin":
        base = Path.home() / "Library" / "Application Support"
    elif os.name == "nt":
        base = Path(os.environ.get("APPDATA") or Path.home() / "AppData" / "Roaming")
    else:
        base = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local" / "share")
    return base / "fovea"


class Settings:
    """Remembered paths (data_dir()/settings.json)."""

    def __init__(self, path: Path | None = None):
        self.path = path or data_dir() / "settings.json"
        try:
            self.values = json.loads(self.path.read_text())
        except (OSError, ValueError):
            self.values = {}

    def value(self, key: str) -> str | None:
        v = self.values.get(key)
        return v if isinstance(v, str) else None

    def setValue(self, key: str, value: str) -> None:
        self.values[key] = value
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_text(json.dumps(self.values, indent=1))
        except OSError:
            pass


# ---- the stock firmware ----


@dataclass
class Stock:
    path: Path
    data: bytes

    @functools.cached_property
    def main_code(self) -> bytes:
        """The main code, unpacked: the camera's curves for the converters."""
        fw = unpack_firmware(self.data)
        return fw.blocks[fw.find_block("main-code-01")].body


def load_stock(path: Path) -> Stock:
    """The E-PL3 1.6 stock firmware, checked by its hash."""
    path = Path(path)
    target = TARGETS[TARGET]
    data = path.read_bytes()
    if path.suffix.lower() == ".lzma":
        data = lzma.decompress(data)
    digest = hashlib.sha256(data).hexdigest()
    if digest != target.sha256:
        raise ManagerError(
            f"{path.name} is not the {target.model} body firmware {target.version} "
            f"({target.file}): its sha256 is {digest[:16]}..., fovea needs {target.sha256[:16]}..."
        )
    return Stock(path, data)


def patched_firmware(stock: Stock) -> bytes:
    """The firmware update with the fovea loader in it."""
    return apply_patches(stock.data, [PATCHES[f"{TARGET}/fovea-loader"]])


# ---- SD cards ----


@dataclass(frozen=True)
class Card:
    path: Path
    name: str
    camera: bool
    """It has a DCIM folder."""

    @property
    def label(self) -> str:
        return f"{self.name}  ({self.path})" + ("  · camera card" if self.camera else "")


def _roots() -> list[Path]:
    if sys.platform == "darwin":
        vols = Path("/Volumes")
        return [p for p in vols.iterdir() if not p.name.startswith((".", "com.apple"))
                and p.is_dir() and p.resolve() != Path("/")] if vols.is_dir() else []
    if os.name == "nt":
        import ctypes

        kernel = ctypes.windll.kernel32
        mask = kernel.GetLogicalDrives()
        removable = 2   # DRIVE_REMOVABLE
        return [Path(f"{c}:\\") for i, c in enumerate(string.ascii_uppercase)
                if mask >> i & 1 and kernel.GetDriveTypeW(f"{c}:\\") == removable]
    user = os.environ.get("USER", "")
    out = []
    for base in (Path("/media") / user, Path("/run/media") / user, Path("/media")):
        if base.is_dir():
            out += [p for p in base.iterdir() if p.is_dir() and os.path.ismount(p)]
    return out


def find_cards() -> list[Card]:
    """Mounted removable volumes we may write to, camera cards first."""
    cards = {}
    for root in _roots():
        try:
            if os.access(root, os.W_OK):
                cards[root] = Card(root, root.name or str(root), (root / "DCIM").is_dir())
        except OSError:
            continue
    return sorted(cards.values(), key=lambda c: (not c.camera, c.name.lower()))


def card_at(path: Path) -> Card:
    path = Path(path)
    return Card(path, path.name or str(path), (path / "DCIM").is_dir())


def _write_synced(path: Path, data: bytes) -> None:
    part = path.with_name(path.name + ".part")
    with open(part, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(part, path)


def _updates(root: Path) -> list[Path]:
    d = Path(root) / UPDATE_DIR
    if not d.is_dir():
        return []
    return sorted(p for p in d.iterdir()
                  if p.name.upper().startswith("E086") and p.name.upper().endswith(".BIN"))


def other_updates(root: Path) -> list[Path]:
    """Firmware updates on the card besides ours: the camera needs ours to be the only one."""
    return [p for p in _updates(root) if p.name.upper() != UPDATE_NAME]


def pending_update(root: Path) -> bool:
    return bool(_updates(root))


def write_firmware(root: Path, data: bytes, remove_others: bool = False) -> Path:
    others = other_updates(root)
    if others and not remove_others:
        raise ManagerError("the card has other firmware updates: "
                           + ", ".join(p.name for p in others))
    d = Path(root) / UPDATE_DIR
    d.mkdir(exist_ok=True)
    for p in others:
        p.unlink()
    out = d / UPDATE_NAME
    _write_synced(out, data)
    return out


def remove_updates(root: Path) -> None:
    """Deletes the firmware updates from the card, and DCOLYMP if nothing else is in it."""
    for p in _updates(root):
        p.unlink()
    d = Path(root) / UPDATE_DIR
    if d.is_dir() and not any(d.iterdir()):
        d.rmdir()


def write_plugin(root: Path, image: bytes) -> Path:
    out = Path(root) / PLUGIN_NAME
    _write_synced(out, image)
    return out


# ---- the looks ----


class Catalog:
    """The looks the plugin is built with, and the ones made here (data_dir()/looks)."""

    def __init__(self, image: Path | None = None, store: Path | None = None):
        image = Path(image) if image else PLUGIN
        if not image.is_file():
            raise ManagerError(f"no {PLUGIN_NAME} at {image}: build the main plugin "
                               "(uv run fovea plugin build sdk/projects/main)")
        self.image = image.read_bytes()
        self.bank = read_bank(self.image)
        self.built_in = self.bank.looks
        self.store = Path(store) if store else data_dir() / "looks"

    def user_looks(self) -> list[Look]:
        out = []
        for f in sorted(self.store.glob("*.json")) if self.store.is_dir() else []:
            try:
                look = Look.from_dict(json.loads(f.read_text())["look"])
                look.check(self.bank.knots)
            except (ValueError, KeyError, TypeError):
                continue
            out.append(look)
        return out

    def looks(self) -> list[Look]:
        built = {lk.id for lk in self.built_in}
        return self.built_in + [lk for lk in self.user_looks() if lk.id not in built]

    def is_user(self, ident: str) -> bool:
        return (self.store / f"{ident}.json").is_file() and ident not in {
            lk.id for lk in self.built_in}

    def unique_id(self, label: str) -> str:
        base = re.sub(r"[^A-Za-z0-9]", "", label)[:12] or "Look"
        taken = {lk.id for lk in self.looks()}
        ident, n = base, 2
        while ident in taken:
            ident = f"{base}{n}"
            n += 1
        return ident

    def add(self, look: Look, fit: dict | None = None) -> None:
        look.check(self.bank.knots)
        if look.id in {lk.id for lk in self.looks()}:
            raise ManagerError(f"a look {look.id} exists")
        self.store.mkdir(parents=True, exist_ok=True)
        (self.store / f"{look.id}.json").write_text(
            json.dumps({"look": look.to_dict(), "fit": fit}, indent=1))

    def remove(self, ident: str) -> None:
        if self.is_user(ident):
            (self.store / f"{ident}.json").unlink()

    def build(self, chosen: list[Look]) -> bytes:
        """The plugin image with the chosen looks, Off first."""
        return write_bank(self.image, [OFF] + [lk for lk in chosen if lk.id != OFF.id])

    def selection_file(self) -> Path:
        return self.store.parent / "selection.json"

    def load_selection(self) -> list[str] | None:
        try:
            ids = json.loads(self.selection_file().read_text())
        except (OSError, ValueError):
            return None
        return [i for i in ids if isinstance(i, str)] if isinstance(ids, list) else None

    def save_selection(self, ids: list[str]) -> None:
        self.selection_file().parent.mkdir(parents=True, exist_ok=True)
        self.selection_file().write_text(json.dumps(ids))


# ---- the converters ----


@functools.cache
def _tool(name: str):
    spec = importlib.util.spec_from_file_location(f"fovea_tool_{name}", TOOLS / f"{name}.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def image_files(paths: list[Path]) -> list[Path]:
    """The images among paths, and in the folders among them."""
    out = []
    for p in map(Path, paths):
        if p.is_dir():
            out += sorted(f for f in p.iterdir() if f.suffix.lower() in IMAGES)
        elif p.suffix.lower() in IMAGES:
            out.append(p)
    return out


def match_pairs(camera: list[Path], exported: list[Path]) -> tuple[list[tuple[Path, Path]],
                                                                   list[Path]]:
    """Each camera photo with its Lightroom export (the same name, or the name and a suffix such
    as _t or -Edit), and the photos without one."""
    by_stem = sorted(exported, key=lambda p: len(p.stem))
    pairs, missing = [], []
    for c in camera:
        s = c.stem.lower()
        match = next((e for e in by_stem if e.stem.lower() == s or (
            e.stem.lower().startswith(s) and not e.stem[len(s)].isalnum())), None)
        if match:
            pairs.append((c, match))
        else:
            missing.append(c)
    return pairs, missing


def sample_card():
    """A grey ramp, skin tones and hues at three saturations, as camera JPEG values."""
    import numpy as np

    w = 720
    x = np.linspace(0, 1, w)
    rows = [np.repeat(np.stack([x, x, x], -1)[None], 70, 0)]
    skin = np.array([[0.96, 0.80, 0.69], [0.88, 0.67, 0.53], [0.76, 0.55, 0.42],
                     [0.60, 0.42, 0.31], [0.42, 0.29, 0.21], [0.30, 0.20, 0.15]])
    rows.append(np.repeat(np.repeat(skin, w // len(skin), 0)[None], 60, 0))
    h6 = x * 6
    for sat, val in ((0.25, 0.85), (0.55, 0.75), (0.9, 0.65)):
        c = np.stack([np.clip(np.abs(h6 - 3) - 1, 0, 1), np.clip(2 - np.abs(h6 - 2), 0, 1),
                      np.clip(2 - np.abs(h6 - 4), 0, 1)], -1)
        rows.append(np.repeat((val * (1 - sat + sat * c))[None], 60, 0))
    return np.concatenate(rows)


@dataclass
class Conversion:
    look: Look
    fit: dict
    error: float
    """Mean Oklab difference x100 to the source, on the photos or the near-greys of the grid."""
    untouched: float
    """The same for the camera's own picture."""
    panels: list
    """Three images (H x W x 3, 0..1): the camera's, the source's, the look's."""
    captions: tuple[str, str, str]

    @property
    def verdict(self) -> str:
        if self.error <= 1.5:
            return "close"
        return "fair" if self.error <= 3 else "rough"


def _weighted_error(lr, cam, L, maps, a, b, w):
    import numpy as np

    e = np.linalg.norm(lr.oklab(cam.still(cam.linear(a), L, maps)) - lr.oklab(b), axis=-1) * 100
    e0 = np.linalg.norm(lr.oklab(a) - lr.oklab(b), axis=-1) * 100
    return float((e * w).sum() / w.sum()), float((e0 * w).sum() / w.sum())


def convert_lut(stock: Stock, cube: Path, inp: str, photos: list[Path], ident: str, label: str,
                tag: str, grain: int = 0) -> Conversion:
    lut_fit = _tool("lut_fit")
    lr = lut_fit.lr
    cam = lr.Camera(stock.main_code)
    lut = lut_fit.Cube(cube)
    photos = image_files(photos)
    L, maps, sets, stats = lut_fit.fit_lut(cam, lut, inp, [str(p) for p in photos])
    import numpy as np

    if photos:
        error, untouched = stats["photos"]["mean"], stats["photos"]["untouched_mean"]
    else:
        a, b = sets["grid"]
        error, untouched = _weighted_error(lr, cam, L, maps, a, b, lut_fit.grid_weights(a))
    fit = lr.look_json(ident.lower(), f"fovea manager: {Path(cube).name} ({lut.title}), "
                       f"input {inp}, {len(photos)} photos", L, maps, stats)
    look = from_fit(fit, ident, label, tag, grain=grain, source=f"LUT {Path(cube).name}")
    sample = lr.load(str(photos[0])) if photos else sample_card()
    panels = [sample, lut(lut_fit.INPUTS[inp](sample)), cam.still(cam.linear(sample), L, maps)]
    return Conversion(look, fit, round(error, 2), round(untouched, 2),
                      [np.clip(p, 0, 1) for p in panels], ("camera", "LUT", "fovea look"))


def convert_lightroom(stock: Stock, pairs: list[tuple[Path, Path]], ident: str, label: str,
                      tag: str, grain: int = 0) -> Conversion:
    if not pairs:
        raise ManagerError("no photo has a Lightroom export")
    lr = _tool("lr_fit")
    import numpy as np

    cam = lr.Camera(stock.main_code)
    a, b = lr.sample_pairs([(str(c), str(e)) for c, e in pairs], np.random.default_rng(1))
    L, maps = lr.unpack(lr.fit(cam, [(a, b)], [1.0]))
    stats = lr.summary(cam, L, maps, {"photos": (a, b)})
    fit = lr.look_json(ident.lower(), f"fovea manager: {len(pairs)} Lightroom pairs", L, maps,
                       stats)
    look = from_fit(fit, ident, label, tag, grain=grain,
                    source=f"Lightroom, {len(pairs)} photos")
    cam_img, lr_img = lr.load(str(pairs[0][0])), lr.load(str(pairs[0][1]))
    panels = [cam_img, lr_img, cam.still(cam.linear(cam_img), L, maps)]
    return Conversion(look, fit, stats["photos"]["mean"], stats["photos"]["untouched_mean"],
                      [np.clip(p, 0, 1) for p in panels], ("camera", "Lightroom", "fovea look"))


def guess_input(cube: Path) -> str:
    """cineon when the LUT's comments say it takes Cineon log (Resolve's Film Looks)."""
    try:
        head = Path(cube).read_text(errors="replace")[:2000].lower()
    except OSError:
        return "srgb"
    return "cineon" if "cineon" in head else "srgb"
