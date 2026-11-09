"""Film looks for the fenykl main plugin: generates sdk/projects/main/main_film_looks.h.

Each look is a 3x3 matrix L on the camera's linear RGB (after its own colour matrix). Rows sum to
1.0: the camera keeps white neutral whatever we send (camera test 2026-11-09: the row sums of a
"white-balance shifted" matrix had no effect on white), so the matrix only moves colours and a
look's white-balance shift (TINT) goes through the camera's WB gains instead.

A look is built in an opponent space (Y, two chroma axes). Its chroma part is a 2x2 map fixed by
where two key hues go:
    skin    (orange)  : hue turn in degrees (+ = toward yellow), saturation factor
    foliage (green)   : hue turn in degrees (+ = toward yellow), saturation factor
Their opposites follow (teal with skin, magenta with foliage). A luminance term can darken one
hue and brighten its opposite: blue_dark > 0 makes blue skies deeper (slide films, a red filter's
effect in colour). Mono looks use channel weights instead.

The intent of each look follows popular film-simulation recipes (Fuji X Weekly and others) and
the stocks they imitate. A matrix cannot do tone (contrast, highlight roll-off, faded blacks) or
grain; the tone hint is the camera picture-mode setting to pair a look with.

Run from the repository root:
    uv run --no-project --with numpy python -I sdk/projects/main/tools/film_looks.py \
        sdk/projects/main/main_film_looks.h
"""
import sys
import numpy as np

ONE = 4096
w = np.array([0.2126, 0.7152, 0.0722])                    # luminance weights
c1 = np.array([1, -0.5, -0.5]); c1 /= np.linalg.norm(c1)  # red <-> cyan
c2 = np.array([0, 1, -1]) / np.sqrt(2)                    # green <-> blue
A = np.vstack([w, c1, c2]); Ai = np.linalg.inv(A)


def chroma_of(rgb):
    return (A @ np.array(rgb, float))[1:]


def unit(v):
    return v / np.linalg.norm(v)


def rot(deg):
    t = np.radians(deg)
    return np.array([[np.cos(t), -np.sin(t)], [np.sin(t), np.cos(t)]])


SKIN = unit(chroma_of([1.0, 0.55, 0.35]))
FOLIAGE = unit(chroma_of([0.25, 0.6, 0.12]))
YELLOW = unit(chroma_of([1.0, 1.0, 0.0]))
BLUE = unit(chroma_of([0.15, 0.35, 1.0]))


def toward_yellow(u):
    """+1 if a counter-clockwise turn moves u toward yellow, else -1."""
    return 1.0 if u[0] * YELLOW[1] - u[1] * YELLOW[0] > 0 else -1.0


def look(skin=(0, 1.0), foliage=(0, 1.0), blue_dark=0.0):
    u, v = SKIN, FOLIAGE
    u2 = skin[1] * rot(toward_yellow(u) * skin[0]) @ u
    v2 = foliage[1] * rot(toward_yellow(v) * foliage[0]) @ v
    S = np.column_stack([u2, v2]) @ np.linalg.inv(np.column_stack([u, v]))
    D = np.eye(3)
    D[1:, 1:] = S
    D[0, 1:] = -blue_dark * BLUE      # Y' = Y - k (chroma . blue): blue darker, orange lighter
    return Ai @ D @ A


def mono(r, g, b):
    v = np.array([r, g, b], float); v /= v.sum()
    return np.tile(v, (3, 1))


