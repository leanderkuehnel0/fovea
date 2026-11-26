# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy", "pillow", "scipy", "scikit-image"]
# ///
"""Merges a pixel-shift capture of the iswatch plugin (sdk/docs/ibis.md 7.4, 7.7) into one image at
twice the width and height.

    uv run sdk/projects/iswatch/tools/pxmerge.py SHOT1.JPG ... SHOT16.JPG -o merged.png

The shots are the capture's frames in order. The plan (PLANS, --plan) gives each shot's stage
offset; by default the number of shots picks it: 4 -> pixel4 ((0,0), (+6,0), (+6,+7), (0,+7)
steps), 8 -> burst8 (the retail burst, 7.13), 16 -> grid5 (axis 1 {-5,0,5,10} x axis 2 {0,3,6,9},
the plugin's order since 7.9). The
first 16-shot captures (run 5, ibis.md 7.8) need --plan grid3. --steps gives other offsets.

1. Registration, each frame against the first, on 256 px tiles of the green channel (every 128
   px): Hann-windowed phase correlation, each frame's tile cut at the shift the plan predicts (one
   step is about 0.92 px on axis 1 and 0.88 px on axis 2, a higher count moves the image left and
   up; the previous frame's error is carried over, so a slow drift is followed), so both tiles hold
   the same content. The frame's shift is the dominant one among the sharp
   tiles within --search px of the prediction; tiles that read about 0 when the prediction is far
   from it are out of focus and locked onto the sensor's fixed pattern (ibis.md 7.3) and do not
   count.
2. With --field, a shift field instead of one shift per frame: for shots pressed by hand, where the
   camera itself moves a little between shots and near and far objects then shift differently
   (ibis.md 7.5). Each sharp tile (SHARP_FIELD) within 1 px of the frame's shift keeps its own, the
   others take their neighbours', the field is median-smoothed (5x5 tiles) and interpolated to every
   pixel. Not for shots the plugin fired: nothing moves the camera then, and the field only adds the
   tiles' scatter (edge-dominated tiles pin one axis and not the other, ibis.md 7.6).
3. Merge: each frame's pixels go onto a grid of twice the size at their positions from the field
   (bilinear weights), are summed and normalized. Output pixel (X, Y) sits at (X/2, Y/2) of the
   first frame. Cells no frame reached take frame 1's bicubic value.
4. Writes the merged image, <out>-bicubic.png (frame 1 at 2x, bicubic, on the same grid) and
   <out>-crop.png (the sharpest 512 px square, merged left, bicubic right).

The gain depends on the frames' sub-pixel phases (printed per frame): the merge adds detail only
where frames sample between frame 1's pixels, best at a phase of 0.5. The camera's JPEGs are
already demosaiced, sharpened and denoised and the sensor has an anti-aliasing filter, so expect
finer detail and less aliasing than one frame, not 4x the resolution.
"""
import argparse
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage
from skimage.registration import phase_cross_correlation

# stage offsets per shot (iswatch_plan.c: isw_plan_pixel, isw_plan_pixel16)
PLANS = {
    "pixel4": [(0, 0), (6, 0), (6, 7), (0, 7)],
    # the first 16-shot grid (run 5): a snake over {0,3,6,9} x {0,3,6,9}
    "grid3": [(x, y) for j, y in enumerate((0, 3, 6, 9)) for x in ((0, 3, 6, 9) if j % 2 == 0 else (9, 6, 3, 0))],
    # the 16-shot grid since ibis.md 7.9: axis 1 {-5,0,5,10}, axis 2 {0,3,6,9}
    "grid5": [(0, 0), (5, 0), (10, 0), (-5, 0), (-5, 3), (0, 3), (5, 3), (10, 3),
              (10, 6), (5, 6), (0, 6), (-5, 6), (-5, 9), (10, 9), (5, 9), (0, 9)],
    # the retail mode's 8-frame burst (ibis.md 7.13): rows of axis 2 alternate
    "burst8": [(0, 0), (5, 3), (10, 0), (-5, 3), (5, 0), (0, 3), (-5, 0), (10, 3)],
}
DEFAULT_PLAN = {4: "pixel4", 8: "burst8", 16: "grid5"}
PLAN_WARN_PX = 1.2  # a frame this far off its plan step from the previous frame: warn (drift and
                    # step errors stayed below 0.6 px per frame in run 5, ibis.md 7.8)
