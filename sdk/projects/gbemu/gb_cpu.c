/* LR35902 interpreter and interrupt dispatch (gb.h). */
#include "gb_opt.h"
#include "gb.h"

#define R gb->r
#define A R[GB_A]
#define F R[GB_F]
#define HL ((unsigned int)(R[GB_H_] << 8 | R[GB_L]))
#define SET_HL(v) (R[GB_H_] = (uint8_t)((v) >> 8), R[GB_L] = (uint8_t)(v))

/* Cycles of each opcode, conditional ones not taken; 0xCB is counted by its handler. */
static const uint8_t gb_cycles[256] = {
	4,  12, 8,  8,  4,  4,  8,  4,  20, 8,  8,  8,  4,  4,  8,  4,
	4,  12, 8,  8,  4,  4,  8,  4,  12, 8,  8,  8,  4,  4,  8,  4,
	8,  12, 8,  8,  4,  4,  8,  4,  8,  8,  8,  8,  4,  4,  8,  4,
	8,  12, 8,  8,  12, 12, 12, 4,  8,  8,  8,  8,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	8,  8,  8,  8,  8,  8,  4,  8,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	4,  4,  4,  4,  4,  4,  8,  4,  4,  4,  4,  4,  4,  4,  8,  4,
	8,  12, 12, 16, 12, 16, 8,  16, 8,  16, 12, 0,  12, 24, 8,  16,
	8,  12, 12, 4,  12, 16, 8,  16, 8,  16, 12, 4,  12, 4,  8,  16,
	12, 12, 8,  4,  4,  16, 8,  16, 16, 4,  16, 4,  4,  4,  8,  16,
	12, 12, 8,  4,  4,  16, 8,  16, 12, 8,  16, 4,  4,  4,  8,  16,
};

GB_INLINE unsigned int rd(struct gb *gb, unsigned int a)
{
	uintptr_t p = gb->map[a >> 13];

	if (p)
		return *(const uint8_t *)(p + a);
	return gb_read(gb, a);
}

GB_INLINE void wr(struct gb *gb, unsigned int a, unsigned int v)
{
	uintptr_t p;

	if (a >= 0xA000 && (p = gb->map[a >> 13]) != 0) /* VRAM stores are watched by the bus */
		*(uint8_t *)(p + a) = (uint8_t)v;
	else
		gb_write(gb, a, v);
}

/* Writes from the interpreter: a write the bus handles may switch banks, so the fetch page is
   looked up again after it. */
#define WR(a, v)                                                     \
	do {                                                         \
		unsigned int a_ = (a);                               \
		uintptr_t p_;                                        \
		if (a_ >= 0xA000 && (p_ = gb->map[a_ >> 13]) != 0) { \
			*(uint8_t *)(p_ + a_) = (uint8_t)(v);        \
		} else {                                             \
			gb_write(gb, a_, (v));                       \
			page = NO_PAGE;                              \
		}                                                    \
	} while (0)
/* Opcode and operand bytes come through `base`, the map entry of 8 KiB slot `page`. */
#define NO_PAGE 8u
#define FETCH(v)                                                     \
	do {                                                         \
		if ((pc >> 13) == page) {                            \
			(v) = *(const uint8_t *)(base + pc);         \
		} else {                                             \
			page = pc >> 13;                             \
			base = gb->map[page];                        \
			if (base) {                                  \
				(v) = *(const uint8_t *)(base + pc); \
			} else {                                     \
				page = NO_PAGE;                      \
				(v) = gb_read(gb, pc);               \
			}                                            \
		}                                                    \
		pc = (pc + 1) & 0xFFFF;                              \
	} while (0)
#define FETCH16(v)                    \
	do {                          \
		unsigned int hi_;     \
		FETCH(v);             \
		FETCH(hi_);           \
		(v) |= hi_ << 8;      \
	} while (0)
