/* The gbemu core around the CPU (sdk/projects/gbemu/gb_mem.c, gb_ppu.c timing) in the GDB
   simulator, with ../hooks/sim_start.S: small programs written here and bus accesses.
   plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1  timer: TIMA's rate, its overflow interrupts counted by a handler, the TMA reload
     2  interrupts: EI takes effect after the next instruction, priority order, RETI, HALT woken
        by a button with and without IME
     4  joypad register P1 for both select lines
     8  cartridge banking: MBC1 (ROM bank 0 -> 1, wrap, RAM enable and banks, mode 1), MBC3,
        MBC5 (bank 0, bit 8), a bank switched by a program (also the one it runs in), refused
        images
     16 PPU timing: one VBlank interrupt per frame, modes 2, 3 and 0 and the LY = LYC flag in
        STAT, the LYC interrupt, the mode 2 and mode 0 interrupts of one line
     32 OAM DMA
     64 serial transfer without a partner: 0xFF and the interrupt after 4096 cycles
     128 waiting loops (a flag in HRAM or work RAM, through HL, LY polled, a jump to itself with
        a fast timer, waits that record when they ended, shifted through every phase against the
        interrupt): the machine after each of 5 frames is the same with the shortcut as
        without, and a third of the cycles or more were skipped; loops on STAT's mode or DIV, a counting loop and
        a loop that stores are never skipped */
#define T_CHUNKS 16u /* 128 KiB: 8 banks */
#include "t_gb.h"

/* --- 1: timer --- */

static const uint8_t t_timer[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0xAF,		/* XOR A */
	/* 0104 */ 0xE0, 0x05,		/* LDH (TIMA),A */
	/* 0106 */ 0xE0, 0x06,		/* LDH (TMA),A */
	/* 0108 */ 0x3E, 0x04,		/* LD A,04 */
	/* 010A */ 0xE0, 0xFF,		/* LDH (IE),A	timer */
	/* 010C */ 0x3E, 0x05,		/* LD A,05	on, one tick per 16 cycles */
	/* 010E */ 0xE0, 0x04,		/* LDH (DIV),A	divider = 0 at cycle 68 */
	/* 0110 */ 0xE0, 0x07,		/* LDH (TAC),A */
	/* 0112 */ 0x06, 0x00,		/* LD B,0 */
	/* 0114 */ 0xFB,		/* EI */
	/* 0115 */ 0x18, 0xFE,		/* JR 0115 */
};
static const uint8_t t_timer_isr[] = {
	/* 0050 */ 0x04,		/* INC B */
	/* 0051 */ 0xD9,		/* RETI */
};
#define T_TIMER_DIV0 68u /* cycle of the DIV write */

static bool t_timer_test(void)
{
	t_put(0x50, t_timer_isr, sizeof(t_timer_isr));
	if (T_BOOT(t_timer))
		return false;
	/* 256 ticks of 16 cycles per overflow */
	gb_run_cycles(&gb, T_TIMER_DIV0 + 5 * 4096 + 2000);
	if (gb.r[GB_B] != 5 || gb_read(&gb, 0xFF05) != 2000 / 16)
		return false;
	if (gb_read(&gb, 0xFF04) != (5 * 4096 + 2000) >> 8)
		return false;
	gb_run_cycles(&gb, 4096);
	if (gb.r[GB_B] != 6)
		return false;
	/* reload value F0: an overflow every 16 ticks; one tick per 64 cycles */
	gb_write(&gb, 0xFF06, 0xF0);
	gb_write(&gb, 0xFF07, 0x06);
	gb_write(&gb, 0xFF04, 0);
	gb_write(&gb, 0xFF05, 0xF0);
	gb.r[GB_B] = 0;
	gb_run_cycles(&gb, 10 * 16 * 64 + 8 * 64);
	if (gb.r[GB_B] != 10 || gb_read(&gb, 0xFF05) != 0xF8)
		return false;
	/* the four rates: 100.5 periods are 100 ticks; a stopped timer does not count */
	gb_write(&gb, 0xFFFF, 0);
	for (unsigned int rate = 0; rate < 4; rate++) {
		static const uint16_t period[4] = { 1024, 16, 64, 256 };

		gb_write(&gb, 0xFF07, 4 | rate);
		gb_write(&gb, 0xFF06, 0);
		gb_write(&gb, 0xFF04, 0);
		gb_write(&gb, 0xFF05, 0);
		gb_run_cycles(&gb, 100 * period[rate] + period[rate] / 2);
		if (gb_read(&gb, 0xFF05) != 100)
			return false;
		gb_write(&gb, 0xFF07, rate);
		gb_run_cycles(&gb, 5000);
		if (gb_read(&gb, 0xFF05) != 100 || gb_read(&gb, 0xFF07) != (0xF8 | rate))
			return false;
	}
	return true;
}

/* --- 2: interrupts --- */

