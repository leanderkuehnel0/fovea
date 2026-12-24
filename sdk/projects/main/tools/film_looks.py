"""Film looks for the fovea main plugin: generates sdk/projects/main/main_film_looks.h, the look
bank's contents (main_film_bank.h). A built FOVEA.BIN can get other looks without the toolchain
(py/fovea/looks.py: `fovea looks set`, the manager app); records() gives the looks as the bank
stores them.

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

A look can also be fitted (fit): each palette colour gets a target (hue turn toward a reference
colour, saturation and luminance factors, weight), and each row of L is the weighted least-squares
answer with its sum held at exactly 1.0. For looks whose skies and skin move independently
(Classic Chrome recipes), which the two-hue form cannot express. A matrix cannot reach every
target at once: the generator prints what it got.

GRAIN is each look's recipe grain, used while option "Film grain" is "Look" (main_grain.c).

HALATION is each look's halation, the red glow film without an anti-halation layer puts around
lights and bright edges, used while option "Halation" is "Look" (main_halation.c, on the raw image
of stills).

WB is a look's fixed white balance, a colour temperature in K: while option "Film WB" is "Look",
each pass gets the body's white-balance gains at that temperature in place of the camera's own
(auto or preset), mixed in by "Film strength" (main_film_wb, main_rbswap_hook.c; the body's table
is fovea_img_wb). The look's TINT and "Film warmth" then shift those. Looks not listed keep the
camera's.

CHROME is a recipe's Color Chrome Effect and Color Chrome FX Blue (0 Off, 1 Weak, 2 Strong):
- Color Chrome Effect darkens saturated colours, which a matrix cannot do (it is not linear). The
  plugin lifts the camera's R, G and B curves alike and lowers its brightness curve to match, so
  greys stay put and saturated colours come out darker (main_rgb_px.h, main_curve.c), on stills
  while option "Film tone" is "Look".
- FX Blue darkens blues only. Separate channel curves cannot do that without tinting greys, so it
  goes into the matrix: the fitted sky's luminance factor is FX_BLUE_SKY_Y[level]. None: a look()
  look whose blue_dark does it.

TONING is a look's tint of the shadows and/or highlights, which only the R, G and B curves can put
(main_rgb_px.h: per channel offsets peaking at 1/3 and 2/3 of the full scale, black and white
kept), on stills while option "Film tone" is "Look", scaled by "Film strength". Each direction's
luminance (BT.601) is 0, so greys change hue, not brightness.

The intent of each look follows popular film-simulation recipes (Fuji X Weekly and others) and
the stocks they imitate. A matrix cannot do tone or grain. A look's tone (sharpness, contrast,
saturation: the picture mode's -2..+2; nf "off": noise filter Off, the only value known) replaces
the picture mode's in each pass while option "Film tone" is "Look" (main_rbswap_hook.c); fields
left out stay the camera's. highlight and shadow (Fuji steps, tenths allowed) reshape the camera's
brightness curve on stills (main_curve.c, main_curve_px.h: 3 % of the full scale per step at
2/3 and 1/3), not in live view. A recipe's H/S are combined with its Fuji film simulation's own
curve relative to the camera's Natural, an estimate: Classic Chrome H 0 S +1, Classic Negative
H +1 S +1.5, Nostalgic Neg. H -0.5 S +0.5, Eterna H -1.5 S -1.5; a DR200 setting counts as H -1,
DR400 as H -2. Clarity has no counterpart.

MAPPED looks come from a Lightroom preset, fitted by lr_fit.py to before/after pairs, or from a
LUT (.cube), fitted by lut_fit.py (tools/looks/<file>.json): the matrix, and maps of the R, G and B curves' outputs and of the
brightness curve's output (65 points each, x = 16 i of the 10-bit full scale), on stills while
option "Film tone" is "Look", scaled by "Film strength" (main_rgb_px.h). Such a look has no
highlight/shadow, Color Chrome or toning: the maps hold its whole tone.

Run from the repository root:
    uv run --no-project --with numpy python -I sdk/projects/main/tools/film_looks.py \
        sdk/projects/main/main_film_looks.h
"""
import json
import os
import re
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


PALETTE = {  # linear RGB test colours: what each look does to them
    "skin": [0.80, 0.50, 0.38], "foliage": [0.22, 0.42, 0.10], "sky": [0.30, 0.50, 0.90],
    "red": [0.70, 0.10, 0.08], "yellow": [0.85, 0.75, 0.10], "teal": [0.10, 0.45, 0.45],
}

CYAN, ORANGE, YELLOW_RGB, MAGENTA = [0.0, 1.0, 1.0], [1.0, 0.5, 0.0], [1.0, 1.0, 0.0], [1.0, 0.0, 1.0]


