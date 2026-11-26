/*
 * A Game Boy (DMG) emulator core: LR35902 CPU, timer, interrupts, joypad, serial stub, PPU
 * (background, window, sprites) and MBC1/MBC3/MBC5 cartridge banking. No audio. Portable C with
 * no firmware calls and no libc: the simulator tests (tests/sim/gbemu/) run it as built.
 *
 * The core is game-agnostic. It holds no ROM, boot ROM or game data: the caller hands it the
 * cartridge image as a table of GB_ROM_CHUNK-sized pieces, and execution starts at 0x100 with the
 * documented register state the boot ROM leaves.
 *
 * Accuracy: instruction level. An instruction's memory accesses all see the clock of its first
 * cycle, the PPU draws a whole line at the end of mode 3 (fixed 172 cycles), and a timer interrupt
 * is raised at the first instruction boundary after the overflow.
 *
 * Unchanged rows: gb_run_frame draws a row only if VRAM, OAM, the registers of that line or
 * its window line differ from what the row was last drawn from; lines_drawn says how many it
 * drew. The frame is the same as if every row were drawn.
 *
 * Waiting loops: a program that polls a flag in a short loop instead of halting would cost full
 * emulation for doing nothing. When such a loop only reads (no store, no stack, nothing that
 * changes with time inside one CPU run) and its registers are the same as one iteration before,
 * the next iterations are identical, so their cycles are added without running them, up to the
 * next event. The result is the same machine state as running them.
 */
#ifndef GB_EMU_H
#define GB_EMU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GB_W 160u
#define GB_H 144u
/* A frame row: 8 spare bytes, 160 pixels, 8 spare bytes; the pixels start at gb_row(). */
#define GB_ROW 176u
#define GB_ROM_CHUNK 0x2000u	/* the ROM comes in pieces of this size (half a bank) */
#define GB_RAM_MAX 0x8000u	/* cartridge RAM the core uses at most (4 banks) */
#define GB_FRAME_CYCLES 70224u	/* 154 lines of 456 cycles at 4194304 Hz: 59.73 frames/s */

/* gb_set_buttons mask */
#define GB_BTN_RIGHT 0x01u
#define GB_BTN_LEFT 0x02u
#define GB_BTN_UP 0x04u
#define GB_BTN_DOWN 0x08u
#define GB_BTN_A 0x10u
#define GB_BTN_B 0x20u
#define GB_BTN_SELECT 0x40u
#define GB_BTN_START 0x80u

#define GB_EROM (-1)	/* chunk count not a power of two of at least 4 (32 KiB) */
#define GB_EMAPPER (-2) /* cartridge type (header 0x147) is not ROM, MBC1, MBC3 or MBC5 */

/* r[] indices: the opcode register encoding, with F in the (HL) slot */
enum { GB_B, GB_C, GB_D, GB_E, GB_H_, GB_L, GB_F, GB_A };

#define GB_FZ 0x80u
#define GB_FN 0x40u
#define GB_FH 0x20u
#define GB_FC 0x10u

enum gb_mbc { GB_MBC_NONE, GB_MBC_1, GB_MBC_3, GB_MBC_5 };

struct gb {
	/* CPU */
	union {
		uint8_t r[8];
		uint32_t rw[2];	/* the same bytes, to compare them at once */
	};
	uint16_t pc, sp;
	uint8_t ime;
	uint8_t ime_delay;	/* EI: IME after the next instruction */
	uint8_t halted;
	uint8_t resched;	/* a timer register was written: the next event must be recomputed */
	uint32_t clk;		/* cycles (4194304 Hz) since gb_init */
	uint32_t run_until;	/* the CPU loop runs while clk is before this */
	/* 8 KiB slots of the address space: host address - GB address of the slot, 0 = no direct
	   access (reads and writes go through gb_read / gb_write) */
	uintptr_t map[8];

	/* the short loop last closed by a backward jump (gb_cpu.c, waiting loops) */
	uint16_t idle_pc;	/* address after its jump if it only reads (iterations with equal
				   registers can be skipped), 0 = none */
	uint16_t idle_no;	/* the same of the last loop found to do more, 0 = none */
	uint16_t idle_target;
	uint16_t idle_hl;	/* HL when it was checked, if it reads through HL */
	uint8_t idle_io;	/* it reads I/O registers, which change at the end of a CPU run */
	uint8_t idle_hl_used;
	uint8_t idle_fresh;	/* it closed before in the current CPU run */
	uint8_t idle_off;	/* tests: never skip */
	uint32_t idle_cycles;	/* cycles of one iteration */
	uint32_t idle_clk;	/* clk after its last closing */
	uint32_t idle_rw[2];	/* the registers then */
	uint32_t idle_skipped;	/* cycles skipped so far (statistics) */

	/* timer */
	uint32_t timer_clk;	/* clk the timer state is valid for */
	uint16_t div;		/* the 16-bit divider; DIV is its high byte */
	uint8_t buttons;
	uint8_t serial_busy;
	uint32_t serial_done;	/* clk at which a started transfer ends */

