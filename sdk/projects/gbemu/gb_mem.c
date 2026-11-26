/* Bus, cartridge banking, timer, joypad and serial stub (gb.h). */
#include "gb_opt.h"
#include "gb.h"

#define IO(reg) gb->hi[GB_IO(reg)]

/* --- cartridge --- */

static void gb_map_update(struct gb *gb)
{
	unsigned int low = 0, bank = gb->bank_lo, ram_bank = 0;
	bool ram = gb->ram_on && gb->ram_mask;

	switch (gb->mbc) {
	case GB_MBC_1:
		bank &= 0x1F;
		if (!bank)
			bank = 1;
		bank |= (unsigned int)gb->bank_hi << 5;
		if (gb->mbc_mode) {
			low = (unsigned int)gb->bank_hi << 5;
			ram_bank = gb->bank_hi;
		}
		break;
	case GB_MBC_3:
		bank &= 0x7F;
		if (!bank)
			bank = 1;
		ram_bank = gb->bank_hi;
		if (ram_bank > 3) /* an RTC register (reads 0xFF) */
			ram = false;
		break;
	case GB_MBC_5:
		ram_bank = gb->bank_hi & 0x0F;
		break;
	default:
		bank = 1;
		break;
	}
	gb->map[0] = (uintptr_t)gb->rom[(2 * low) & gb->rom_mask];
	gb->map[1] = (uintptr_t)gb->rom[(2 * low + 1) & gb->rom_mask] - 0x2000;
	gb->map[2] = (uintptr_t)gb->rom[(2 * bank) & gb->rom_mask] - 0x4000;
	gb->map[3] = (uintptr_t)gb->rom[(2 * bank + 1) & gb->rom_mask] - 0x6000;
	gb->map[5] = ram ? (uintptr_t)gb->ram + ((ram_bank << 13) & gb->ram_mask) - 0xA000 : 0;
}

static void gb_mbc_write(struct gb *gb, unsigned int a, unsigned int v)
{
	switch (a >> 13) {
	case 0:
		gb->ram_on = (v & 0x0F) == 0x0A;
		break;
	case 1:
		if (gb->mbc == GB_MBC_5) {
			if (a & 0x1000)
				gb->bank_lo = (uint16_t)((gb->bank_lo & 0xFF) | (v & 1) << 8);
			else
				gb->bank_lo = (uint16_t)((gb->bank_lo & 0x100) | v);
		} else {
			gb->bank_lo = (uint16_t)v;
		}
		break;
	case 2:
		gb->bank_hi = (uint8_t)(gb->mbc == GB_MBC_1 ? v & 3 : v & 0x0F);
		break;
	default:
		gb->mbc_mode = v & 1;
		break;
	}
	if (gb->mbc != GB_MBC_NONE)
		gb_map_update(gb);
	gb->idle_pc = gb->idle_no = 0; /* a remembered loop's code may have been switched away */
}

/* --- timer --- */

/* log2 of the TIMA period in cycles, by TAC bits 1..0 */
static const uint8_t gb_tima_shift[4] = { 10, 4, 6, 8 };

/* Brings DIV and TIMA to clk. */
void gb_timer_sync(struct gb *gb)
{
	uint32_t elapsed = gb->clk - gb->timer_clk;
	unsigned int tac = IO(GB_TAC);

	gb->timer_clk = gb->clk;
	if (tac & 4) {
		unsigned int shift = gb_tima_shift[tac & 3];
		uint32_t ticks = ((gb->div & ((1u << shift) - 1)) + elapsed) >> shift;

		if (ticks) {
			uint32_t tima = IO(GB_TIMA) + ticks;

			if (tima > 0xFF) {
				uint32_t tma = IO(GB_TMA);

				tima = tma + (tima - 0x100) % (0x100 - tma);
				gb_irq(gb, GB_INT_TIMER);
			}
			IO(GB_TIMA) = (uint8_t)tima;
		}
	}
	gb->div = (uint16_t)(gb->div + elapsed);
}

/* Cycles from the synced timer state to the next TIMA overflow; 0 if the timer is off. */
static uint32_t gb_timer_next(const struct gb *gb)
{
	unsigned int tac = gb->hi[GB_IO(GB_TAC)];
	unsigned int shift = gb_tima_shift[tac & 3];

	if (!(tac & 4))
		return 0;
	return ((0x100u - gb->hi[GB_IO(GB_TIMA)]) << shift) - (gb->div & ((1u << shift) - 1));
}