def fit(targets):
    """targets: palette name -> (degrees, toward rgb, saturation factor, Y factor, weight)."""
    X, T, W = [], [], []
    for name, (deg, ref, sat, yf, wt) in targets.items():
        p = np.array(PALETTE[name], float)
        c, r = chroma_of(p), unit(chroma_of(ref))
        sign = 1.0 if c[0] * r[1] - c[1] * r[0] > 0 else -1.0
        t = Ai @ np.concatenate([[(w @ p) * yf], sat * rot(sign * deg) @ c])
        n = np.linalg.norm(p)
        X.append(p / n)
        T.append(t / n)
        W.append(np.sqrt(wt))
    Xw, Tw = np.array(X) * np.array(W)[:, None], np.array(T) * np.array(W)[:, None]
    # minimise |Xw l - Tw[:, r]|^2 subject to sum(l) = 1 (Lagrange)
    K = np.block([[2 * Xw.T @ Xw, np.ones((3, 1))], [np.ones((1, 3)), np.zeros((1, 1))]])
    return np.array([np.linalg.solve(K, np.concatenate([2 * Xw.T @ Tw[:, r], [1.0]]))[:3]
                     for r in range(3)])


# Color Chrome Effect and FX Blue levels per recipe look (0 Off, 1 Weak, 2 Strong); others 0, 0
CHROME = {"ReggiePortra": (2, 1), "ReggieSuperia": (2, 2), "Vision250D": (2, 0),
          "Cinestill": (2, 1), "Kodachrome": (2, None), "Velvia": (2, None),
          "Ektachrome": (1, None), "Ektar100": (2, None)}
FX_BLUE_SKY_Y = (1.00, 0.94, 0.84)

# Toning per look: part -> (direction, percent of the full scale at the bump's peak)
# hues after the luminance is taken out: warm 37 degrees, cool 210, cyan 200, magenta 300
TONE_DIRECTIONS = {"warm": (1.0, 0.25, -1.0), "cool": (-1.0, 0.0, 1.0), "cyan": (-1.0, 0.33, 1.0),
                   "magenta": (1.0, -1.0, 1.0)}
TONING = {
    "Kodachrome": {"highlight": ("warm", 1.5)},	# golden highlights
    "Velvia": {"shadow": ("magenta", 1.5)},	# its magenta-leaning shadows
    "Ektachrome": {"shadow": ("cool", 1.2)},	# clean, cool shadows
    # cyan shadows, warm highlights: the CineStill presets' grading (shadows 195-210 degrees,
    # highlights 20-50), "shadows lean cyan, not blue" (FujiRecipes)
    "Cinestill": {"shadow": ("cyan", 1.5), "highlight": ("warm", 1.0)},
}
Y601 = np.array([0.299, 0.587, 0.114])


def tone_offsets(direction, pct):
    """Per mille offsets of R, G, B: the direction with its luminance taken out, the largest
    channel at pct %."""
    d = np.array(TONE_DIRECTIONS[direction], float)
    d -= Y601 @ d	# the weights sum to 1: luminance 0
    d *= pct * 10 / np.abs(d).max()
    return [int(round(v)) for v in d]


def toning_row(ident):
    t = TONING.get(ident, {})
    row = []
    for part in ("shadow", "highlight"):
        row += tone_offsets(*t[part]) if part in t else [0, 0, 0]
    assert set(t) <= {"shadow", "highlight"} and all(-100 <= v <= 100 for v in row), ident
    return row


def chrome_of(ident):
    return CHROME.get(ident, (0, 0))


def fx_blue_sky_y(ident):
    return FX_BLUE_SKY_Y[chrome_of(ident)[1]]


def mono(r, g, b):
    v = np.array([r, g, b], float); v /= v.sum()
    return np.tile(v, (3, 1))


