# PyInstaller spec of the fovea manager app. From the repository root, after building the plugin
# (uv run fovea plugin build sdk/projects/main -t epl3):
#     uv run --extra manager --with pyinstaller pyinstaller packaging/manager.spec --noconfirm
# writes dist/fovea-manager/ (Windows, Linux) or dist/fovea manager.app (macOS). The bundle keeps
# the files it carries at their checkout paths (py/fovea/sdk.py FOVEA_ROOT).
import sys
from pathlib import Path

ROOT = Path(SPECPATH).parent
TOOLS = ROOT / "sdk/projects/main/tools"
PLUGIN = ROOT / "sdk/projects/main/build/epl3/FOVEA.BIN"
if not PLUGIN.is_file():
    sys.exit(f"{PLUGIN} missing: uv run fovea plugin build sdk/projects/main -t epl3")

datas = [
    (str(PLUGIN), "sdk/projects/main/build/epl3"),
    (str(TOOLS / "lr_fit.py"), "sdk/projects/main/tools"),
    (str(TOOLS / "lut_fit.py"), "sdk/projects/main/tools"),
    (str(ROOT / "toolchain/cflags"), "toolchain"),
    (str(ROOT / "LICENSE"), "."),
]
for f in sorted((ROOT / "sdk/arch").glob("*/target.toml")):
    datas.append((str(f), str(f.parent.relative_to(ROOT))))
for f in sorted((ROOT / "sdk/arch").glob("*/loader/patch.toml")):
    datas.append((str(f), str(f.parent.relative_to(ROOT))))

a = Analysis(
    [str(ROOT / "packaging/manager_entry.py")],
    # the converters are loaded from their files at run time: analyse them for their imports
    pathex=[str(ROOT / "py"), str(TOOLS)],
    hiddenimports=["lr_fit", "lut_fit"],
    datas=datas,
    excludes=["tkinter", "matplotlib", "IPython", "pytest"],
)
pyz = PYZ(a.pure)
exe = EXE(pyz, a.scripts, [], exclude_binaries=True, name="fovea-manager", console=False,
          upx=False)
coll = COLLECT(exe, a.binaries, a.datas, name="fovea-manager", upx=False)
if sys.platform == "darwin":
    app = BUNDLE(coll, name="fovea manager.app", bundle_identifier="io.github.fovea.manager",
                 info_plist={"NSHighResolutionCapable": True, "CFBundleShortVersionString":
                             "0.1.0", "NSRemovableVolumesUsageDescription":
                             "fovea manager writes the firmware update and fovea to the SD card."})
