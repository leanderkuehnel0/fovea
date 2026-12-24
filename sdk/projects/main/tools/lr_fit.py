"""Fit a film look to a Lightroom preset from before/after pairs: writes tools/looks/<name>.json,
which film_looks.py turns into a look (matrix and still curves).

The pairs are camera JPEGs (E-PL3, picture mode Natural, all 0) and the same files exported from
Lightroom Classic with the preset applied (vignette off: it is not a colour transform). A colour
chart (chart.tif and chart_patches.npy: y, x, r, g, b per 40-pixel patch) adds saturated colours.

The model of a still (sdk/docs/imgparam.md):
  linear RGB after the camera's matrix -> the look's matrix L (rows sum to 1)
  -> the camera's R, G, B curve G (firmware table 0x6E9409B8) -> the look's maps A_r, A_g, A_b
  -> YCbCr (BT.601) -> the camera's brightness curve (0x6E94A0EC: contrast 0, gradation Normal,
     the look sets contrast 0) -> the look's map A_y
  -> the camera's chroma gains: Cb x1.12, Cr x1.49 for small chroma, fading to x1 for large (fitted
     to the RGB test photos P1016450..54 of 2026-11-18: the white paper's channels moved 1.5x as
     far as the inverted channel alone explains)
  -> JPEG.
A camera JPEG is run backwards through the same chain to get its linear RGB. The fit minimises the
Oklab difference (x100) to Lightroom's output, with smooth, rising maps, and keeps the look matrix
composed with the camera's (film_looks.py's CAM) within COEF_MAX: the range other looks already
run on the camera; larger coefficients are untested.

Run from the repository root (the firmware's main code, unpacked, for the camera's curves):
    uv run --no-project --with numpy --with scipy --with pillow python -I \
        sdk/projects/main/tools/lr_fit.py FW_MAIN_CODE PAIRS_DIR NAME [CHART_WEIGHT]
PAIRS_DIR holds in/<name>.tif (camera) and out/novig/<name>_t.jpg (Lightroom). CHART_WEIGHT (0.7 by
default) weighs the chart against the photos: lower when the preset's local, image-adaptive tools
(Dehaze, Highlights/Shadows) make the chart pull the photos' brightness off.
"""
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy.optimize import least_squares

FW_BASE = 0x6E601420            # runtime address of main-code-01's first byte
RGB_CURVE = 0x6E9409B8          # the stills' R, G and B curve (all three channels)
Y_CURVE = 0x6E94A0EC            # brightness curve #2: contrast 0, gradation Normal
CHROMA_GAIN = (1.12, 1.49)      # Cb, Cr, for small chroma
CHROMA_KNEE = 0.12              # chroma (0..1 units) where the extra gain is half gone
NK = 17                         # knots of a fitted map, 0..1 of the full scale
MAP_N = 65                      # entries of a map in the plugin: x = 16 i (10-bit)
CAM = np.array([0xB5, -0x1C, -0x19, -0x1C, 0xC0, -0x24, 0x01, -0x44, 0xC3]).reshape(3, 3)  # Q7
COEF_MAX = 0xFE                 # |L x CAM| bound, Q7 (film_looks.py's worst before fitted looks)
Y601 = np.array([0.299, 0.587, 0.114])
KN = np.linspace(0, 1, NK)
LOOKS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "looks")


