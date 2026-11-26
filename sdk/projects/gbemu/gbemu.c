/*
 * Game Boy emulator plugin for the E-PL3: runs the cartridge image the user put on the card as
 * C:\GAME.GB or C:\GAME.ROM (a dump of a cartridge they own; nothing of any game is part of this
 * plugin) with the core in gb.h and shows it on OSD layer 1 over the live view.
 *
 * Use: the camera starts as stock. A short Fn press in live view starts the game, another one
 * pauses it and gives every key back to the camera. While it runs: arrow pad = direction keys,
 * OK = A, INFO = B, PLAY = START, DEL = SELECT. The game also stops while the camera shows anything
 * but live view (MENU still opens the menu).
 *
 * On the camera (2026-11-12): loads, plays at full speed, keys and picture right with one image
 * without a mapper (README.md). Larger images and mappers are simulator-tested only.
 *
 * Rules kept (sdk/README.md, Payload rules): the emulator runs in its own task below the watchdog's
 * priority and sleeps every frame; it writes nothing to flash, EEPROM, settings or the card (the
 * log library writes C:\FENYKL.LOG); the ROM file is read once, in one batch, behind the card gate.
 */
#include <fenykl.h>
#include <body.h>
#include <hud.h>
#include <key.h>
#include <log.h>

#include "gb.h"
#include "gb_blit.h"

#define GBE_PRIO 13		/* below the watchdog (11) and the SDK's library tasks (12) */
#define GBE_STACK 0x2000u
#define GBE_CHUNKS_MAX 256u	/* 2 MiB */
#ifndef GBE_POOL_CHUNKS
#define GBE_POOL_CHUNKS 32u	/* images up to 256 KiB live in the plugin's own .bss */
#endif
#define GBE_CARD_WAIT_MS 500
#define GBE_CARD_TRIES 40	/* 20 s for the card to mount */
#define GBE_OPEN_TRIES 3u	/* opens of the image before giving up */
#define GBE_IDLE_MS 50
#define GBE_MIN_SLEEP_MS 1	/* every frame, however late: lower tasks must run */
#define GBE_FRAME_US 16742u	/* GB_FRAME_CYCLES at 4194304 Hz */
#define GBE_SKIP_MAX 5u		/* frames in a row without drawing */
#define GBE_RESYNC_US (8u * GBE_FRAME_US)	/* further behind than this: slow motion */
#define GBE_REFRESH_ROWS 2u	/* rows of each buffer drawn again every frame (the GUI paints
				   there too): the whole picture in 72 frames */
#define GBE_SPARE_US 4000u	/* left of the frame: time to bring the hidden buffer up to date */
#define GBE_HIDDEN_WAIT 8u	/* frames it may be left behind when there is never time */
#define GBE_STATS_FIRST 120u	/* frames before the first log line */
#define GBE_STATS_EVERY 600u	/* frames between the later ones */
#define GBE_LAYER 1u
#define GBE_X ((FENYKL_DISP_W - GB_BLIT_W) / 2)
#define GBE_Y ((FENYKL_DISP_H - GB_BLIT_H) / 2)

_Static_assert(GBE_X % 4 == 0 && FENYKL_OSD_PLANE_W % 4 == 0, "the scaler writes whole words");

static FENYKL_LOG_MODULE(gbe_log, "gbemu", FENYKL_LOG_INFO);

static struct gbe_state {
	struct gb gb;
	struct gb_blit blit[2];		/* one for each buffer of the layer */
	const uint8_t *chunks[GBE_CHUNKS_MAX];
	unsigned int nchunks;
	const char *path;		/* the name the image opened under */
	uint32_t recfile;		/* the lent buffer of an image above the pool, 0 = none */
	bool loaded;
	volatile bool running;		/* the game has the keys */
	volatile uint8_t pad;		/* GB_BTN_* held; written by the key task only */
	volatile uint32_t toggle_req;	/* Fn presses */
	uint32_t toggle_done;
	int shown;			/* index of the buffer on screen at the last draw */
	uint32_t skipped;
	bool pending[2];		/* rows the core drew are not in this buffer yet */
	uint8_t refresh[2];		/* next row of each buffer to draw again anyway */
	uint8_t waited;			/* frames the hidden buffer was left behind */
	uint8_t why;			/* enum gbe_why of the last draw, for the log */
	bool by_index;			/* the shown buffer came from the GUI's draw index */
	uint32_t stats_at;		/* frames at which the next log line is due */
	/* since the last log line */
	uint32_t frames, drawn, blits, rows, flips, emu_us, blit_us, active_us, resyncs;
} gbe;

