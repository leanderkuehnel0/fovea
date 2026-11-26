/* The gbemu CPU core (sdk/projects/gbemu/gb_cpu.c) in the GDB simulator, with ../hooks/sim_start.S.
   Every instruction result is compared with a reference written here from the instruction's
   definition (nibble and decimal arithmetic), not with the core's own formulas. plugin_main sets
   sim_exit_code to the failure bit mask (0 = pass):
     1  ADD ADC SUB SBC AND XOR OR CP: result or flags, from each register, (HL) and immediate
     2  INC / DEC of a register or (HL): result or flags
     4  DAA after ADD, ADC, SUB, SBC of two BCD bytes is not the decimal result
     8  a 0xCB opcode (rotates, shifts, SWAP, BIT, RES, SET; registers and (HL))
     16 RLCA RRCA RLA RRA CPL SCF CCF
     32 ADD HL,rr / ADD SP,e / LD HL,SP+e / INC rr / DEC rr
     64 the fixed program: loads, stack, CALL/RET, JR loop, LDH, LD (nn),SP, PUSH/POP AF, JP
     128 the fixed program's cycle count (400 up to its HALT), an undefined opcode's, or a
         program of conditional JR / JP / CALL / RET taken and not taken (332 cycles), POP AF */
#include "t_gb.h"

static const uint8_t t_vals[] = { 0x00, 0x01, 0x0F, 0x10, 0x7F, 0x80, 0xFF, 0xFE,
				  0x55, 0xAA, 0x99, 0x09, 0x0A, 0x3C, 0xF0, 0x08 };
#define T_NVALS (sizeof(t_vals))
#define T_HL 0xC100u

static unsigned int t_flags(bool z, bool n, bool h, bool c)
{
	return (z ? GB_FZ : 0) | (n ? GB_FN : 0) | (h ? GB_FH : 0) | (c ? GB_FC : 0);
}

/* --- 1: accumulator operations --- */

static void t_ref_alu(unsigned int kind, unsigned int a, unsigned int v, unsigned int cin,
		      unsigned int *ra, unsigned int *rf)
{
	unsigned int r, c;
	bool h = false, cy = false, n = false;

	switch (kind) {
	case 0:
	case 1:
		c = kind == 1 ? cin : 0;
		r = a + v + c;
		h = (a & 15) + (v & 15) + c > 15;
		cy = r > 255;
		break;
	case 2:
	case 3:
	case 7:
		c = kind == 3 ? cin : 0;
		r = a + 256 - v - c;
		h = (a & 15) < (v & 15) + c;
		cy = a < v + c;
		n = true;
		break;
	case 4:
		r = a & v;
		h = true;
		break;
	case 5:
		r = a ^ v;
		break;
	default:
		r = a | v;
		break;
	}
	r %= 256;
	*rf = t_flags(r == 0, n, h, cy);
	*ra = kind == 7 ? a : r;
}

static void t_set_reg(unsigned int reg, unsigned int v)
{
	if (reg == 6) {
		gb.r[GB_H_] = T_HL >> 8;
		gb.r[GB_L] = T_HL & 0xFF;
		gb.wram[T_HL - 0xC000] = (uint8_t)v;
	} else {
		gb.r[reg] = (uint8_t)v;
	}
}

static unsigned int t_get_reg(unsigned int reg)
{
	return reg == 6 ? gb.wram[T_HL - 0xC000] : gb.r[reg];
}