/* Ends a serial transfer that is due and brings the timer to clk. */
static void gb_events(struct gb *gb)
{
	if (gb->serial_busy && (int32_t)(gb->clk - gb->serial_done) >= 0) {
		gb->serial_busy = 0;
		IO(GB_SB) = 0xFF;
		IO(GB_SC) &= 0x7F;
		gb_irq(gb, GB_INT_SERIAL);
	}
	gb_timer_sync(gb);
}

/* Runs the CPU to `target`, stopping at every timer overflow and at the end of a serial transfer
   to raise their interrupts. */
void gb_run_to(struct gb *gb, uint32_t target)
{
	while ((int32_t)(target - gb->clk) > 0) {
		uint32_t left = target - gb->clk, next;

		gb_events(gb);
		next = gb_timer_next(gb);
		if (next && next < left)
			left = next;
		if (gb->serial_busy && gb->serial_done - gb->clk < left)
			left = gb->serial_done - gb->clk;
		gb->resched = 0;
		gb_cpu_run(gb, gb->clk + left);
	}
	gb_events(gb);
}

void gb_run_cycles(struct gb *gb, uint32_t cycles)
{
	gb_run_to(gb, gb->clk + cycles);
}

/* --- joypad --- */

static unsigned int gb_p1(const struct gb *gb)
{
	unsigned int sel = gb->hi[GB_IO(GB_P1)] & 0x30, v = 0xCF | sel;

	if (!(sel & 0x10))
		v &= ~(gb->buttons & 0x0Fu);
	if (!(sel & 0x20))
		v &= ~(unsigned int)(gb->buttons >> 4);
	return v;
}

void gb_set_buttons(struct gb *gb, unsigned int mask)
{
	if (mask & ~gb->buttons)
		gb_irq(gb, GB_INT_JOYPAD);
	gb->buttons = (uint8_t)mask;
}

/* --- bus --- */

unsigned int gb_read(struct gb *gb, unsigned int a)
{
	uintptr_t p = gb->map[a >> 13];

	if (p)
		return *(const uint8_t *)(p + a);
	if (a < 0xE000) /* cartridge RAM off or absent, RTC register */
		return 0xFF;
	if (a < 0xFE00)
		return gb->wram[a & 0x1FFF];
	if (a >= 0xFF80)
		return gb->hi[a - 0xFE00];
	if (a < 0xFEA0)
		return gb->hi[a - 0xFE00];
	if (a < 0xFF00)
		return 0xFF;
	switch (a & 0xFF) {
	case GB_P1:
		return gb_p1(gb);
	case GB_SB:
		return IO(GB_SB);
	case GB_SC:
		return IO(GB_SC) | 0x7E;
	case GB_DIV:
		gb_timer_sync(gb);
		return gb->div >> 8;
	case GB_TIMA:
		gb_timer_sync(gb);
		return IO(GB_TIMA);
	case GB_TMA:
		return IO(GB_TMA);
	case GB_TAC:
		return IO(GB_TAC) | 0xF8;
	case GB_IF:
		return IO(GB_IF) | 0xE0;
	case GB_NR52: /* no audio: every channel reads as off */
		return (IO(GB_NR52) & 0x80) | 0x70;
	case GB_STAT:
		return (IO(GB_STAT) & ~3u) | gb_ppu_mode_now(gb) | 0x80;
	default:
		if ((a & 0xFF) >= 0x4C) /* nothing there on a DMG */
			return 0xFF;
		return gb->hi[a - 0xFE00];
	}
}