static uint32_t gbe_pool[GBE_POOL_CHUNKS * GB_ROM_CHUNK / 4];
static uint8_t gbe_ram[GB_RAM_MAX];

/* --- keys --- */

struct gbe_key {
	struct fenykl_key_handler h;
	uint8_t btn;
};

/* key task (hook): a claimed press is a held button until its release completes it */
static bool gbe_pad_claim(enum fenykl_key key, uint16_t gui, void *arg)
{
	const struct gbe_key *k = arg;

	(void)key;
	(void)gui;
	if (!gbe.running || !fenykl_gui_live_view())
		return false;
	gbe.pad |= k->btn;
	return true;
}

static void gbe_pad_on(const struct fenykl_key_event *ev, void *arg)
{
	const struct gbe_key *k = arg;

	if (ev->kind != FENYKL_KEY_PRESS)
		gbe.pad &= (uint8_t)~k->btn;
}

static bool gbe_fn_claim(enum fenykl_key key, uint16_t gui, void *arg)
{
	(void)key;
	(void)gui;
	(void)arg;
	return gbe.loaded && fenykl_gui_live_view();
}

static void gbe_fn_on(const struct fenykl_key_event *ev, void *arg)
{
	(void)arg;
	if (ev->kind == FENYKL_KEY_SHORT || ev->kind == FENYKL_KEY_LONG)
		gbe.toggle_req++;
}

#define GBE_PAD(key_, btn_)                                                         \
	{ .h = { .name = "pad", .keys = FENYKL_KEY_BIT(key_), .claim = gbe_pad_claim, \
		 .on = gbe_pad_on, .enabled = true },                               \
	  .btn = (btn_) }

/* One handler per key: a handler holds one key at a time, a game wants several. */
static struct gbe_key gbe_keys[] = {
	GBE_PAD(FENYKL_KEY_RIGHT, GB_BTN_RIGHT), GBE_PAD(FENYKL_KEY_LEFT, GB_BTN_LEFT),
	GBE_PAD(FENYKL_KEY_UP, GB_BTN_UP),	 GBE_PAD(FENYKL_KEY_DOWN, GB_BTN_DOWN),
	GBE_PAD(FENYKL_KEY_OK, GB_BTN_A),	 GBE_PAD(FENYKL_KEY_INFO, GB_BTN_B),
	GBE_PAD(FENYKL_KEY_DEL, GB_BTN_SELECT),	 GBE_PAD(FENYKL_KEY_PLAY, GB_BTN_START),
};

static struct fenykl_key_handler gbe_fn_key = {
	.name = "gbemu", .keys = FENYKL_KEY_BIT(FENYKL_KEY_FN), .claim = gbe_fn_claim,
	.on = gbe_fn_on, .enabled = true,
};

static int gbe_keys_install(void)
{
	int r = fenykl_key_add(&gbe_fn_key);

	for (unsigned int i = 0; !r && i < sizeof(gbe_keys) / sizeof(gbe_keys[0]); i++) {
		gbe_keys[i].h.arg = &gbe_keys[i];
		r = fenykl_key_add(&gbe_keys[i].h);
	}
	return r ? r : fenykl_key_install();
}

/* --- the ROM file --- */

/*
 * The image's names on the card, tried in order. The firmware takes the last three characters of
 * a dotted name as its extension (sdk/README.md, "Getting output"): "C:\GAME.GB" is looked up as
 * GAM.EGB and never opens (camera, 2026-11-11). Spelled with a trailing space the same parser
 * builds "GAME    GB ", the directory entry a PC writes for GAME.GB. GAME.ROM needs no such help.
 */
static const char *const gbe_rom_paths[] = { "C:\\GAME.GB ", "C:\\GAME.ROM" };
#define GBE_ROM_PATHS (sizeof(gbe_rom_paths) / sizeof(gbe_rom_paths[0]))

