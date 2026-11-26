/*
 * main: diagnostic dump of the parameter blocks a pass builds (MAIN_FDUMP in main_fdump.h).
 *
 * The still handler of img_ctx_build (0x6E75B01F, sdk/docs/imgparam.md) builds 1948 bytes at
 * 0x60569438 (0x6E75BEFB) and copies them into the pass, next to the blocks at 0x6056B81C,
 * 0x6056BE98, 0x6056C7F0 and 0x60571860 it also uses. One of them, or a table they point at, holds
 * the tone curves the pass loads. Right after a still's develop pass (ucMode 01) the hook copies
 * those regions, the pass's IMG_PARAM and IMG_CTRL into a static buffer; after each still the next
 * live-view pass (ucMode 07) is taken the same way. The plugin task writes each snapshot to
 * C:\FENYKL.Snn (still) or C:\FENYKL.Lnn (live view), nn counting from 00 per boot, at most
 * MAIN_FDUMP_MAX of each.
 *
 * File: per region a 16-byte header {"RGN:", u32 address, u32 length, u32 0} and its bytes, all
 * little-endian, after a 64-byte text line naming the pass.
 */
#include "main.h"
#include "main_fdump.h"

#if FENYKL_HAS_IMG_EXEC && FENYKL_TARGET_EPL3 && MAIN_FDUMP

#define MAIN_FDUMP_MAX 8u
#define MAIN_FDUMP_STILL_FLAG 0x04000000u
#define MAIN_FDUMP_IMG_PARAM_BYTES 0x60u
#define MAIN_FDUMP_IMG_CTRL_BYTES 0xC8u

struct main_fdump_region {
	uint32_t addr, len;
};

/* Firmware RAM regions, whole 4 KiB pages around the blocks named above. */
static const struct main_fdump_region main_fdump_ram[] = {
	{ 0x60569000u, 0x1000u },	/* 0x60569438: the 1948 bytes copied into the pass */
	{ 0x6056B000u, 0x2000u },	/* 0x6056B81C, 0x6056BE98, 0x6056C7F0 */
	{ 0x60571000u, 0x1000u },	/* 0x60571860 */
};

#define MAIN_FDUMP_N (sizeof(main_fdump_ram) / sizeof(main_fdump_ram[0]))
#define MAIN_FDUMP_RAM_BYTES (0x1000u + 0x2000u + 0x1000u)

enum { MAIN_FDUMP_IDLE, MAIN_FDUMP_TAKEN };

struct main_fdump_state {
	volatile uint32_t state;	/* the hook takes a snapshot only while IDLE */
	volatile bool want_lv;		/* the next live-view pass is taken (after a still) */
	uint32_t mode, flag;		/* of the pass taken */
	uint32_t param_addr;
	uint32_t stills, lvs;		/* files written */
	uint32_t failed;
	uint8_t param[MAIN_FDUMP_IMG_PARAM_BYTES];
	uint8_t ctrl[MAIN_FDUMP_IMG_CTRL_BYTES];
	uint8_t ram[MAIN_FDUMP_RAM_BYTES];
};

static struct main_fdump_state main_fdump_st;

static FENYKL_LOG_MODULE(main_fdump_log, "fdump", FENYKL_LOG_INFO);

static void main_fdump_copy(uint8_t *dst, uint32_t src, uint32_t len)
{
	const volatile uint8_t *s = (const volatile uint8_t *)src;

	for (uint32_t i = 0; i < len; i++)
		dst[i] = s[i];
}