static const uint8_t t_irq[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x21, 0x00, 0xC2,	/* LD HL,C200 */
	/* 0106 */ 0x3E, 0x1F,		/* LD A,1F */
	/* 0108 */ 0xE0, 0xFF,		/* LDH (IE),A */
	/* 010A */ 0x3E, 0x15,		/* LD A,15	joypad, timer, VBlank */
	/* 010C */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 010E */ 0xFB,		/* EI */
	/* 010F */ 0x22,		/* LD (HL+),A	before any handler: [C200] = 15 */
	/* 0110 */ 0x36, 0xEE,		/* LD (HL),EE	after the three handlers: [C204] */
	/* 0112 */ 0x76,		/* HALT */
	/* 0113 */ 0x18, 0xFE,		/* JR 0113 */
};

static bool t_irq_test(void)
{
	static const uint8_t noime[] = { 0xF3, 0x76, 0x3C, 0x18, 0xFE }; /* DI; HALT; INC A; JR */
	static const uint8_t want[5] = { 0x15, 0x01, 0x03, 0x05, 0xEE };

	/* the handler of interrupt n stores n + 1 through HL */
	for (unsigned int n = 0; n < 5; n++) {
		const uint8_t isr[4] = { 0x36, (uint8_t)(n + 1), 0x23, 0xD9 };

		t_put(0x40 + 8 * n, isr, sizeof(isr));
	}
	if (T_BOOT(t_irq))
		return false;
	gb_run_cycles(&gb, 1000);
	for (unsigned int i = 0; i < 5; i++)
		if (gb.wram[0x200 + i] != want[i])
			return false;
	if (!gb.halted || !gb.ime || gb.hi[GB_IO(GB_IF)])
		return false;
	/* a button press wakes it into the joypad handler */
	gb_set_buttons(&gb, GB_BTN_A);
	gb_run_cycles(&gb, 1000);
	if (gb.wram[0x204] != 0x05 || gb.halted || gb.pc < 0x113 || gb.pc > 0x115 || !gb.ime)
		return false;
	/* released and pressed again: another interrupt; held: none */
	gb_set_buttons(&gb, 0);
	gb_set_buttons(&gb, GB_BTN_A | GB_BTN_UP);
	gb_set_buttons(&gb, GB_BTN_A | GB_BTN_UP);
	gb_run_cycles(&gb, 1000);
	if (gb.wram[0x205] != 0x05 || gb.wram[0x206] != 0)
		return false;
	/* with IME off a pending interrupt ends HALT and stays pending */
	for (unsigned int i = 0; i < sizeof(noime); i++)
		gb.wram[i] = noime[i];
	gb.pc = 0xC000;
	gb.r[GB_A] = 7;
	gb_run_cycles(&gb, 1000);
	if (!gb.halted || gb.r[GB_A] != 7)
		return false;
	gb_set_buttons(&gb, 0);
	gb_set_buttons(&gb, GB_BTN_START);
	gb_run_cycles(&gb, 1000);
	return !gb.halted && gb.r[GB_A] == 8 && gb.hi[GB_IO(GB_IF)] == GB_INT_JOYPAD && !gb.ime &&
	       gb.wram[0x206] == 0;
}

/* --- 4: joypad --- */

static bool t_joypad_test(void)
{
	static const uint8_t halt[] = { 0xF3, 0x76 };

	if (T_BOOT(halt))
		return false;
	gb_set_buttons(&gb, GB_BTN_RIGHT | GB_BTN_UP | GB_BTN_A | GB_BTN_START);
	gb_write(&gb, 0xFF00, 0x20); /* direction keys */
	if (gb_read(&gb, 0xFF00) != 0xEA)
		return false;
	gb_write(&gb, 0xFF00, 0x10); /* buttons */
	if (gb_read(&gb, 0xFF00) != 0xD6)
		return false;
	gb_write(&gb, 0xFF00, 0x30);
	if (gb_read(&gb, 0xFF00) != 0xFF)
		return false;
	gb_write(&gb, 0xFF00, 0x00);
	return gb_read(&gb, 0xFF00) == 0xC2;
}

/* --- 8: banking --- */

#define T_MARK_A 0x1234u /* in the bank's first chunk */
#define T_MARK_B 0x3FF0u /* in its second */

static bool t_bank_is(unsigned int bank)
{
	return gb_read(&gb, 0x4000 + T_MARK_A) == bank && gb_read(&gb, 0x4000 + T_MARK_B) == bank + 0x40;
}