static bool t_alu(void)
{
	for (unsigned int kind = 0; kind < 8; kind++)
		for (unsigned int i = 0; i < T_NVALS; i++)
			for (unsigned int j = 0; j < T_NVALS; j++)
				for (unsigned int cin = 0; cin < 2; cin++) {
					/* the operand register rotates; 8 = immediate */
					unsigned int reg = (i + j + cin + kind) % 9;
					unsigned int a = t_vals[i], v = t_vals[j], ra, rf;
					uint8_t code[2];

					if (reg == GB_A)
						v = a;
					gb.r[GB_A] = (uint8_t)a;
					gb.r[GB_F] = (uint8_t)(cin ? GB_FC | GB_FZ : GB_FN | GB_FH);
					if (reg == 8) {
						code[0] = (uint8_t)(0xC6 | kind << 3);
						code[1] = (uint8_t)v;
						t_exec(code, 2);
					} else {
						t_set_reg(reg, v);
						code[0] = (uint8_t)(0x80 | kind << 3 | reg);
						t_exec(code, 1);
					}
					t_ref_alu(kind, a, v, cin, &ra, &rf);
					if (gb.r[GB_A] != ra || gb.r[GB_F] != rf)
						return false;
				}
	return true;
}

/* --- 2: INC / DEC --- */

static bool t_incdec(void)
{
	for (unsigned int v = 0; v < 256; v++)
		for (unsigned int reg = 0; reg < 8; reg++)
			for (unsigned int dec = 0; dec < 2; dec++) {
				unsigned int cin = (v ^ reg) & 1, r = (v + (dec ? 255 : 1)) % 256;
				unsigned int f = t_flags(r == 0, dec, dec ? (v & 15) == 0 : (v & 15) == 15,
							 cin);
				uint8_t code = (uint8_t)(0x04 | dec | reg << 3);

				if (reg == GB_F) /* slot 6 is (HL) */
					t_set_reg(6, v);
				else
					gb.r[reg] = (uint8_t)v;
				gb.r[GB_F] = (uint8_t)(cin ? GB_FC : GB_FZ | GB_FN | GB_FH);
				t_exec(&code, 1);
				if (t_get_reg(reg) != r || gb.r[GB_F] != f)
					return false;
			}
	return true;
}

/* --- 4: DAA --- */

static unsigned int t_bcd(unsigned int n)
{
	return (n / 10) << 4 | n % 10;
}

static bool t_daa(void)
{
	/* ADD / ADC / SUB / SBC A,B then DAA */
	static const uint8_t ops[4] = { 0x80, 0x88, 0x90, 0x98 };

	for (unsigned int k = 0; k < 4; k++)
		for (unsigned int x = 0; x < 100; x++)
			for (unsigned int y = (x * 7 + k) % 3; y < 100; y += 3) {
				unsigned int cin = k & 1, r, f;
				uint8_t code[2] = { ops[k], 0x27 };
				bool cy;

				if (k < 2) {
					r = x + y + cin;
					cy = r > 99;
				} else {
					r = x + 100 - y - cin;
					cy = x < y + cin;
				}
				r = t_bcd(r % 100);
				f = t_flags(r == 0, k >= 2, false, cy);
				gb.r[GB_A] = (uint8_t)t_bcd(x);
				gb.r[GB_B] = (uint8_t)t_bcd(y);
				gb.r[GB_F] = (uint8_t)(cin ? GB_FC : 0);
				t_exec(code, 2);
				if (gb.r[GB_A] != r || gb.r[GB_F] != f)
					return false;
			}
	return true;
}

/* --- 8: the 0xCB page --- */

static void t_ref_cb(unsigned int op, unsigned int v, unsigned int fin, unsigned int *rv,
		     unsigned int *rf)
{
	unsigned int bit = (op / 8) % 8, cin = fin & GB_FC ? 1 : 0, r = v, c = 0;

	switch (op / 64) {
	case 0:
		switch (bit) {
		case 0:
			c = v / 128;
			r = v * 2 % 256 + c;
			break;
		case 1:
			c = v % 2;
			r = v / 2 + c * 128;
			break;
		case 2:
			c = v / 128;
			r = v * 2 % 256 + cin;
			break;
		case 3:
			c = v % 2;
			r = v / 2 + cin * 128;
			break;
		case 4:
			c = v / 128;
			r = v * 2 % 256;
			break;
		case 5:
			c = v % 2;
			r = v / 2 + (v / 128) * 128;
			break;
		case 6:
			r = v % 16 * 16 + v / 16;
			break;
		default:
			c = v % 2;
			r = v / 2;
			break;
		}
		*rf = t_flags(r == 0, false, false, c);
		break;
	case 1:
		*rf = t_flags(!((v >> bit) % 2), false, true, cin);
		break;
	case 2:
		if ((v >> bit) % 2)
			r = v - (1u << bit);
		*rf = fin;
		break;
	default:
		if (!((v >> bit) % 2))
			r = v + (1u << bit);
		*rf = fin;
		break;
	}
	*rv = r;
}