class Camera:
    def __init__(self, fw):
        """fw: the firmware's main code, unpacked: a file or its bytes."""
        if isinstance(fw, (bytes, bytearray)):
            blob = bytes(fw)
        else:
            with open(fw, "rb") as f:
                blob = f.read()

        def table(a):
            o = a - FW_BASE
            return np.frombuffer(blob[o:o + 512], "<u2").astype(float) / 1023.0
        self.g, self.y = table(RGB_CURVE), table(Y_CURVE)
        self.idx = np.arange(256, dtype=float)
        self.cs = np.linspace(-0.7, 0.7, 2801)

    def G(self, x):
        return np.interp(np.clip(x, 0, 255), self.idx, self.g)

    def Ginv(self, d):
        return np.interp(d, np.maximum.accumulate(self.g + self.idx * 1e-9), self.idx)

    def Y(self, v):
        return np.interp(np.clip(v, 0, 1) * 255, self.idx, self.y)

    def Yinv(self, v):
        return np.interp(v, np.maximum.accumulate(self.y + self.idx * 1e-9), self.idx) / 255

    @staticmethod
    def knee(c, g):
        return c * (1 + (g - 1) / (1 + (c / CHROMA_KNEE) ** 2))

    def knee_inv(self, c, g):
        return np.interp(c, self.knee(self.cs, g), self.cs)

    @staticmethod
    def ycc(d):
        y = d @ Y601
        return y, (d[..., 2] - y) / 1.772, (d[..., 0] - y) / 1.402

    @staticmethod
    def rgb(y, cb, cr):
        r, b = y + 1.402 * cr, y + 1.772 * cb
        return np.stack([r, (y - 0.299 * r - 0.114 * b) / 0.587, b], -1)

    def linear(self, d0):
        """a camera JPEG's pixels (0..1) -> the linear input of the R, G, B curve"""
        y, cb, cr = self.ycc(d0)
        d = self.rgb(self.Yinv(y), self.knee_inv(cb, CHROMA_GAIN[0]), self.knee_inv(cr, CHROMA_GAIN[1]))
        return self.Ginv(np.clip(d, 0, 1))

    def still(self, lin, L, maps):
        """the JPEG a still gets with look matrix L and maps {r, g, b, y: NK knots}"""
        d = self.G(lin @ L.T)
        d = np.stack([np.interp(d[..., i], KN, maps[c]) for i, c in enumerate("rgb")], -1)
        y, cb, cr = self.ycc(np.clip(d, 0, 1))
        y = np.interp(self.Y(y), KN, maps["y"])
        return np.clip(self.rgb(y, self.knee(cb, CHROMA_GAIN[0]), self.knee(cr, CHROMA_GAIN[1])), 0, 1)


def oklab(d):
    lin = np.where(d <= 0.04045, d / 12.92, ((np.clip(d, 0, None) + 0.055) / 1.055) ** 2.4)
    m1 = np.array([[0.4122214708, 0.5363325363, 0.0514459929],
                   [0.2119034982, 0.6806995451, 0.1073969566],
                   [0.0883024619, 0.2817188376, 0.6299787005]])
    m2 = np.array([[0.2104542553, 0.7936177850, -0.0040720468],
                   [1.9779984951, -2.4285922050, 0.4505937099],
                   [0.0259040371, 0.7827717662, -0.8086757660]])
    return np.cbrt(lin @ m1.T) @ m2.T


def unpack(x):
    L, k = np.zeros((3, 3)), 0
    for r in range(3):
        for c in range(3):
            if r != c:
                L[r, c] = x[k]
                k += 1
        L[r, r] = 1 - L[r].sum()
    maps = {c: x[6 + i * NK:6 + (i + 1) * NK] for i, c in enumerate("rgby")}
    return L, maps


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), float) / 255.0