# id (no spaces, the settings file), label (<= 14, the menu), tag (<= 4, the HUD), L, tone
LOOKS = [
    ("Off", "Off", "", np.eye(3), {}),
    # warm golden skin, muted olive greens, soft
    ("Portra400", "Portra 400", "P400",
     look(skin=(6, 1.05), foliage=(18, 0.70)), dict(contrast=-1, sharpness=-1)),
    # Reggie Ballesteros' Portra recipe (Fuji X Weekly 2022: Classic Chrome, Color +2, Color
    # Chrome Effect Strong, CC FX Blue Weak, WB Auto R+2 B-4, Highlight -1, Shadow -1, Sharpness
    # -2, NR -4, Grain Weak Small): Classic Chrome's cyan, muted skies and olive greens at near
    # normal saturation; skin's hue is left to the recipe's WB shift (TINT). Color Chrome Effect
    # and FX Blue as CHROME. Tone: Classic Chrome (H 0 S +1) with H -1 S -1
    ("ReggiePortra", "Reggie Portra", "RPOR",
     fit({"skin": (0, ORANGE, 1.02, 1.04, 4), "foliage": (14, YELLOW_RGB, 0.72, 0.97, 3),
          "sky": (10, CYAN, 0.80, fx_blue_sky_y("ReggiePortra"), 3),
          "red": (0, YELLOW_RGB, 0.98, 0.97, 2),
          "yellow": (4, ORANGE, 0.92, 1.00, 1), "teal": (0, CYAN, 0.85, 0.98, 1)}),
     dict(contrast=0, sharpness=-2, saturation=0, nf="off", highlight=-1.0, shadow=0.0)),
    # saturated warm yellows, yellow-green foliage
    ("Gold200", "Kodak Gold", "GOLD",
     look(skin=(12, 1.14), foliage=(26, 0.95), blue_dark=-0.05), dict(contrast=0)),
    # punchy consumer film: everything up, slightly warm
    ("Ultramax", "Ultramax 400", "UMAX",
     look(skin=(6, 1.18), foliage=(10, 1.10), blue_dark=0.0), dict(contrast=1)),
    # deep reds, cool greens, dark blue skies; Color Chrome Strong (dense reds), golden highlights
    # (TONING)
    ("Kodachrome", "Kodachrome 64", "K64",
     look(skin=(-4, 1.16), foliage=(-10, 0.92), blue_dark=0.20), dict(contrast=1)),
    # clean neutral skin, cyan-leaning greens, saturated deep blues; Color Chrome Weak, cool shadows
    ("Ektachrome", "Ektachrome", "E100",
     look(skin=(0, 1.00), foliage=(-14, 1.20), blue_dark=0.12), dict(contrast=1)),
    # Kodak Ektar 100: the finest-grain colour negative and the most vivid: punchy reds and oranges
    # (skin turns ruddy), saturated greens, deep blue skies, a little contrast; Color Chrome Strong
    ("Ektar100", "Ektar 100", "EKTR",
     look(skin=(-2, 1.22), foliage=(4, 1.18), blue_dark=0.15), dict(contrast=1)),
    # very saturated, magenta-red, deep blues; Color Chrome Strong (slide film's density),
    # magenta-leaning shadows
    ("Velvia", "Velvia 50", "V50",
     look(skin=(-6, 1.22), foliage=(-6, 1.30), blue_dark=0.15), dict(contrast=2)),
    # magenta-leaning skin, teal-green foliage (Fuji consumer negative)
    ("Superia", "Superia 400", "SUP",
     look(skin=(-12, 1.00), foliage=(-24, 1.15)), dict(contrast=0)),
    # Reggie Ballesteros' Superia recipe (Fuji X Weekly 2026: Classic Negative, Color +1, Color
    # Chrome Effect Strong, CC FX Blue Strong, WB Auto R+1 B-3, Highlight -2, Shadow -1, Sharpness
    # -2, NR -4, Grain Strong Large): "more Fujicolor-like", moodier and more contrasty than his
    # Portra, rich skin. Deep blue skies (FX Blue), richer skin and reds, muted greens without
    # Classic Negative's olive turn. Color Chrome Effect and FX Blue as CHROME. Tone: Classic
    # Negative (H +1 S +1.5) with H -2 S -1
    ("ReggieSuperia", "Reggie Superia", "RSUP",
     fit({"skin": (4, MAGENTA, 1.06, 1.03, 4), "foliage": (2, CYAN, 0.88, 1.00, 3),
          "sky": (8, CYAN, 1.02, fx_blue_sky_y("ReggieSuperia"), 5),
          "red": (2, MAGENTA, 1.04, 1.00, 1),
          "yellow": (8, ORANGE, 0.94, 1.00, 1), "teal": (0, CYAN, 1.02, 0.95, 1)}),
     dict(contrast=0, sharpness=-2, saturation=0, nf="off", highlight=-1.0, shadow=0.5)),
    # pastel: soft skin, minty cyan greens, light blues
    ("Pro400H", "Pro 400H", "400H",
     look(skin=(-2, 0.80), foliage=(-30, 0.80), blue_dark=-0.08), dict(contrast=-2)),
    # Fuji Classic Negative: red-magenta skin, yellow-olive greens, desaturated, darker blues
    ("ClassicNeg", "Classic Neg", "CNEG",
     look(skin=(-4, 1.05), foliage=(20, 0.70), blue_dark=0.12), dict(contrast=1)),
    # Fuji X Weekly's CineStill 800T (X-Trans V, 2024: Eterna, Color +4, Color Chrome Effect
    # Strong, CC FX Blue Weak, WB Fluorescent 3 R-6 B-4, DR400, Highlight 0, Shadow +2, Sharpness
    # -3, NR -4, Clarity -5, Grain Strong Large; the author's pick after dark over his 2026 v2):
    # Vision3 500T without its remjet. Eterna's palette at Color +4: near normal saturation, greens
    # turned teal and muted, skies toward cyan, slightly pink skin, deep reds, sodium-lamp yellows
    # toward orange, rich teal shadows. Tone: Eterna (H -1.5 S -1.5) and DR400 (H -2) with H 0
    # S +2, Color Chrome Effect and FX Blue as CHROME. Checked on 2026-12-21 against 15 recipes
    # (Fuji X Weekly, FujiRecipes, Ricoh, Sony, OM), two Lightroom presets and the film's
    # descriptions (CineStill, Kodak, reviews), four changes:
    # - White balance fixed at 3200 K (WB), the film's own tungsten balance, not the camera's auto
    #   WB with R-4 B+3, which kept white white in any light. 9 of the recipes fix it between
    #   3200 and 4500 K (the X Weekly author calls Fluorescent 3 "about 4000K"; the Ricoh recipe's
    #   3800 K); "the white-balance is doing 80% of the lifting" (FujiRecipes). At 3200 K every
    #   source warmer than tungsten (sodium lamps, warm bulbs) glows amber and every cooler one
    #   (LEDs, neon, fluorescent, the sky) goes cyan: the teal/orange split of the film at night,
    #   daylight strongly blue (Kodak and CineStill: an 85 filter for daylight). 3800 K (the first
    #   choice) pushed both toward orange: in a 3300-3600 K room it came out warmer than the
    #   camera's auto WB (macula, E-M10, camera 2026-12-21). TINT R-2 on top: the recipes shift R
    #   by -1..-8 (6 of the 9), B by -4..+2 (left at 0)
    # - halation Medium (HALATION): CineStill calls the film "particularly sensitive";
    #   spektrafilm models its remjet-free halation at about 20x normal Vision3, red-orange
    # - toning: cyan shadows and warm highlights (TONING), as both presets grade them
    # - shadow -0.5, not the recipe's +0.5: the presets fade the blacks (output 12-20 of 255); the
    #   curve keeps black at 0, so a softer toe is the nearest it gets. Highlight -3.5 stays soft
    ("Cinestill", "CineStill 800T", "800T",
     fit({"skin": (4, MAGENTA, 1.02, 1.02, 4), "foliage": (24, CYAN, 0.80, 0.97, 3),
          "sky": (10, CYAN, 0.92, fx_blue_sky_y("Cinestill"), 4),
          "red": (2, MAGENTA, 1.06, 0.97, 2),
          "yellow": (6, ORANGE, 1.00, 1.00, 3), "teal": (0, CYAN, 1.05, 0.97, 1)}),
     dict(contrast=0, sharpness=-2, saturation=0, nf="off", highlight=-3.5, shadow=-0.5)),
    # Fuji X Weekly's Kodak Vision3 250D v2 (2023: Nostalgic Neg., Color -1, Color Chrome Effect
    # Strong, CC FX Blue Off, WB Fluorescent 1 R-5 B0, DR200, Highlight +4, Shadow +3, Sharpness
    # -2, NR -4, Clarity -2, Grain Strong Small): the motion-picture daylight stock, amber-leaning
    # skin and reds, olive greens, muted cyan skies, a little desaturated. The fixed Fluorescent 1
    # white balance with R-5 is a cool cyan cast on daylight: R-3 B-1 on the camera's own WB
    # (an estimate: Fluorescent 1 warms and adds magenta, R-5 takes much red). Tone: Nostalgic
    # Neg. (H -0.5 S +0.5) with H +4 S +3, DR200 (H -1); Color Chrome Effect as CHROME
    ("Vision250D", "Vision3 250D", "250D",
     fit({"skin": (6, YELLOW_RGB, 0.96, 1.03, 4), "foliage": (10, YELLOW_RGB, 0.80, 1.00, 3),
          "sky": (8, CYAN, 0.82, fx_blue_sky_y("Vision250D"), 3),
          "red": (6, YELLOW_RGB, 0.92, 1.00, 2),
          "yellow": (8, ORANGE, 0.98, 1.00, 1), "teal": (0, CYAN, 0.86, 1.00, 1)}),
     dict(contrast=0, sharpness=-2, saturation=0, nf="off", highlight=2.5, shadow=3.0)),
    # A Lightroom preset (Exposure +0.75, Contrast +58, Highlights -58, Shadows +37, Blacks +78, a
    # matte point curve, Temp -7 Tint +14, Vibrance +21 Saturation +33, HSL muting every hue and
    # greens most, Aqua toward blue, colour grading magenta shadows / teal mids / pink highlights)
    # as Lightroom renders it on E-PL3 JPEGs: pink-magenta, bright, lifted blacks, muted greens.
    # Fitted (MAPPED); its Clarity -23 and Texture -4 as sharpness -1, its vignette (-18) left out.
    # The fit's camera model assumes contrast 0 and saturation 0, so the look sets them
    ("RoseMatte", "Rose Matte", "ROSE", "map:rose_matte", dict(contrast=0, sharpness=-1, saturation=0)),
    # A Lightroom preset (Exposure +1.15, Contrast -37, Highlights -75, Shadows +34, Whites +20,
    # Blacks +60, a matte point curve topping out at 237, Temp +15 Tint +39, Vibrance -3 Saturation
    # +87, HSL purple to blue, colour grading yellow mids / violet highlights, Grain 72) as
    # Lightroom renders it on E-PL3 JPEGs: greys go coral pink, warm light amber, blacks lifted.
    # Fitted (MAPPED); its Clarity -65 and Dehaze -15 as sharpness -2. Saturation +87 lifts
    # near-greys more than the matrix and maps can (the fit's weakest part).
    ("CoralHaze", "Coral Haze", "CORL", "map:coral_haze", dict(contrast=0, sharpness=-2, saturation=0)),
    # A Lightroom "90s" preset (Exposure +0.18, Contrast -16, Highlights -54, Shadows +23, Whites +16,
    # Blacks -21, a soft S point curve and R, G, B curves (blue's top at 240), Temp +18 Tint +18,
    # Vibrance +14 Saturation -16, HSL muting reds and oranges, colour grading olive shadows / blue
    # mids / gold highlights and global, Grain 46, Vignette -23) as Lightroom renders it on E-PL3
    # JPEGs: warm, muted, brown-pink. Fitted (MAPPED) with the chart at 0.3: its Dehaze -25 and
    # Highlights/Shadows adapt per image, and the chart pulled the dark photos too bright. Its
    # Clarity -18 and Texture -12 against Sharpening +38: sharpness 0. Its vignette (corners about
    # -63/255) left out.
    ("Nineties", "Nineties", "90S", "map:nineties", dict(contrast=0, sharpness=0, saturation=0)),
    # A Lightroom "OK Computer" preset (Contrast -12, Highlights -18, Shadows +30, Whites +22,
    # Blacks -12, a point curve lifting black to 12, Vibrance -18 Saturation -12, HSL muting every
    # hue (yellow -55, purple and magenta -50) and lifting their luminance, colour grading cyan
    # shadows 205/18, mids 185/10 and highlights 195/12, Dehaze -8) as Lightroom renders it on
    # E-PL3 JPEGs: cold, cyan-grey, muted, warm lights neutral. Fitted (MAPPED) with the chart at
    # 0.3, as Nineties; its Clarity -12 and Texture -5 leave sharpness at 0. No grain or vignette.
    ("ColdStatic", "Cold Static", "COLD", "map:cold_static", dict(contrast=0, sharpness=0, saturation=0)),
    ("TealOrange", "Teal Orange", "TEAL",
     look(skin=(4, 1.40), foliage=(-35, 0.60)), dict(contrast=1)),
    ("Bleach", "Bleach Bypass", "BLCH",
     look(skin=(0, 0.50), foliage=(0, 0.45), blue_dark=0.10), dict(contrast=2)),
    # Kodak Aerochrome III 1443, the false-colour infrared film, through the usual yellow filter:
    # its layers see infrared, red and green and print them red, green and blue. The camera sees
    # no infrared; it stands in what foliage (which reflects infrared strongly) has more of than
    # sky has, weighted to red as red dyes, brick and wood reflect infrared too: IR = 1.0 R +
    # 0.7 G - 0.7 B (1.0 on white). Green out takes a little G with the R (0.85 R + 0.15 G), so
    # orange things come out orange-yellow, not lime. So foliage goes crimson to purple, skies deep
    # blue, red and orange things yellow, skin pale peach, greys stay grey. A contrasty, saturated
    # reversal film with an anti-halation layer: no halation
    ("Aerochrome", "Aerochrome", "AERO",
     np.array([[1.0, 0.7, -0.7], [0.85, 0.15, 0.0], [0.0, 0.7, 0.3]]),
     dict(contrast=1, saturation=1)),
    ("TriX", "Tri-X 400", "TRIX", mono(0.36, 0.54, 0.10), dict(contrast=2)),
    ("HP5", "HP5 Plus", "HP5", mono(0.30, 0.59, 0.11), dict(contrast=0)),
    ("AcrosR", "Acros Red", "ACRR", mono(0.60, 0.37, 0.03), dict(contrast=1)),
    ("Ortho", "Ortho", "ORTH", mono(0.00, 0.62, 0.38), dict(contrast=1)),
]