# id (no spaces, the settings file), label (<= 14, the menu), tag (<= 4, the HUD), L, tone hint
LOOKS = [
    ("Off", "Off", "", np.eye(3), ""),
    # warm golden skin, muted olive greens, soft
    ("Portra400", "Portra 400", "P400",
     look(skin=(6, 1.05), foliage=(18, 0.70)), "contrast -1, sharpness -1"),
    # saturated warm yellows, yellow-green foliage
    ("Gold200", "Kodak Gold", "GOLD",
     look(skin=(12, 1.14), foliage=(26, 0.95), blue_dark=-0.05), "contrast 0"),
    # punchy consumer film: everything up, slightly warm
    ("Ultramax", "Ultramax 400", "UMAX",
     look(skin=(6, 1.18), foliage=(10, 1.10), blue_dark=0.0), "contrast +1"),
    # deep reds, cool greens, dark blue skies
    ("Kodachrome", "Kodachrome 64", "K64",
     look(skin=(-4, 1.16), foliage=(-10, 0.92), blue_dark=0.20), "contrast +1"),
    # clean neutral skin, cyan-leaning greens, saturated deep blues
    ("Ektachrome", "Ektachrome", "E100",
     look(skin=(0, 1.00), foliage=(-14, 1.20), blue_dark=0.12), "contrast +1"),
    # very saturated, magenta-red, deep blues
    ("Velvia", "Velvia 50", "V50",
     look(skin=(-6, 1.22), foliage=(-6, 1.30), blue_dark=0.15), "contrast +2"),
    # magenta-leaning skin, teal-green foliage (Fuji consumer negative)
    ("Superia", "Superia 400", "SUP",
     look(skin=(-12, 1.00), foliage=(-24, 1.15)), "contrast 0"),
    # pastel: soft skin, minty cyan greens, light blues
    ("Pro400H", "Pro 400H", "400H",
     look(skin=(-2, 0.80), foliage=(-30, 0.80), blue_dark=-0.08), "contrast -2"),
    # Fuji Classic Negative: red-magenta skin, yellow-olive greens, desaturated, darker blues
    ("ClassicNeg", "Classic Neg", "CNEG",
     look(skin=(-4, 1.05), foliage=(20, 0.70), blue_dark=0.12), "contrast +1"),
    # tungsten film by day: red-magenta skin, strong teal-cyan greens, cool and moody
    ("Cinestill", "CineStill 800T", "800T",
     look(skin=(-5, 1.10), foliage=(-28, 0.85), blue_dark=-0.10), "contrast 0"),
    ("TealOrange", "Teal Orange", "TEAL",
     look(skin=(4, 1.40), foliage=(-35, 0.60)), "contrast +1"),
    ("Bleach", "Bleach Bypass", "BLCH",
     look(skin=(0, 0.50), foliage=(0, 0.45), blue_dark=0.10), "contrast +2"),
    ("TriX", "Tri-X 400", "TRIX", mono(0.36, 0.54, 0.10), "contrast +2"),
    ("HP5", "HP5 Plus", "HP5", mono(0.30, 0.59, 0.11), "contrast 0"),
    ("AcrosR", "Acros Red", "ACRR", mono(0.60, 0.37, 0.03), "contrast +1"),
    ("Ortho", "Ortho", "ORTH", mono(0.00, 0.62, 0.38), "contrast +1"),
]

# White-balance shift per look in recipe steps (R, B), done on the camera's WB gains (1 % a
# raw step, about 3-4 % in the JPEG): the recipes' "WB R+2 B-4" and the stocks' casts. Looks not listed have none.
TINT = {
    "Portra400": (2, -4), "Gold200": (3, -5), "Ultramax": (1, -2), "Kodachrome": (2, -4),
    "Ektachrome": (-1, 1), "Superia": (-1, 1), "Pro400H": (-1, 2), "ClassicNeg": (1, -1),
    "Cinestill": (-3, 5),
}

CAM = np.array([0xB5, -0x1C, -0x19, -0x1C, 0xC0, -0x24, 0x01, -0x44, 0xC3]).reshape(3, 3)
PALETTE = {  # linear RGB test colours: what each look does to them
    "skin": [0.80, 0.50, 0.38], "foliage": [0.22, 0.42, 0.10], "sky": [0.30, 0.50, 0.90],
    "red": [0.70, 0.10, 0.08], "yellow": [0.85, 0.75, 0.10], "teal": [0.10, 0.45, 0.45],
}