static bool t_mbc_test(void)
{
	static const uint8_t prog[] = {
		/* 0100 */ 0x3E, 0x05,		/* LD A,5 */
		/* 0102 */ 0xEA, 0x00, 0x20,	/* LD (2000),A	ROM bank 5 */
		/* 0105 */ 0xFA, 0x34, 0x52,	/* LD A,(5234) */
		/* 0108 */ 0x47,		/* LD B,A */
		/* 0109 */ 0x3E, 0x0A,		/* LD A,0A */
		/* 010B */ 0xEA, 0x00, 0x00,	/* LD (0000),A	RAM on */
		/* 010E */ 0xEA, 0x10, 0xA0,	/* LD (A010),A */
		/* 0111 */ 0xF3,		/* DI */
		/* 0112 */ 0x76,		/* HALT */
	};

	for (unsigned int b = 0; b < T_CHUNKS / 2; b++) {
		t_rom[b * 0x4000 + T_MARK_A] = (uint8_t)b;
		t_rom[b * 0x4000 + T_MARK_B] = (uint8_t)(b + 0x40);
	}
	t_put(T_ENTRY, prog, sizeof(prog));

	/* MBC1 with 32 KiB of RAM */
	if (t_init(0x03, 3) || !t_bank_is(1))
		return false;
	gb_write(&gb, 0x2000, 0);
	if (!t_bank_is(1))
		return false;
	gb_write(&gb, 0x2100, 6);
	if (!t_bank_is(6) || gb_read(&gb, T_MARK_A) != 0)
		return false;
	gb_write(&gb, 0x3FFF, 0xEB); /* 5 bits, then the image's 8 banks: 0x0B -> 3 */
	if (!t_bank_is(3))
		return false;
	gb_write(&gb, 0x2000, 0x20); /* the low 5 bits are 0: bank 1 */
	if (!t_bank_is(1))
		return false;
	gb_write(&gb, 0xA000, 0x11); /* RAM off: ignored, reads FF */
	if (gb_read(&gb, 0xA000) != 0xFF)
		return false;
	gb_write(&gb, 0x0000, 0x0A);
	gb_write(&gb, 0xA000, 0x11);
	gb_write(&gb, 0xBFFF, 0x22);
	if (gb_read(&gb, 0xA000) != 0x11 || t_ram[0] != 0x11 || t_ram[0x1FFF] != 0x22)
		return false;
	gb_write(&gb, 0x4000, 2); /* mode 0: still RAM bank 0 */
	if (gb_read(&gb, 0xA000) != 0x11)
		return false;
	gb_write(&gb, 0x6000, 1); /* mode 1: RAM bank 2 */
	gb_write(&gb, 0xA000, 0x33);
	if (t_ram[0x4000] != 0x33 || t_ram[0] != 0x11)
		return false;
	gb_write(&gb, 0x0000, 0x00);
	if (gb_read(&gb, 0xA000) != 0xFF)
		return false;
	/* the same through a program */
	if (t_init(0x01, 2))
		return false;
	t_ram[0x10] = 0;
	gb_run_cycles(&gb, 200);
	if (gb.r[GB_B] != 5 || t_ram[0x10] != 0x0A || !gb.halted)
		return false;

	/* code that switches the bank it runs in goes on in the new bank */
	{
		static const uint8_t jump[] = { 0xF3, 0xC3, 0x00, 0x40 };	/* DI; JP 4000 */
		static const uint8_t sw[] = { 0x3E, 0x02, 0xEA, 0x00, 0x20 };	/* LD A,2; LD (2000),A */
		static const uint8_t in1[] = { 0x06, 0x11, 0x76 };		/* LD B,11; HALT */
		static const uint8_t in2[] = { 0x06, 0x77, 0x76 };		/* LD B,77; HALT */

		t_put(T_ENTRY, jump, sizeof(jump));
		t_put(0x4000, sw, sizeof(sw));
		t_put(0x4005, in1, sizeof(in1));
		t_put(0x8005, in2, sizeof(in2));
		if (t_init(0x01, 0))
			return false;
		gb_run_cycles(&gb, 200);
		if (gb.r[GB_B] != 0x77 || !gb.halted)
			return false;
	}

	/* MBC3: 7 bank bits, 0 -> 1, RAM banks 0..3, RTC registers read FF */
	if (t_init(0x13, 3) || !t_bank_is(1))
		return false;
	gb_write(&gb, 0x2000, 0x87);
	if (!t_bank_is(7))
		return false;
	gb_write(&gb, 0x2000, 0);
	if (!t_bank_is(1))
		return false;
	gb_write(&gb, 0x0000, 0x0A);
	gb_write(&gb, 0x4000, 3);
	gb_write(&gb, 0xA123, 0x44);
	if (t_ram[0x6123] != 0x44)
		return false;
	gb_write(&gb, 0x4000, 0x08);
	if (gb_read(&gb, 0xA123) != 0xFF)
		return false;

	/* MBC5: bank 0 selectable, 9 bank bits (the image wraps at 8 banks), 8 KiB of RAM */
	if (t_init(0x1B, 2) || !t_bank_is(1))
		return false;
	gb_write(&gb, 0x2000, 0);
	if (!t_bank_is(0))
		return false;
	gb_write(&gb, 0x2000, 0x04);
	gb_write(&gb, 0x3000, 0x01);
	if (!t_bank_is(4))
		return false;
	gb_write(&gb, 0x2FFF, 0x0A);
	if (!t_bank_is(2))
		return false;
	gb_write(&gb, 0x0000, 0x0A);
	gb_write(&gb, 0x4000, 1); /* one RAM bank only: bank 1 is bank 0 again */
	gb_write(&gb, 0xA005, 0x55);
	if (t_ram[5] != 0x55)
		return false;

	/* plain ROM ignores bank writes; unknown mappers and odd sizes are refused */
	if (t_init(0x00, 0) || !t_bank_is(1))
		return false;
	gb_write(&gb, 0x2000, 3);
	if (!t_bank_is(1) || gb_read(&gb, 0xA000) != 0xFF)
		return false;
	if (t_init(0x05, 0) != GB_EMAPPER || t_init(0xFC, 0) != GB_EMAPPER)
		return false;
	t_rom[0x147] = 0;
	return gb_init(&gb, t_chunks, 3, t_ram, sizeof(t_ram)) == GB_EROM &&
	       gb_init(&gb, t_chunks, 2, t_ram, sizeof(t_ram)) == GB_EROM;
}