PX_PER_STEP = (0.917, 0.88)  # ibis.md 7.3, 7.6: axis 1 (x), axis 2 (y; 0.83..0.93 measured)
TILE = 256
STEP = 128
SHARP_MIN = 1.0  # mean squared gradient of a tile (smoothed): below it a tile is too flat to count
LOCAL_MAX = 1.0  # px a tile's own shift may differ from the frame's and still be kept
SHARP_FIELD = 10.0  # a tile's sharpness to keep its own shift in the field: weaker tiles scatter by
                    # +-0.4 px on a noisy 0.5 s ISO 400 frame, sharp ones by +-0.1 (ibis.md 7.6)


def load(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def predicted(steps) -> list[tuple[float, float]]:
    return [(-sx * PX_PER_STEP[0], -sy * PX_PER_STEP[1]) for sx, sy in steps]


HANN = np.hanning(TILE)[:, None] * np.hanning(TILE)[None, :]


def windowed(a: np.ndarray) -> np.ndarray:
    return (a - a.mean()) * HANN


def tile_shifts(ref: np.ndarray, mov: np.ndarray, prior):
    """Per tile on the grid: (dx, dy, sharpness); dx, dy NaN where the tile cannot be measured.
    Content at ref (x, y) is at mov (x+dx, y+dy). Also the tiles' top-left corners."""
    h, w = ref.shape
    px, py = int(round(prior[0])), int(round(prior[1]))
    ys = list(range(0, h - TILE + 1, STEP))
    xs = list(range(0, w - TILE + 1, STEP))
    out = np.full((len(ys), len(xs), 3), np.nan, dtype=np.float64)
    for j, y in enumerate(ys):
        for i, x in enumerate(xs):
            a = ref[y:y + TILE, x:x + TILE]
            gy, gx = np.gradient(ndimage.gaussian_filter(a, 1.0))
            sharp = float((gx * gx + gy * gy).mean())
            out[j, i, 2] = sharp
            if sharp < SHARP_MIN or not (0 <= y + py and y + py + TILE <= h and 0 <= x + px and x + px + TILE <= w):
                continue
            b = mov[y + py:y + py + TILE, x + px:x + px + TILE]
            (sy, sx), _, _ = phase_cross_correlation(windowed(a), windowed(b), upsample_factor=100,
                                                     normalization=None)
            out[j, i, 0], out[j, i, 1] = px - sx, py - sy
    return out, np.array(ys), np.array(xs)


def dominant(t: np.ndarray, prior, search: float):
    """The frame's shift: the dominant cluster of tile shifts near the prior. None if none."""
    d = t[..., :2].reshape(-1, 2)
    sharp = t[..., 2].ravel()
    ok = ~np.isnan(d[:, 0])
    ok &= (np.abs(d[:, 0] - prior[0]) <= search) & (np.abs(d[:, 1] - prior[1]) <= search)
    if math.hypot(*prior) > 2.0:  # a far prediction: about 0 is the fixed-pattern lock
        ok &= np.hypot(d[:, 0], d[:, 1]) > 1.0
    if ok.sum() < 4:
        return None
    d, sharp = d[ok], sharp[ok]
    c = np.median(d, axis=0)
    for r in (1.0, 0.5, 0.3):
        near = np.hypot(*(d - c).T) <= r
        if near.sum() >= 4:
            c = np.median(d[near], axis=0)
    near = np.hypot(*(d - c).T) <= 0.3
    best = np.argsort(-sharp[near])[: max(4, int(near.sum()) // 4)]  # the sharpest quarter
    c = np.median(d[near][best], axis=0)
    return float(c[0]), float(c[1]), int(near.sum()), int(ok.sum())


def shift_field(t: np.ndarray, ys, xs, centre, shape):
    """Per-pixel dx, dy maps: tiles near the frame's shift keep their own, the rest are filled from
    neighbours, then a 5x5 median and bilinear interpolation between tile centres."""
    f = t[..., :2].copy()
    bad = np.isnan(f[..., 0]) | (np.hypot(f[..., 0] - centre[0], f[..., 1] - centre[1]) > LOCAL_MAX)
    bad |= t[..., 2] < SHARP_FIELD
    f[bad] = np.nan
    kept = float((~bad).mean())
    if (~bad).sum() == 0:
        f[...] = centre
    else:
        # fill holes with the nearest kept tile's value
        idx = ndimage.distance_transform_edt(np.isnan(f[..., 0]), return_distances=False, return_indices=True)
        f = f[idx[0], idx[1]]
    f = np.stack([ndimage.median_filter(f[..., k], size=5, mode="nearest") for k in (0, 1)], axis=-1)
    h, w = shape
    cy = (np.arange(h) - (ys[0] + TILE / 2)) / STEP
    cx = (np.arange(w) - (xs[0] + TILE / 2)) / STEP
    yy, xx = np.meshgrid(cy.astype(np.float32), cx.astype(np.float32), indexing="ij")
    maps = [ndimage.map_coordinates(f[..., k].astype(np.float32), [yy, xx], order=1, mode="nearest")
            for k in (0, 1)]
    spread = tuple(float(np.subtract(*np.percentile(f[..., k], [95, 5]))) for k in (0, 1))
    return maps[0], maps[1], kept, spread


def splat(acc: np.ndarray, wsum: np.ndarray, img: np.ndarray, dxm: np.ndarray, dym: np.ndarray) -> None:
    """Adds img onto the 2x grid: its pixel (u, v) shows frame 1's (u - dx, v - dy)."""
    h, w = img.shape[:2]
    oh, ow = acc.shape[:2]
    v, u = np.mgrid[0:h, 0:w].astype(np.float32)
    X = 2.0 * (u - dxm)
    Y = 2.0 * (v - dym)
    del u, v
    x0 = np.floor(X).astype(np.int64)
    y0 = np.floor(Y).astype(np.int64)
    ax = (X - x0).astype(np.float32)
    ay = (Y - y0).astype(np.float32)
    del X, Y
    flat_acc = acc.reshape(-1, acc.shape[2])
    flat_w = wsum.reshape(-1)
    for oy in (0, 1):
        wy = ay if oy else 1.0 - ay
        for ox in (0, 1):
            wgt = wy * (ax if ox else 1.0 - ax)
            yy, xx = y0 + oy, x0 + ox
            ok = (yy >= 0) & (yy < oh) & (xx >= 0) & (xx < ow) & (wgt > 1e-6)
            idx = (yy * ow + xx)[ok]
            wk = wgt[ok]
            flat_w += np.bincount(idx, weights=wk, minlength=oh * ow).astype(np.float32)
            for c in range(acc.shape[2]):
                flat_acc[:, c] += np.bincount(idx, weights=wk * img[..., c][ok], minlength=oh * ow).astype(np.float32)


def bicubic2x(img: np.ndarray) -> np.ndarray:
    """img at 2x on the merge grid: output (X, Y) samples img at (X/2, Y/2)."""
    h, w = img.shape[:2]
    yy, xx = np.meshgrid(np.arange(2 * h, dtype=np.float32) / 2, np.arange(2 * w, dtype=np.float32) / 2,
                         indexing="ij")
    out = np.empty((2 * h, 2 * w, img.shape[2]), dtype=np.float32)
    for c in range(img.shape[2]):
        out[..., c] = ndimage.map_coordinates(img[..., c], [yy, xx], order=3, mode="nearest")
    return out


def sharpest_square(g: np.ndarray, size: int = 512) -> tuple[int, int]:
    gy, gx = np.gradient(g)
    e = ndimage.uniform_filter(gx * gx + gy * gy, size=size // 4)[::size // 8, ::size // 8]
    y, x = np.unravel_index(np.argmax(e), e.shape)
    h, w = g.shape
    cy = min(max(y * (size // 8), size // 2), h - size // 2)
    cx = min(max(x * (size // 8), size // 2), w - size // 2)
    return cx - size // 2, cy - size // 2


def save(path: Path, img: np.ndarray) -> None:
    Image.fromarray(np.clip(img + 0.5, 0, 255).astype(np.uint8)).save(path, compress_level=1)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("shots", nargs="+", type=Path, help="the capture's frames, in order")
    ap.add_argument("-o", "--out", type=Path, default=Path("pxmerge.png"))
    ap.add_argument("--search", type=float, default=3.0,
                    help="px around the plan's prediction to look for the frame's shift (default 3)")
    ap.add_argument("--plan", choices=sorted(PLANS), help="the capture's plan (default by the number of shots)")
    ap.add_argument("--steps", help='stage offsets per frame in steps, "x,y x,y ..." (instead of a plan)')
    ap.add_argument("--field", action="store_true",
                    help="a shift field per frame instead of one shift (shots pressed by hand)")
    args = ap.parse_args()

    if args.steps:
        steps = [tuple(int(v) for v in s.split(",")) for s in args.steps.split()]
    elif args.plan or len(args.shots) in DEFAULT_PLAN:
        name = args.plan or DEFAULT_PLAN[len(args.shots)]
        steps = PLANS[name]
        print(f"plan {name}")
    else:
        print(f"{len(args.shots)} shots: no default plan; give --plan or --steps", file=sys.stderr)
        return 2
    if len(steps) != len(args.shots):
        print(f"{len(args.shots)} shots but {len(steps)} offsets", file=sys.stderr)
        return 2
    first = load(args.shots[0])
    h, w = first.shape[:2]
    ref = first[..., 1].copy()
    centre = (slice(h // 4, 3 * h // 4), slice(w // 4, 3 * w // 4))
    ref_mean = float(ref[centre].mean())

    acc = np.zeros((2 * h, 2 * w, 3), dtype=np.float32)
    wsum = np.zeros((2 * h, 2 * w), dtype=np.float32)
    phases = []
    carry = (0.0, 0.0)  # the previous frame's measured minus predicted shift: drift
    warned = 0
    print(f"{len(args.shots)} frames {w}x{h}")
    for i, (p, pred) in enumerate(zip(args.shots, predicted(steps))):
        f = first if i == 0 else load(p)
        if f.shape != first.shape:
            print(f"  {p.name}: {f.shape[1]}x{f.shape[0]}, not the first frame's size", file=sys.stderr)
            return 2
        g = f[..., 1]
        if i == 0:
            dxm = np.zeros((h, w), np.float32)
            dym = dxm
            phases.append((0.0, 0.0))
            print(f"  {p.name}: reference")
        else:
            prior = (pred[0] + carry[0], pred[1] + carry[1])
            t, ys, xs = tile_shifts(ref, g, prior)
            r = dominant(t, prior, args.search)
            if r is None:
                print(f"  {p.name}: no shift found within {args.search} px of the predicted "
                      f"({prior[0]:+.2f}, {prior[1]:+.2f}): not this capture's frame, or nothing sharp",
                      file=sys.stderr)
                return 1
            dx, dy, n, cand = r
            off = math.hypot(dx - pred[0] - carry[0], dy - pred[1] - carry[1])
            if off > PLAN_WARN_PX:
                warned += 1
                print(f"  warning: {p.name} sits {off:.2f} px off the plan's step from the previous frame: "
                      f"wrong --plan (grid3 for 16-shot captures before ibis.md 7.9), or the camera moved",
                      file=sys.stderr)
            carry = (dx - pred[0], dy - pred[1])
            phases.append(((-dx) % 1, (-dy) % 1))
            print(f"  {p.name}: shift {dx:+.3f}, {dy:+.3f} px (plan {pred[0]:+.2f}, {pred[1]:+.2f}; "
                  f"{n} of {cand} tiles agree); sub-pixel phase {(-dx) % 1:.2f}, {(-dy) % 1:.2f}")
            if args.field:
                dxm, dym, kept, spread = shift_field(t, ys, xs, (dx, dy), (h, w))
                print(f"      shift field: {kept * 100:.0f}% of tiles sharp enough, 5..95% range {spread[0]:.2f} x "
                      f"{spread[1]:.2f} px")
            else:
                dxm = np.full((h, w), dx, np.float32)
                dym = np.full((h, w), dy, np.float32)
        gain = ref_mean / max(float(g[centre].mean()), 1e-3)
        splat(acc, wsum, f * gain, dxm, dym)
        del f, g
    # which quarter of the 2x grid each frame samples: phase near 0 or near 0.5, per axis
    q = np.zeros((2, 2), int)
    for px, py in phases:
        q[int(round(2 * py)) % 2, int(round(2 * px)) % 2] += 1
    print(f"  frames per 2x grid position (x 0 / 0.5, y 0 / 0.5): [{q[0, 0]} {q[0, 1]}] [{q[1, 0]} {q[1, 1]}]")
    cubic = bicubic2x(first)
    k = 0.02  # pulls cells with little weight toward the bicubic value
    merged = (acc + k * cubic) / (wsum[..., None] + k)
    print(f"  grid cells reached: {float((wsum > 0.25).mean()) * 100:.1f}% with weight > 0.25")

    out = args.out
    save(out, merged)
    save(out.with_name(out.stem + "-bicubic.png"), cubic)
    x0, y0 = sharpest_square(ref)
    crop = np.concatenate([merged[2 * y0:2 * y0 + 1024, 2 * x0:2 * x0 + 1024],
                           cubic[2 * y0:2 * y0 + 1024, 2 * x0:2 * x0 + 1024]], axis=1)
    save(out.with_name(out.stem + "-crop.png"), crop)
    print(f"wrote {out}, {out.stem}-bicubic.png, {out.stem}-crop.png (frame 1 at x {x0}..{x0 + 512}, "
          f"y {y0}..{y0 + 512}: merged left, bicubic right)")
    if warned:
        print(f"{warned} frame(s) off the plan (warnings above): check --plan", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