void gb_write(struct gb *gb, unsigned int a, unsigned int v)
{
	uintptr_t p;

	v &= 0xFF;
	if (a < 0x8000) {
		gb_mbc_write(gb, a, v);
		return;
	}
	if (a < 0xA000) { /* VRAM: a changed byte means rows to draw again */
		uint8_t *q = &gb->vram[a & 0x1FFF];

		if (*q != v) {
			*q = (uint8_t)v;
			gb->video_gen++;
		}
		return;
	}
	p = gb->map[a >> 13];
	if (p) {
		*(uint8_t *)(p + a) = (uint8_t)v;
		return;
	}
	if (a < 0xE000)
		return;
	if (a < 0xFE00) {
		gb->wram[a & 0x1FFF] = (uint8_t)v;
		return;
	}
	if (a >= 0xFF80) {
		gb->hi[a - 0xFE00] = (uint8_t)v;
		if (a == 0xFFFF)
			gb->run_until = gb->clk; /* interrupts are looked at again */
		return;
	}
	if (a < 0xFF00) {
		if (a < 0xFEA0 && gb->hi[a - 0xFE00] != v) { /* OAM, as VRAM */
			gb->hi[a - 0xFE00] = (uint8_t)v;
			gb->video_gen++;
		}
		return;
	}
	switch (a & 0xFF) {
	case GB_P1:
		IO(GB_P1) = (uint8_t)(v & 0x30);
		break;
	case GB_SC:
		IO(GB_SC) = (uint8_t)v;
		if ((v & 0x81) == 0x81) { /* internal clock, nothing connected: 0xFF arrives */
			gb->serial_busy = 1;
			gb->serial_done = gb->clk + 8 * 512;
			gb->resched = 1;
			gb->run_until = gb->clk;
		}
		break;
	case GB_DIV:
	case GB_TIMA:
	case GB_TMA:
	case GB_TAC:
		gb_timer_sync(gb);
		if ((a & 0xFF) == GB_DIV)
			gb->div = 0;
		else
			gb->hi[a - 0xFE00] = (uint8_t)v;
		gb->resched = 1;
		gb->run_until = gb->clk;
		break;
	case GB_IF:
		IO(GB_IF) = (uint8_t)(v & 0x1F);
		gb->run_until = gb->clk;
		break;
	case GB_LCDC:
		gb_ppu_lcdc_write(gb, v);
		break;
	case GB_STAT:
		IO(GB_STAT) = (uint8_t)((IO(GB_STAT) & 0x07) | (v & 0x78));
		gb_ppu_stat_update(gb);
		break;
	case GB_LY:
		break;
	case GB_LYC:
		IO(GB_LYC) = (uint8_t)v;
		gb_ppu_stat_update(gb);
		break;
	case GB_DMA: {
		unsigned int src = v << 8;

		IO(GB_DMA) = (uint8_t)v;
		if (src >= 0xE000) /* reads as the echo of work RAM */
			src -= 0x2000;
		for (unsigned int i = 0; i < 0xA0; i++) {
			unsigned int b = gb_read(gb, src + i);

			if (gb->hi[i] != b) {
				gb->hi[i] = (uint8_t)b;
				gb->video_gen++;
			}
		}
		break;
	}
	default:
		gb->hi[a - 0xFE00] = (uint8_t)v;
		break;
	}
}

/* --- reset --- */

int gb_init(struct gb *gb, const uint8_t *const *rom, unsigned int chunks, uint8_t *ram,
	    unsigned int ram_bytes)
{
	/* header 0x149: RAM size code -> bytes */
	static const uint32_t ram_sizes[6] = { 0, 0x800, 0x2000, 0x8000, 0x20000, 0x10000 };
	unsigned int type, code;
	uint32_t want;

	if (chunks < 4 || (chunks & (chunks - 1)))
		return GB_EROM;
	type = rom[0][0x147];
	code = rom[0][0x149];
	for (size_t i = 0; i < sizeof(*gb); i++)
		((uint8_t *)gb)[i] = 0;
	if (type == 0x00 || type == 0x08 || type == 0x09)
		gb->mbc = GB_MBC_NONE;
	else if (type >= 0x01 && type <= 0x03)
		gb->mbc = GB_MBC_1;
	else if (type >= 0x0F && type <= 0x13)
		gb->mbc = GB_MBC_3;
	else if (type >= 0x19 && type <= 0x1E)
		gb->mbc = GB_MBC_5;
	else
		return GB_EMAPPER;
	gb->rom = rom;
	gb->rom_mask = chunks - 1;
	want = code < 6 ? ram_sizes[code] : 0;
	if (want > ram_bytes)
		want = ram_bytes;
	if (want > GB_RAM_MAX)
		want = GB_RAM_MAX;
	gb->ram = ram;
	gb->ram_mask = want && ram ? want - 1 : 0;
	gb->ram_on = gb->mbc == GB_MBC_NONE; /* plain ROM + RAM has no enable register */
	gb->bank_lo = 1;
	gb->map[4] = (uintptr_t)gb->vram - 0x8000;
	gb->map[6] = (uintptr_t)gb->wram - 0xC000;
	gb_map_update(gb);

	/* the state the DMG boot ROM leaves */
	gb->r[GB_A] = 0x01;
	gb->r[GB_F] = 0xB0;
	gb->r[GB_B] = 0x00;
	gb->r[GB_C] = 0x13;
	gb->r[GB_D] = 0x00;
	gb->r[GB_E] = 0xD8;
	gb->r[GB_H_] = 0x01;
	gb->r[GB_L] = 0x4D;
	gb->sp = 0xFFFE;
	gb->pc = 0x0100;
	gb->div = 0xABCC;
	IO(GB_P1) = 0x30;
	IO(GB_IF) = 0x01;
	IO(GB_NR52) = 0xF1;
	IO(GB_LCDC) = 0x91;
	IO(GB_BGP) = 0xFC;
	IO(GB_OBP0) = 0xFF;
	IO(GB_OBP1) = 0xFF;
	gb_ppu_reset(gb);
	return 0;
}
