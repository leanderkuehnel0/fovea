/* Cost of the gbemu core in host instructions, for bench.py (not a pass/fail test): the linker
   symbol bench_mode (0x100 + mode) picks what runs after a common setup; bench.py counts the simulator's
   instruction trace and subtracts mode 0. Workloads are programs written here.
     0  setup only
     1  BENCH_FRAMES frames of a program that never halts (copy loop, calls, stack, arithmetic)
     2  BENCH_FRAMES frames of a halted CPU, not drawn (the timing skeleton)
     3  the same, every row drawn: scrolled background, window bar, 40 sprites
     4  BENCH_FRAMES full draws of the scaler
     5  BENCH_FRAMES scaler calls with nothing changed
     6  as 2, drawn, with nothing changed: the renderer skips every row
     7  BENCH_FRAMES frames of a program that waits for VBlank by polling a flag and then copies
        200 bytes (1000 instructions of work a frame), not drawn
     8  the same with the waiting-loop shortcut off */
#include "t_gb.h"
#include "../../../sdk/projects/gbemu/gb_blit.h"

#define BENCH_FRAMES 4u

extern char bench_mode[];

static const uint8_t t_busy[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x21, 0x00, 0xC0,	/* LD HL,C000 */
	/* 0106 */ 0x11, 0x00, 0xD0,	/* LD DE,D000 */
	/* 0109 */ 0x06, 0x40,		/* LD B,40 */
	/* 010B */ 0x2A,		/* LD A,(HL+) */
	/* 010C */ 0x12,		/* LD (DE),A */
	/* 010D */ 0x13,		/* INC DE */
	/* 010E */ 0x05,		/* DEC B */
	/* 010F */ 0x20, 0xFA,		/* JR NZ,010B */
	/* 0111 */ 0xCD, 0x20, 0x01,	/* CALL 0120 */
	/* 0114 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0116 */ 0xFE, 0x90,		/* CP 90 */
	/* 0118 */ 0x20, 0x02,		/* JR NZ,011C */
	/* 011A */ 0xCB, 0x37,		/* SWAP A */
	/* 011C */ 0xC3, 0x03, 0x01,	/* JP 0103 */
	/* 011F */ 0x00,
	/* 0120 */ 0xF5,		/* PUSH AF */
	/* 0121 */ 0xC5,		/* PUSH BC */
	/* 0122 */ 0x01, 0x34, 0x12,	/* LD BC,1234 */
	/* 0125 */ 0x09,		/* ADD HL,BC */
	/* 0126 */ 0x79,		/* LD A,C */
	/* 0127 */ 0x80,		/* ADD A,B */
	/* 0128 */ 0xE6, 0x3F,		/* AND 3F */
	/* 012A */ 0x4F,		/* LD C,A */
	/* 012B */ 0xCB, 0x21,		/* SLA C */
	/* 012D */ 0xC1,		/* POP BC */
	/* 012E */ 0xF1,		/* POP AF */
	/* 012F */ 0xC9,		/* RET */
};
static const uint8_t t_poll[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x3E, 0x01,		/* LD A,1 */
	/* 0105 */ 0xE0, 0xFF,		/* LDH (IE),A	VBlank */
	/* 0107 */ 0xAF,		/* XOR A */
	/* 0108 */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 010A */ 0xFB,		/* EI */
	/* 010B */ 0xAF,		/* XOR A */
	/* 010C */ 0xE0, 0x85,		/* LDH (85),A */
	/* 010E */ 0xF0, 0x85,		/* LDH A,(85)	the wait */
	/* 0110 */ 0xA7,		/* AND A */
	/* 0111 */ 0x28, 0xFB,		/* JR Z,010E */
	/* 0113 */ 0x21, 0x00, 0xC0,	/* LD HL,C000	the frame's work */
	/* 0116 */ 0x11, 0x00, 0xD0,	/* LD DE,D000 */
	/* 0119 */ 0x06, 0xC8,		/* LD B,200 */
	/* 011B */ 0x2A,		/* LD A,(HL+) */
	/* 011C */ 0x12,		/* LD (DE),A */
	/* 011D */ 0x13,		/* INC DE */
	/* 011E */ 0x05,		/* DEC B */
	/* 011F */ 0x20, 0xFA,		/* JR NZ,011B */
	/* 0121 */ 0x18, 0xE8,		/* JR 010B */
};
static const uint8_t t_poll_isr[] = {
	/* 0040 */ 0xF5,		/* PUSH AF */
	/* 0041 */ 0x3E, 0x01,		/* LD A,1 */
	/* 0043 */ 0xE0, 0x85,		/* LDH (85),A */
	/* 0045 */ 0xF1,		/* POP AF */
	/* 0046 */ 0xD9,		/* RETI */
};
static const uint8_t t_halt[] = { 0xF3, 0x76 };

static uint32_t t_seed = 2463534242u;
static uint32_t t_surface[GB_BLIT_H * 448 / 4];
static struct gb_blit t_blit;

static uint32_t t_rand(void)
{
	t_seed ^= t_seed << 13;
	t_seed ^= t_seed >> 17;
	t_seed ^= t_seed << 5;
	return t_seed;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	static const uint8_t color[4] = { 4, 5, 6, 16 };
	/* 0x100 + mode: the address of an object is never 0 to the compiler */
	unsigned int mode = (unsigned int)(uintptr_t)bench_mode - 0x100;

	(void)load_base;
	(void)image_size;
	t_put(0x40, t_poll_isr, sizeof(t_poll_isr));
	if (mode == 1)
		T_BOOT(t_busy);
	else if (mode >= 7)
		T_BOOT(t_poll);
	else
		T_BOOT(t_halt);
	gb.idle_off = mode == 8;
	for (unsigned int i = 0; i < sizeof(gb.vram); i++)
		gb.vram[i] = (uint8_t)(t_rand() >> 8);
	for (unsigned int i = 0; i < 40; i++) {
		gb.hi[4 * i] = (uint8_t)(16 + i * 3);
		gb.hi[4 * i + 1] = (uint8_t)(t_rand() % 168);
		gb.hi[4 * i + 2] = (uint8_t)t_rand();
		gb.hi[4 * i + 3] = (uint8_t)(t_rand() & 0x70);
	}
	gb_video_changed(&gb);
	gb_write(&gb, 0xFF43, 3);
	gb_write(&gb, 0xFF42, 5);
	gb_write(&gb, 0xFF4B, 7);
	gb_write(&gb, 0xFF4A, 128);
	gb_write(&gb, 0xFF40, 0xF3);
	gb_blit_init(&t_blit, color);
	gb_run_frame(&gb, true);
	gb_blit_frame(&t_blit, &gb, t_surface, 448, true);
	sim_exit_code = 0;
	for (unsigned int i = 0; i < BENCH_FRAMES; i++) {
		switch (mode) {
		case 1:
		case 2:
		case 7:
		case 8:
			gb_run_frame(&gb, false);
			break;
		case 3:
			gb.redraw_all = 1;
			gb_run_frame(&gb, true);
			break;
		case 6:
			gb_run_frame(&gb, true);
			break;
		case 4:
			gb_blit_frame(&t_blit, &gb, t_surface, 448, true);
			break;
		case 5:
			gb_blit_frame(&t_blit, &gb, t_surface, 448, false);
			break;
		default:
			break;
		}
	}
}
