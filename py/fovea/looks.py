"""The film look bank of the main plugin's FOVEA.BIN (sdk/projects/main/main_film_bank.h): read the
looks a built image carries, and write others into it without the toolchain.

The bank is found by its magic. Little-endian; addresses are run addresses (load + file offset):

```
0x00 char[8]       magic "FOVLOOK2" (FOVLOOK1: before the looks' white balance, 72-byte looks)
0x08 u16           n: looks in use, 1..cap; look 0 is Off
0x0A u16           cap
0x0C u16           map_cap
0x0E u16           knots
0x10 u16           look_size: 74
0x12 u16           reserved
0x14 u32           cfg_max: address of the "Film look" option's max (s32), n - 1
0x18 u32[cap]      ids: address of each look's id
     u32[cap]      labels: address of each look's label
     look[cap]     LOOK, 74 bytes each
     s16[map_cap][4][knots]  fitted maps: R, G, B, brightness knots, 10-bit at x = 64 k
```

Writing replaces the looks, n, the pointers and the option's max, and fixes the header's word sum
(payload.py). The settings file stores a look by its id, so ids never change meaning.
"""

import json
import re
import struct
from dataclasses import asdict, dataclass, field
from pathlib import Path

from .payload import HEADER_SIZE, check_image, parse_header, word_sum

MAGIC = b"FOVLOOK2"
OLD_MAGICS = (b"FOVLOOK1",)
_HEAD = struct.Struct("<8s6HI")
# id, label, tag, tint[2], grain, grain size, halation, cce, tones[4], curves[2], toning[6],
# map, wb, mat[9]
LOOK = struct.Struct("<15s15s5s2b4B4b2b6bbH9h")
ID_MAX, LABEL_MAX, TAG_MAX = 14, 14, 4
WB_MIN, WB_MAX = 2000, 14000    # a fixed white balance, K (the camera's custom WB range)
ONE = 4096
KEEP = 0x7F                 # a tone field the look leaves to the camera; a curve it has none of
GRAIN_SIZE_OPTION = 0xFF    # the "Grain size" option's size
IDENTITY = (ONE, 0, 0, 0, ONE, 0, 0, 0, ONE)
# the fit's camera model (lr_fit.py) assumes contrast and saturation 0: a fitted look sets them
FITTED_TONES = (0, 0, 0, KEEP)


class LookError(ValueError):
    pass


@dataclass
class Look:
    """One look as the bank stores it (main_film_bank.h struct main_film_look)."""

    id: str
    """The settings file's name for it: letters, digits, '_', '-', '.', at most 14."""
    label: str
    """The menu's, ASCII, at most 14."""
    tag: str
    """The HUD's, ASCII, at most 4."""
    mat: tuple[int, ...] = IDENTITY
    """Q12 matrix on the camera's linear RGB, row major, rows summing to 4096."""
    tint: tuple[int, int] = (0, 0)
    grain: int = 0
    grain_size: int = GRAIN_SIZE_OPTION
    halation: int = 0
    cce: int = 0
    tones: tuple[int, ...] = (KEEP, KEEP, KEEP, KEEP)
    """Sharpness, contrast, saturation, noise filter; KEEP leaves the camera's."""
    curves: tuple[int, int] = (KEEP, KEEP)
    """Highlight and shadow in tenths of a Fuji step; KEEP for none."""
    toning: tuple[int, ...] = (0,) * 6
    maps: list[list[int]] | None = None
    """Fitted looks: R, G, B and brightness knots."""
    wb: int = 0
    """Fixed white balance in K (WB_MIN..WB_MAX) in place of the camera's; 0 keeps the camera's."""
    source: str = field(default="", compare=False)
    """Where it came from (not in the bank)."""

    @property
    def fitted(self) -> bool:
        return self.maps is not None

    def check(self, knots: int = 17) -> None:
        def ascii_ok(s: str) -> bool:
            return all(32 <= ord(c) < 127 for c in s)

        if not re.fullmatch(rf"[A-Za-z0-9_.-]{{1,{ID_MAX}}}", self.id):
            raise LookError(f"id {self.id!r}: 1..{ID_MAX} letters, digits, '_', '-' or '.'")
        if not 1 <= len(self.label) <= LABEL_MAX or not ascii_ok(self.label):
            raise LookError(
                f"{self.id}: label {self.label!r} is not 1..{LABEL_MAX} ASCII characters")
        if len(self.tag) > TAG_MAX or not ascii_ok(self.tag):
            raise LookError(f"{self.id}: tag {self.tag!r} is not 0..{TAG_MAX} ASCII characters")
        if len(self.mat) != 9 or any(not -0x8000 <= v < 0x8000 for v in self.mat):
            raise LookError(f"{self.id}: matrix needs 9 Q12 values")
        if any(sum(self.mat[3 * r : 3 * r + 3]) != ONE for r in range(3)):
            raise LookError(f"{self.id}: matrix rows must sum to {ONE}")
        if len(self.tint) != 2 or any(not -20 <= v <= 20 for v in self.tint):
            raise LookError(f"{self.id}: tint must be 2 steps in -20..20")
        if self.grain not in range(4) or self.halation not in range(4) or self.cce not in range(3):
            raise LookError(f"{self.id}: grain, halation 0..3, Color Chrome 0..2")
        if self.grain_size not in (0, 1, GRAIN_SIZE_OPTION):
            raise LookError(f"{self.id}: grain size 0, 1 or {GRAIN_SIZE_OPTION}")
        if len(self.tones) != 4 or any(v != KEEP and not -2 <= v <= 2 for v in self.tones):
            raise LookError(f"{self.id}: tones are 4 values in -2..2 or {KEEP}")
        if len(self.curves) != 2 or any(v != KEEP and not -40 <= v <= 40 for v in self.curves):
            raise LookError(f"{self.id}: curves are 2 values in -40..40 or {KEEP}")
        if len(self.toning) != 6 or any(not -100 <= v <= 100 for v in self.toning):
            raise LookError(f"{self.id}: toning is 6 per mille values in -100..100")
        if self.wb != 0 and not WB_MIN <= self.wb <= WB_MAX:
            raise LookError(f"{self.id}: white balance 0 (the camera's) or {WB_MIN}..{WB_MAX} K")
        if self.maps is not None and (
            len(self.maps) != 4
            or any(len(m) != knots or any(not -0x8000 <= v < 0x8000 for v in m) for m in self.maps)
        ):
            raise LookError(f"{self.id}: maps are 4 channels of {knots} knots")

    def to_dict(self) -> dict:
        return {k: list(v) if isinstance(v, tuple) else v for k, v in asdict(self).items()}

    @classmethod
    def from_dict(cls, d: dict) -> "Look":
        known = {f: d[f] for f in cls.__dataclass_fields__ if f in d}
        for f in ("mat", "tint", "tones", "curves", "toning"):
            if f in known:
                known[f] = tuple(known[f])
        return cls(**known)


