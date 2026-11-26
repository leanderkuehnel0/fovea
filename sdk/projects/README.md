# Plugins

Build with `uv run fovea plugin build sdk/projects/main`.

| project | what it is |
|---|---|
| `main/` | the daily-use plugin (focus distance, depth of field, focus meter, battery percentage, Fn screenshot, R/B swap, focus peaking (E-PL3: red edges over the still live view on the rear LCD, settings page row "Peaking" Off / Low / Medium / High), pre-capture (E-M10 II: settings page row "Pre-capture", HUD tag `PRE` / `PRE!`), a manual lens and the film look in the EXIF (E-PL3: settings page rows "Lens focal" and "Lens aperture", `sdk/docs/exif.md`), settings page); reference user of the cfg, log, ui, HUD, key, shot and precap libraries; names no firmware symbol: camera state through `include/body.h`, features per body capability (`plugin.toml`), screen layout per camera in `main_layout.h`. E-M10 II: logging, the saved settings (cfg), the settings page from the Custom K Eye-Fi row (option "Log level") the battery percentage on the basic and histogram INFO screens (hidden in MENU, the Super Control Panel and playback) and under it the focus meter (fcs's fc grid read-only in S-AF, C-AF and S-AF+MF, the own contrast client in MF); no Fn override (`key` capability off) |