static bool t_cb(void)
{
	for (unsigned int op = 0; op < 256; op++)
		for (unsigned int i = 0; i < T_NVALS; i++)
			for (unsigned int cin = 0; cin < 2; cin++) {
				unsigned int reg = op & 7, v = t_vals[i], rv, rf;
				unsigned int fin = cin ? GB_FC | GB_FN : GB_FZ | GB_FH;
				uint8_t code[2] = { 0xCB, (uint8_t)op };

				t_set_reg(reg, v);
				gb.r[GB_F] = (uint8_t)fin;
				t_exec(code, 2);
				t_ref_cb(op, v, fin, &rv, &rf);
				if (t_get_reg(reg) != rv || gb.r[GB_F] != rf)
					return false;
			}
	return true;
}

/* --- 16: accumulator rotates and flag instructions --- */

static bool t_misc(void)
{
	static const uint8_t ops[7] = { 0x07, 0x0F, 0x17, 0x1F, 0x2F, 0x37, 0x3F };

	for (unsigned int k = 0; k < 7; k++)
		for (unsigned int a = 0; a < 256; a++)
			for (unsigned int fin = 0; fin < 16; fin++) {
				unsigned int f = fin << 4, cin = f & GB_FC ? 1 : 0, r = a, rf;

				switch (k) {
				case 0:
					r = a * 2 % 256 + a / 128;
					rf = t_flags(false, false, false, a / 128);
					break;
				case 1:
					r = a / 2 + a % 2 * 128;
					rf = t_flags(false, false, false, a % 2);
					break;
				case 2:
					r = a * 2 % 256 + cin;
					rf = t_flags(false, false, false, a / 128);
					break;
				case 3:
					r = a / 2 + cin * 128;
					rf = t_flags(false, false, false, a % 2);
					break;
				case 4:
					r = 255 - a;
					rf = t_flags(f & GB_FZ, true, true, cin);
					break;
				case 5:
					rf = t_flags(f & GB_FZ, false, false, true);
					break;
				default:
					rf = t_flags(f & GB_FZ, false, false, !cin);
					break;
				}
				gb.r[GB_A] = (uint8_t)a;
				gb.r[GB_F] = (uint8_t)f;
				t_exec(&ops[k], 1);
				if (gb.r[GB_A] != r || gb.r[GB_F] != rf)
					return false;
			}
	return true;
}

/* --- 32: 16-bit arithmetic --- */

static const uint16_t t_words[] = { 0x0000, 0x0001, 0x00FF, 0x0100, 0x0FFF, 0x1000, 0x7FFF,
				    0x8000, 0xFFFF, 0xFF00, 0x1234, 0xF00F, 0x0800, 0x00F0 };
#define T_NWORDS (sizeof(t_words) / sizeof(t_words[0]))

static void t_set_pair(unsigned int p, unsigned int v)
{
	if (p == 3) {
		gb.sp = (uint16_t)v;
	} else {
		gb.r[2 * p] = (uint8_t)(v >> 8);
		gb.r[2 * p + 1] = (uint8_t)v;
	}
}

static unsigned int t_get_pair(unsigned int p)
{
	return p == 3 ? gb.sp : (unsigned int)(gb.r[2 * p] << 8 | gb.r[2 * p + 1]);
}