OFF = Look("Off", "Off", "")


def q12(matrix: list[list[float]]) -> tuple[int, ...]:
    """A float matrix as Q12 with each row summing to exactly 4096: the rounding goes into the
    row's largest entry (film_looks.py's q12)."""
    out = []
    for row in matrix:
        q = [round(v * ONE) for v in row]
        big = max(range(3), key=lambda i: abs(q[i]))
        q[big] += ONE - sum(q)
        out += q
    return tuple(out)


def from_fit(fit: dict, id: str, label: str, tag: str, grain: int = 0, sharpness: int = 0,
             source: str = "") -> Look:
    """A look fitted by tools/lr_fit.py or lut_fit.py (its JSON) as a bank look. Fits from before
    the tools wrote their knots go through film_looks.py instead."""
    if "knots" not in fit:
        raise LookError("the fit has no knots: refit it with the current lr_fit.py or lut_fit.py")
    tones = (sharpness, *FITTED_TONES[1:])
    look = Look(id, label, tag, mat=q12(fit["matrix"]), grain=grain, tones=tones,
                maps=[list(fit["knots"][c]) for c in "rgby"],
                source=source or fit.get("source", ""))
    look.check(len(look.maps[0]))
    return look


def load_look(path: Path) -> Look:
    """A look file (Look.to_dict) or a fit (lr_fit.py, lut_fit.py) with its suggested names."""
    d = json.loads(Path(path).read_text())
    if "matrix" in d:
        s = d.get("look") or {}
        name = d.get("name", Path(path).stem)
        return from_fit(d, s.get("id", name), s.get("label", name[:LABEL_MAX]),
                        s.get("tag", name[:TAG_MAX].upper()), source=str(path))
    return Look.from_dict(d)


@dataclass
class Bank:
    offset: int
    """File offset of the bank in the image."""
    load: int
    cap: int
    map_cap: int
    knots: int
    cfg_max: int
    """Address of the "Film look" option's max."""
    looks: list[Look]

    @property
    def address(self) -> int:
        return self.load + self.offset

    def size(self) -> int:
        return _HEAD.size + 8 * self.cap + LOOK.size * self.cap + 8 * self.map_cap * self.knots


def _cstr(b: bytes) -> str:
    return b.split(b"\0", 1)[0].decode("ascii", errors="replace")