/* --- 16: PPU timing --- */

static const uint8_t t_vbl[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0xAF,		/* XOR A */
	/* 0104 */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 0106 */ 0x47,		/* LD B,A */
	/* 0107 */ 0x3C,		/* INC A */
	/* 0108 */ 0xE0, 0xFF,		/* LDH (IE),A	VBlank */
	/* 010A */ 0xFB,		/* EI */
	/* 010B */ 0x76,		/* HALT */
	/* 010C */ 0x18, 0xFD,		/* JR 010B */
};
static const uint8_t t_vbl_isr[] = {
	/* 0040 */ 0x04,		/* INC B */
	/* 0041 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0043 */ 0x4F,		/* LD C,A */
	/* 0044 */ 0xF0, 0x41,		/* LDH A,(STAT) */
	/* 0046 */ 0x57,		/* LD D,A */
	/* 0047 */ 0xD9,		/* RETI */
};
static const uint8_t t_stat[] = {
	/* 0100 */ 0xF3,		/* DI */
	/* 0101 */ 0x3E, 0x40,		/* LD A,40 */
	/* 0103 */ 0xE0, 0x45,		/* LDH (LYC),A */
	/* 0105 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0107 */ 0xFE, 0x40,		/* CP 40 */
	/* 0109 */ 0x20, 0xFA,		/* JR NZ,0105 */
	/* 010B */ 0xF0, 0x41,		/* LDH A,(STAT)	28..60 cycles into line 40: mode 2 */
	/* 010D */ 0x47,		/* LD B,A */
	/* 010E */ 0x16, 0x07,		/* LD D,7 */
	/* 0110 */ 0x15,		/* DEC D */
	/* 0111 */ 0x20, 0xFD,		/* JR NZ,0110 */
	/* 0113 */ 0xF0, 0x41,		/* LDH A,(STAT)	160..192 cycles: mode 3 */
	/* 0115 */ 0x5F,		/* LD E,A */
	/* 0116 */ 0x0E, 0x08,		/* LD C,8 */
	/* 0118 */ 0x0D,		/* DEC C */
	/* 0119 */ 0x20, 0xFD,		/* JR NZ,0118 */
	/* 011B */ 0xF0, 0x41,		/* LDH A,(STAT)	308..340 cycles: mode 0 */
	/* 011D */ 0x4F,		/* LD C,A */
	/* 011E */ 0x76,		/* HALT */
};
static const uint8_t t_lyc[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x3E, 0x50,		/* LD A,50 */
	/* 0105 */ 0xE0, 0x45,		/* LDH (LYC),A */
	/* 0107 */ 0x3E, 0x40,		/* LD A,40 */
	/* 0109 */ 0xE0, 0x41,		/* LDH (STAT),A	LYC interrupt */
	/* 010B */ 0x3E, 0x02,		/* LD A,02 */
	/* 010D */ 0xE0, 0xFF,		/* LDH (IE),A	STAT */
	/* 010F */ 0xAF,		/* XOR A */
	/* 0110 */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 0112 */ 0x47,		/* LD B,A */
	/* 0113 */ 0xFB,		/* EI */
	/* 0114 */ 0x76,		/* HALT */
	/* 0115 */ 0x18, 0xFD,		/* JR 0114 */
};
static const uint8_t t_lyc_isr[] = {
	/* 0048 */ 0x04,		/* INC B */
	/* 0049 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 004B */ 0x4F,		/* LD C,A */
	/* 004C */ 0xD9,		/* RETI */
};

/* counts STAT interrupts in BC; t_statirq[4] is the STAT value */
static uint8_t t_statirq[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x3E, 0x00,		/* LD A,(the sources) */
	/* 0105 */ 0xE0, 0x41,		/* LDH (STAT),A */
	/* 0107 */ 0x3E, 0x02,		/* LD A,02 */
	/* 0109 */ 0xE0, 0xFF,		/* LDH (IE),A */
	/* 010B */ 0xAF,		/* XOR A */
	/* 010C */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 010E */ 0x01, 0x00, 0x00,	/* LD BC,0 */
	/* 0111 */ 0xFB,		/* EI */
	/* 0112 */ 0x76,		/* HALT */
	/* 0113 */ 0x18, 0xFD,		/* JR 0112 */
};
static const uint8_t t_statirq_isr[] = {
	/* 0048 */ 0x03,		/* INC BC */
	/* 0049 */ 0xD9,		/* RETI */
};