static bool t_wide(void)
{
	for (unsigned int i = 0; i < T_NWORDS; i++)
		for (unsigned int j = 0; j < T_NWORDS; j++)
			for (unsigned int p = 0; p < 4; p++) {
				unsigned int hl = t_words[i], v = p == 2 ? hl : t_words[j];
				unsigned int fin = (i + j) & 1 ? GB_FZ | GB_FN : GB_FH | GB_FC;
				unsigned int r = (hl + v) % 65536;
				unsigned int f = (fin & GB_FZ) |
						 t_flags(false, false, hl % 4096 + v % 4096 > 4095,
							 hl + v > 65535);
				uint8_t code = (uint8_t)(0x09 | p << 4);

				t_set_pair(p, v);
				t_set_pair(2, hl);
				gb.r[GB_F] = (uint8_t)fin;
				t_exec(&code, 1);
				if (t_get_pair(2) != r || gb.r[GB_F] != f)
					return false;
			}
	/* ADD SP,e and LD HL,SP+e: flags from the unsigned low byte addition */
	for (unsigned int i = 0; i < T_NWORDS; i++)
		for (unsigned int e = 0; e < 256; e += 5)
			for (unsigned int k = 0; k < 2; k++) {
				unsigned int sp = t_words[i];
				unsigned int r = (sp + e + (e > 127 ? 65536 - 256 : 0)) % 65536;
				unsigned int f = t_flags(false, false, sp % 16 + e % 16 > 15,
							 sp % 256 + e > 255);
				uint8_t code[2] = { k ? 0xF8 : 0xE8, (uint8_t)e };

				gb.sp = (uint16_t)sp;
				t_set_pair(2, 0x5A5A);
				gb.r[GB_F] = 0xF0;
				t_exec(code, 2);
				if (gb.r[GB_F] != f || gb.sp != (k ? sp : r) ||
				    t_get_pair(2) != (k ? r : 0x5A5A))
					return false;
			}
	/* INC rr / DEC rr: no flags */
	for (unsigned int i = 0; i < T_NWORDS; i++)
		for (unsigned int p = 0; p < 4; p++)
			for (unsigned int dec = 0; dec < 2; dec++) {
				unsigned int v = t_words[i];
				uint8_t code = (uint8_t)(0x03 | dec << 3 | p << 4);

				t_set_pair(p, v);
				gb.r[GB_F] = 0xA0;
				t_exec(&code, 1);
				if (t_get_pair(p) != (v + (dec ? 65535 : 1)) % 65536 || gb.r[GB_F] != 0xA0)
					return false;
			}
	return true;
}

/* --- 64, 128: a fixed program --- */

