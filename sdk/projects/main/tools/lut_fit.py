"""Fit a film look to a LUT (.cube): writes tools/looks/<name>.json, which film_looks.py turns into
a look (map:<name>), as lr_fit.py does for a Lightroom preset.

A LUT is a fixed colour transform per pixel, so it needs no Lightroom export: the targets are the
LUT applied to camera JPEG colours, and the fit is lr_fit.py's (its camera model, the look matrix
and the four maps, its limits). The colours come from
- a grid over the JPEG's RGB cube (GRID^3 colours, each moved to the nearest one the camera's
  model produces), weighted toward the near-greys photos are mostly made of: exp(-(C / 0.05)^2)
  + 0.005, C the Oklab chroma. A uniform grid lets saturated colours, which one matrix can follow
  least, pull the greys off: on the held-out photos of four film LUTs (lab run lrcal4) this
  weighting fit 0.96..1.30, a uniform grid 1.93..4.48. And
- camera photos given with --photos (E-PL3 JPEGs or TIFFs, picture mode Natural, all 0, such as
  lr_fit.py's in/ folder), for the colours real scenes have. With 8 photos the held-out ones fit
  0.87..1.07. Together they weigh 1, the grid --grid-weight of it (default 0.3, which keeps the
  grid near its own fit: photos alone left saturated colours 5.5..8.7 off; 1 without photos).

The LUT's input is the camera JPEG's own values (--input srgb, the default: Rec.709 or sRGB
creative LUTs, such as Premiere's Lumetri film emulations), or those decoded to linear (sRGB) and
encoded as Cineon log (--input cineon: print film LUTs such as Resolve's Film Looks, whose headers
say "Input: Cineon Log"). The JPEG's decode stands in for scene linear, so a Cineon LUT sees the
camera's tone curve as well. The LUT's output is taken as JPEG values. 1D, 3D and Resolve's 1D+3D
.cube files are read; 3D LUTs are interpolated trilinearly.

The look follows a LUT as far as one matrix in linear RGB, three channel curves and a brightness
curve can: a LUT that turns colours of the same brightness different ways (a hue-selective grade)
is only approximated, and the printed Oklab errors (x100, as lr_fit.py's) say how well. Live view
gets only the matrix.

Run from the repository root:
    uv run --no-project --with numpy --with scipy --with pillow python -I \\
        sdk/projects/main/tools/lut_fit.py FW_MAIN_CODE LUT.cube NAME [--input srgb|cineon] \\
        [--photos PHOTO|DIR ...] [--grid-weight W] [--preview PHOTO OUT.jpg] [-o OUT.json]
FW_MAIN_CODE is the unpacked firmware's main code (as for lr_fit.py). -o writes the look elsewhere
than tools/looks/<name>.json. --preview renders PHOTO three times side by side, as the camera took
it, through the LUT and through the fitted look, into OUT.jpg (outside the repository), and prints
the look's error on it.
"""
import argparse
import importlib.util
import os
import re

import numpy as np
from PIL import Image, ImageDraw

_spec = importlib.util.spec_from_file_location(
    "lr_fit", os.path.join(os.path.dirname(os.path.abspath(__file__)), "lr_fit.py"))
lr = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lr)

GRID = 17                       # grid colours per channel
GREY_CHROMA = 0.05              # Oklab chroma where a grid colour's weight is down to 1/e
GREY_FLOOR = 0.005              # the weight of saturated grid colours
PHOTO_SAMPLES = 2500            # pixels (8x8 box means) per photo, as lr_fit.py
CINEON_BLACK = 10 ** ((95 - 685) / 300)     # linear at code 95 (Cineon: white 685, 300 per decade)
IMAGES = (".tif", ".tiff", ".jpg", ".jpeg", ".png")


class CubeError(ValueError):
    pass