static const char gbe_no_file[] = "no GAME.GB or GAME.ROM in the card's root";

/* Which spellings open for reading, for the log: bit n = gbe_rom_paths[n], then the plain
   spelling of GAME.GB (expected not to open). */
static unsigned int gbe_probe(void)
{
	unsigned int mask = 0;

	for (unsigned int i = 0; i <= GBE_ROM_PATHS; i++) {
		void *fp = fenykl_fopen(i < GBE_ROM_PATHS ? gbe_rom_paths[i] : "C:\\GAME.GB", "r");

		if (fp) {
			fenykl_fclose(fp);
			mask |= 1u << i;
		}
	}
	return mask;
}

/* Reads the image of 4 << (header 0x148) chunks: up to GBE_POOL_CHUNKS into the pool, a larger
   one into a buffer lent from RECFILE. NULL, or why not. */
static const char *gbe_load(void)
{
	uint8_t *base = (uint8_t *)gbe_pool;
	unsigned int code, n, which = 0;
	const char *err = NULL;
	void *fp = NULL;

	if (!fenykl_card_io_allowed())
		return "card not available";
	for (; which < GBE_ROM_PATHS; which++) {
		fp = fenykl_fopen(gbe_rom_paths[which], "r");
		if (fp)
			break;
	}
	if (!fp)
		return gbe_no_file;
	gbe.path = gbe_rom_paths[which];
	/* the file server stores into DRAM: no dirty cache line of the pool may be written back
	   over it, and the image is read through the cache afterwards */
	fenykl_dcache_flush();
	if (fw_rpc_fread(FENYKL_UNCACHED(base), 1, GB_ROM_CHUNK, fp) != (int)GB_ROM_CHUNK) {
		err = "file shorter than 8 KiB";
		goto out;
	}
	code = ((const volatile uint8_t *)FENYKL_UNCACHED(base))[0x148];
	n = 4u << code;
	if (code > 6) {
		err = "ROM size code above 2 MiB";
		goto out;
	}
	if (n > GBE_POOL_CHUNKS) {
		uint32_t bytes = n * GB_ROM_CHUNK, buf;

		if (!fenykl_recfile_fits(bytes)) {
			err = "no room for the image";
			goto out;
		}
		buf = fenykl_recfile_alloc(bytes);
		if (!fenykl_dram(buf, bytes)) {
			err = "bad image buffer";
			goto out;
		}
		gbe.recfile = buf;
		for (unsigned int i = 0; i < GB_ROM_CHUNK; i += 4)
			fenykl_wr32((uint32_t)FENYKL_UNCACHED(buf) + i,
				    fenykl_rd32((uint32_t)FENYKL_UNCACHED(base) + i));
		base = (uint8_t *)(uintptr_t)fenykl_cached(buf);
	}
	for (unsigned int i = 1; i < n; i++) {
		if (!fenykl_card_io_allowed()) {
			err = "card taken away";
			goto out;
		}
		if (fw_rpc_fread(FENYKL_UNCACHED(base + i * GB_ROM_CHUNK), 1, GB_ROM_CHUNK, fp) !=
		    (int)GB_ROM_CHUNK) {
			err = "file shorter than its header says";
			goto out;
		}
		if (i % 8 == 0)
			fenykl_task_sleep(1);
	}
	for (unsigned int i = 0; i < n; i++)
		gbe.chunks[i] = base + i * GB_ROM_CHUNK;
	gbe.nchunks = n;
out:
	fenykl_fclose(fp);
	fenykl_dcache_flush();
	if (err && gbe.recfile) {
		fenykl_recfile_free(gbe.recfile);
		gbe.recfile = 0;
	}
	return err;
}

/* Waits for the card and reads the image: NULL, or why not (logged). */
static const char *gbe_load_image(void)
{
	const char *err = "card not available";

	for (unsigned int i = 0, opens = 0; i < GBE_CARD_TRIES; i++) {
		fenykl_task_sleep(GBE_CARD_WAIT_MS);
		if (fenykl_card_io_allowed()) {
			err = gbe_load();
			if (err != gbe_no_file || ++opens >= GBE_OPEN_TRIES)
				break;
			continue;
		}
		if (fenykl_card_usb_seen())
			break;
	}
	if (err)
		fenykl_log_err(&gbe_log, "%s (opens %02x)", err,
			       fenykl_card_io_allowed() ? gbe_probe() : 0);
	else
		fenykl_log_info(&gbe_log, "read %s, %u KiB (opens %02x)", gbe.path,
				gbe.nchunks * (GB_ROM_CHUNK / 1024), gbe_probe());
	return err;
}