static const uint8_t t_prog[] = {
	/* 0100 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0 */
	/* 0103 */ 0x21, 0x00, 0xC1,	/* LD HL,C100 */
	/* 0106 */ 0x3E, 0x12,		/* LD A,12 */
	/* 0108 */ 0x22,		/* LD (HL+),A	[C100] = 12 */
	/* 0109 */ 0x3C,		/* INC A */
	/* 010A */ 0x22,		/* LD (HL+),A	[C101] = 13 */
	/* 010B */ 0x36, 0x77,		/* LD (HL),77	[C102] = 77 */
	/* 010D */ 0x01, 0x34, 0x12,	/* LD BC,1234 */
	/* 0110 */ 0xC5,		/* PUSH BC */
	/* 0111 */ 0xD1,		/* POP DE	DE = 1234 */
	/* 0112 */ 0xCD, 0x30, 0x01,	/* CALL 0130	A = D + E = 46 */
	/* 0115 */ 0xEA, 0x03, 0xC1,	/* LD (C103),A */
	/* 0118 */ 0x08, 0x04, 0xC1,	/* LD (C104),SP	[C104] = F0, [C105] = DF */
	/* 011B */ 0x06, 0x05,		/* LD B,5 */
	/* 011D */ 0xAF,		/* XOR A */
	/* 011E */ 0x80,		/* ADD A,B */
	/* 011F */ 0x05,		/* DEC B */
	/* 0120 */ 0x20, 0xFC,		/* JR NZ,011E	A = 5 + 4 + 3 + 2 + 1 */
	/* 0122 */ 0xE0, 0x80,		/* LDH (80),A	[FF80] = 0F */
	/* 0124 */ 0xF5,		/* PUSH AF	F = Z N from DEC B */
	/* 0125 */ 0xE1,		/* POP HL	HL = 0FC0 */
	/* 0126 */ 0x3A,		/* LD A,(HL-)	A = ROM[0FC0] = 5A, HL = 0FBF */
	/* 0127 */ 0xC3, 0x50, 0x01,	/* JP 0150 (past the header) */
};
static const uint8_t t_prog_sub[] = {
	/* 0130 */ 0x7A,		/* LD A,D */
	/* 0131 */ 0x83,		/* ADD A,E */
	/* 0132 */ 0xC9,		/* RET */
};
static const uint8_t t_prog_end[] = {
	/* 0150 */ 0x11, 0xFF, 0xFF,	/* LD DE,FFFF */
	/* 0153 */ 0x13,		/* INC DE */
	/* 0154 */ 0x1B,		/* DEC DE */
	/* 0155 */ 0x1B,		/* DEC DE	DE = FFFE */
	/* 0156 */ 0xF3,		/* DI */
	/* 0157 */ 0x76,		/* HALT */
};
#define T_PROG_CYCLES 400u /* up to the HALT */

static unsigned int t_program(void)
{
	static const struct {
		uint16_t addr;
		uint8_t value;
	} mem[] = { { 0xC100, 0x12 }, { 0xC101, 0x13 }, { 0xC102, 0x77 }, { 0xC103, 0x46 },
		    { 0xC104, 0xF0 }, { 0xC105, 0xDF }, { 0xFF80, 0x0F }, { 0xDFEF, 0x0F },
		    { 0xDFEE, 0xC0 } };
	unsigned int fail = 0;
	uint32_t start;

	t_put(0x130, t_prog_sub, sizeof(t_prog_sub));
	t_put(0x150, t_prog_end, sizeof(t_prog_end));
	t_rom[0x0FC0] = 0x5A;
	if (T_BOOT(t_prog))
		return 64;
	start = gb.clk;
	gb_run_cycles(&gb, T_PROG_CYCLES);
	if (gb.clk != start + T_PROG_CYCLES || gb.pc != 0x157 || gb.halted)
		fail |= 128;
	gb_run_cycles(&gb, 100);
	if (!gb.halted || gb.pc != 0x158 || gb.clk != start + T_PROG_CYCLES + 100)
		fail |= 64;
	for (unsigned int i = 0; i < sizeof(mem) / sizeof(mem[0]); i++)
		if (gb_read(&gb, mem[i].addr) != mem[i].value)
			fail |= 64;
	if (gb.r[GB_A] != 0x5A || gb.r[GB_B] != 0x00 || gb.r[GB_C] != 0x34 || gb.r[GB_D] != 0xFF ||
	    gb.r[GB_E] != 0xFE || gb.r[GB_H_] != 0x0F || gb.r[GB_L] != 0xBF || gb.sp != 0xDFF0 ||
	    gb.ime)
		fail |= 64;
	/* an undefined opcode is a 4-cycle no-operation */
	{
		static const uint8_t undef[] = { 0xD3, 0x3C };

		gb.r[GB_A] = 1;
		start = gb.clk;
		gb.wram[0] = undef[0];
		gb.wram[1] = undef[1];
		gb.wram[2] = 0x76;
		gb.pc = 0xC000;
		gb.halted = 0;
		gb_run_cycles(&gb, 8);
		if (gb.r[GB_A] != 2 || gb.pc != 0xC002 || gb.clk != start + 8)
			fail |= 128;
	}
	return fail;
}

/* --- 128: conditional jumps, calls and returns, taken and not --- */

