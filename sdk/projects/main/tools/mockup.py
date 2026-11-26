"""Clean, modern mockups of photos: the picture centred on a plain card with a soft shadow, and the
shot's details underneath. Left: the film look (or the camera) and the camera and lens. Right: focal
length, aperture, shutter speed and ISO, then the date and the exposure compensation.

The film look is the ImageDescription the main plugin writes (main_exif.c: "Reggie Portra 70%"); a
camera's default description ("OLYMPUS DIGITAL CAMERA") is left out, as is any value the camera
recorded as 0 (a manual lens without the plugin's "Lens focal"). EXIF comes from exiftool, which
also reads the Olympus maker note's lens name; without exiftool, Pillow's EXIF is used.

    uv run --no-project --with pillow python -I sdk/projects/main/tools/mockup.py \\
        PHOTO.JPG [MORE.JPG | DIR ...] [-o OUTDIR] [--theme light|dark] [--aspect auto|1:1|4:5|...]
        [--width 2400] [--no-shadow]

Each photo becomes OUTDIR/<name>_mockup.jpg (default OUTDIR: ./mockups); the photos are not
changed.
"""
import argparse
import datetime
import json
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageOps

THEMES = {
    "light": {"bg": (244, 243, 239), "text": (28, 28, 30), "muted": (142, 142, 147),
              "shadow": 70},
    "dark": {"bg": (18, 18, 18), "text": (242, 242, 242), "muted": (142, 142, 147),
             "shadow": 160},
}
# camera defaults for ImageDescription: not a film look
DEFAULT_DESCRIPTIONS = {"OLYMPUS DIGITAL CAMERA", "SONY DSC", "DIGITAL CAMERA", "DCIM", ""}
# (path, how to pick a weight): a variable font by variation name, a collection by style name
FONTS = [
    ("/System/Library/Fonts/SFNS.ttf", "variable"),
    ("/System/Library/Fonts/HelveticaNeue.ttc", "collection"),
    ("/System/Library/Fonts/Helvetica.ttc", "collection"),
    ("/Library/Fonts/Arial.ttf", "single"),
    ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "single"),
]
# style names to look for per weight, in order (a collection's faces)
WEIGHT_STYLES = {
    "Regular": ("Regular", "Roman", "Book"),
    "Medium": ("Medium", "Regular"),
    "Semibold": ("Semibold", "SemiBold", "Bold"),
}


@dataclass
class Shot:
    camera: str = ""
    lens: str = ""
    look: str = ""
    exposure: list = field(default_factory=list)	# "50mm", "f/1.8", "1/250s", "ISO 200"
    extra: list = field(default_factory=list)	# date, exposure compensation


def fmt_focal(v):
    return f"{v:g}mm" if v else ""


def fmt_aperture(v):
    return f"f/{v:g}" if v else ""


def fmt_shutter(t):
    if not t:
        return ""
    if t < 1:
        d = 1 / t
        return f"1/{round(d)}s" if d >= 3 else f"{t:.1f}s"
    return f"{t:g}s"


def fmt_ev(v):
    if abs(v) < 0.05:
        return ""
    return f"{v:+.1f} EV".replace("-", "−")


def fmt_date(s):
    try:
        d = datetime.datetime.strptime(str(s)[:19], "%Y:%m:%d %H:%M:%S")
    except ValueError:
        return ""	# unset clocks write 0000:00:00
    return f"{d.day} {d.strftime('%b %Y')}"


def fmt_camera(make, model):
    make, model = (make or "").strip(), (model or "").strip()
    brand = make.split()[0].title() if make else ""
    if brand and brand.lower() in model.lower():
        return model
    return f"{brand} {model}".strip()