/* The cartridge header's own checksums over the image as the emulator reads it, for the log:
   bit 0 = header (0x134..0x14C against 0x14D, the one a Game Boy checks), bit 1 = whole image
   (against 0x14E, 0x14F). */
static unsigned int gbe_checksums(void)
{
	const uint8_t *h = gbe.chunks[0];
	unsigned int x = 0, sum = 0, ok = 0;

	for (unsigned int i = 0x134; i <= 0x14C; i++)
		x = x - h[i] - 1;
	if ((x & 0xFF) == h[0x14D])
		ok |= 1;
	for (unsigned int c = 0; c < gbe.nchunks; c++) {
		const uint8_t *p = gbe.chunks[c];

		for (unsigned int i = 0; i < GB_ROM_CHUNK; i++)
			sum += p[i];
		if (c % 8 == 7)
			fenykl_task_sleep(1);
	}
	sum -= h[0x14E] + h[0x14F];
	if ((sum & 0xFFFF) == (unsigned int)(h[0x14E] << 8 | h[0x14F]))
		ok |= 2;
	return ok;
}

/* --- display --- */

/* why the game does not draw, for the log */
enum gbe_why { GBE_DRAWS, GBE_NOT_LIVE_VIEW, GBE_LAYER_HIDDEN, GBE_LAYER_BPP, GBE_NO_BUFFERS };

/* The two buffers of layer 1 through their uncached aliases and the index of the one on screen;
   -1, with *why saying why, while the game must not draw. */
static int gbe_buffers(uint32_t buf[2], unsigned int *why)
{
	uint32_t b[2], shown;

	*why = GBE_NOT_LIVE_VIEW;
	if (!fenykl_gui_live_view())
		return -1;
	*why = GBE_LAYER_HIDDEN;
	if (fenykl_osd_hide_mask() & (1u << (4 * GBE_LAYER)))
		return -1;
	*why = GBE_LAYER_BPP;
	if (fenykl_osd_bpp(GBE_LAYER) != 8)
		return -1;
	*why = GBE_NO_BUFFERS;
	b[0] = fenykl_osd_buf(GBE_LAYER, 0);
	b[1] = fenykl_osd_buf(GBE_LAYER, 1);
	if (!b[0] || !b[1])
		return -1;
	*why = GBE_DRAWS;
	buf[0] = (uint32_t)FENYKL_UNCACHED(b[0]);
	buf[1] = (uint32_t)FENYKL_UNCACHED(b[1]);
	shown = fenykl_cached(fenykl_osd_shown(GBE_LAYER));
	gbe.by_index = false;
	if (shown == fenykl_cached(b[0]))
		return 0;
	if (shown == fenykl_cached(b[1]))
		return 1;
	gbe.by_index = true; /* not one of the GUI's two buffers: the one it is not drawing into */
	return (int)((fenykl_osd_draw_buf() ^ 1u) & 1u);
}

static uint32_t *gbe_origin(uint32_t surface)
{
	return (uint32_t *)(uintptr_t)(surface + GBE_Y * FENYKL_OSD_PLANE_W + GBE_X);
}

/*
 * Shows the core's frame. The GUI flips between the layer's two buffers whenever it redraws (on
 * the camera after most key presses), and a buffer drawn into only while it was on screen would
 * then show the game as it was seconds ago. So both are kept current: the one on screen now,
 * the other one when the frame has time to `spare`, or after a few frames without. Only rows
 * that changed are drawn, plus a few every frame to repair what the GUI painted over.
 */