static const uint8_t t_cond_entry[] = {
	/* 0100 */ 0xC3, 0x00, 0x02,	/* JP 0200		16 */
};
static const uint8_t t_cond[] = {
	/* 0200 */ 0x31, 0xF0, 0xDF,	/* LD SP,DFF0		12 */
	/* 0203 */ 0x01, 0xFF, 0x12,	/* LD BC,12FF		12 */
	/* 0206 */ 0xC5,		/* PUSH BC		16 */
	/* 0207 */ 0xF1,		/* POP AF		12	F keeps its high nibble */
	/* 0208 */ 0xF5,		/* PUSH AF		16 */
	/* 0209 */ 0xD1,		/* POP DE		12	DE = 12F0 */
	/* 020A */ 0xAF,		/* XOR A		4	Z set, C clear */
	/* 020B */ 0x20, 0x02,		/* JR NZ,020F		8 */
	/* 020D */ 0x28, 0x01,		/* JR Z,0210		12 */
	/* 020F */ 0x76,		/* HALT			(not reached) */
	/* 0210 */ 0xC2, 0x0F, 0x02,	/* JP NZ,020F		12 */
	/* 0213 */ 0xCA, 0x17, 0x02,	/* JP Z,0217		16 */
	/* 0216 */ 0x76,
	/* 0217 */ 0xC4, 0x0F, 0x02,	/* CALL NZ,020F		12 */
	/* 021A */ 0xCC, 0x40, 0x02,	/* CALL Z,0240		24 + 28 */
	/* 021D */ 0xD4, 0x44, 0x02,	/* CALL NC,0244		24 + 28 */
	/* 0220 */ 0xDC, 0x0F, 0x02,	/* CALL C,020F		12 */
	/* 0223 */ 0x37,		/* SCF			4 */
	/* 0224 */ 0x38, 0x01,		/* JR C,0227		12 */
	/* 0226 */ 0x76,
	/* 0227 */ 0x30, 0xFD,		/* JR NC,0226		8 */
	/* 0229 */ 0xDA, 0x2D, 0x02,	/* JP C,022D		16 */
	/* 022C */ 0x76,
	/* 022D */ 0xD2, 0x0F, 0x02,	/* JP NC,020F		12 */
	/* 0230 */ 0xF3,		/* DI			4 */
	/* 0231 */ 0x76,		/* HALT */
};
static const uint8_t t_cond_subs[] = {
	/* 0240 */ 0xC0,		/* RET NZ		8 */
	/* 0241 */ 0xC8,		/* RET Z		20 */
	/* 0242 */ 0x76, 0x76,
	/* 0244 */ 0xD8,		/* RET C		8 */
	/* 0245 */ 0xD0,		/* RET NC		20 */
	/* 0246 */ 0x76,
};
#define T_COND_CYCLES 332u /* up to the last HALT */

static bool t_cond_test(void)
{
	uint32_t start;

	t_put(0x200, t_cond, sizeof(t_cond));
	t_put(0x240, t_cond_subs, sizeof(t_cond_subs));
	if (T_BOOT(t_cond_entry))
		return false;
	start = gb.clk;
	gb_run_cycles(&gb, T_COND_CYCLES);
	return gb.clk == start + T_COND_CYCLES && gb.pc == 0x231 && !gb.halted &&
	       gb.r[GB_D] == 0x12 && gb.r[GB_E] == 0xF0 && gb.sp == 0xDFF0;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	unsigned int fail;

	(void)load_base;
	(void)image_size;
	fail = t_program();
	if (!t_cond_test())
		fail |= 128;
	if (!t_alu())
		fail |= 1;
	if (!t_incdec())
		fail |= 2;
	if (!t_daa())
		fail |= 4;
	if (!t_cb())
		fail |= 8;
	if (!t_misc())
		fail |= 16;
	if (!t_wide())
		fail |= 32;
	sim_exit_code = fail;
}