def num(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return 0.0


def shot_from(tags):
    """A Shot from numeric tag values (exiftool -n names)."""
    look = str(tags.get("ImageDescription") or "").strip()
    if look.upper() in DEFAULT_DESCRIPTIONS:
        look = ""
    iso = int(num(tags.get("ISO")))
    exposure = [fmt_focal(num(tags.get("FocalLength"))), fmt_aperture(num(tags.get("FNumber"))),
                fmt_shutter(num(tags.get("ExposureTime"))), f"ISO {iso}" if iso else ""]
    extra = [fmt_date(tags.get("DateTimeOriginal", "")),
             fmt_ev(num(tags.get("ExposureCompensation")))]
    lens = str(tags.get("LensModel") or tags.get("Lens") or "").strip()
    return Shot(camera=fmt_camera(tags.get("Make"), tags.get("Model")),
                lens="" if lens.lower() in ("", "none", "unknown") else lens, look=look,
                exposure=[e for e in exposure if e], extra=[e for e in extra if e])


TAGS = ["Make", "Model", "LensModel", "Lens", "FocalLength", "FNumber", "ExposureTime", "ISO",
        "ExposureCompensation", "DateTimeOriginal", "ImageDescription"]


def read_exiftool(paths):
    """{path: tags} through exiftool, or None without it."""
    exe = shutil.which("exiftool")
    if not exe:
        return None
    cmd = [exe, "-json", "-n", "-charset", "utf8", *(f"-{t}" for t in TAGS), "--",
           *map(str, paths)]
    out = subprocess.run(cmd, capture_output=True, text=True)
    if not out.stdout.strip():
        return None
    return {str(Path(d["SourceFile"]).resolve()): d for d in json.loads(out.stdout)}


def read_pillow(im):
    """Numeric tags from Pillow's EXIF (no maker note, so no Olympus lens name)."""
    ex = im.getexif()
    sub = ex.get_ifd(0x8769)
    ids = {"Make": (ex, 271), "Model": (ex, 272), "ImageDescription": (ex, 270),
           "ExposureTime": (sub, 33434), "FNumber": (sub, 33437), "ISO": (sub, 34855),
           "DateTimeOriginal": (sub, 36867), "ExposureCompensation": (sub, 37380),
           "FocalLength": (sub, 37386), "LensModel": (sub, 42036)}
    tags = {}
    for name, (ifd, tag) in ids.items():
        v = ifd.get(tag)
        if v is not None:
            tags[name] = v.strip("\0 ") if isinstance(v, str) else v
    return tags


class Fonts:
    """The first installed font of FONTS at a weight and size (Pillow's own as the last resort)."""

    def __init__(self):
        self.found = next(((p, k) for p, k in FONTS if Path(p).exists()), None)
        self.cache = {}

    def get(self, weight, size):
        key = (weight, size)
        if key not in self.cache:
            self.cache[key] = self._load(weight, size)
        return self.cache[key]

    def _load(self, weight, size):
        if not self.found:
            return ImageFont.load_default(size)
        path, kind = self.found
        if kind == "variable":
            f = ImageFont.truetype(path, size)
            try:
                f.set_variation_by_name(weight)
            except (OSError, ValueError):
                pass
            return f
        if kind == "collection":
            faces = []
            for i in range(32):
                try:
                    faces.append(ImageFont.truetype(path, size, index=i))
                except OSError:
                    break
            for style in WEIGHT_STYLES[weight]:
                for f in faces:
                    if f.getname()[1] == style:
                        return f
            return faces[0]
        return ImageFont.truetype(path, size)


def parse_aspect(s):
    if s == "auto":
        return None
    w, h = (float(x) for x in s.split(":"))
    return w / h


def layout_text(fonts, shot, box_w, scale):
    """Fonts and lines for the band, shrunk until the left and right columns fit side by side."""
    left1 = shot.look or shot.camera
    left2 = " · ".join(x for x in ((shot.camera if shot.look else ""), shot.lens) if x)
    right1 = "   ".join(shot.exposure)
    right2 = "   ".join(shot.extra)
    for step in range(12):
        k = scale * (0.92 ** step)
        big, small = max(8, round(k * 0.024)), max(6, round(k * 0.0165))
        f1, f1r = fonts.get("Semibold", big), fonts.get("Medium", big)
        f2 = fonts.get("Regular", small)
        lw = max(f1.getlength(left1), f2.getlength(left2))
        rw = max(f1r.getlength(right1), f2.getlength(right2))
        if lw + rw + big * 2 <= box_w:
            break
    return {"f1": f1, "f1r": f1r, "f2": f2, "big": big, "small": small,
            "left": (left1, left2), "right": (right1, right2)}


def mockup(path, tags, out_dir, theme, aspect, width, shadow):
    src = Image.open(path)
    icc = src.info.get("icc_profile")
    if tags is None:
        tags = read_pillow(src)
    shot = shot_from(tags)
    im = ImageOps.exif_transpose(src).convert("RGB")
    t = THEMES[theme]

    margin = round(width * 0.06)
    band = round(width * 0.13)
    box_w = width - 2 * margin
    if aspect is None:
        iw, ih = box_w, round(im.height * box_w / im.width)
        height = margin + ih + band
    else:
        height = round(width / aspect)
        area_h = height - margin - band
        k = min(box_w / im.width, area_h / im.height)
        iw, ih = round(im.width * k), round(im.height * k)
    x0 = (width - iw) // 2
    # a fixed aspect: the photo and its text centred together (the band's padding falls below)
    y0 = max(margin, (height - ih - band) // 2) if aspect else margin
    im = im.resize((iw, ih), Image.LANCZOS)

    card = Image.new("RGB", (width, height), t["bg"])
    if shadow:
        blur = max(4, round(width * 0.012))
        sh = Image.new("L", (width, height), 0)
        ImageDraw.Draw(sh).rectangle(
            (x0 + blur // 2, y0 + blur, x0 + iw - blur // 2, y0 + ih + blur), fill=t["shadow"])
        sh = sh.filter(ImageFilter.GaussianBlur(blur))
        card.paste(Image.new("RGB", (width, height), (0, 0, 0)), (0, 0), sh)
    card.paste(im, (x0, y0))

    fonts = Fonts()
    L = layout_text(fonts, shot, iw, width)
    d = ImageDraw.Draw(card)
    top = y0 + ih + round(band * 0.30)
    line2 = top + round(L["big"] * 1.45)
    left1, left2 = L["left"]
    right1, right2 = L["right"]
    d.text((x0, top), left1, font=L["f1"], fill=t["text"])
    d.text((x0, line2), left2, font=L["f2"], fill=t["muted"])
    xr = x0 + iw
    d.text((xr, top), right1, font=L["f1r"], fill=t["text"], anchor="ra")
    d.text((xr, line2), right2, font=L["f2"], fill=t["muted"], anchor="ra")

    out = out_dir / f"{path.stem}_mockup.jpg"
    if out.resolve() == path.resolve():
        raise SystemExit(f"{out}: would overwrite the photo")
    card.save(out, quality=95, subsampling=0, icc_profile=icc)
    return out, shot


def photos(args):
    for a in args:
        p = Path(a)
        if p.is_dir():
            yield from sorted(q for q in p.iterdir()
                              if q.suffix.lower() in (".jpg", ".jpeg") and not q.name.startswith("."))
        elif p.is_file():
            yield p
        else:
            print(f"{a}: no such file or directory", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("photos", nargs="+", help="JPEG files or directories of them")
    ap.add_argument("-o", "--out", default="mockups", help="output directory (default ./mockups)")
    ap.add_argument("--theme", choices=sorted(THEMES), default="light")
    ap.add_argument("--aspect", default="auto",
                    help="card aspect w:h (e.g. 1:1, 4:5, 3:2), or auto: the photo's own plus margins")
    ap.add_argument("--width", type=int, default=2400, help="card width in pixels (default 2400)")
    ap.add_argument("--no-shadow", action="store_true", help="no shadow under the photo")
    args = ap.parse_args()

    files = list(photos(args.photos))
    if not files:
        raise SystemExit("no photos")
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    meta = read_exiftool(files)
    if meta is None:
        print("exiftool not found: Pillow's EXIF only (no Olympus lens name)", file=sys.stderr)
    aspect = parse_aspect(args.aspect)
    for f in files:
        tags = meta.get(str(f.resolve()), {}) if meta is not None else None
        out, shot = mockup(f, tags, out_dir, args.theme, aspect, args.width, not args.no_shadow)
        detail = " | ".join(x for x in (shot.look, shot.camera, shot.lens, " ".join(shot.exposure))
                            if x)
        print(f"{out}: {detail}")


main()
