/* USB and card state for the E-PL3 (README, Startup and USB boots). */
#include <fovea.h>

/* Key code "UsbC" (GIO key kind 1): plugging the cable in switched the camera on. */
#define FOVEA_EPL3_POWERON_USB 0x400u
/* GIO key "UsbC": ui_key_get_state returns 0 while the cable is in. */
#define FOVEA_EPL3_KEY_USB 0x400u

int fovea_usb_attached(void)
{
	return *(volatile uint32_t *)FW_POWERON_FACTOR == FOVEA_EPL3_POWERON_USB;
}

/* The firmware's own test, pcsub_is_usb_connected 0x6EE194E8. */
bool fovea_usb_cable_present(void)
{
	return fw_ui_key_get_state(FOVEA_EPL3_KEY_USB) == 0;
}

bool fovea_card_mounted(void)
{
	return *(volatile uint16_t *)FW_FAT_MOUNTED == 1;
}