def box(a, f=8):
    h, w = a.shape[0] // f * f, a.shape[1] // f * f
    return a[:h, :w].reshape(h // f, f, w // f, f, 3).mean((1, 3)).reshape(-1, 3)


def sample_pairs(paths, rng, n=2500):
    """[(camera image, the same exported by Lightroom)] -> the same n pixels (8x8 box means) of
    each pair, stacked."""
    a, b = [], []
    for cam_path, lr_path in paths:
        x, y = box(load(cam_path)), box(load(lr_path))
        if x.shape != y.shape:
            raise ValueError(f"{lr_path} is not the size of {cam_path}: export at full size")
        i = rng.choice(len(x), min(len(x), n), replace=False)
        a.append(x[i])
        b.append(y[i])
    return np.concatenate(a), np.concatenate(b)


def pairs(root, rng):
    names = sorted(f[:-4] for f in os.listdir(f"{root}/in")
                   if f.endswith(".tif") and f[:-4] not in ("chart", "flatgrey"))
    photos = sample_pairs([(f"{root}/in/{n}.tif", f"{root}/out/novig/{n}_t.jpg") for n in names],
                          rng)
    P = np.load(f"{root}/in/chart_patches.npy")
    ci, co = load(f"{root}/in/chart.tif"), load(f"{root}/out/novig/chart_t.jpg")

    def patch(img, y, x):
        return img[int(y) + 10:int(y) + 30, int(x) + 10:int(x) + 30].reshape(-1, 3).mean(0)
    chart = (np.array([patch(ci, y, x) for y, x, *_ in P]), np.array([patch(co, y, x) for y, x, *_ in P]))
    return names, photos, chart


def fit(cam, sets, weights, reg=3.0):
    lins = [cam.linear(a) for a, _ in sets]
    tgts = [oklab(b) for _, b in sets]
    # a set's weight: a number, or one per colour (their mean is the set's)
    ws = [np.sqrt(np.broadcast_to(w, len(a)) / len(a))[:, None]
          for (a, _), w in zip(sets, weights)]

    def res(x):
        L, maps = unpack(x)
        r = [(w * (oklab(cam.still(lin, L, maps)) - t) * 100).ravel() for lin, t, w in zip(lins, tgts, ws)]
        for c in "rgby":
            r.append(reg * np.diff(maps[c], 2) * 10)
            r.append(300 * np.minimum(np.diff(maps[c]), 0))
        r.append(3 * (maps["y"] - KN))      # the tone goes into R, G and B first, as Lightroom's
        r.append(2 * np.maximum(np.abs(L @ CAM) - COEF_MAX, 0).ravel())
        return np.concatenate(r)
    x0 = np.concatenate([np.zeros(6)] + [KN] * 4)
    return least_squares(res, x0, max_nfev=600, x_scale="jac").x


def de(cam, L, maps, a, b):
    return np.linalg.norm(oklab(cam.still(cam.linear(a), L, maps)) - oklab(b), axis=-1) * 100


def summary(cam, L, maps, sets):
    """The Oklab error (x100) of the look and of the untouched camera JPEG per set {tag: (a, b)}."""
    stats = {}
    for tag, (a, b) in sets.items():
        e, e0 = de(cam, L, maps, a, b), np.linalg.norm(oklab(a) - oklab(b), axis=-1) * 100
        stats[tag] = {"mean": round(float(e.mean()), 2), "p90": round(float(np.percentile(e, 90)), 2),
                      "untouched_mean": round(float(e0.mean()), 2)}
        print(f"{tag}: Oklab error mean {e.mean():.2f} p90 {np.percentile(e, 90):.2f} "
              f"(untouched {e0.mean():.2f})")
    print(f"max |coef| after the camera matrix: 0x{int(np.abs(L @ CAM).max()):X} (bound 0x{COEF_MAX:X})")
    return stats


def names(name):
    """The look's suggested id, label and tag (film_looks.py's limits: 14, 14 and 4 characters)
    from a file name such as kodak_5205."""
    words = [w for w in name.replace("-", "_").split("_") if w]
    ident = "".join(w[:1].upper() + w[1:] for w in words)[:14] or "Look"
    label = " ".join(w[:1].upper() + w[1:] for w in words)[:14].strip() or ident
    tag = ("".join(w[:1] for w in words) + words[-1][1:] if words else ident)[:4].upper()
    return {"id": ident, "label": label, "tag": tag}


def look_json(name, source, L, maps, stats):
    """A fitted look as film_looks.py reads it: the matrix and the maps at the plugin's 65 points,
    with its knots and suggested names for py/fovea/looks.py (fovea looks set, the manager)."""
    x10 = np.minimum(np.arange(MAP_N) * 16, 1023) / 1023.0
    return {
        "name": name,
        "look": names(name),
        "source": source,
        "matrix": np.round(L, 5).tolist(),
        "maps": {c: [int(round(1023 * min(max(v, 0.0), 1.0))) for v in np.interp(x10, KN, maps[c])]
                 for c in "rgby"},
        # the NK knots unclipped (the plugin's bank keeps them: main_film_bank.h)
        "knots": {c: [int(round(1023 * v)) for v in maps[c]] for c in "rgby"},
        "fit": stats,
    }


def write_look(path, name, source, L, maps, stats):
    out = look_json(name, source, L, maps, stats)
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w") as f:
        json.dump(out, f, indent=1)
    print("wrote", path)


def main(fw, root, name, chart_weight="0.7"):
    cam = Camera(fw)
    names, photos, chart = pairs(root, np.random.default_rng(1))
    L, maps = unpack(fit(cam, [photos, chart], [1.0, float(chart_weight)]))
    stats = {"chart_weight": float(chart_weight),
             **summary(cam, L, maps, {"photos": photos, "chart": chart})}
    source = f"lr_fit.py on {len(names)} photos ({', '.join(names)}) and the chart"
    write_look(os.path.join(LOOKS_DIR, f"{name}.json"), name, source, L, maps, stats)


if __name__ == "__main__":
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    main(*sys.argv[1:])
