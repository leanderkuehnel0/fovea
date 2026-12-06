/*
 * Myset events and the mode dial (sdk/docs/myset.md), E-PL3. The OlyShell SettingController's
 * saveCustom, clearCustom and loadCustom are vtable words (firmware.toml slots.setting_ctl_*,
 * target.toml sdk_slots); each replacement runs the stock method in the caller's task (the GUI
 * menu, the Myset button function) and queues an event when it returns 0. The queue is a ring under
 * the CPU0 interrupt mask; the plugin task empties it with fovea_myset_poll.
 */
#include "myset.h"

#define FMS_QLEN 8u
#define FMS_REGISTERED 1003u		/* setting 1003 + bank: 1 = the Myset holds settings */
#define FMS_ACTIVE 63u			/* setting: the active bank, 0 none */
#define FMS_BUSY 0xF0000058u		/* loadCustom: picture being taken or release armed */
#define FMS_DIAL 0x02021901u		/* the mode dial's key code */
#define FMS_DIAL_CHANNELS 2u		/* A/D key readers (dial_raw, dial_poll) */
#define FMS_DIAL_POLL_SIZE 52u
#define FMS_DIAL_POLL_HANDLER 0x20u

struct fms_state {
	struct fovea_myset_event q[FMS_QLEN];
	volatile uint8_t wr, rd;
	volatile struct fovea_myset_stats st;
};

static struct fms_state fms;

static void fms_note(unsigned int kind, unsigned int bank, unsigned int cmd, unsigned int r)
{
	uint32_t psw;
	uint8_t wr;

	fms.st.calls[kind]++;
	if (FOVEA_CORE_ID() != 0) {
		fms.st.cpu1++;
		return;
	}
	if (r || bank >= FOVEA_MYSET_BANKS) {
		fms.st.failed++;
		fms.st.last_fail = r;
		return;
	}
	psw = fw_psw_get();
	fw_irq_disable_all();
	wr = fms.wr;
	if ((uint8_t)(wr - fms.rd) < FMS_QLEN) {
		fms.q[wr % FMS_QLEN] = (struct fovea_myset_event){ (uint8_t)kind, (uint8_t)bank,
								   (uint8_t)cmd };
		fms.wr = wr + 1;
	} else {
		fms.st.lost++;
	}
	fw_irq_mask_restore(psw);
}

static unsigned int fms_on_save(void *ctl, unsigned int bank)
{
	unsigned int r = fw_orig_setting_ctl_save_custom(ctl, bank);

	fms_note(FOVEA_MYSET_SAVE, bank, 0, r);
	return r;
}
FOVEA_CALLBACK(custom_bank, fms_on_save);

static unsigned int fms_on_clear(void *ctl, unsigned int bank)
{
	unsigned int r = fw_orig_setting_ctl_clear_custom(ctl, bank);

	fms_note(FOVEA_MYSET_CLEAR, bank, 0, r);
	return r;
}
FOVEA_CALLBACK(custom_bank, fms_on_clear);

static unsigned int fms_on_load(void *ctl, unsigned int bank, unsigned int cmd)
{
	unsigned int r = fw_orig_setting_ctl_load_custom(ctl, bank, cmd);

	fms_note(FOVEA_MYSET_LOAD, bank, cmd, r);
	return r;
}
FOVEA_CALLBACK(custom_load, fms_on_load);

int fovea_myset_install(void)
{
	bool ok = !FOVEA_SLOT_REPLACE(setting_ctl_save_custom, fms_on_save) &&
		  !FOVEA_SLOT_REPLACE(setting_ctl_clear_custom, fms_on_clear) &&
		  !FOVEA_SLOT_REPLACE(setting_ctl_load_custom, fms_on_load);

	if (!ok) {
		fovea_slot_restore(&fovea_slot_setting_ctl_save_custom);
		fovea_slot_restore(&fovea_slot_setting_ctl_clear_custom);
		fovea_slot_restore(&fovea_slot_setting_ctl_load_custom);
		return FOVEA_MYSET_ESLOT;
	}
	fms.st.installed = true;
	return 0;
}

bool fovea_myset_poll(struct fovea_myset_event *e)
{
	uint32_t psw = fw_psw_get();
	bool any;

	fw_irq_disable_all();
	any = fms.rd != fms.wr;
	if (any)
		*e = fms.q[fms.rd++ % FMS_QLEN];
	fw_irq_mask_restore(psw);
	return any;
}

bool fovea_myset_registered(unsigned int bank)
{
	return bank < FOVEA_MYSET_BANKS && fw_setting_get(FMS_REGISTERED + bank) == 1;
}

int fovea_myset_load(unsigned int bank)
{
	void *ctl = fw_setting_ctl_get();
	unsigned int r;

	if (bank >= FOVEA_MYSET_BANKS)
		return FOVEA_MYSET_EINVAL;
	if (!ctl || fovea_rd32((uint32_t)ctl) != FW_SETTING_CTL_VTABLE)
		return FOVEA_MYSET_ECTL;
	if (!fovea_myset_registered(bank))
		return FOVEA_MYSET_EEMPTY;
	r = fms_on_load(ctl, bank, FOVEA_MYSET_RECALL);
	return !r ? 0 : r == FMS_BUSY ? FOVEA_MYSET_EBUSY : FOVEA_MYSET_EFAIL;
}

unsigned int fovea_myset_active(void)
{
	return fw_setting_get(FMS_ACTIVE);
}

unsigned int fovea_mode_dial(void)
{
	return fw_api_modedial_get() & 0xFFFFu;
}

/* The physical dial's position bit (one bit set), 0 if the reader is not found or the reading is
   not one position. */
static unsigned int fms_dial_raw(void)
{
	for (unsigned int c = 0; c < FMS_DIAL_CHANNELS; c++) {
		unsigned int raw;

		if (fovea_rd32(FW_DIAL_POLL + c * FMS_DIAL_POLL_SIZE + FMS_DIAL_POLL_HANDLER) !=
		    FW_DIAL_READER)
			continue;
		raw = fovea_rd8(FW_DIAL_RAW + 2 * c);
		return raw && !(raw & (raw - 1)) ? raw : 0;
	}
	return 0;
}

unsigned int fovea_mode_dial_physical(void)
{
	unsigned int raw = fms_dial_raw(), n = 0;

	if (!raw)
		return 0;
	while (!(raw & 1u << n))
		n++;
	return fovea_rd32(FW_MODE_DIAL_TABLE + 4 * n);
}

int fovea_mode_dial_resync(void)
{
	unsigned int raw = fms_dial_raw();
	uint32_t psw;
	int r = FOVEA_MYSET_EBUSY;

	if (!raw || fovea_rd8(FW_DIAL_SNAPSHOT) == raw)
		return 0;
	psw = fw_psw_get();
	fw_irq_disable_all();
	if (fovea_rd32(FW_KEY_RING_WR) == fovea_rd32(FW_KEY_RING_RD)) {
		fovea_wr8(FW_DIAL_SNAPSHOT, raw);
		r = 1;
	}
	fw_irq_mask_restore(psw);
	return r;
}

int fovea_mode_dial_set(unsigned int v)
{
	if (fovea_rd32(FW_KEY_RING_WR) != fovea_rd32(FW_KEY_RING_RD))
		return FOVEA_MYSET_EBUSY;
	/* the dial's level, as a step sets it; not api_modedial_set, whose store pins the dial */
	return fw_ui_key_inject_level(FMS_DIAL, v) ? FOVEA_MYSET_EFAIL : 0;
}

void fovea_myset_get_stats(struct fovea_myset_stats *st)
{
	*st = fms.st;
}
