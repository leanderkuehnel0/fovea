/*
 * MySet (sdk/projects/main/main_myset.c on sdk/lib/myset.c) in the GDB simulator, with the real cfg library (card gate
 * closed: profiles live in RAM) and fw.S here: the SettingController's stock methods are mocks at
 * their real addresses, the slot words are RAM holding the stock values, and the "firmware" calls
 * through the slot words with `calls` as the menu does. Checks: the three slots are replaced at
 * start; a successful save, clear or load reaches the profile of its bank in the plugin task, a
 * refused one does not; the button function's press and release (cmd 1 and 2) go back to the
 * options before the press; "Follow MySet" off changes nothing; the remap loads a mapped position's
 * Myset once the physical dial (the dial reader's reading, found by its poll handler) has rested
 * 500 ms (while the camera's mode display still shows: it refuses after, camera logs 2026-12-06),
 * sets the Myset's mode option as a dial key level if the key ring is empty, sets the camera's
 * dial snapshot back to the physical position once the dial has held still 1 s and the ring is
 * empty (so turning to the mode a Myset set is seen), ignores readings between positions, does
 * not retry a refusal and never loads an empty Myset.
 * plugin_main sets sim_exit_code to 0 or 1 + the number of the first failed check.
 */
#include <fovea.h>
#include <cfg.h>
#include <myset.h>

#define SIM_GUI_SUPER (*(volatile uint8_t *)0x60702278u)
#define SIM_GUI_STATE (*(volatile uint8_t *)0x60702279u)
#define SIM_DISPLAY 0x1Du
#define SIM_RING_WR (*(volatile uint32_t *)0x60551674u)
#define SIM_SNAPSHOT (*(volatile uint8_t *)0x60551919u)
#define SIM_DIAL_RAW1 (*(volatile uint8_t *)0x60551924u)	/* dial_raw[1]: the dial on channel 1 */
#define SIM_DIAL_POLL1_HANDLER (*(volatile uint32_t *)(0x6055192Cu + 52u + 0x20u))
#define SIM_DIAL_TABLE ((volatile uint32_t *)0x6E91453Cu)
#define BIT_M 0x02u			/* positions: bit n is mode_dial_table[n] */
#define BIT_S 0x04u
#define BIT_A 0x08u
#define BIT_P 0x10u
#define SIM_TIMER (*(volatile uint32_t *)0x98900074u)
#define SIM_PSW_IE 0x800u
#define SIM_LIVE 0x02u
#define SIM_MENU 0x03u
#define SLOT_SAVE (*(volatile uint32_t *)0x6EE3F5D0u)
#define SLOT_CLEAR (*(volatile uint32_t *)0x6EE3F5D4u)
#define SLOT_LOAD (*(volatile uint32_t *)0x6EE3F5D8u)
#define STOCK_SAVE 0x6EB8D82Au
#define STOCK_CLEAR 0x6EB8D017u
#define STOCK_LOAD 0x6EB8D499u
#define BAD_BANK 0xF0000016u
#define BUSY 0xF0000058u

#define CHECK(n, cond)				\
	do {					\
		if (!(cond) && !first_fail)	\
			first_fail = (n);	\
	} while (0)

enum { SAVES, SAVE_BANK, CLEARS, LOADS, LOAD_BANK, LOAD_CMD, RESULT, CLEAR_BANK };

volatile uint32_t mreg[5];
volatile uint32_t mock_psw = SIM_PSW_IE, mock_masks;
volatile uint32_t mock_usb_key = 1;	/* 1 = no USB cable */
volatile uint32_t mock_purges;
volatile uint32_t mock_my[8];
uint32_t sim_exit_code = 99;

static uint32_t first_fail;
static uint32_t sim_ctl[4] = { FW_SETTING_CTL_VTABLE };
static uint32_t sim_dial = 1;			/* P */
static uint32_t sim_registered[4] = { 1, 1, 1, 0 };	/* Myset4 empty */
static uint32_t sim_dials_set, sim_dial_code, sim_dial_level;

void main_myset_start(void);
void main_myset_tick(void);
extern int32_t main_myset_follow;
extern const struct fovea_cfg_opt fovea_cfg_main_myset_follow, fovea_cfg_main_myset_a,
	fovea_cfg_main_myset_s, fovea_cfg_main_myset_m, fovea_cfg_main_myset_mode2;

/* a profiled option */
FOVEA_CFG_GROUP(sim_grp, "T", 1);
FOVEA_CFG_INT(sim_val, "t.val", "Val", &sim_grp, 0, 0, 100, 1);

/* --- mocks (fw.S forwards here; registers in mreg: A0, A1, D0, D1, SP) --- */

uint32_t c_setting_get(void)
{
	uint32_t id = mreg[2] & 0xFFFF;

	return id >= 1003 && id <= 1006 ? sim_registered[id - 1003] : 0;
}