#define PUSH16(v)                                    \
	do {                                         \
		unsigned int sp_ = gb->sp;           \
		sp_ = (sp_ - 1) & 0xFFFF;            \
		WR(sp_, (v) >> 8);                 \
		sp_ = (sp_ - 1) & 0xFFFF;            \
		WR(sp_, (v) & 0xFF);               \
		gb->sp = (uint16_t)sp_;              \
	} while (0)
#define POP16(v)                                     \
	do {                                         \
		unsigned int sp_ = gb->sp;           \
		(v) = rd(gb, sp_);                   \
		sp_ = (sp_ + 1) & 0xFFFF;            \
		(v) |= rd(gb, sp_) << 8;             \
		gb->sp = (uint16_t)((sp_ + 1) & 0xFFFF); \
	} while (0)

/* The eight accumulator operations of 0x80..0xBF and their immediate forms. */
static void gb_alu(struct gb *gb, unsigned int kind, unsigned int v)
{
	unsigned int a = A, r, f;

	switch (kind) {
	case 1: /* ADC */
		r = a + v + ((F >> 4) & 1);
		goto add;
	case 0: /* ADD */
		r = a + v;
add:
		f = (((a ^ v ^ r) & 0x10) << 1) | ((r >> 4) & GB_FC);
		break;
	case 3: /* SBC */
		r = a - v - ((F >> 4) & 1);
		goto sub;
	case 2: /* SUB */
	case 7: /* CP */
		r = a - v;
sub:
		f = GB_FN | (((a ^ v ^ r) & 0x10) << 1) | ((r >> 4) & GB_FC);
		break;
	case 4: /* AND */
		r = a & v;
		f = GB_FH;
		break;
	case 5: /* XOR */
		r = a ^ v;
		f = 0;
		break;
	default: /* OR */
		r = a | v;
		f = 0;
		break;
	}
	r &= 0xFF;
	if (!r)
		f |= GB_FZ;
	F = (uint8_t)f;
	if (kind != 7)
		A = (uint8_t)r;
}

static unsigned int gb_inc(struct gb *gb, unsigned int v)
{
	unsigned int f = F & GB_FC;

	v = (v + 1) & 0xFF;
	if (!v)
		f |= GB_FZ;
	if (!(v & 0xF))
		f |= GB_FH;
	F = (uint8_t)f;
	return v;
}

static unsigned int gb_dec(struct gb *gb, unsigned int v)
{
	unsigned int f = (F & GB_FC) | GB_FN;

	v = (v - 1) & 0xFF;
	if (!v)
		f |= GB_FZ;
	if ((v & 0xF) == 0xF)
		f |= GB_FH;
	F = (uint8_t)f;
	return v;
}

static void gb_daa(struct gb *gb)
{
	unsigned int a = A, f = F, c = f & GB_FC;

	if (!(f & GB_FN)) {
		if (c || a > 0x99) {
			a += 0x60;
			c = GB_FC;
		}
		if ((f & GB_FH) || (a & 0x0F) > 0x09)
			a += 0x06;
	} else {
		if (c)
			a -= 0x60;
		if (f & GB_FH)
			a -= 0x06;
	}
	a &= 0xFF;
	A = (uint8_t)a;
	F = (uint8_t)((f & GB_FN) | c | (a ? 0 : GB_FZ));
}

