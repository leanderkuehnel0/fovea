# devmon1: the dev monitor (E-M10 II)

The dev monitor library (`sdk/lib/devmon_*.c`, reference `sdk/docs/devmon.md`) and the settings page
that holds its options, nothing else. The camera opens the access point `FOVEA-DEV` (WPA2,
passphrase from `FOVEA_DEVMON_KEY` at build time, else the public default `fovea-devmon`) 15 s
after the start and serves the framed protocol v1 on port 5555; the PC drives it with `fovea dev`.

```sh
FOVEA_DEVMON_KEY=... uv run fovea plugin build sdk/projects/devmon1 -t em10ii --isa-check
# FOVEA.BIN to the card root by hand; Sleep Off; lever ON; PC joins FOVEA-DEV (docs/devmon.md 10)
uv run fovea dev wait --connect wlan0
uv run fovea dev ping
uv run fovea dev read 0xA0021000 0x100000 -o dram.bin --timing
uv run fovea dev log -f
uv run fovea tp build -t em10ii --slot 0 sdk/tp/examples/peek.c -o build/tp
uv run fovea dev exec build/tp/peek.bin --arg 0x60021020
uv run fovea dev put notes.txt FOVEA.DAT && uv run fovea dev get FOVEA.DAT -o back.txt
uv run fovea dev put build/em10ii/FOVEA.BIN FOVEA.TST   # a test build: the loader runs it once
uv run fovea dev keys "MENU 500 DOWN 300 OK HALF:1500"
uv run fovea dev poweroff      # or, after WRITE or TPRUN: uv run fovea dev power off (relay)
```

`FOVEA.BIN` is never written or deleted by the monitor: the stable image is installed by hand.
main with the monitor, for a remote-controlled demo: `fovea plugin build sdk/projects/main -t em10ii
--with devmon`.

Options (Custom menu K, Eye-Fi row): `Wi-Fi monitor` (`devmon.ap`, default on) and `Power-off test`
(`devmon.off`, default off: the power-off sequence at 585 s). Every step goes to `C:\FOVEA.LOG`.