uint32_t c_api_modedial_get(void)
{
	return sim_dial;
}

/* ui_key_inject_level(code@D0, level@D1): queued (0); the dial moves later, when the test plays
   the camera's key task */
uint32_t c_ui_key_inject_level(void)
{
	sim_dials_set++;
	sim_dial_code = mreg[2];
	sim_dial_level = mreg[3];
	return 0;
}

uint32_t c_setting_ctl_get(void)
{
	return (uint32_t)sim_ctl;
}

uint32_t c_sprintf(void)
{
	return 0;
}

uint32_t c_rpc_fopen(void)
{
	return 0;
}

uint32_t c_rpc_fclose(void)
{
	return 0;
}

uint32_t c_rpc_fread(void)
{
	return (uint32_t)-1;
}

uint32_t c_rpc_fwrite(void)
{
	return 0;
}

uint32_t c_rpc_fremove(void)
{
	return (uint32_t)-1;
}

uint32_t c_malloc(void)
{
	return 0;
}

uint32_t c_free(void)
{
	return 0;
}

uint32_t c_OlyTaskSleep(void)
{
	return 0;
}

/* --- helpers --- */

static void at(uint32_t ms)
{
	SIM_TIMER = FOVEA_TIMER_MASK - ms * 1000u;
}

static void tick_at(uint32_t ms)
{
	at(ms);
	main_myset_tick();
}

/* The firmware's calls through the vtable words, as the menu and the button function make them. */
static unsigned int fw_save(unsigned int bank)
{
	return fw_call_custom_bank(SLOT_SAVE, sim_ctl, bank);
}

static unsigned int fw_clear(unsigned int bank)
{
	return fw_call_custom_bank(SLOT_CLEAR, sim_ctl, bank);
}

static unsigned int fw_load(unsigned int bank, unsigned int cmd)
{
	return fw_call_custom_load(SLOT_LOAD, sim_ctl, bank, cmd);
}

static void set(const struct fovea_cfg_opt *o, int32_t v)
{
	CHECK(99, fovea_cfg_set(o, v) == 0);
}

static void turn(uint8_t bit);

/* --- checks --- */

static void check_start(void)
{
	static const uint32_t table[8] = { 0x0A, 4, 3, 2, 1, 0x31, 0x33, 0x2A };

	SLOT_SAVE = STOCK_SAVE;
	SLOT_CLEAR = STOCK_CLEAR;
	SLOT_LOAD = STOCK_LOAD;
	for (unsigned int i = 0; i < 8; i++)
		SIM_DIAL_TABLE[i] = table[i];
	SIM_DIAL_POLL1_HANDLER = 0x6E7115E2u;	/* the dial reader on channel 1 */
	turn(BIT_P);
	SIM_GUI_SUPER = SIM_LIVE;
	at(0);
	CHECK(1, fovea_cfg_init() == FOVEA_CFG_ENOCARD);
	main_myset_start();
	CHECK(2, SLOT_SAVE != STOCK_SAVE && SLOT_CLEAR != STOCK_CLEAR && SLOT_LOAD != STOCK_LOAD);
	CHECK(3, SLOT_SAVE != SLOT_CLEAR && SLOT_LOAD != SLOT_SAVE);
	tick_at(10);	/* the dial baseline: no load at boot */
	CHECK(4, mock_my[LOADS] == 0);
}

static void check_profiles(void)
{
	/* save Myset2: the stock method runs with the bank, the profile follows in the task */
	set(&fovea_cfg_sim_val, 42);
	CHECK(10, fw_save(1) == 0 && mock_my[SAVES] == 1 && mock_my[SAVE_BANK] == 1);
	CHECK(11, !fovea_cfg_profile_has(1));
	tick_at(20);
	CHECK(12, fovea_cfg_profile_has(1) && !fovea_cfg_profile_has(0));

	/* recall it from the menu (cmd 0) */
	set(&fovea_cfg_sim_val, 7);
	CHECK(13, fw_load(1, 0) == 0 && mock_my[LOADS] == 1 && mock_my[LOAD_BANK] == 1 &&
		  mock_my[LOAD_CMD] == 0);
	tick_at(30);
	CHECK(14, sim_val == 42);

	/* a Myset without a profile changes nothing */
	set(&fovea_cfg_sim_val, 8);
	fw_load(0, 0);
	tick_at(40);
	CHECK(15, sim_val == 8);

	/* a refused save stores nothing */
	mock_my[RESULT] = BAD_BANK;
	CHECK(16, fw_save(2) == BAD_BANK && mock_my[SAVES] == 2);
	mock_my[RESULT] = 0;
	tick_at(50);
	CHECK(17, !fovea_cfg_profile_has(2));

	/* the button function: press (cmd 1) loads, release (cmd 2) goes back, in one tick */
	set(&fovea_cfg_sim_val, 5);
	fw_load(1, 1);
	fw_load(1, 2);
	CHECK(18, sim_val == 5);
	tick_at(60);
	CHECK(19, sim_val == 5);
	fw_load(1, 1);
	tick_at(70);
	CHECK(20, sim_val == 42);
	fw_load(1, 2);
	tick_at(80);
	CHECK(21, sim_val == 5);

	/* reset Myset2 */
	CHECK(22, fw_clear(1) == 0 && mock_my[CLEARS] == 1 && mock_my[CLEAR_BANK] == 1);
	tick_at(90);
	CHECK(23, !fovea_cfg_profile_has(1));

	/* not followed */
	set(&fovea_cfg_main_myset_follow, 0);
	fw_save(3);
	tick_at(100);
	CHECK(24, !fovea_cfg_profile_has(3));
	set(&fovea_cfg_main_myset_follow, 1);
}

