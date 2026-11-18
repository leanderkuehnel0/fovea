/* Dev monitor (E-M10 II, docs/devmon.md): a headless Wi-Fi access point and a TCP monitor on CPU1
   that a PC drives with `fovea dev`. Opt-in: a plugin links it by listing [capabilities.devmon]
   in plugin.toml. Its options (devmon.ap, devmon.off) are on the settings page. */
#ifndef FOVEA_DEVMON_H
#define FOVEA_DEVMON_H

/* Starts the monitor's CPU0 task; call once from plugin_main after fovea_log_init and
   fovea_cfg_init. The task id or < 0. */
int fovea_devmon_start(void) FOVEA_CPU0_ONLY("fovea_devmon_start");

#endif