# White-balance shift per look in recipe steps (R, B), done on the camera's WB gains or the look's
# fixed white balance (WB) (1 % a raw step, about 3-4 % in the JPEG): the recipes' "WB R+2 B-4"
# and the stocks' casts. Looks not listed have none.
TINT = {
    "Portra400": (2, -4), "Gold200": (3, -5), "Ultramax": (1, -2), "Kodachrome": (2, -4),
    "Ektachrome": (-1, 1), "Superia": (-1, 1), "Pro400H": (-1, 2), "ClassicNeg": (1, -1),
    "Cinestill": (-2, 0), "ReggiePortra": (2, -4), "ReggieSuperia": (1, -3),
    "Vision250D": (-3, -1),
}

# Fixed white balance per look in K (WB, MAIN_FILM_WB_MIN..MAX): the recipes that set a colour
# temperature instead of auto. Looks not listed keep the camera's.
WB = {"Cinestill": 3200}
WB_RANGE = range(2000, 14001)

# Recipe grain per look (main_grain.c levels: 0 Off, 1 Weak, 2 Medium, 3 Strong), used while
# option "Film grain" is "Look"; (level, size) also sets the size ("fine": the recipes' Small,
# "coarse": Large), else the "Grain size" option's stays.
GRAIN = {
    "Off": 0, "Portra400": 1, "ReggiePortra": (1, "fine"), "ReggieSuperia": (3, "coarse"),
    "Vision250D": (3, "fine"),
    "Gold200": 1, "Ultramax": 2, "Kodachrome": 1,
    "Ektachrome": 1, "Ektar100": (1, "fine"), "Velvia": 0, "Superia": 2, "Pro400H": 1, "ClassicNeg": 1, "Cinestill": (3, "coarse"),
    "RoseMatte": 0, "CoralHaze": (3, "coarse"), "Nineties": (2, "coarse"), "ColdStatic": 0, "TealOrange": 1, "Bleach": 2, "Aerochrome": 2, "TriX": 3, "HP5": 2, "AcrosR": 1, "Ortho": 2,
}