class Cube:
    """A .cube LUT (Adobe's format, with Resolve's 1D shaper before a 3D LUT)."""

    def __init__(self, path):
        sizes, domain, ranges, rows = {}, [np.zeros(3), np.ones(3)], {}, []
        self.title = os.path.splitext(os.path.basename(path))[0]
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
        for n, line in enumerate(lines, 1):
            if line.lstrip().upper().startswith("TITLE"):
                self.title = line.strip()[5:].strip().strip('"') or self.title
                continue
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            key, *vals = line.split()
            try:
                if re.match(r"[-+.\d]", key):
                    rows.append([float(v) for v in (key, *vals)])
                    if len(rows[-1]) != 3:
                        raise CubeError(f"{path}:{n}: a row needs 3 values")
                elif key in ("LUT_1D_SIZE", "LUT_3D_SIZE"):
                    sizes[key[4:6]] = int(vals[0])
                elif key in ("DOMAIN_MIN", "DOMAIN_MAX"):
                    domain[key == "DOMAIN_MAX"] = np.array(vals, float).reshape(3)
                elif key in ("LUT_1D_INPUT_RANGE", "LUT_3D_INPUT_RANGE"):
                    lo, hi = (float(v) for v in vals)
                    ranges[key[4:6]] = [np.full(3, lo), np.full(3, hi)]
                elif key in ("LUT_IN_VIDEO_RANGE", "LUT_OUT_VIDEO_RANGE"):
                    raise CubeError(f"{path}:{n}: video-range LUTs are not supported")
                else:
                    raise CubeError(f"{path}:{n}: unknown keyword {key}")
            except (IndexError, ValueError) as e:
                raise CubeError(f"{path}:{n}: {e}") from None
        n1, n3 = sizes.get("1D", 0), sizes.get("3D", 0)
        if not n1 and not n3:
            raise CubeError(f"{path}: no LUT_1D_SIZE or LUT_3D_SIZE")
        if len(rows) != n1 + n3 ** 3:
            raise CubeError(f"{path}: {len(rows)} rows, the sizes need {n1 + n3 ** 3}")
        rows = np.array(rows)
        self.lut1 = (rows[:n1], *ranges.get("1D", domain)) if n1 else None
        # rows run red fastest, then green, then blue: [b, g, r]
        self.lut3 = (rows[n1:].reshape(n3, n3, n3, 3), *ranges.get("3D", domain)) if n3 else None
        self.size = f"{n1} 1D + {n3}^3" if n1 and n3 else f"{n1} 1D" if n1 else f"{n3}^3"

    @staticmethod
    def _scale(x, lo, hi, n):
        return np.clip((x - lo) / (hi - lo), 0, 1) * (n - 1)

    def __call__(self, x):
        if self.lut1:
            t, lo, hi = self.lut1
            u = self._scale(x, lo, hi, len(t))
            k = np.arange(len(t))
            x = np.stack([np.interp(u[..., c], k, t[:, c]) for c in range(3)], -1)
        if self.lut3:
            t, lo, hi = self.lut3
            n = t.shape[0]
            u = self._scale(x, lo, hi, n)
            i = np.minimum(u.astype(int), n - 2)
            f = u - i
            r, g, b = i[..., 0], i[..., 1], i[..., 2]
            fr, fg, fb = f[..., 0:1], f[..., 1:2], f[..., 2:3]

            def lerp_r(bb, gg):
                return t[bb, gg, r] * (1 - fr) + t[bb, gg, r + 1] * fr
            lo_b = lerp_r(b, g) * (1 - fg) + lerp_r(b, g + 1) * fg
            hi_b = lerp_r(b + 1, g) * (1 - fg) + lerp_r(b + 1, g + 1) * fg
            x = lo_b * (1 - fb) + hi_b * fb
        return np.clip(x, 0, 1)


def cineon(d):
    """JPEG values -> Cineon log code values (0..1 of 1023), through the sRGB decode."""
    d = np.clip(d, 0, 1)
    lin = np.where(d <= 0.04045, d / 12.92, ((d + 0.055) / 1.055) ** 2.4)
    return (685 + 300 * np.log10(lin * (1 - CINEON_BLACK) + CINEON_BLACK)) / 1023


INPUTS = {"srgb": lambda d: d, "cineon": cineon}


def grid_colours(cam):
    """GRID^3 JPEG colours over the RGB cube, each as the camera's model makes it (Camera.linear
    clips what the camera cannot produce): the targets then ask nothing of the look the camera
    could not show."""
    g = np.linspace(0, 1, GRID)
    a = np.stack(np.meshgrid(g, g, g, indexing="ij"), -1).reshape(-1, 3)
    ident = {c: lr.KN for c in "rgby"}
    return cam.still(cam.linear(a), np.eye(3), ident)


def grid_weights(grid):
    ok = lr.oklab(grid)
    w = np.exp(-(np.hypot(ok[:, 1], ok[:, 2]) / GREY_CHROMA) ** 2) + GREY_FLOOR
    return w / w.mean()


def photo_paths(args):
    out = []
    for p in args:
        if os.path.isdir(p):
            out += sorted(os.path.join(p, f) for f in os.listdir(p) if f.lower().endswith(IMAGES))
        else:
            out.append(p)
    return out


def photo_colours(paths, rng):
    a = []
    for p in paths:
        x = lr.box(lr.load(p))
        a.append(x[rng.choice(len(x), min(len(x), PHOTO_SAMPLES), replace=False)])
    return np.concatenate(a)


