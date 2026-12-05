"""Grain textures for the fovea main plugin: generates sdk/projects/main/main_grain_tex.h from a
scan of evenly exposed film (the grain, without the scan's own light falloff, streaks or dust).

Steps:
 - luma, cropped away from the frame edges (CROP);
 - high-pass (minus a Gaussian blur of HP_SIGMA px): removes uneven exposure, vignetting and
   streaks, keeps the grain (its autocorrelation is gone within 2 px);
 - dust and scratches: where the high-pass blurred by 1.5 px (grain averages out, larger specks
   do not) passes DUST_SIGMA sigma, or a sample passes 5 sigma, the grain there is replaced by
   grain copied from a clean spot nearby (a median leaves smooth patches);
 - resampled (Lanczos) to the camera's scale: the plugin puts one texel on each 2x2 Bayer quad, a
   quad is 2 output pixels, and the scan's frame width maps to the camera's CAMERA_W output pixels,
   so texels per scan pixel = (CAMERA_W / 2) / scan width for "Fine" (the film's own grain at the
   camera's frame size) and twice that for "Coarse" (grain twice as large, still smooth);
 - per size, the TEX x TEX window with the fewest outliers, normalised to mean 0 and sigma
   TEX_SIGMA, clipped to int8.

Run (repository root), per camera (CAMERAS: texture side and JPEG width):
    uv run --no-project --with numpy --with pillow --with scipy python -I \\
        sdk/projects/main/tools/grain_texture.py SCAN.jpg sdk/projects/main/main_grain_tex.h
    uv run --no-project --with numpy --with pillow --with scipy python -I \\
        sdk/projects/main/tools/grain_texture.py SCAN.jpg \\
        sdk/projects/main/main_grain_tex_em10ii.h em10ii
Writes a preview PNG of each texture next to the header (OUT.fine.png, OUT.coarse.png).
"""
import sys
import numpy as np
from PIL import Image
from scipy import ndimage as nd

# Per camera: the texture side (two textures of TEX^2 bytes must fit the payload with the grain
# code) and the JPEG width the scan's frame maps to.
CAMERAS = {
    "epl3": (384, 4032),
    # the E-M10 II's payload is smaller: 384 did not fit, 256 overflowed with the grain code, 224
    # the dev-monitor build with the row buffer; 208 then too, with fovea's longer texts
    "em10ii": (200, 4608),
}
TEX, CAMERA_W = CAMERAS["epl3"]
TEX_SIGMA = 32      # int8 scale: 1 sigma = 32, clip at about 4 sigma
CROP = 150          # scan pixels dropped at each edge (frame border, falloff)
HP_SIGMA = 8.0
DUST_SIGMA = 3.5    # on the blurred high-pass
SIZES = (("fine", 1.0), ("coarse", 2.0))


def clean_grain(path):
    rgb = np.asarray(Image.open(path).convert("RGB")).astype(np.float64)
    y = rgb.mean(2)[CROP:-CROP, CROP:-CROP]
    hp = y - nd.gaussian_filter(y, HP_SIGMA)
    s = hp.std()
    sm = nd.gaussian_filter(hp, 1.5)
    dust = (np.abs(sm) > DUST_SIGMA * sm.std()) | (np.abs(hp) > 5 * s)
    dust = nd.binary_dilation(dust, iterations=3)
    n_dust = int(dust.sum())
    for dy, dx in ((41, 67), (-53, 29), (71, -47), (-89, -83), (113, 7)):
        src = np.roll(np.roll(hp, dy, 0), dx, 1)
        fill = dust & ~np.roll(np.roll(dust, dy, 0), dx, 1)
        hp = np.where(fill, src, hp)
        dust &= ~fill
    return rgb.shape[1], rgb.shape[0], s, n_dust, hp


def texture(hp, scale):
    w, h = round(hp.shape[1] * scale), round(hp.shape[0] * scale)
    t = np.asarray(Image.fromarray(hp.astype(np.float32), mode="F").resize((w, h), Image.LANCZOS),
                   dtype=np.float64)
    best, best_bad = (0, 0), None
    for oy in range(0, h - TEX + 1, 32):
        for ox in range(0, w - TEX + 1, 32):
            win = t[oy:oy + TEX, ox:ox + TEX]
            bad = np.count_nonzero(np.abs(win - win.mean()) > 4 * win.std())
            if best_bad is None or bad < best_bad:
                best, best_bad = (ox, oy), bad
    ox, oy = best
    win = t[oy:oy + TEX, ox:ox + TEX]
    win = win - nd.gaussian_filter(win, HP_SIGMA * max(scale, 1.0) * 2, mode="wrap")
    win = (win - win.mean()) / win.std() * TEX_SIGMA
    q = np.clip(np.rint(win), -127, 127).astype(np.int8)
    qf = q.astype(np.float64)
    ac = lambda dx, dy: float(np.mean(qf * np.roll(np.roll(qf, dx, 1), dy, 0)) / np.var(qf))
    note = (f"scale {scale:.3f}, window ({ox},{oy}), outliers {best_bad}, sigma {qf.std():.2f}, "
            f"clipped {int(np.count_nonzero(np.abs(win) > 127))}, "
            f"autocorr x1 {ac(1, 0):.2f} x2 {ac(2, 0):.2f} x4 {ac(4, 0):.2f}")
    return q, note


def main():
    global TEX, CAMERA_W
    src, out = sys.argv[1], sys.argv[2]
    TEX, CAMERA_W = CAMERAS[sys.argv[3] if len(sys.argv) > 3 else "epl3"]
    sw, sh, s, n_dust, hp = clean_grain(src)
    base = (CAMERA_W / 2) / sw
    head = f"scan {sw}x{sh}, grain sigma {s:.2f}, dust {n_dust} px filled"
    print(head)
    texs = []
    for name, mul in SIZES:
        q, note = texture(hp, base * mul)
        print(f"{name}: {note}")
        texs.append((name, q, note))
        Image.fromarray(np.uint8(np.clip(128 + q.astype(int) * 2, 0, 255))).save(
            f"{out}.{name}.png")
    lines = [
        "/* Generated by sdk/projects/main/tools/grain_texture.py: do not edit. */",
        f"/* {head} */",
        *[f"/* {name}: {note} */" for name, _, note in texs],
        f"#define MAIN_GRAIN_TEX {TEX}",
        f"#define MAIN_GRAIN_TEX_SIGMA {TEX_SIGMA}",
        f"#define MAIN_GRAIN_TEX_N {len(texs)}",
        "static const int8_t main_grain_tex[MAIN_GRAIN_TEX_N][MAIN_GRAIN_TEX * MAIN_GRAIN_TEX] = {",
    ]
    for name, q, _ in texs:
        lines.append(f"\t{{\t/* {name} */")
        flat = q.ravel()
        for i in range(0, flat.size, 32):
            lines.append("\t\t" + ",".join(str(int(v)) for v in flat[i:i + 32]) + ",")
        lines.append("\t},")
    lines.append("};")
    open(out, "w").write("\n".join(lines) + "\n")


main()