/* The 0xCB page; returns its cycles. */
static unsigned int gb_cb(struct gb *gb, unsigned int op)
{
	unsigned int reg = op & 7, bit = (op >> 3) & 7, v, c, cin = (F >> 4) & 1;

	v = reg == 6 ? rd(gb, HL) : R[reg];
	switch (op >> 6) {
	case 0:
		switch (bit) {
		case 0: /* RLC */
			c = v >> 7;
			v = (v << 1 | c) & 0xFF;
			break;
		case 1: /* RRC */
			c = v & 1;
			v = v >> 1 | c << 7;
			break;
		case 2: /* RL */
			c = v >> 7;
			v = (v << 1 | cin) & 0xFF;
			break;
		case 3: /* RR */
			c = v & 1;
			v = v >> 1 | cin << 7;
			break;
		case 4: /* SLA */
			c = v >> 7;
			v = (v << 1) & 0xFF;
			break;
		case 5: /* SRA */
			c = v & 1;
			v = v >> 1 | (v & 0x80);
			break;
		case 6: /* SWAP */
			c = 0;
			v = (v << 4 | v >> 4) & 0xFF;
			break;
		default: /* SRL */
			c = v & 1;
			v >>= 1;
			break;
		}
		F = (uint8_t)((v ? 0 : GB_FZ) | (c ? GB_FC : 0));
		break;
	case 1: /* BIT */
		F = (uint8_t)((F & GB_FC) | GB_FH | ((v >> bit) & 1 ? 0 : GB_FZ));
		return reg == 6 ? 12 : 8;
	case 2: /* RES */
		v &= ~(1u << bit);
		break;
	default: /* SET */
		v |= 1u << bit;
		break;
	}
	if (reg == 6) {
		wr(gb, HL, v);
		return 16;
	}
	R[reg] = (uint8_t)v;
	return 8;
}

/* --- waiting loops (gb.h) --- */

#define GB_IDLE_MAX 16u /* bytes from the target of a backward jump to its end */

/*
 * Checks the loop from `target` to `end` (the address after its closing jump) and remembers it
 * as one that can be skipped (idle_pc) or not (idle_no). It can be if it is straight-line code in ROM (nothing rewrites that unnoticed)
 * of instructions that only read: register moves and arithmetic, loads from fixed addresses or
 * through an HL the loop does not change, BIT, and the jump back. Reads of DIV, TIMA and STAT
 * rule it out: they change inside a CPU run.
 */
static void gb_idle_check(struct gb *gb, unsigned int target, unsigned int end)
{
	unsigned int a = target, cycles = 0, hl = HL;
	bool ok = end <= 0x8000, reads_hl = false, writes_hl = false, io = false, closed = false;

	while (ok && a < end) {
		unsigned int op = rd(gb, a), n = 1, reg = op & 7, addr = 0x10000;

		cycles += gb_cycles[op];
		if (op >= 0x40 && op < 0xC0) { /* LD r,r' and the accumulator operations */
			if (op < 0x80) {
				unsigned int dst = (op >> 3) & 7;

				if (dst == 6) /* LD (HL),r and HALT */
					ok = false;
				if (dst == GB_H_ || dst == GB_L)
					writes_hl = true;
			}
			if (reg == 6) {
				reads_hl = true;
				addr = hl;
			}
		} else {
			switch (op) {
			case 0x00: case 0x07: case 0x0F: case 0x17: case 0x1F: case 0x27: case 0x2F:
			case 0x37: case 0x3F: /* NOP, rotates of A, DAA, CPL, SCF, CCF */
			case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C:
			case 0x1D: case 0x3C: case 0x3D: /* INC r, DEC r */
				break;
			case 0x24: case 0x25: case 0x2C: case 0x2D: /* INC / DEC of H, L */
				writes_hl = true;
				break;
			case 0x26: case 0x2E: /* LD H,n / LD L,n */
				writes_hl = true;
				n = 2;
				break;
			case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x3E: /* LD r,n */
			case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6:
			case 0xFE: /* accumulator operation with n */
				n = 2;
				break;
			case 0xF0: /* LDH A,(n) */
				addr = 0xFF00 | rd(gb, a + 1);
				n = 2;
				break;
			case 0xFA: /* LD A,(nn) */
				addr = rd(gb, a + 1) | rd(gb, a + 2) << 8;
				n = 3;
				break;
			case 0xCB:
				op = rd(gb, a + 1);
				reg = op & 7;
				n = 2;
				if (op >> 6 == 1) { /* BIT */
					cycles += reg == 6 ? 12 : 8;
					if (reg == 6) {
						reads_hl = true;
						addr = hl;
					}
				} else if (reg == 6) { /* stores to (HL) */
					ok = false;
				} else {
					cycles += 8;
					if (reg == GB_H_ || reg == GB_L)
						writes_hl = true;
				}
				break;
			case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: /* JR, taken */
				n = 2;
				cycles += 12 - gb_cycles[op];
				closed = true;
				break;
			case 0xC3: case 0xC2: case 0xCA: case 0xD2: case 0xDA: /* JP, taken */
				n = 3;
				cycles += 16 - gb_cycles[op];
				closed = true;
				break;
			default:
				ok = false;
				break;
			}
		}
		if (closed && a + n != end) /* a jump inside the loop */
			ok = false;
		if (addr >= 0xFE00 && addr < 0xFF80) {
			if (addr == 0xFF04 || addr == 0xFF05 || addr == 0xFF41)
				ok = false; /* DIV, TIMA and STAT's mode change inside a run */
			io = true;
		}
		a += n;
	}
	if (!(ok && closed && a == end && !(reads_hl && writes_hl) && !gb->idle_off)) {
		gb->idle_no = (uint16_t)end;
		if (gb->idle_pc == end)
			gb->idle_pc = 0;
		return;
	}
	gb->idle_pc = (uint16_t)end;
	gb->idle_target = (uint16_t)target;
	gb->idle_hl = (uint16_t)hl;
	gb->idle_hl_used = reads_hl;
	gb->idle_io = io;
	gb->idle_cycles = cycles;
}

