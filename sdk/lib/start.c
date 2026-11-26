#include <fovea.h>

extern char fovea_bss_start[], fovea_bss_end[];

void fovea_start(uint32_t load_base, uint32_t image_size);

void fovea_start(uint32_t load_base, uint32_t image_size)
{
	for (char *p = fovea_bss_start; p < fovea_bss_end; p++)
		*p = 0;
	/* The PC may mount the card: no file I/O, hooks or tasks on a USB boot. */
	if (!FOVEA_RUN_ON_USB && fovea_usb_attached()) {
		fw_dbg_puts("[fovea] USB boot, plugin skipped\n");
		return;
	}
	plugin_main(load_base, image_size);
}