def preview(cam, graded, L, maps, photo, out):
    d = lr.load(photo)
    panels = [d, graded(d), cam.still(cam.linear(d), L, maps)]
    e = np.linalg.norm(lr.oklab(panels[2]) - lr.oklab(panels[1]), axis=-1) * 100
    print(f"preview {os.path.basename(photo)}: Oklab error mean {e.mean():.2f} "
          f"p90 {np.percentile(e, 90):.2f}")
    h, w = d.shape[:2]
    s = min(1.0, 900 / w)
    tw, th = int(w * s), int(h * s)
    sheet = Image.new("RGB", (3 * tw + 40, th + 44), (24, 24, 24))
    draw = ImageDraw.Draw(sheet)
    for k, (img, label) in enumerate(zip(panels, ("camera", "LUT", "fovea look"))):
        im = Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)).resize((tw, th))
        sheet.paste(im, (10 + k * (tw + 10), 10))
        draw.text((10 + k * (tw + 10), th + 18), label, fill=(220, 220, 220))
    sheet.save(out, quality=92)
    print("wrote", out)


def suggestion(name):
    """A LOOKS line for film_looks.py."""
    n = lr.names(name)
    return (f'    ("{n["id"]}", "{n["label"]}", "{n["tag"]}", "map:{name}", '
            f'dict(contrast=0, sharpness=0, saturation=0)),\n'
            f'  and to GRAIN: "{n["id"]}": 0,')


def fit_lut(cam, lut, inp="srgb", paths=(), grid_share=0.3):
    """The look's matrix and maps fitted to lut (a Cube) taking inp, from the grid and the camera
    photos at paths: (L, maps, sets {tag: (camera colours, LUT colours)}, stats)."""
    enc = INPUTS[inp]

    def graded(d):
        return lut(enc(d))
    grid = grid_colours(cam)
    gw = grid_weights(grid)
    sets, weights = {"grid": (grid, graded(grid))}, [gw]
    if paths:
        a = photo_colours(paths, np.random.default_rng(1))
        sets["photos"] = (a, graded(a))
        weights = [gw * grid_share, 1.0 - grid_share]
    L, maps = lr.unpack(lr.fit(cam, list(sets.values()), weights))
    stats = {"input": inp, "grid_weight": round(float(np.mean(weights[0])), 3),
             **lr.summary(cam, L, maps, sets)}
    return L, maps, sets, stats


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("fw", metavar="FW_MAIN_CODE", help="the firmware's main code, unpacked")
    ap.add_argument("lut", metavar="LUT.cube")
    ap.add_argument("name", metavar="NAME", help="the look's file name: tools/looks/NAME.json")
    ap.add_argument("--input", choices=INPUTS, default="srgb",
                    help="what the LUT takes: JPEG values (srgb) or Cineon log (cineon)")
    ap.add_argument("--photos", nargs="+", default=[], metavar="PHOTO|DIR",
                    help="camera JPEGs or TIFFs (Natural, all 0) whose colours the fit uses")
    ap.add_argument("--grid-weight", type=float, default=None, metavar="W",
                    help="the grid's share against the photos (default 0.3; 1 without photos)")
    ap.add_argument("--preview", nargs=2, metavar=("PHOTO", "OUT.jpg"))
    ap.add_argument("-o", "--out", metavar="OUT.json", help="default tools/looks/NAME.json")
    args = ap.parse_args()
    if not re.fullmatch(r"[a-z0-9_]+", args.name):
        ap.error("NAME: lower case letters, digits and _ (a file name film_looks.py reads)")

    share = 0.3 if args.grid_weight is None else args.grid_weight
    if not 0 < share <= 1:
        ap.error("--grid-weight: above 0, at most 1")
    cam, lut, paths = lr.Camera(args.fw), Cube(args.lut), photo_paths(args.photos)
    print(f"{lut.title}: {lut.size}, input {args.input}; {GRID ** 3} grid colours, "
          f"{len(paths)} photos")
    L, maps, _, stats = fit_lut(cam, lut, args.input, paths, share)
    source = (f"lut_fit.py on {os.path.basename(args.lut)} ({lut.title}, input {args.input}): "
              f"a {GRID}^3 grid" + (f" and {len(paths)} photos ("
                                     + ", ".join(os.path.splitext(os.path.basename(p))[0]
                                                 for p in paths) + ")" if paths else ""))
    out = args.out or os.path.join(lr.LOOKS_DIR, f"{args.name}.json")
    lr.write_look(out, args.name, source, L, maps, stats)
    if args.preview:
        preview(cam, lambda d: lut(INPUTS[args.input](d)), L, maps, *args.preview)
    print("for every build: add to LOOKS in tools/film_looks.py, then run it (the fit assumes "
          "contrast and saturation 0):\n" + suggestion(args.name) +
          f"\nfor one built FOVEA.BIN: uv run fovea looks set FOVEA.BIN LOOK... {out} -o OUT.BIN")


if __name__ == "__main__":
    main()