/*
 * The jump of `cyc` cycles ending at `end` was taken back to `target`. If the loop only reads,
 * exactly one iteration passed since its last closing (so no interrupt ran in between) and the
 * registers are what they were then, every iteration up to run_until repeats this one: their
 * cycles are added to clk without running them. A loop that reads I/O registers also needs its
 * last closing in this CPU run: those registers change between runs.
 */
static void gb_idle(struct gb *gb, unsigned int target, unsigned int end, unsigned int cyc)
{
	uint32_t now = gb->clk + cyc, skip = 0;

	if (end != gb->idle_pc || target != gb->idle_target || (gb->idle_hl_used && HL != gb->idle_hl)) {
		gb_idle_check(gb, target, end);
		if (gb->idle_pc != end)
			return;
	} else if (now - gb->idle_clk == gb->idle_cycles && gb->rw[0] == gb->idle_rw[0] &&
		   gb->rw[1] == gb->idle_rw[1] && (gb->idle_fresh || !gb->idle_io)) {
		int32_t left = (int32_t)(gb->run_until - now);

		if (left > 0)
			skip = (uint32_t)left / gb->idle_cycles * gb->idle_cycles;
		gb->idle_skipped += skip;
		gb->clk += skip;
	}
	gb->idle_clk = now + skip;
	gb->idle_rw[0] = gb->rw[0];
	gb->idle_rw[1] = gb->rw[1];
	gb->idle_fresh = 1;
}

/* In the interpreter, after a jump from before `pc` to `w` was taken: a short loop closed. The
   loop last found to do more than read costs one compare here. */
#define IDLE_LOOP(w)                                                  \
	do {                                                          \
		if (pc != gb->idle_no && pc - (w) - 1 < GB_IDLE_MAX)  \
			gb_idle(gb, (w), pc, cyc);                    \
	} while (0)

GB_INLINE bool gb_cond(const struct gb *gb, unsigned int op)
{
	unsigned int f = gb->r[GB_F];
	bool set = op & 0x10 ? f & GB_FC : f & GB_FZ;

	return op & 0x08 ? set : !set;
}