static void gbe_draw(bool spare)
{
	unsigned int why;
	uint32_t buf[2] = { 0, 0 }, t0;
	int shown = gbe_buffers(buf, &why);

	if (why != gbe.why) {
		/* 0 draws, 1 not live view, 2 layer hidden, 3 not 8 bpp, 4 no layer buffers */
		fenykl_log_info(&gbe_log, "draw state %u, gui %04x, shown buffer %d, by index %u", why,
				fenykl_gui_state(), shown, gbe.by_index);
		fenykl_log_info(&gbe_log, "  shown %08x, buffers %08x %08x, draw index %u",
				fenykl_osd_shown(GBE_LAYER), fenykl_osd_buf(GBE_LAYER, 0),
				fenykl_osd_buf(GBE_LAYER, 1), fenykl_osd_draw_buf());
		gbe.why = (uint8_t)why;
		fenykl_log_flush();
	}
	if (gbe.gb.lines_drawn)
		gbe.pending[0] = gbe.pending[1] = true;
	if (shown < 0)
		return;
	if (shown != gbe.shown)
		gbe.flips++;
	gbe.shown = shown;
	gbe.drawn++;
	if (!spare && ++gbe.waited >= GBE_HIDDEN_WAIT)
		spare = true;
	if (spare)
		gbe.waited = 0;
	t0 = FENYKL_TIMER_NOW();
	for (unsigned int k = 0; k < (spare ? 2u : 1u); k++) {
		unsigned int b = (unsigned int)shown ^ k;
		uint32_t *dst = gbe_origin(buf[b]);

		if (gbe.pending[b] || !gbe.blit[b].valid) {
			gbe.rows += gb_blit_frame(&gbe.blit[b], &gbe.gb, dst, FENYKL_OSD_PLANE_W,
						  false);
			gbe.pending[b] = false;
			gbe.blits++;
		}
		gb_blit_rows(&gbe.blit[b], &gbe.gb, dst, FENYKL_OSD_PLANE_W, gbe.refresh[b],
			     GBE_REFRESH_ROWS);
		gbe.refresh[b] = (uint8_t)((gbe.refresh[b] + GBE_REFRESH_ROWS) % GB_H);
	}
	gbe.blit_us += FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
}

/* Makes the game's area transparent again in both layer buffers. */
static void gbe_erase(void)
{
	const uint32_t clear = FENYKL_HUD_CLEAR * 0x01010101u;
	uint32_t buf[2];
	unsigned int why;

	gbe.blit[0].valid = gbe.blit[1].valid = false; /* drawn in full when the game goes on */
	if (gbe_buffers(buf, &why) < 0)
		return;
	for (unsigned int b = 0; b < 2; b++) {
		uint32_t *p = gbe_origin(buf[b]);

		for (unsigned int y = 0; y < GB_BLIT_H; y++, p += FENYKL_OSD_PLANE_W / 4) {
			for (unsigned int x = 0; x < GB_BLIT_W / 4; x++)
				p[x] = clear;
			if (y % 64 == 63)
				fenykl_task_sleep(1);
		}
	}
}

/* --- the emulator task --- */

static void gbe_stats(void)
{
	/* drawn: frames the core drew; blits: buffer updates with changed rows; rows: those rows */
	fenykl_log_info(&gbe_log, "frames %u drawn %u blits %u rows %u", gbe.frames, gbe.drawn,
			gbe.blits, gbe.rows);
	/* speed: emulated time against the time it took, sleeps included */
	fenykl_log_info(&gbe_log, "  emulation %u us/frame, drawing %u us/drawn frame, speed %u %%, flips %u",
			gbe.emu_us / gbe.frames, gbe.drawn ? gbe.blit_us / gbe.drawn : 0,
			gbe.frames * GBE_FRAME_US / (gbe.active_us / 100 + 1), gbe.flips);
	if (gbe.resyncs)
		fenykl_log_info(&gbe_log, "  too slow: schedule dropped %u times", gbe.resyncs);
	gbe.frames = gbe.drawn = gbe.blits = gbe.rows = gbe.flips = gbe.resyncs = 0;
	gbe.emu_us = gbe.blit_us = gbe.active_us = 0;
	gbe.stats_at = GBE_STATS_EVERY;
}