/* STAT interrupts in one frame with the sources `stat` enabled. */
static unsigned int t_stat_irqs(unsigned int stat)
{
	unsigned int before;

	t_statirq[4] = (uint8_t)stat;
	t_put(0x48, t_statirq_isr, sizeof(t_statirq_isr));
	if (T_BOOT(t_statirq))
		return 0xFFFF;
	gb_run_frame(&gb, false);
	before = gb.r[GB_B] << 8 | gb.r[GB_C];
	gb_run_frame(&gb, false);
	return (gb.r[GB_B] << 8 | gb.r[GB_C]) - before;
}

static bool t_ppu_timing_test(void)
{
	/* one per visible line for mode 2 and for mode 0. With both the interrupt line stays high
	   from mode 0 into the next line's mode 2 and falls in mode 3: one per line again, and one
	   more for the mode 2 of line 0, which follows VBlank */
	if (t_stat_irqs(0x20) != 144 || t_stat_irqs(0x08) != 144 || t_stat_irqs(0x28) != 145)
		return false;
	/* mode 1 once a frame, LY = LYC (line 0) once; together still once: line 0 follows mode 1
	   without the interrupt line falling */
	if (t_stat_irqs(0x10) != 1 || t_stat_irqs(0x40) != 1 || t_stat_irqs(0x50) != 1)
		return false;

	t_put(0x40, t_vbl_isr, sizeof(t_vbl_isr));
	t_put(0x48, t_lyc_isr, sizeof(t_lyc_isr));
	if (T_BOOT(t_vbl))
		return false;
	/* the first frame's VBlank comes before the program enabled it */
	for (unsigned int i = 0; i < 4; i++)
		gb_run_frame(&gb, false);
	if (gb.r[GB_B] != 3 || gb.r[GB_C] != 144 || (gb.r[GB_D] & 3) != 1)
		return false;
	if (gb.clk != 4 * GB_FRAME_CYCLES)
		return false;

	if (T_BOOT(t_stat))
		return false;
	gb_run_frame(&gb, false);
	gb_run_frame(&gb, false);
	if ((gb.r[GB_B] & 7) != 6 || (gb.r[GB_E] & 7) != 7 || (gb.r[GB_C] & 7) != 4 || !gb.halted)
		return false;

	if (T_BOOT(t_lyc))
		return false;
	for (unsigned int i = 0; i < 3; i++)
		gb_run_frame(&gb, false);
	if (gb.r[GB_B] != 3 || gb.r[GB_C] != 0x50)
		return false;
	/* LCD off: LY reads 0, no STAT interrupt; back on, a frame runs lines 0..153 */
	gb_write(&gb, 0xFF40, 0x11);
	gb_run_frame(&gb, false);
	if (gb.r[GB_B] != 3 || gb_read(&gb, 0xFF44) != 0 || (gb_read(&gb, 0xFF41) & 3) != 0)
		return false;
	gb_write(&gb, 0xFF40, 0x91);
	gb_run_frame(&gb, false);
	return gb.r[GB_B] == 4 && gb_read(&gb, 0xFF44) == 0;
}

/* --- 32: OAM DMA --- */

static bool t_dma_test(void)
{
	static const uint8_t halt[] = { 0xF3, 0x76 };

	if (T_BOOT(halt))
		return false;
	for (unsigned int i = 0; i < 0x100; i++)
		gb.wram[0x300 + i] = (uint8_t)(i * 7 + 3);
	gb_write(&gb, 0xFF46, 0xC3);
	for (unsigned int i = 0; i < 0xA0; i++)
		if (gb_read(&gb, 0xFE00 + i) != (uint8_t)(i * 7 + 3))
			return false;
	/* the unused area above OAM reads FF and ignores writes */
	gb_write(&gb, 0xFEA0, 0x12);
	return gb_read(&gb, 0xFEA0) == 0xFF && gb_read(&gb, 0xFF46) == 0xC3;
}

/* --- 64: serial --- */

static bool t_serial_test(void)
{
	static const uint8_t halt[] = { 0xF3, 0x76 };

	if (T_BOOT(halt))
		return false;
	gb_write(&gb, 0xFF0F, 0);
	gb_write(&gb, 0xFF01, 0x12);
	gb_write(&gb, 0xFF02, 0x81);
	gb_run_cycles(&gb, 4000);
	if (gb.hi[GB_IO(GB_IF)] || gb_read(&gb, 0xFF01) != 0x12 || !(gb_read(&gb, 0xFF02) & 0x80))
		return false;
	gb_run_cycles(&gb, 200);
	return gb.hi[GB_IO(GB_IF)] == GB_INT_SERIAL && gb_read(&gb, 0xFF01) == 0xFF &&
	       !(gb_read(&gb, 0xFF02) & 0x80);
}