void main_fdump_after(void *ctrl)
{
	struct main_fdump_state *st = &main_fdump_st;
	uint32_t c = (uint32_t)ctrl, mode, flag, param, off = 0;
	bool still;

	if (FENYKL_CORE_ID() != 0 || !ctrl || st->state != MAIN_FDUMP_IDLE)
		return;
	mode = fenykl_rd8(c + FENYKL_IMG_CTRL_MODE);
	flag = fenykl_rd32(c + FENYKL_IMG_CTRL_FLAG);
	still = mode == 0x01 && (flag & MAIN_FDUMP_STILL_FLAG) && st->stills < MAIN_FDUMP_MAX;
	if (!still && !(mode == 0x07 && st->want_lv && st->lvs < MAIN_FDUMP_MAX))
		return;
	param = fenykl_rd32(c + FENYKL_IMG_CTRL_PARAM);
	st->mode = mode;
	st->flag = flag;
	st->param_addr = param;
	main_fdump_copy(st->ctrl, c, MAIN_FDUMP_IMG_CTRL_BYTES);
	if (param && fenykl_dram(param, MAIN_FDUMP_IMG_PARAM_BYTES))
		main_fdump_copy(st->param, param, MAIN_FDUMP_IMG_PARAM_BYTES);
	for (unsigned int i = 0; i < MAIN_FDUMP_N; i++) {
		main_fdump_copy(st->ram + off, main_fdump_ram[i].addr, main_fdump_ram[i].len);
		off += main_fdump_ram[i].len;
	}
	st->want_lv = still;
	__asm__ volatile("" ::: "memory");	/* the task sees the copy before the state */
	st->state = MAIN_FDUMP_TAKEN;
}

static int main_fdump_region(void *fp, uint32_t addr, uint32_t len, const uint8_t *bytes)
{
	uint32_t head[4] = { 0x3A4E4752u, addr, len, 0 };	/* "RGN:" */

	if (fenykl_fwrite(head, 1, sizeof(head), fp) != (int)sizeof(head))
		return 0;
	return fenykl_fwrite(bytes, 1, len, fp) == (int)len;
}

static void main_fdump_write(struct main_fdump_state *st)
{
	bool still = st->mode == 0x01;
	uint32_t n = still ? st->stills : st->lvs, off = 0, t0 = FENYKL_TIMER_NOW();
	char path[] = "C:\\FENYKL.S00", line[64];
	void *fp;
	int ok = 1;

	path[10] = still ? 'S' : 'L';
	path[11] = (char)('0' + n / 10u);
	path[12] = (char)('0' + n % 10u);
	for (unsigned int i = 0; i < sizeof(line); i++)
		line[i] = ' ';
	fenykl_sprintf(line, "FENYKL FDUMP ucMode %02x flag %08x param %08x", st->mode, st->flag,
		       st->param_addr);
	line[sizeof(line) - 1] = '\n';
	fp = fenykl_fopen(path, "w");
	if (!fp) {
		st->failed++;
		fenykl_log_warn(&main_fdump_log, "%s: open failed", path);
		return;
	}
	ok &= fenykl_fwrite(line, 1, sizeof(line), fp) == (int)sizeof(line);
	ok &= main_fdump_region(fp, st->param_addr, MAIN_FDUMP_IMG_PARAM_BYTES, st->param);
	ok &= main_fdump_region(fp, 0, MAIN_FDUMP_IMG_CTRL_BYTES, st->ctrl);
	for (unsigned int i = 0; i < MAIN_FDUMP_N && ok; i++) {
		ok &= main_fdump_region(fp, main_fdump_ram[i].addr, main_fdump_ram[i].len,
					st->ram + off);
		off += main_fdump_ram[i].len;
	}
	fenykl_fclose(fp);
	if (still)
		st->stills++;
	else
		st->lvs++;
	if (!ok)
		st->failed++;
	fenykl_log_info(&main_fdump_log, "%s: ucMode %02x, %s, %u ms", path, st->mode,
			ok ? "written" : "short write",
			FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW()) / 1000u);
	fenykl_log_info(&main_fdump_log, "  tone sharp %d contrast %d sat %d nf %d",
			(int8_t)st->param[FENYKL_IMG_PARAM_SHARP],
			(int8_t)st->param[FENYKL_IMG_PARAM_CONTRAST],
			(int8_t)st->param[FENYKL_IMG_PARAM_SATURATION],
			(int8_t)st->param[FENYKL_IMG_PARAM_NF]);
}

void main_fdump_tick(void)
{
	struct main_fdump_state *st = &main_fdump_st;

	if (st->state != MAIN_FDUMP_TAKEN || !fenykl_card_io_allowed())
		return;
	main_fdump_write(st);
	__asm__ volatile("" ::: "memory");
	st->state = MAIN_FDUMP_IDLE;
}

#endif