# Halation per look (main_halation.c levels: 0 Off, 1 Weak, 2 Medium, 3 Strong), used while option
# "Halation" is "Look". CineStill 800T is Vision3 500T without its remjet backing: the stock known
# for it. Looks not listed have none (modern stocks have an anti-halation layer).
HALATION = {"Cinestill": 2}

LOOKS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "looks")
MAP_N = 65          # entries of a map (main_rgb_px.h MAIN_RGB_MAP_N)
MAP_CHANNELS = "rgby"
MAPPED = {}         # look id -> its fit (tools/looks JSON: maps {r, g, b, y: MAP_N 10-bit values})


def resolve(ident, L):
    """A look's matrix; "map:<file>" reads a fitted look (lr_fit.py) and records its maps."""
    if isinstance(L, str):
        d = json.load(open(os.path.join(LOOKS_DIR, L[4:] + ".json")))
        maps = d["maps"]
        assert all(len(maps[c]) == MAP_N and all(0 <= v <= 1023 for v in maps[c]) and
                   all(b >= a for a, b in zip(maps[c], maps[c][1:])) for c in MAP_CHANNELS), ident
        MAPPED[ident] = d
        L = np.array(d["matrix"], float)
        L += (1.0 - L.sum(1, keepdims=True)) * np.eye(3)    # rows sum to exactly 1.0
    return L