/* Runs instructions while clk is before run_until (handlers pull run_until in to stop it). */
static void gb_cpu_exec(struct gb *gb)
{
	unsigned int pc = gb->pc, page = NO_PAGE;
	uintptr_t base = 0;

	gb->idle_fresh = 0;

	while ((int32_t)(gb->run_until - gb->clk) > 0) {
		unsigned int op, cyc, v, w, p;

		FETCH(op);
		cyc = gb_cycles[op];
		switch (op) {
		case 0x00:
			break;
		case 0x01: case 0x11: case 0x21: case 0x31: /* LD rr,nn */
			FETCH16(v);
			p = op >> 4;
			if (p == 3) {
				gb->sp = (uint16_t)v;
			} else {
				R[2 * p] = (uint8_t)(v >> 8);
				R[2 * p + 1] = (uint8_t)v;
			}
			break;
		case 0x02: case 0x12: /* LD (BC),A / LD (DE),A */
			p = op >> 3;
			WR(R[p] << 8 | R[p + 1], A);
			break;
		case 0x0A: case 0x1A: /* LD A,(BC) / LD A,(DE) */
			p = (op >> 3) & 2;
			A = (uint8_t)rd(gb, R[p] << 8 | R[p + 1]);
			break;
		case 0x22: case 0x32: /* LD (HL+),A / LD (HL-),A */
			v = HL;
			WR(v, A);
			v += op == 0x22 ? 1 : 0xFFFF;
			SET_HL(v);
			break;
		case 0x2A: case 0x3A: /* LD A,(HL+) / LD A,(HL-) */
			v = HL;
			A = (uint8_t)rd(gb, v);
			v += op == 0x2A ? 1 : 0xFFFF;
			SET_HL(v);
			break;
		case 0x03: case 0x13: case 0x23: /* INC rr */
			p = op >> 3;
			if (!++R[p + 1])
				R[p]++;
			break;
		case 0x33:
			gb->sp++;
			break;
		case 0x0B: case 0x1B: case 0x2B: /* DEC rr */
			p = (op >> 3) & 6;
			if (!R[p + 1]--)
				R[p]--;
			break;
		case 0x3B:
			gb->sp--;
			break;
		case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x3C:
			p = op >> 3;
			R[p] = (uint8_t)gb_inc(gb, R[p]);
			break;
		case 0x34:
			v = HL;
			WR(v, gb_inc(gb, rd(gb, v)));
			break;
		case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x3D:
			p = op >> 3;
			R[p] = (uint8_t)gb_dec(gb, R[p]);
			break;
		case 0x35:
			v = HL;
			WR(v, gb_dec(gb, rd(gb, v)));
			break;
		case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x3E:
			FETCH(v);
			R[op >> 3] = (uint8_t)v;
			break;
		case 0x36:
			FETCH(v);
			WR(HL, v);
			break;
		case 0x07: /* RLCA */
			v = A;
			v = (v << 1 | v >> 7) & 0xFF;
			A = (uint8_t)v;
			F = (uint8_t)((v & 1) << 4);
			break;
		case 0x0F: /* RRCA */
			v = A;
			F = (uint8_t)((v & 1) << 4);
			A = (uint8_t)(v >> 1 | v << 7);
			break;
		case 0x17: /* RLA */
			v = A << 1 | ((F >> 4) & 1);
			A = (uint8_t)v;
			F = (uint8_t)((v >> 4) & GB_FC);
			break;
		case 0x1F: /* RRA */
			v = A;
			A = (uint8_t)(v >> 1 | (F & GB_FC) << 3);
			F = (uint8_t)((v & 1) << 4);
			break;
		case 0x08: /* LD (nn),SP */
			FETCH16(v);
			WR(v, gb->sp & 0xFF);
			WR((v + 1) & 0xFFFF, gb->sp >> 8);
			break;
		case 0x09: case 0x19: case 0x29: case 0x39: /* ADD HL,rr */
			p = (op >> 3) & 6;
			w = p == 6 ? gb->sp : (unsigned int)(R[p] << 8 | R[p + 1]);
			v = HL;
			p = v + w;
			F = (uint8_t)((F & GB_FZ) | (((v ^ w ^ p) >> 7) & GB_FH) |
				      ((p >> 12) & GB_FC));
			SET_HL(p);
			break;
		case 0x10: /* STOP: waits like HALT */
			pc = (pc + 1) & 0xFFFF;
			gb->halted = 1;
			gb->run_until = gb->clk;
			break;
		case 0x76: /* HALT */
			gb->halted = 1;
			gb->run_until = gb->clk;
			break;
		case 0x20: case 0x28: case 0x30: case 0x38: /* JR cc,e */
			if (!gb_cond(gb, op)) {
				pc = (pc + 1) & 0xFFFF;
				break;
			}
			cyc = 12;
			/* fall through */
		case 0x18: /* JR e */
			FETCH(v);
			w = (pc + (unsigned int)(int8_t)v) & 0xFFFF;
			IDLE_LOOP(w);
			pc = w;
			break;
		case 0x27:
			gb_daa(gb);
			break;
		case 0x2F: /* CPL */
			A = (uint8_t)~A;
			F |= GB_FN | GB_FH;
			break;
		case 0x37: /* SCF */
			F = (uint8_t)((F & GB_FZ) | GB_FC);
			break;
		case 0x3F: /* CCF */
			F = (uint8_t)((F ^ GB_FC) & (GB_FZ | GB_FC));
			break;
		case 0xC0: case 0xC8: case 0xD0: case 0xD8: /* RET cc */
			if (!gb_cond(gb, op))
				break;
			cyc = 20;
			POP16(v);
			pc = v;
			break;
		case 0xD9: /* RETI */
			gb->ime = 1;
			gb->run_until = gb->clk;
			/* fall through */
		case 0xC9: /* RET */
			POP16(v);
			pc = v;
			break;
		case 0xC1: case 0xD1: case 0xE1: /* POP rr */
			POP16(v);
			p = (op >> 3) & 6;
			R[p] = (uint8_t)(v >> 8);
			R[p + 1] = (uint8_t)v;
			break;
		case 0xF1: /* POP AF */
			POP16(v);
			A = (uint8_t)(v >> 8);
			F = (uint8_t)(v & 0xF0);
			break;
		case 0xC5: case 0xD5: case 0xE5: /* PUSH rr */
			p = (op >> 3) & 6;
			v = R[p] << 8 | R[p + 1];
			PUSH16(v);
			break;
		case 0xF5: /* PUSH AF */
			v = A << 8 | F;
			PUSH16(v);
			break;
		case 0xC2: case 0xCA: case 0xD2: case 0xDA: /* JP cc,nn */
			if (!gb_cond(gb, op)) {
				pc = (pc + 2) & 0xFFFF;
				break;
			}
			cyc = 16;
			/* fall through */
		case 0xC3: /* JP nn */
			FETCH16(v);
			IDLE_LOOP(v);
			pc = v;
			break;
		case 0xE9: /* JP HL */
			pc = HL;
			break;
		case 0xC4: case 0xCC: case 0xD4: case 0xDC: /* CALL cc,nn */
			if (!gb_cond(gb, op)) {
				pc = (pc + 2) & 0xFFFF;
				break;
			}
			cyc = 24;
			/* fall through */
		case 0xCD: /* CALL nn */
			FETCH16(v);
			PUSH16(pc);
			pc = v;
			break;
		case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7:
		case 0xFF: /* RST */
			PUSH16(pc);
			pc = op & 0x38;
			break;
		case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6:
		case 0xFE: /* accumulator operation with n */
			FETCH(v);
			gb_alu(gb, (op >> 3) & 7, v);
			break;
		case 0xCB:
			FETCH(v);
			cyc = gb_cb(gb, v);
			if (cyc > 8) /* (HL) may be a banking register */
				page = NO_PAGE;
			break;
		case 0xE0: /* LDH (n),A */
			FETCH(v);
			if (v >= 0x80 && v != 0xFF) /* HRAM is plain memory */
				gb->hi[0x100 + v] = A;
			else
				gb_write(gb, 0xFF00 | v, A);
			break;
		case 0xF0: /* LDH A,(n) */
			FETCH(v);
			if (v >= 0x80) /* HRAM and IE */
				A = gb->hi[0x100 + v];
			else
				A = (uint8_t)gb_read(gb, 0xFF00 | v);
			break;
		case 0xE2: /* LD (C),A */
			gb_write(gb, 0xFF00 | R[GB_C], A);
			break;
		case 0xF2: /* LD A,(C) */
			A = (uint8_t)gb_read(gb, 0xFF00 | R[GB_C]);
			break;
		case 0xEA: /* LD (nn),A */
			FETCH16(v);
			WR(v, A);
			break;
		case 0xFA: /* LD A,(nn) */
			FETCH16(v);
			A = (uint8_t)rd(gb, v);
			break;
		case 0xE8: /* ADD SP,e */
		case 0xF8: /* LD HL,SP+e */
			FETCH(v);
			v = (unsigned int)(int8_t)v;
			w = gb->sp;
			p = w + v;
			F = (uint8_t)((((w ^ v ^ p) & 0x10) << 1) | (((w ^ v ^ p) >> 4) & GB_FC));
			if (op == 0xE8)
				gb->sp = (uint16_t)p;
			else
				SET_HL(p);
			break;
		case 0xF9: /* LD SP,HL */
			gb->sp = (uint16_t)HL;
			break;
		case 0xF3: /* DI */
			gb->ime = 0;
			gb->ime_delay = 0;
			break;
		case 0xFB: /* EI: IME after the next instruction (gb_cpu_run) */
			gb->ime_delay = 1;
			gb->run_until = gb->clk;
			break;
		default:
			if (op >= 0xC0) /* undefined opcode: no operation */
				break;
			v = op & 7;
			v = v == 6 ? rd(gb, HL) : R[v];
			if (op >= 0x80) {
				gb_alu(gb, (op >> 3) & 7, v);
				break;
			}
			p = (op >> 3) & 7; /* LD r,r' */
			if (p == 6)
				WR(HL, v);
			else
				R[p] = (uint8_t)v;
			break;
		}
		gb->clk += cyc;
	}
	gb->pc = (uint16_t)pc;
}