	/* cartridge */
	const uint8_t *const *rom;	/* chunks of GB_ROM_CHUNK bytes */
	uint32_t rom_mask;		/* chunk count - 1 */
	uint8_t *ram;
	uint32_t ram_mask;		/* usable RAM bytes - 1, 0 = none */
	uint8_t mbc;
	uint8_t ram_on;
	uint8_t mbc_mode;		/* MBC1 mode select */
	uint8_t bank_hi;		/* MBC1 upper bits, MBC3/MBC5 RAM bank or RTC register */
	uint16_t bank_lo;		/* ROM bank register */

	/* PPU */
	uint32_t line_clk;	/* clk at which the current line ends */
	/* A row is drawn again only if it could come out differently: video_gen counts the
	   changes of VRAM and OAM content, line_gen and line_sig are what each row was drawn
	   from (line_gen 0: never, or blanked for an LCD that is off). */
	uint32_t video_gen;
	uint32_t line_gen[GB_H];
	uint32_t line_sig[GB_H][3];	/* LCDC SCX SCY WX, WY BGP OBP0 OBP1, the window line */
	uint16_t lines_drawn;	/* rows drawn by the last gb_run_frame */
	uint8_t redraw_all;	/* tests: draw every row */
	uint8_t stat_line;	/* the STAT interrupt line, for its rising edge */
	uint8_t win_line;	/* next window line of this frame */
	uint8_t table_bgp;	/* the BGP value bg_table is built for */
	uint8_t table_ok;
	uint8_t xoff[GB_H];	/* gb_row() offset of each row */
	uint32_t bg_table[256]; /* (high nibble plane 1, low nibble plane 0) -> 4 shade bytes */
	uint32_t frame[GB_H * GB_ROW / 4];
	uint32_t win_row[GB_ROW / 4];

	uint8_t vram[0x2000];
	uint8_t wram[0x2000];
	uint8_t hi[0x200];	/* 0xFE00..0xFFFF: OAM, I/O registers, HRAM, IE */
};

/* I/O registers as offsets into hi[] */
#define GB_IO(reg) (0x100u + (reg))
#define GB_P1 0x00u
#define GB_SB 0x01u
#define GB_SC 0x02u
#define GB_DIV 0x04u
#define GB_TIMA 0x05u
#define GB_TMA 0x06u
#define GB_TAC 0x07u
#define GB_IF 0x0Fu
#define GB_NR52 0x26u
#define GB_LCDC 0x40u
#define GB_STAT 0x41u
#define GB_SCY 0x42u
#define GB_SCX 0x43u
#define GB_LY 0x44u
#define GB_LYC 0x45u
#define GB_DMA 0x46u
#define GB_BGP 0x47u
#define GB_OBP0 0x48u
#define GB_OBP1 0x49u
#define GB_WY 0x4Au
#define GB_WX 0x4Bu
#define GB_IE 0xFFu

#define GB_INT_VBLANK 0x01u
#define GB_INT_STAT 0x02u
#define GB_INT_TIMER 0x04u
#define GB_INT_SERIAL 0x08u
#define GB_INT_JOYPAD 0x10u

/*
 * Resets the machine around a cartridge: `rom` is `chunks` pointers to consecutive GB_ROM_CHUNK
 * pieces of the image (a power of two, at least 4), `ram` is `ram_bytes` of cartridge RAM (a power
 * of two up to GB_RAM_MAX, or 0), kept by the caller and not cleared. Both must outlive the gb.
 * The cartridge type comes from the image's header. 0 or GB_E*.
 */
int gb_init(struct gb *gb, const uint8_t *const *rom, unsigned int chunks, uint8_t *ram,
	    unsigned int ram_bytes);
/* Buttons held now (GB_BTN_*). */
void gb_set_buttons(struct gb *gb, unsigned int mask);
/* Runs 154 lines (GB_FRAME_CYCLES). With `render` the visible lines are drawn into the frame;
   without it the frame keeps its content (frame skip). */
void gb_run_frame(struct gb *gb, bool render);
/* Runs the CPU and the timer for `cycles` without the PPU (tests). */
void gb_run_cycles(struct gb *gb, uint32_t cycles);
/* The bus, as the CPU sees it. */
unsigned int gb_read(struct gb *gb, unsigned int addr);
void gb_write(struct gb *gb, unsigned int addr, unsigned int value);

/* For a caller that changed vram[] or OAM (hi[0..0x9F]) itself instead of through gb_write:
   the rows are drawn again. */
static inline void gb_video_changed(struct gb *gb)
{
	gb->video_gen++;
}

/* Row y of the frame: GB_W bytes, each a shade 0 (white) .. 3 (black). Rows are not contiguous
   and their alignment varies. */
static inline const uint8_t *gb_row(const struct gb *gb, unsigned int y)
{
	return (const uint8_t *)gb->frame + y * GB_ROW + gb->xoff[y];
}

/* internal: gb_cpu.c, gb_mem.c, gb_ppu.c */
void gb_cpu_run(struct gb *gb, uint32_t target);
void gb_run_to(struct gb *gb, uint32_t target);
void gb_timer_sync(struct gb *gb);
void gb_ppu_reset(struct gb *gb);
void gb_ppu_lcdc_write(struct gb *gb, unsigned int value);
void gb_ppu_stat_update(struct gb *gb);
unsigned int gb_ppu_mode_now(const struct gb *gb);

static inline void gb_irq(struct gb *gb, unsigned int bits)
{
	gb->hi[GB_IO(GB_IF)] |= (uint8_t)bits;
}

#endif