/* --- 128: waiting loops --- */

/* Every program starts with this at 0100 and has its own code at 0110; the VBlank handler sets
   the flags the loops wait for, the timer handler counts in E. */
static const uint8_t t_idle_head[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x3E, 0x05,		/* LD A,05 */
	/* 0105 */ 0xE0, 0xFF,		/* LDH (IE),A	VBlank and timer */
	/* 0107 */ 0xAF,		/* XOR A */
	/* 0108 */ 0xE0, 0x0F,		/* LDH (IF),A */
	/* 010A */ 0x47,		/* LD B,A */
	/* 010B */ 0x5F,		/* LD E,A */
	/* 010C */ 0xFB,		/* EI */
	/* 010D */ 0xC3, 0x10, 0x01,	/* JP 0110 */
};
static const uint8_t t_idle_vblank[] = {
	/* 0040 */ 0xF5,		/* PUSH AF */
	/* 0041 */ 0x3E, 0x01,		/* LD A,1 */
	/* 0043 */ 0xE0, 0x85,		/* LDH (85),A */
	/* 0045 */ 0xEA, 0x80, 0xC0,	/* LD (C080),A */
	/* 0048 */ 0xF1,		/* POP AF */
	/* 0049 */ 0xD9,		/* RETI */
};
static const uint8_t t_idle_timer[] = {
	/* 0050 */ 0xF5,		/* PUSH AF	a wait loop's flags must survive */
	/* 0051 */ 0x1C,		/* INC E */
	/* 0052 */ 0xF1,		/* POP AF */
	/* 0053 */ 0xD9,		/* RETI */
};

/* the usual wait for VBlank: a flag in HRAM; B counts the frames */
static const uint8_t t_idle_hram[] = {
	/* 0110 */ 0xAF,		/* XOR A */
	/* 0111 */ 0xE0, 0x85,		/* LDH (85),A */
	/* 0113 */ 0xF0, 0x85,		/* LDH A,(85) */
	/* 0115 */ 0xA7,		/* AND A */
	/* 0116 */ 0x28, 0xFB,		/* JR Z,0113 */
	/* 0118 */ 0x04,		/* INC B */
	/* 0119 */ 0x18, 0xF5,		/* JR 0110 */
};
/* the flag in work RAM, read with LD A,(nn), closed with JP */
static const uint8_t t_idle_wram[] = {
	/* 0110 */ 0xAF,		/* XOR A */
	/* 0111 */ 0xEA, 0x80, 0xC0,	/* LD (C080),A */
	/* 0114 */ 0xFA, 0x80, 0xC0,	/* LD A,(C080) */
	/* 0117 */ 0xB7,		/* OR A */
	/* 0118 */ 0xCA, 0x14, 0x01,	/* JP Z,0114 */
	/* 011B */ 0x04,		/* INC B */
	/* 011C */ 0xC3, 0x10, 0x01,	/* JP 0110 */
};
/* through HL with BIT, and a fast timer interrupting the wait */
static const uint8_t t_idle_hl[] = {
	/* 0110 */ 0x3E, 0xF0,		/* LD A,F0 */
	/* 0112 */ 0xE0, 0x06,		/* LDH (TMA),A	an overflow every 256 cycles */
	/* 0114 */ 0x3E, 0x05,		/* LD A,05 */
	/* 0116 */ 0xE0, 0x07,		/* LDH (TAC),A */
	/* 0118 */ 0x21, 0x80, 0xC0,	/* LD HL,C080 */
	/* 011B */ 0x36, 0x00,		/* LD (HL),0 */
	/* 011D */ 0xCB, 0x46,		/* BIT 0,(HL) */
	/* 011F */ 0x28, 0xFC,		/* JR Z,011D */
	/* 0121 */ 0x04,		/* INC B */
	/* 0122 */ 0x18, 0xF7,		/* JR 011B */
};
/* polling LY for line 144 and for its end */
static const uint8_t t_idle_ly[] = {
	/* 0110 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0112 */ 0xFE, 0x90,		/* CP 90 */
	/* 0114 */ 0x20, 0xFA,		/* JR NZ,0110 */
	/* 0116 */ 0x04,		/* INC B */
	/* 0117 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0119 */ 0xFE, 0x90,		/* CP 90 */
	/* 011B */ 0x28, 0xFA,		/* JR Z,0117 */
	/* 011D */ 0x18, 0xF1,		/* JR 0110 */
};
/* a jump to itself, left by interrupts only, with the fast timer */
static const uint8_t t_idle_self[] = {
	/* 0110 */ 0x3E, 0xF0,		/* LD A,F0 */
	/* 0112 */ 0xE0, 0x06,		/* LDH (TMA),A */
	/* 0114 */ 0x3E, 0x05,		/* LD A,05 */
	/* 0116 */ 0xE0, 0x07,		/* LDH (TAC),A */
	/* 0118 */ 0x18, 0xFE,		/* JR 0118 */
};
/* not to be skipped: STAT's mode, DIV, a counting loop, a loop that stores */
static const uint8_t t_idle_stat[] = {
	/* 0110 */ 0xF0, 0x41,		/* LDH A,(STAT) */
	/* 0112 */ 0xE6, 0x03,		/* AND 3 */
	/* 0114 */ 0x20, 0xFA,		/* JR NZ,0110	until mode 0 */
	/* 0116 */ 0x04,		/* INC B */
	/* 0117 */ 0xF0, 0x41,		/* LDH A,(STAT) */
	/* 0119 */ 0xE6, 0x03,		/* AND 3 */
	/* 011B */ 0x28, 0xFA,		/* JR Z,0117	until it ends */
	/* 011D */ 0x18, 0xF1,		/* JR 0110 */
};
static const uint8_t t_idle_div[] = {
	/* 0110 */ 0xF0, 0x04,		/* LDH A,(DIV) */
	/* 0112 */ 0xE6, 0x0F,		/* AND 0F */
	/* 0114 */ 0x20, 0xFA,		/* JR NZ,0110 */
	/* 0116 */ 0x04,		/* INC B */
	/* 0117 */ 0xF0, 0x04,		/* LDH A,(DIV) */
	/* 0119 */ 0xE6, 0x0F,		/* AND 0F */
	/* 011B */ 0x28, 0xFA,		/* JR Z,0117 */
	/* 011D */ 0x18, 0xF1,		/* JR 0110 */
};
static const uint8_t t_idle_count[] = {
	/* 0110 */ 0x0E, 0x00,		/* LD C,0 */
	/* 0112 */ 0x0D,		/* DEC C */
	/* 0113 */ 0x20, 0xFD,		/* JR NZ,0112	256 times */
	/* 0115 */ 0x04,		/* INC B */
	/* 0116 */ 0x18, 0xF8,		/* JR 0110 */
};
static const uint8_t t_idle_store[] = {
	/* 0110 */ 0xAF,		/* XOR A */
	/* 0111 */ 0xE0, 0x85,		/* LDH (85),A */
	/* 0113 */ 0xF0, 0x85,		/* LDH A,(85) */
	/* 0115 */ 0xE0, 0x86,		/* LDH (86),A	a store: the loop does more than wait */
	/* 0117 */ 0xA7,		/* AND A */
	/* 0118 */ 0x28, 0xF9,		/* JR Z,0113 */
	/* 011A */ 0x04,		/* INC B */
	/* 011B */ 0x18, 0xF3,		/* JR 0110 */
};