CAM = np.array([0xB5, -0x1C, -0x19, -0x1C, 0xC0, -0x24, 0x01, -0x44, 0xC3]).reshape(3, 3)


TONE_FIELDS = ("sharpness", "contrast", "saturation", "nf")  # main_rbswap.h order
CURVE_FIELDS = ("highlight", "shadow")
CURVE_NONE = 0x7F
TONE_KEEP = 0x7F
NF = {"off": -2}  # fovea_body.h FOVEA_IMG_NF_OFF; the other noise filter values are unmeasured


def curve_row(tone):
    """Highlight and shadow in tenths of a step, CURVE_NONE for a look without a curve."""
    if not any(f in tone for f in CURVE_FIELDS):
        return [CURVE_NONE, CURVE_NONE]
    row = [int(round(10 * tone.get(f, 0.0))) for f in CURVE_FIELDS]
    assert all(-40 <= v <= 40 for v in row), tone
    return row


def tone_row(tone):
    assert set(tone) <= set(TONE_FIELDS) | set(CURVE_FIELDS), tone
    row = []
    for f in TONE_FIELDS:
        v = tone.get(f)
        if v is None:
            row.append(TONE_KEEP)
        elif f == "nf":
            row.append(NF[v])
        else:
            assert v in range(-2, 3), (f, v)
            row.append(v)
    return row


def tone_text(tone):
    return ", ".join(f"{f} {v:+d}" if isinstance(v, int) and v
                     else f"{f} {v:+.1f}" if isinstance(v, float) else f"{f} {v}"
                     for f, v in tone.items())


def chrome_text(ident):
    cce, blue = chrome_of(ident)
    names = ("Off", "Weak", "Strong")
    if blue is None:
        return f": CCE {names[cce]}, FX Blue in blue_dark"
    return f": CCE {names[cce]}, FX Blue {names[blue]}" if cce or blue else ""


def grain_of(ident):
    """(level, size code) of a look's recipe grain: size 0 fine, 1 coarse, 0xFF the option's."""
    g = GRAIN[ident]
    level, size = g if isinstance(g, tuple) else (g, None)
    return level, {"fine": 0, "coarse": 1, None: 0xFF}[size]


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


BANK_H = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "main_film_bank.h")
KNOT_STEP = (MAP_N - 1) // 16   # map points per knot: the fits' 17 knots at x = 64 k


def bank_limits():
    """MAIN_FILM_CAP, MAIN_FILM_MAP_CAP and MAIN_FILM_KNOTS from main_film_bank.h."""
    text = open(BANK_H).read()
    return [int(re.search(rf"#define {n}\s+(\d+)", text).group(1))
            for n in ("MAIN_FILM_CAP", "MAIN_FILM_MAP_CAP", "MAIN_FILM_KNOTS")]