def q12(L):
    """Q12 with each row summing to exactly 4096; rounding goes into the row's largest entry, so
    identical rows (mono) stay identical."""
    q = np.rint(L * ONE).astype(int)
    for r in range(3):
        q[r, np.argmax(np.abs(q[r]))] += ONE - q[r].sum()
    return q


def describe(L):
    out = []
    for name, rgb in PALETTE.items():
        c0, c = chroma_of(rgb), chroma_of(L @ np.array(rgb))
        dh = np.degrees(np.arctan2(c[1], c[0]) - np.arctan2(c0[1], c0[0]))
        dh = ((dh + 180) % 360 - 180) * toward_yellow(unit(c0))
        y0, y = w @ rgb, w @ (L @ np.array(rgb))
        out.append(f"{name} {dh:+4.0f}y x{np.linalg.norm(c)/np.linalg.norm(c0):.2f} Y{y/y0:.2f}")
    return ", ".join(out)


def distance(L1, L2):
    """Mean chroma difference over the palette, relative to the colours' own chroma."""
    d = [np.linalg.norm(chroma_of(L1 @ np.array(p)) - chroma_of(L2 @ np.array(p))) /
         np.linalg.norm(chroma_of(p)) for p in PALETTE.values()]
    return float(np.mean(d))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else None
    rows, worst = [], 0
    for ident, label, tag, L, tone in LOOKS:
        assert len(label) <= 14 and len(tag) <= 4 and " " not in ident and len(ident) <= 14
        assert np.allclose(L.sum(1), 1.0)
        q = q12(L)
        m = np.abs(q @ CAM / ONE).max()
        worst = max(worst, m)
        rows.append((ident, label, tag, q, tone, m))
        print(f"{label:15s} max 0x{int(m):X}  {describe(L)}")
    colour = [(lb, L) for _, lb, _, L, _ in LOOKS[1:] if not np.allclose(L[0], L[1])]
    pairs = sorted((distance(a[1], b[1]), a[0], b[0]) for i, a in enumerate(colour)
                   for b in colour[i + 1:])
    print("closest pairs:", "; ".join(f"{a}/{b} {d:.2f}" for d, a, b in pairs[:4]))
    lines = [
        "/* Generated by sdk/projects/main/tools/film_looks.py: do not edit. */",
        "/* Q12 (4096 = 1.0), row major, rows sum to 4096 (white stays white). */",
        f"#define MAIN_FILM_N {len(rows)}",
        "static const char *const main_film_ids[MAIN_FILM_N] = {",
        *[f'\t"{r[0]}",' for r in rows], "};",
        "static const char *const main_film_labels[MAIN_FILM_N] = {",
        *[f'\t"{r[1]}",' for r in rows], "};",
        "static const char *const main_film_tags[MAIN_FILM_N] = {",
        *[f'\t"{r[2]}",' for r in rows], "};",
        "/* white-balance shift in recipe steps (1 % raw each): R, B */",
        "static const int8_t main_film_tint[MAIN_FILM_N][2] = {",
        *[f"\t{{ {TINT.get(r[0], (0, 0))[0]}, {TINT.get(r[0], (0, 0))[1]} }},\t/* {r[1]} */"
          for r in rows], "};",
        "static const int16_t main_film_mat[MAIN_FILM_N][9] = {",
    ]
    for ident, label, tag, q, tone, m in rows:
        lines.append(f"\t{{ {', '.join(str(v) for v in q.ravel())} }},"
                     f"\t/* {label}: x cam max 0x{int(m):X}{'; ' + tone if tone else ''} */")
    lines.append("};")
    if out:
        open(out, "w").write("\n".join(lines) + "\n")
    print(f"worst |coef| after a camera matrix: 0x{int(worst):X} (camera's own: 0xC3, "
          f"tested on the camera: 0xF6)")


main()