/* Runs the CPU until `target` or until a timer register write asks for a new event time. */
void gb_cpu_run(struct gb *gb, uint32_t target)
{
	while ((int32_t)(target - gb->clk) > 0 && !gb->resched) {
		unsigned int pending, page;

		if (gb->ime_delay == 1) {
			/* the instruction after EI runs before interrupts are taken */
			gb->ime_delay = 2;
			gb->run_until = gb->clk + 1;
			gb_cpu_exec(gb);
			if (gb->ime_delay == 2) {
				gb->ime_delay = 0;
				gb->ime = 1;
			}
			continue;
		}
		pending = gb->hi[GB_IO(GB_IF)] & gb->hi[GB_IO(GB_IE)] & 0x1F;
		if (pending) {
			gb->halted = 0;
			if (gb->ime) {
				unsigned int n = 0, pc = gb->pc;

				while (!(pending & 1)) {
					pending >>= 1;
					n++;
				}
				gb->ime = 0;
				gb->hi[GB_IO(GB_IF)] &= (uint8_t)~(1u << n);
				PUSH16(pc);
				(void)page;
				gb->pc = (uint16_t)(0x40 + 8 * n);
				gb->clk += 20;
				continue;
			}
		}
		if (gb->halted) {
			gb->clk = target;
			break;
		}
		gb->run_until = target;
		gb_cpu_exec(gb);
	}
}