def read_bank(image: bytes) -> Bank:
    """The look bank of a built FOVEA.BIN."""
    offset = image.find(MAGIC)
    if offset < 0 and any(image.find(m) >= 0 for m in OLD_MAGICS):
        raise LookError("the image has an older look bank: rebuild the main plugin with this fovea")
    if offset < 0 or image.find(MAGIC, offset + 1) >= 0:
        raise LookError("no single look bank in the image (a main plugin built before 2026-12-12?)")
    if offset % 4:
        raise LookError(f"look bank at unaligned offset 0x{offset:x}")
    _, n, cap, map_cap, knots, look_size, _, cfg_max = _HEAD.unpack_from(image, offset)
    if look_size != LOOK.size:
        raise LookError(f"look size {look_size}, this fovea knows {LOOK.size}")
    if not 1 <= n <= cap:
        raise LookError(f"bank holds {n} looks of {cap}")
    load = parse_header(image).load
    bank = Bank(offset, load, cap, map_cap, knots, cfg_max, [])
    looks_at = offset + _HEAD.size + 8 * cap
    maps_at = looks_at + LOOK.size * cap
    for i in range(n):
        f = LOOK.unpack_from(image, looks_at + LOOK.size * i)
        idx, wb = f[21], f[22]
        maps = None
        if 0 <= idx < map_cap:
            base = maps_at + idx * 8 * knots
            maps = [list(struct.unpack_from(f"<{knots}h", image, base + 2 * knots * c))
                    for c in range(4)]
        bank.looks.append(Look(
            _cstr(f[0]), _cstr(f[1]), _cstr(f[2]), mat=tuple(f[23:32]), tint=tuple(f[3:5]),
            grain=f[5], grain_size=f[6], halation=f[7], cce=f[8], tones=tuple(f[9:13]),
            curves=tuple(f[13:15]), toning=tuple(f[15:21]), maps=maps, wb=wb, source="built in"))
    return bank


def check_looks(looks: list[Look], cap: int, map_cap: int, knots: int) -> None:
    """Why a bank cannot hold looks (LookError), in the plugin's terms."""
    if not looks or looks[0].id != "Off" or looks[0].mat != IDENTITY or looks[0].fitted:
        raise LookError("the first look must be Off")
    if len(looks) > cap:
        raise LookError(f"{len(looks)} looks, the plugin has room for {cap}")
    fitted = sum(look.fitted for look in looks)
    if fitted > map_cap:
        raise LookError(
            f"{fitted} fitted looks (Lightroom or LUT), the plugin has room for {map_cap}")
    seen = set()
    for look in looks:
        look.check(knots)
        if look.id in seen:
            raise LookError(f"look id {look.id} twice")
        seen.add(look.id)


def write_bank(image: bytes, looks: list[Look]) -> bytes:
    """image with looks in its bank (Off first), the option's max and the word sum to match."""
    bank = read_bank(image)
    check_looks(looks, bank.cap, bank.map_cap, bank.knots)
    out = bytearray(image)
    header = parse_header(image)
    size = header.size

    def at(address: int, length: int) -> int:
        o = address - bank.load
        if not HEADER_SIZE <= o <= size - length:
            raise LookError(f"address 0x{address:08x} is outside the image")
        return o

    cfg = at(bank.cfg_max, 4)
    old_max = struct.unpack_from("<i", image, cfg)[0]
    if old_max != len(bank.looks) - 1:
        raise LookError(f"the option's max is {old_max}, the bank holds {len(bank.looks)} looks")
    looks_addr = bank.address + _HEAD.size + 8 * bank.cap
    blob = bytearray(_HEAD.pack(MAGIC, len(looks), bank.cap, bank.map_cap, bank.knots, LOOK.size,
                                0, bank.cfg_max))
    blob += struct.pack(f"<{bank.cap}I", *(looks_addr + LOOK.size * i for i in range(bank.cap)))
    blob += struct.pack(f"<{bank.cap}I",
                        *(looks_addr + LOOK.size * i + ID_MAX + 1 for i in range(bank.cap)))
    maps = []
    for look in looks:
        idx = -1
        if look.fitted:
            idx = len(maps)
            maps.append(look.maps)
        blob += LOOK.pack(look.id.encode(), look.label.encode(), look.tag.encode(), *look.tint,
                          look.grain, look.grain_size, look.halation, look.cce, *look.tones,
                          *look.curves, *look.toning, idx, look.wb, *look.mat)
    blob += bytes(LOOK.size) * (bank.cap - len(looks))
    for m in maps:
        for ch in m:
            blob += struct.pack(f"<{bank.knots}h", *ch)
    blob += bytes(8 * bank.knots) * (bank.map_cap - len(maps))
    assert len(blob) == bank.size()
    out[bank.offset : bank.offset + len(blob)] = blob
    struct.pack_into("<i", out, cfg, len(looks) - 1)
    struct.pack_into("<I", out, 0x10, word_sum(bytes(out[HEADER_SIZE:size])))
    why = check_image(bytes(out))
    if why:
        raise LookError(f"the written image is not loadable: {why}")
    return bytes(out)