/* Waits that record when they ended, in ticks of a timer of 16 cycles, one byte a frame at C100.
   They are run with 0..6 NOPs in front: the interrupt or the new line then falls on every
   place in the loop, also between its read and its jump. */
static const uint8_t t_idle_stamp[] = {
	/* 0110 */ 0x3E, 0x05,		/* LD A,05 */
	/* 0112 */ 0xE0, 0x07,		/* LDH (TAC),A */
	/* 0114 */ 0xAF,		/* XOR A */
	/* 0115 */ 0xE0, 0x85,		/* LDH (85),A */
	/* 0117 */ 0xF0, 0x85,		/* LDH A,(85) */
	/* 0119 */ 0xA7,		/* AND A */
	/* 011A */ 0x28, 0xFB,		/* JR Z,0117 */
	/* 011C */ 0xF0, 0x05,		/* LDH A,(TIMA) */
	/* 011E */ 0x26, 0xC1,		/* LD H,C1 */
	/* 0120 */ 0x68,		/* LD L,B */
	/* 0121 */ 0x77,		/* LD (HL),A */
	/* 0122 */ 0x04,		/* INC B */
	/* 0123 */ 0x18, 0xEF,		/* JR 0114 */
};
/* the same for line 144 found by polling LY, with interrupts off: nothing but the loop's own
   read tells it that the line began */
static const uint8_t t_idle_lystamp[] = {
	/* 0110 */ 0xF3,		/* DI */
	/* 0111 */ 0x3E, 0x05,		/* LD A,05 */
	/* 0113 */ 0xE0, 0x07,		/* LDH (TAC),A */
	/* 0115 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0117 */ 0xFE, 0x90,		/* CP 90 */
	/* 0119 */ 0x20, 0xFA,		/* JR NZ,0115 */
	/* 011B */ 0xF0, 0x05,		/* LDH A,(TIMA) */
	/* 011D */ 0x26, 0xC1,		/* LD H,C1 */
	/* 011F */ 0x68,		/* LD L,B */
	/* 0120 */ 0x77,		/* LD (HL),A */
	/* 0121 */ 0x04,		/* INC B */
	/* 0122 */ 0xF0, 0x44,		/* LDH A,(LY) */
	/* 0124 */ 0xFE, 0x90,		/* CP 90 */
	/* 0126 */ 0x28, 0xFA,		/* JR Z,0122 */
	/* 0128 */ 0x18, 0xEB,		/* JR 0115 */
};

#define T_IDLE_FRAMES 5u