def unclip(m):
    """The 17 knots a 65-point map was interpolated from (lr_fit.py: linearly, then clipped to
    0..1023), so that main_film_maps (interpolate, then clamp) gives the points back: every
    KNOT_STEP-th point, but a knot clipped to 0 or 1023 next to an unclipped one continues the line
    through their segment's unclipped points, or, where all of them are clipped, the next
    segment's line, at least as far as keeps them clipped. Only for fits written before lr_fit.py
    kept its knots."""
    k = [float(v) for v in m[::KNOT_STEP]]
    n = len(k)
    clipped = [not 0 < m[KNOT_STEP * j] < 1023 for j in range(n)]
    for j in (j for j in range(n) if clipped[j]):
        low = m[KNOT_STEP * j] <= 0
        for o in (o for o in (j - 1, j + 1) if 0 <= o < n and not clipped[o]):
            d = 1 if o > j else -1
            seg = [(t / KNOT_STEP, m[KNOT_STEP * j + d * t]) for t in range(1, KNOT_STEP)]
            est = [(v - k[o] * t) / (1 - t) for t, v in seg if 0 < v < 1023]
            if est:
                k[j] = sum(est) / len(est)
            else:
                oo = 2 * o - j
                if 0 <= oo < n and not clipped[oo]:
                    k[j] = 2 * k[o] - k[oo]
                edge = 1 - 1 / KNOT_STEP    # the point next to knot o, as a fraction from j
                bound = (0 - k[o] * edge) / (1 - edge) if low else (1023 - k[o] * edge) / (1 - edge)
                k[j] = min(k[j], bound) if low else max(k[j], bound)
            break
    return [int(np.floor(v)) if v < 0 else int(np.ceil(v)) if v > 1023 else int(round(v))
            for v in k]


def knots(d):
    """A fitted look's maps as the bank keeps them: the fit's 17 knots per channel, unclipped."""
    if "knots" in d:
        return [list(d["knots"][c]) for c in MAP_CHANNELS]
    return [unclip(d["maps"][c]) for c in MAP_CHANNELS]