static void turn(uint8_t bit)
{
	SIM_DIAL_RAW1 = bit;
}

static void check_remap(void)
{
	uint32_t loads;

	/* Myset2 holds sim_val 42; M -> Myset2 shot in A, A -> Myset3, S -> Myset4 (empty) */
	set(&fovea_cfg_sim_val, 42);
	fw_save(1);
	tick_at(1000);
	set(&fovea_cfg_main_myset_m, 2);
	set(&fovea_cfg_main_myset_a, 3);
	set(&fovea_cfg_main_myset_s, 4);
	set(&fovea_cfg_main_myset_mode2, FOVEA_DIAL_A);
	set(&fovea_cfg_sim_val, 9);
	loads = mock_my[LOADS];

	/* the dial to M: nothing before 500 ms, then Myset2 and its mode A */
	turn(BIT_M);
	tick_at(2000);
	tick_at(2450);
	CHECK(30, mock_my[LOADS] == loads);
	tick_at(2500);
	CHECK(31, mock_my[LOADS] == loads + 1 && mock_my[LOAD_BANK] == 1 && mock_my[LOAD_CMD] == 0);
	CHECK(32, sim_dials_set == 1 && sim_dial_code == 0x02021901u &&
		  sim_dial_level == FOVEA_DIAL_A);
	tick_at(2550);
	CHECK(33, sim_val == 42);

	/* the camera takes A over (snapshot and dial value), the dial stays on M: no choice; once
	   the dial has held still 1 s the snapshot goes back to M */
	SIM_SNAPSHOT = BIT_A;
	sim_dial = FOVEA_DIAL_A;
	tick_at(2800);
	CHECK(34, mock_my[LOADS] == loads + 1 && SIM_SNAPSHOT == BIT_A);
	tick_at(3100);
	CHECK(35, SIM_SNAPSHOT == BIT_M && mock_my[LOADS] == loads + 1);

	/* turning to A, the mode Myset2 set, is a choice: Myset3 */
	turn(BIT_A);
	tick_at(4000);
	tick_at(4500);
	CHECK(36, mock_my[LOADS] == loads + 2 && mock_my[LOAD_BANK] == 2);

	/* the key ring busy: no resync until it is empty */
	SIM_SNAPSHOT = BIT_S;
	SIM_RING_WR = 6;
	tick_at(6000);
	CHECK(37, SIM_SNAPSHOT == BIT_S);
	SIM_RING_WR = 0;
	tick_at(6100);
	CHECK(38, SIM_SNAPSHOT == BIT_A);

	/* between two positions: no change */
	turn(BIT_A | BIT_S);
	tick_at(7000);
	tick_at(8000);
	turn(BIT_A);
	tick_at(8100);
	CHECK(39, mock_my[LOADS] == loads + 2);

	/* Saved: no mode set */
	set(&fovea_cfg_main_myset_mode2, 0);
	turn(BIT_M);
	tick_at(9000);
	tick_at(9500);
	CHECK(40, mock_my[LOADS] == loads + 3 && sim_dials_set == 1);

	/* refused (display gone, shutter ready): one try, no retry */
	mock_my[RESULT] = BUSY;
	turn(BIT_A);
	tick_at(10000);
	tick_at(10500);
	tick_at(10600);
	tick_at(13000);
	mock_my[RESULT] = 0;
	CHECK(41, mock_my[LOADS] == loads + 4);

	/* an empty Myset (S -> Myset4) is not loaded */
	turn(BIT_S);
	tick_at(14000);
	tick_at(14600);
	CHECK(42, mock_my[LOADS] == loads + 4);
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	(void)load_base;
	(void)image_size;
	check_start();
	check_profiles();
	check_remap();
	sim_exit_code = first_fail ? 1 + first_fail : 0;
}