struct t_idle_mark {
	uint32_t rw[2], clk, sum;
	uint16_t pc, sp, div;
	uint8_t ime, halted;
};

/* Runs the program, `pad` NOPs and then `code` at 0110, for T_IDLE_FRAMES frames; the machine
   after each into m[]. Returns the cycles skipped. */
static uint32_t t_idle_run(const uint8_t *code, unsigned int n, unsigned int pad, bool off,
			   struct t_idle_mark *m)
{
	t_put(0x40, t_idle_vblank, sizeof(t_idle_vblank));
	t_put(0x50, t_idle_timer, sizeof(t_idle_timer));
	for (unsigned int i = 0; i < 0x30; i++)
		t_rom[0x110 + i] = i < pad ? 0x00 : i < pad + n ? code[i - pad] : 0x76;
	if (T_BOOT(t_idle_head))
		return 0;
	gb.idle_off = off;
	for (unsigned int f = 0; f < T_IDLE_FRAMES; f++, m++) {
		uint32_t sum = 0;

		gb_run_frame(&gb, false);
		for (unsigned int i = 0; i < sizeof(gb.wram); i++)
			sum = sum * 31 + gb.wram[i];
		for (unsigned int i = 0; i < sizeof(gb.hi); i++)
			sum = sum * 31 + gb.hi[i];
		*m = (struct t_idle_mark){ { gb.rw[0], gb.rw[1] }, gb.clk, sum, gb.pc, gb.sp, gb.div,
					   gb.ime, gb.halted };
	}
	return gb.idle_skipped;
}

static bool t_idle_same(const struct t_idle_mark *a, const struct t_idle_mark *b)
{
	for (unsigned int f = 0; f < T_IDLE_FRAMES; f++, a++, b++)
		if (a->rw[0] != b->rw[0] || a->rw[1] != b->rw[1] || a->clk != b->clk ||
		    a->sum != b->sum || a->pc != b->pc || a->sp != b->sp || a->div != b->div ||
		    a->ime != b->ime || a->halted != b->halted)
			return false;
	return true;
}

static bool t_idle_test(void)
{
	static const struct {
		const uint8_t *code;
		uint8_t size;
		uint8_t pads;	/* run with 0 .. pads - 1 NOPs in front (relative jumps only) */
		bool skips;	/* much of the time is skipped / none is */
		bool frames;	/* B is the number of VBlanks seen */
	} progs[] = {
		{ t_idle_hram, sizeof(t_idle_hram), 1, true, true },
		{ t_idle_wram, sizeof(t_idle_wram), 1, true, true },
		{ t_idle_hl, sizeof(t_idle_hl), 1, true, true },
		{ t_idle_ly, sizeof(t_idle_ly), 1, true, false },
		{ t_idle_self, sizeof(t_idle_self), 1, true, false },
		{ t_idle_stamp, sizeof(t_idle_stamp), 7, true, true },
		{ t_idle_lystamp, sizeof(t_idle_lystamp), 7, true, false },
		{ t_idle_stat, sizeof(t_idle_stat), 1, false, false },
		{ t_idle_div, sizeof(t_idle_div), 1, false, false },
		{ t_idle_count, sizeof(t_idle_count), 1, false, false },
		{ t_idle_store, sizeof(t_idle_store), 1, false, true },
	};
	static struct t_idle_mark plain[T_IDLE_FRAMES], quick[T_IDLE_FRAMES];

	for (unsigned int i = 0; i < sizeof(progs) / sizeof(progs[0]); i++)
		for (unsigned int pad = 0; pad < progs[i].pads; pad++) {
			uint32_t skipped, last;

			if (t_idle_run(progs[i].code, progs[i].size, pad, true, plain))
				return false;
			skipped = t_idle_run(progs[i].code, progs[i].size, pad, false, quick);
			if (!t_idle_same(plain, quick))
				return false;
			/* a third at least: a fast timer leaves less to skip between its interrupts */
			if (progs[i].skips ? skipped < T_IDLE_FRAMES * GB_FRAME_CYCLES / 3 : skipped != 0)
				return false;
			/* the programs did what they are for: B counted frames or passes, or E the
			   timer; the flag loops left their wait once a frame */
			last = plain[T_IDLE_FRAMES - 1].rw[0];
			if (!(last & 0xFF0000FFu))
				return false;
			if (progs[i].frames && (last & 0xFF) != T_IDLE_FRAMES - 1)
				return false;
		}
	return true;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	unsigned int fail = 0;

	(void)load_base;
	(void)image_size;
	if (!t_timer_test())
		fail |= 1;
	if (!t_irq_test())
		fail |= 2;
	if (!t_joypad_test())
		fail |= 4;
	if (!t_mbc_test())
		fail |= 8;
	if (!t_ppu_timing_test())
		fail |= 16;
	if (!t_dma_test())
		fail |= 32;
	if (!t_serial_test())
		fail |= 64;
	if (!t_idle_test())
		fail |= 128;
	sim_exit_code = fail;
}