def map_points(k):
    """main_film_maps: the 65 points between a channel's knots, clamped."""
    out = []
    for i in range(MAP_N):
        a = k[i // KNOT_STEP]
        f = i % KNOT_STEP
        y = ((KNOT_STEP - f) * a + f * k[i // KNOT_STEP + 1] + 2) >> 2 if f else a
        out.append(min(max(y, 0), 1023))
    return out


def record(ident, label, tag, q, tone, maps=None, grain=None, halation=0, chrome=(0, 0),
           toning=None, tint=(0, 0), wb=0):
    """A look as the bank stores it (main_film_bank.h, py/fovea/looks.py's Look)."""
    level, size = grain if grain is not None else (0, 0xFF)
    assert len(label) <= 14 and len(tag) <= 4 and re.fullmatch(r"[A-Za-z0-9_-]{1,14}", ident)
    return {"id": ident, "label": label, "tag": tag, "mat": [int(v) for v in q.ravel()],
            "tint": list(tint), "grain": level, "grain_size": size, "halation": halation,
            "cce": chrome[0], "tones": tone_row(tone), "curves": curve_row(tone),
            "toning": toning or [0] * 6, "maps": maps, "wb": wb}


def fitted_record(ident, label, tag, path, tone=None, grain=0):
    """A look fitted by lr_fit.py or lut_fit.py (its tools/looks JSON) as a bank record; the fit's
    camera model assumes contrast and saturation 0, so tone sets them."""
    d = json.load(open(path))
    L = np.array(d["matrix"], float)
    L += (1.0 - L.sum(1, keepdims=True)) * np.eye(3)
    q = q12(L)
    assert np.abs(q @ CAM / ONE).max() <= 0xFE + 1, ident
    return record(ident, label, tag, q, tone or dict(contrast=0, sharpness=0, saturation=0),
                  maps=knots(d), grain=(grain, 0xFF))


def build(verbose=False):
    """LOOKS resolved: (ident, label, tag, Q12 matrix, tone, worst |coef|) per look."""
    rows = []
    for ident, label, tag, L, tone in LOOKS:
        L = resolve(ident, L)
        assert len(label) <= 14 and len(tag) <= 4 and " " not in ident and len(ident) <= 14
        assert np.allclose(L.sum(1), 1.0) and grain_of(ident)[0] in range(4)
        cce, blue = chrome_of(ident)
        assert cce in range(3) and (blue is None or blue in range(3))
        assert HALATION.get(ident, 0) in range(4)
        assert WB.get(ident, 0) == 0 or WB[ident] in WB_RANGE, ident
        assert ident not in MAPPED or (curve_row(tone) == [CURVE_NONE, CURVE_NONE] and cce == 0
                                       and toning_row(ident) == [0] * 6), ident
        q = q12(L)
        m = np.abs(q @ CAM / ONE).max()
        rows.append((ident, label, tag, q, tone, m))
        if verbose:
            print(f"{label:15s} max 0x{int(m):X}  {describe(L)}"
                  f"{'  (maps)' if ident in MAPPED else ''}")
    return rows


def records():
    """Every look of LOOKS as the bank stores it, in LOOKS order (Off first)."""
    return [record(ident, label, tag, q, tone, maps=knots(MAPPED[ident]) if ident in MAPPED else None,
                   grain=grain_of(ident),
                   halation=HALATION.get(ident, 0), chrome=chrome_of(ident),
                   toning=toning_row(ident), tint=TINT.get(ident, (0, 0)), wb=WB.get(ident, 0))
            for ident, label, tag, q, tone, _ in build()]


def c_str(s):
    assert all(32 <= ord(ch) < 127 and ch not in '"\\' for ch in s), s
    return f'"{s}"'


def header(recs, notes):
    """main_film_looks.h: the bank's initializer (main_film_bank.c) with recs in it."""
    cap, map_cap, nk = bank_limits()
    mapped = [r for r in recs if r["maps"]]
    assert recs[0]["id"] == "Off" and len(recs) <= cap and len(mapped) <= map_cap, \
        f"{len(recs)} looks (cap {cap}), {len(mapped)} fitted (cap {map_cap})"
    assert all(len(m) == nk for r in mapped for m in r["maps"])
    looks = []
    for r in recs:
        mi = mapped.index(r) if r["maps"] else -1
        fields = [c_str(r["id"]), c_str(r["label"]), c_str(r["tag"]),
                  "{ %d, %d }" % tuple(r["tint"]), str(r["grain"]), str(r["grain_size"]),
                  str(r["halation"]), str(r["cce"]),
                  "{ %s }" % ", ".join(map(str, r["tones"])),
                  "{ %s }" % ", ".join(map(str, r["curves"])),
                  "{ %s }" % ", ".join(map(str, r["toning"])), str(mi), str(r["wb"]),
                  "{ %s }" % ", ".join(map(str, r["mat"]))]
        looks.append(f"\t\t{{ {', '.join(fields)} }},\t/* {notes.get(r['id'], '')} */"
                     if notes.get(r["id"]) else f"\t\t{{ {', '.join(fields)} }},")
    lines = [
        "/* Generated by sdk/projects/main/tools/film_looks.py: do not edit. */",
        "/* The build's looks in the bank (main_film_bank.h); py/fovea/looks.py can put others into",
        "   a built FOVEA.BIN. Matrices Q12 (4096 = 1.0), rows sum to 4096 (white stays white). */",
        f"#define MAIN_FILM_BUILD_N {len(recs)}",
        "#ifdef MAIN_FILM_BANK_DEFINE",
        "const struct main_film_bank main_film_bank = {",
        "\t.magic = MAIN_FILM_BANK_MAGIC,",
        f"\t.n = {len(recs)}, .cap = MAIN_FILM_CAP, .map_cap = MAIN_FILM_MAP_CAP,"
        " .knots = MAIN_FILM_KNOTS,",
        "\t.look_size = sizeof(struct main_film_look),",
        "\t.cfg_max = &fovea_cfg_main_film_id.max,",
        "\t.ids = {", *[f"\t\tmain_film_bank.looks[{i}].id," for i in range(cap)], "\t},",
        "\t.labels = {", *[f"\t\tmain_film_bank.looks[{i}].label," for i in range(cap)], "\t},",
        "\t/* id, label, tag, tint R B, grain, grain size, halation, Color Chrome, tone (sharpness,",
        "\t   contrast, saturation, noise filter), curve (highlight, shadow), toning, map, white",
        "\t   balance (K, 0 the camera's), matrix */",
        "\t.looks = {", *looks, "\t},",
        "\t/* fitted maps: R, G, B, then brightness, 10-bit at x = 64 k */",
        "\t.maps = {",
        *[f"\t\t{{\t/* {r['label']} */" + "".join(
            f"\n\t\t\t{{ {', '.join(map(str, m))} }}," for m in r["maps"]) + "\n\t\t},"
          for r in mapped],
        "\t},",
        "};",
        "#endif",
    ]
    return "\n".join(lines) + "\n"


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else None
    rows = build(verbose=True)
    worst = max(r[5] for r in rows)
    colour = [(r[1], r[3] / ONE) for r in rows[1:] if not np.allclose(r[3][0], r[3][1])]
    pairs = sorted((distance(a[1], b[1]), a[0], b[0]) for i, a in enumerate(colour)
                   for b in colour[i + 1:])
    print("closest pairs:", "; ".join(f"{a}/{b} {d:.2f}" for d, a, b in pairs[:4]))
    for ident, d in MAPPED.items():   # the knots give back the fit's 65 points
        dev = max(abs(a - b) for k, c in zip(knots(d), MAP_CHANNELS)
                  for a, b in zip(map_points(k), d["maps"][c]))
        assert dev <= 2, (ident, dev)
    notes = {r[0]: f"x cam max 0x{int(r[5]):X}{'; ' + tone_text(r[4]) if r[4] else ''}"
             f"{chrome_text(r[0])}" for r in rows}
    text = header(records(), notes)
    if out:
        open(out, "w").write(text)
    cap, map_cap, _ = bank_limits()
    print(f"{len(rows)} looks of {cap}, {len(MAPPED)} fitted of {map_cap}")
    print(f"worst |coef| after a camera matrix: 0x{int(worst):X} (camera's own: 0xC3, "
          f"tested on the camera: 0xF6)")


if __name__ == "__main__":
    main()