FENYKL_TASK(gbe_main);
void gbe_main(void)
{
	static const uint8_t colors[4] = { 0x04, 0x05, 0x06, FENYKL_HUD_BLACK };
	uint32_t deadline = 0;
	int r;

	r = gb_init(&gbe.gb, gbe.chunks, gbe.nchunks, gbe_ram, sizeof(gbe_ram));
	fenykl_log_info(&gbe_log, "cartridge type %02x, RAM code %u, checksums %u of 3, init %d",
			gbe.chunks[0][0x147], gbe.chunks[0][0x149], gbe_checksums(), r);
	if (r) {
		fenykl_log_err(&gbe_log, "gb_init %d: cartridge type not supported", r);
		return;
	}
	gb_blit_init(&gbe.blit[0], colors);
	gb_blit_init(&gbe.blit[1], colors);
	gbe.shown = -1;
	r = gbe_keys_install();
	if (r) {
		fenykl_log_err(&gbe_log, "key install %d", r);
		return;
	}
	gbe.why = 0xFF;
	gbe.stats_at = GBE_STATS_FIRST;
	gbe.loaded = true;
	fenykl_log_info(&gbe_log, "ready: Fn in live view starts and pauses");
	fenykl_log_flush(); /* on the card now, whatever happens next */

	for (;;) {
		uint32_t t0, now, late;

		if (gbe.toggle_done != gbe.toggle_req) {
			gbe.toggle_done = gbe.toggle_req;
			gbe.running = !gbe.running;
			fenykl_log_info(&gbe_log, "running %u, gui %04x", gbe.running,
					fenykl_gui_state());
			fenykl_log_flush();
			if (!gbe.running)
				gbe_erase();
			deadline = FENYKL_TIMER_NOW();
			gbe.skipped = 0;
		}
		if (!gbe.running || !fenykl_gui_live_view()) {
			fenykl_task_sleep(GBE_IDLE_MS);
			deadline = FENYKL_TIMER_NOW();
			continue;
		}
		t0 = FENYKL_TIMER_NOW();
		/* behind schedule: emulate without drawing, a few frames at most */
		late = FENYKL_TIMER_ELAPSED(deadline, t0);
		if (late >= (1u << 29))
			late = 0; /* early */
		gb_set_buttons(&gbe.gb, gbe.pad);
		if (late > GBE_FRAME_US && gbe.skipped < GBE_SKIP_MAX) {
			gb_run_frame(&gbe.gb, false);
			gbe.skipped++;
		} else {
			gb_run_frame(&gbe.gb, true);
			gbe.skipped = 0;
		}
		now = FENYKL_TIMER_NOW();
		gbe.emu_us += FENYKL_TIMER_ELAPSED(t0, now);
		deadline = (deadline + GBE_FRAME_US) & FENYKL_TIMER_MASK;
		if (!gbe.skipped) {
			/* time left before the next frame is due (huge when it is past) */
			uint32_t left = FENYKL_TIMER_ELAPSED(now, deadline);

			gbe_draw(left > GBE_SPARE_US && left < (1u << 29));
		}
		gbe.frames++;

		now = FENYKL_TIMER_NOW();
		late = FENYKL_TIMER_ELAPSED(deadline, now);
		if (late >= (1u << 29)) {
			unsigned int ms = FENYKL_TIMER_ELAPSED(now, deadline) / 1000;

			fenykl_task_sleep(ms > GBE_MIN_SLEEP_MS ? (int)ms : GBE_MIN_SLEEP_MS);
		} else {
			if (late > GBE_RESYNC_US) {
				deadline = now;
				gbe.resyncs++;
			}
			fenykl_task_sleep(GBE_MIN_SLEEP_MS);
		}
		gbe.active_us += FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
		if (gbe.frames >= gbe.stats_at)
			gbe_stats();
	}
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct fenykl_log_config lcfg = { 0 };
	int r = fenykl_log_init(&lcfg);

	fenykl_log_task_start();
	fenykl_log_info(&gbe_log, "gbemu, load %08x size %x, log init %d", load_base, image_size, r);
	/* this task may block: the image is read here, the emulator's task only emulates */
	r = gbe_load_image() != NULL;
	fenykl_log_flush();
	if (r)
		return;
	r = fenykl_task_create("GBEMU", gbe_main_task, GBE_PRIO, GBE_STACK);
	if (r < 0)
		fenykl_log_err(&gbe_log, "task create %d", r);
}
