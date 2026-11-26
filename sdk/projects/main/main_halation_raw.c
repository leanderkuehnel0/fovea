/*
 * main: halation on the raw (Bayer) image: the sources, the blur and the pass that adds the halo
 * (main_halation_raw.h).
 *
 * Cost (GDB simulator, instructions counted on a 4080 x 96 L12X16 image): reading the sources,
 * every quad (a thin neon tube is one quad high), is about 7 a dark 16-byte block of five quads in
 * both rows, passed over on bit 11 of each pixel (MAIN_HALATION_RAW_T is above 2048), and about
 * 25 a bright quad (the top 8 bits of each pixel: the table goes in steps of 16). Adding the halo,
 * only where it is not 0, is about 95 a quad: four pixels unpacked and packed byte by byte, with
 * the few registers spilled. In all about 36 a pixel for a bright sky over 40 % of the frame (the
 * halo reaches every quad), 20 for lights at night, against the grain's 32.
 */
#include "main_halation_raw.h"

#define MAIN_HALATION_RAW_HOT __attribute__((optimize("O2")))
#define MAIN_HALATION_RAW_HALF (MAIN_HALATION_RAW_CELL / 2u)	/* quads from a cell's edge to its centre */
#define MAIN_HALATION_RAW_PAD (MAIN_HALATION_RAW_COLS + 2u * MAIN_HALATION_RAW_R2)

_Static_assert(MAIN_HALATION_RAW_T >= 2048u && !(MAIN_HALATION_RAW_T & 15u),
	       "the quick test reads bit 11 only, the table the top 8 bits");
_Static_assert(MAIN_HALATION_RAW_CELL == 8u, "the mean is >> 6");
_Static_assert(MAIN_HALATION_RAW_A1 + MAIN_HALATION_RAW_A2 == 256u, "the halo's parts");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the L12X16 block masks");

/* sigma 1 cell, windowed by (1 - (d / 4)^2)^2 */
const uint16_t main_halation_raw_k1[MAIN_HALATION_RAW_R1 + 1u] = { 14744, 7859, 1122, 31 };
/* sigma 3.5 cells, windowed by (1 - (d / 11)^2)^2 */
const uint16_t main_halation_raw_k2[MAIN_HALATION_RAW_R2 + 1u] = {
	4512, 4258, 3582, 2676, 1768, 1023, 512, 216, 73, 18, 2,
};

typedef uint32_t __attribute__((may_alias)) main_halation_raw_u32;

static uint16_t main_halation_raw_tab[MAIN_HALATION_RAW_SRC_N];	/* s by (v >> 4) - (T >> 4) */
/* the source rows of cells around the halo row being made, as isqrt(4 x mean s) */
static uint8_t main_halation_raw_ring[MAIN_HALATION_RAW_RING][MAIN_HALATION_RAW_COLS];
static uint8_t main_halation_raw_any[MAIN_HALATION_RAW_RING];	/* a ring row is not all 0 */
/*
 * The source row being read, summed (from 0); then the rim's vertical blur, from R2 on, with R2
 * zeros either side for the horizontal blur (the two uses never overlap). The glow's likewise.
 */
static uint32_t main_halation_raw_acc[MAIN_HALATION_RAW_PAD];
static uint32_t main_halation_raw_a2[MAIN_HALATION_RAW_PAD];
static uint16_t main_halation_raw_d[2][MAIN_HALATION_RAW_COLS];	/* the last two halo rows */
static uint16_t main_halation_raw_ln[MAIN_HALATION_RAW_COLS];	/* a quad row's halo by cell */

uint32_t main_halation_raw_src(uint32_t v)
{
	uint32_t x, s;

	if (v < MAIN_HALATION_RAW_T)
		return 0;
	if (v > MAIN_GRAIN_RAW_MAX)
		v = MAIN_GRAIN_RAW_MAX;
	/* the middle of v's step of 16, as the table has it; 1024 x 1528^2 fits */
	x = ((v - MAIN_HALATION_RAW_T) & ~15u) + 8u;
	s = 1024u * x * x /
	    ((MAIN_GRAIN_RAW_MAX - MAIN_HALATION_RAW_T) * (MAIN_GRAIN_RAW_MAX - MAIN_HALATION_RAW_T));
	v = MAIN_HALATION_RAW_T + x;
	if (v > MAIN_HALATION_RAW_CLIP0)	/* 7.5 (15360) over the ramp */
		s += 15360u / (MAIN_HALATION_RAW_CLIP1 - MAIN_HALATION_RAW_CLIP0) *
		     ((v < MAIN_HALATION_RAW_CLIP1 ? v : MAIN_HALATION_RAW_CLIP1) - MAIN_HALATION_RAW_CLIP0);
	return s;
}

/* floor(sqrt(n)), n <= 65536 */
static uint32_t main_halation_raw_isqrt(uint32_t n)
{
	uint32_t r = 0, b = 1u << 16;

	while (b > n)
		b >>= 2;
	for (; b; b >>= 2) {
		if (n >= r + b) {
			n -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
	}
	return r;
}

/* The larger pixel of the pair at b, >> 4. */
MAIN_GRAIN_RAW_INLINE uint32_t main_halation_raw_top8(const uint8_t *b, unsigned int pack)
{
	uint32_t h0, h1;

	if (pack == MAIN_GRAIN_PACK_L16) {
		h0 = (b[0] | (uint32_t)b[1] << 8) >> 4;
		h1 = (b[2] | (uint32_t)b[3] << 8) >> 4;
	} else if (pack == MAIN_GRAIN_PACK_B12) {
		h0 = b[0];
		h1 = (uint32_t)(b[1] & 15u) << 4 | (uint32_t)b[2] >> 4;
	} else {
		h0 = (uint32_t)(b[1] & 15u) << 4 | (uint32_t)b[0] >> 4;
		h1 = b[2];
	}
	return h0 > h1 ? h0 : h1;
}

/* The quad of the pairs at a (upper row) and b into its cell's sum. */
MAIN_GRAIN_RAW_INLINE void main_halation_raw_src_quad(const uint8_t *a, const uint8_t *b,
						      unsigned int pack, uint32_t *acc)
{
	uint32_t m = main_halation_raw_top8(a, pack), m1 = main_halation_raw_top8(b, pack);

	if (m1 > m)
		m = m1;
	if (m < MAIN_HALATION_RAW_T >> 4)
		return;
	m -= MAIN_HALATION_RAW_T >> 4;
	*acc += main_halation_raw_tab[m < MAIN_HALATION_RAW_SRC_N ? m : MAIN_HALATION_RAW_SRC_N - 1u];
}

/* The next pair's offset after the one at *o (*ph: its pair's place in an L12X16 block). */
MAIN_GRAIN_RAW_INLINE void main_halation_raw_next(uint32_t *o, uint32_t *ph, unsigned int pack)
{
	if (pack == MAIN_GRAIN_PACK_L16) {
		*o += 4u;
	} else if (pack != MAIN_GRAIN_PACK_L12X16 || ++*ph < 5u) {
		*o += 3u;
	} else {
		*ph = 0;
		*o += 4u;	/* past the block's zero byte */
	}
}

/* The sources of the quad row in rows r and r + pitch into acc, a cell every 8 quads. */
MAIN_GRAIN_RAW_INLINE void main_halation_raw_src_row(const uint8_t *r, uint32_t pitch,
						     uint32_t quads, unsigned int pack,
						     uint32_t *acc)
{
	uint32_t q = 0, o = 0, ph = 0;

	if (pack == MAIN_GRAIN_PACK_L12X16 && !(((uint32_t)r | pitch) & 3u)) {
		/* bit 11 of each pixel: byte 3k + 1 bit 3 and byte 3k + 2 bit 7 of pair k */
		for (; q + 5u <= quads; q += 5u, o += 16u) {
			const main_halation_raw_u32 *wa = (const main_halation_raw_u32 *)(r + o);
			const main_halation_raw_u32 *wb = (const main_halation_raw_u32 *)(r + pitch + o);

			if (!(((wa[0] | wb[0]) & 0x00800800u) | ((wa[1] | wb[1]) & 0x08008008u) |
			      ((wa[2] | wb[2]) & 0x80080080u) | ((wa[3] | wb[3]) & 0x00800800u)))
				continue;
			for (uint32_t k = 0; k < 5u; k++)
				main_halation_raw_src_quad(r + o + 3u * k, r + pitch + o + 3u * k, pack,
							   &acc[(q + k) >> 3]);
		}
	}
	for (; q < quads; q++) {
		main_halation_raw_src_quad(r + o, r + pitch + o, pack, &acc[q >> 3]);
		main_halation_raw_next(&o, &ph, pack);
	}
}

/* v + d up to MAX; a pixel at or over MAX stays (16-bit packing). */
MAIN_GRAIN_RAW_INLINE uint32_t main_halation_raw_add(uint32_t v, uint32_t d)
{
	if (v >= MAIN_GRAIN_RAW_MAX)
		return v;
	v += d;
	return v > MAIN_GRAIN_RAW_MAX ? MAIN_GRAIN_RAW_MAX : v;
}

/*
 * The span from quad *q to the next cell centre, *e: its halo x 16 at *q and its step a quad (the
 * halo ln[c] at each cell's centre; between two centres the quad at place i of 8 takes
 * (15 - 2i) / 16 of the one and (2i + 1) / 16 of the other). false, with *q moved to *e, when the
 * span has no halo.
 */
MAIN_GRAIN_RAW_INLINE bool main_halation_raw_span(const uint16_t *ln, uint32_t quads, uint32_t gw,
						  uint32_t *q, uint32_t *e, uint32_t *d16,
						  int32_t *step)
{
	uint32_t c0 = 0, c1 = 0, i = 0;

	*e = MAIN_HALATION_RAW_HALF;
	if (*q >= MAIN_HALATION_RAW_HALF) {
		c0 = (*q - MAIN_HALATION_RAW_HALF) / MAIN_HALATION_RAW_CELL;
		c1 = c0 + 1u < gw ? c0 + 1u : c0;
		i = (*q - MAIN_HALATION_RAW_HALF) % MAIN_HALATION_RAW_CELL;
		*e = *q + MAIN_HALATION_RAW_CELL - i;
	}
	if (*e > quads)
		*e = quads;
	if (!(ln[c0] | ln[c1])) {
		*q = *e;
		return false;
	}
	*d16 = ln[c0] * (15u - 2u * i) + ln[c1] * (2u * i + 1u);
	*step = 2 * ((int32_t)ln[c1] - (int32_t)ln[c0]);
	return true;
}

/*
 * One quad row's halo on 12-bit pairs laid out as L12 (p0 = b0 | (b1 & 15) << 8, p1 = b1 >> 4 |
 * b2 << 4), unpacked and packed byte by byte: rr the row with the R pixels, the other row at
 * rr + other, R in column rc. x16: L12X16 in rows that start on 16 bytes, so a block's last pair
 * is the one at byte 12 of 16. The number of quads changed.
 */
MAIN_GRAIN_RAW_INLINE uint32_t main_halation_raw_row12(uint8_t *rr, int32_t other,
						       const uint16_t *ln, uint32_t quads,
						       uint32_t gw, uint32_t kg, unsigned int rc,
						       bool x16)
{
	uint32_t n = 0;

	for (uint32_t q = 0; q < quads;) {
		uint32_t e, d16;
		int32_t step;
		uint8_t *p;

		if (!main_halation_raw_span(ln, quads, gw, &q, &e, &d16, &step))
			continue;
		p = rr + (x16 ? q / 5u * 16u + q % 5u * 3u : 3u * q);
		for (; q < e; q++, d16 += (uint32_t)step,
		     p += x16 && ((uint32_t)p & 15u) == 12u ? 4 : 3) {
			uint32_t d = d16 >> 4, g, b1, v, w;
			uint8_t *o;

			if (!d)
				continue;
			n++;
			g = d * kg >> 8;
			b1 = p[1];
			v = (p[0] | (b1 & 15u) << 8) + (rc ? g : d);
			w = (b1 >> 4 | (uint32_t)p[2] << 4) + (rc ? d : g);
			if (v > MAIN_GRAIN_RAW_MAX)
				v = MAIN_GRAIN_RAW_MAX;
			if (w > MAIN_GRAIN_RAW_MAX)
				w = MAIN_GRAIN_RAW_MAX;
			p[0] = (uint8_t)v;
			p[1] = (uint8_t)(v >> 8 | w << 4);
			p[2] = (uint8_t)(w >> 4);
			if (!g)
				continue;
			/* the other G sits in R's column, in the other row */
			o = p + other;
			b1 = o[1];
			if (rc) {
				w = (b1 >> 4 | (uint32_t)o[2] << 4) + g;
				if (w > MAIN_GRAIN_RAW_MAX)
					w = MAIN_GRAIN_RAW_MAX;
				o[1] = (uint8_t)((b1 & 15u) | w << 4);
				o[2] = (uint8_t)(w >> 4);
			} else {
				v = (o[0] | (b1 & 15u) << 8) + g;
				if (v > MAIN_GRAIN_RAW_MAX)
					v = MAIN_GRAIN_RAW_MAX;
				o[0] = (uint8_t)v;
				o[1] = (uint8_t)((b1 & 0xF0u) | v >> 8);
			}
		}
	}
	return n;
}

/* The same for any packing, pack and rc not constants: B12, L16, L12X16 rows off 16 bytes. */
static uint32_t main_halation_raw_row_any(uint8_t *rr, int32_t other, const uint16_t *ln,
					  uint32_t quads, uint32_t gw, uint32_t kg, unsigned int rc,
					  unsigned int pack)
{
	uint32_t n = 0;

	for (uint32_t q = 0; q < quads;) {
		uint32_t e, d16, o, ph;
		int32_t step;

		if (!main_halation_raw_span(ln, quads, gw, &q, &e, &d16, &step))
			continue;
		o = main_grain_raw_pair_at(pack, q);
		ph = q % 5u;
		for (; q < e; q++, d16 += (uint32_t)step, main_halation_raw_next(&o, &ph, pack)) {
			uint32_t d = d16 >> 4, g = d * kg >> 8, v0, v1;

			if (!d)
				continue;
			n++;
			main_grain_raw_get2b(rr + o, pack, &v0, &v1);
			v0 = main_halation_raw_add(v0, rc ? g : d);
			v1 = main_halation_raw_add(v1, rc ? d : g);
			main_grain_raw_put2b(rr + o, pack, v0, v1);
			if (!g)
				continue;
			main_grain_raw_get2b(rr + other + o, pack, &v0, &v1);
			if (rc)
				v1 = main_halation_raw_add(v1, g);
			else
				v0 = main_halation_raw_add(v0, g);
			main_grain_raw_put2b(rr + other + o, pack, v0, v1);
		}
	}
	return n;
}

typedef uint32_t (*main_halation_raw_row_fn)(uint8_t *rr, int32_t other, const uint16_t *ln,
					     uint32_t quads, uint32_t gw, uint32_t kg);

#define MAIN_HALATION_RAW_ROW12(sfx, rc, x16) \
	static MAIN_HALATION_RAW_HOT __attribute__((noinline)) uint32_t main_halation_raw_row_##sfx( \
		uint8_t *rr, int32_t other, const uint16_t *ln, uint32_t quads, uint32_t gw, \
		uint32_t kg) \
	{ \
		return main_halation_raw_row12(rr, other, ln, quads, gw, kg, rc, x16); \
	}

MAIN_HALATION_RAW_ROW12(l12_r0, 0u, false)
MAIN_HALATION_RAW_ROW12(l12_r1, 1u, false)
MAIN_HALATION_RAW_ROW12(l12x16_r0, 0u, true)
MAIN_HALATION_RAW_ROW12(l12x16_r1, 1u, true)

/* The source pass: L12X16 (its dark blocks passed over) and the rest. */
static MAIN_HALATION_RAW_HOT __attribute__((noinline)) void
main_halation_raw_src_l12x16(const uint8_t *r, uint32_t pitch, uint32_t quads, uint32_t *acc)
{
	main_halation_raw_src_row(r, pitch, quads, MAIN_GRAIN_PACK_L12X16, acc);
}

static void main_halation_raw_src_any(const uint8_t *r, uint32_t pitch, uint32_t quads,
				      uint32_t *acc, unsigned int pack)
{
	main_halation_raw_src_row(r, pitch, quads, pack, acc);
}

struct main_halation_raw_run {
	uint8_t *buf;
	uint32_t pitch, quads, qrows, gw, gh, kr, kg;
	unsigned int red, pack;
	main_halation_raw_row_fn row;	/* NULL: main_halation_raw_row_any */
};

/* Source row of cells y into the ring; the number of its cells with a source. */
static uint32_t main_halation_raw_src_cells(const struct main_halation_raw_run *u, uint32_t y)
{
	uint32_t *acc = main_halation_raw_acc, n = 0;
	uint8_t *e = main_halation_raw_ring[y % MAIN_HALATION_RAW_RING];

	for (uint32_t c = 0; c < u->gw; c++)
		acc[c] = 0;
	for (uint32_t qy = y * MAIN_HALATION_RAW_CELL;
	     qy < u->qrows && qy < (y + 1u) * MAIN_HALATION_RAW_CELL; qy++)
		if (u->pack == MAIN_GRAIN_PACK_L12X16)
			main_halation_raw_src_l12x16(u->buf + 2u * qy * u->pitch, u->pitch, u->quads,
						     acc);
		else
			main_halation_raw_src_any(u->buf + 2u * qy * u->pitch, u->pitch, u->quads,
						  acc, u->pack);
	for (uint32_t c = 0; c < u->gw; c++) {
		uint32_t v = acc[c] ? main_halation_raw_isqrt(4u * (acc[c] >> 6)) : 0;

		e[c] = (uint8_t)(v > 255u ? 255u : v);
		n += v != 0;
	}
	main_halation_raw_any[y % MAIN_HALATION_RAW_RING] = n != 0;
	return n;
}

/* Halo row y into d from the ring (rows y - R2 .. y + R2 read); its largest value. */
static uint32_t main_halation_raw_halo(const struct main_halation_raw_run *u, uint32_t y,
				       uint16_t *d)
{
	uint32_t *a1 = main_halation_raw_acc + MAIN_HALATION_RAW_R2;
	uint32_t *a2 = main_halation_raw_a2 + MAIN_HALATION_RAW_R2, mx = 0, gw = u->gw;
	const uint16_t *k1 = main_halation_raw_k1, *k2 = main_halation_raw_k2;
	bool any = false;

	for (uint32_t c = 0; c < gw + 2u * MAIN_HALATION_RAW_R2; c++)
		main_halation_raw_acc[c] = main_halation_raw_a2[c] = 0;
	for (int32_t dy = -(int32_t)MAIN_HALATION_RAW_R2; dy <= (int32_t)MAIN_HALATION_RAW_R2; dy++) {
		int32_t r = (int32_t)y + dy;
		uint32_t ad = (uint32_t)(dy < 0 ? -dy : dy), w2 = k2[ad];
		const uint8_t *e;

		if (r < 0 || (uint32_t)r >= u->gh || !main_halation_raw_any[r % MAIN_HALATION_RAW_RING])
			continue;
		any = true;
		e = main_halation_raw_ring[r % MAIN_HALATION_RAW_RING];
		if (ad <= MAIN_HALATION_RAW_R1) {
			uint32_t w1 = k1[ad];

			for (uint32_t c = 0; c < gw; c++) {
				uint32_t s = (uint32_t)e[c] * e[c];

				a1[c] += w1 * s;
				a2[c] += w2 * s;
			}
		} else {
			for (uint32_t c = 0; c < gw; c++)
				a2[c] += w2 * ((uint32_t)e[c] * e[c]);
		}
	}
	if (!any) {
		for (uint32_t c = 0; c < gw; c++)
			d[c] = 0;
		return 0;
	}
	for (uint32_t c = 0; c < gw; c++) {
		a1[c] >>= 15;
		a2[c] >>= 15;
	}
	for (uint32_t c = 0; c < gw; c++) {
		const uint32_t *p1 = a1 + c, *p2 = a2 + c;
		uint32_t b1 = k1[0] * p1[0], b2 = k2[0] * p2[0], v;

		for (int32_t k = 1; k <= (int32_t)MAIN_HALATION_RAW_R1; k++)
			b1 += k1[k] * (p1[-k] + p1[k]);
		for (int32_t k = 1; k <= (int32_t)MAIN_HALATION_RAW_R2; k++)
			b2 += k2[k] * (p2[-k] + p2[k]);
		v = (MAIN_HALATION_RAW_A1 * (b1 >> 15) + MAIN_HALATION_RAW_A2 * (b2 >> 15)) >> 8;
		v = v * u->kr >> 13;
		d[c] = (uint16_t)v;
		if (v > mx)
			mx = v;
	}
	return mx;
}

/* Quad row qy at place i between halo rows d0 and d1; the number of quads changed. */
static uint32_t main_halation_raw_put_row(const struct main_halation_raw_run *u, uint32_t qy,
					  const uint16_t *d0, const uint16_t *d1, uint32_t i)
{
	uint16_t *ln = main_halation_raw_ln;
	uint32_t w0 = 15u - 2u * i, w1 = 2u * i + 1u, top = u->red >> 1;
	uint8_t *rr = u->buf + (2u * qy + top) * u->pitch;
	int32_t other = top ? -(int32_t)u->pitch : (int32_t)u->pitch;

	for (uint32_t c = 0; c < u->gw; c++)
		ln[c] = (uint16_t)((d0[c] * w0 + d1[c] * w1) >> 4);
	if (u->row)
		return u->row(rr, other, ln, u->quads, u->gw, u->kg);
	return main_halation_raw_row_any(rr, other, ln, u->quads, u->gw, u->kg, u->red & 1u,
					 u->pack);
}

bool main_halation_raw_apply(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t h,
			     uint32_t kr, uint32_t kg, unsigned int red,
			     struct main_halation_raw_stat *st)
{
	struct main_halation_raw_run u = {
		.buf = buf, .pitch = f->pitch, .quads = f->w / 2u, .qrows = h / 2u,
		.kr = kr > MAIN_HALATION_RAW_KR_MAX ? MAIN_HALATION_RAW_KR_MAX : kr,
		.kg = kg > MAIN_HALATION_RAW_KG_MAX ? MAIN_HALATION_RAW_KG_MAX : kg, .red = red & 3u,
		.pack = f->pack,
	};
	uint16_t *dp = main_halation_raw_d[0], *dc = main_halation_raw_d[1], *t;
	uint32_t next = 0, mp = 0;

	*st = (struct main_halation_raw_stat){ 0 };
	if (f->pack == MAIN_GRAIN_PACK_NONE || f->pack >= MAIN_GRAIN_PACK_N)
		return false;
	if (f->pack == MAIN_GRAIN_PACK_L12)
		u.row = u.red & 1u ? main_halation_raw_row_l12_r1 : main_halation_raw_row_l12_r0;
	else if (f->pack == MAIN_GRAIN_PACK_L12X16 && !(((uint32_t)buf | f->pitch) & 15u))
		u.row = u.red & 1u ? main_halation_raw_row_l12x16_r1 : main_halation_raw_row_l12x16_r0;
	if (!kr || !u.quads || !u.qrows || u.quads > MAIN_HALATION_RAW_COLS * MAIN_HALATION_RAW_CELL)
		return false;
	u.gw = (u.quads + MAIN_HALATION_RAW_CELL - 1u) / MAIN_HALATION_RAW_CELL;
	u.gh = (u.qrows + MAIN_HALATION_RAW_CELL - 1u) / MAIN_HALATION_RAW_CELL;
	for (uint32_t i = 0; i < MAIN_HALATION_RAW_SRC_N; i++)
		main_halation_raw_tab[i] = (uint16_t)main_halation_raw_src(MAIN_HALATION_RAW_T + 16u * i);

	/* halo row y: quad rows from the centres of row y - 1 (the top edge for y 0) to row y's */
	for (uint32_t y = 0; y < u.gh; y++) {
		uint32_t mc, q0, q1;

		for (; next < u.gh && next <= y + MAIN_HALATION_RAW_R2; next++)
			st->src_cells += main_halation_raw_src_cells(&u, next);
		mc = main_halation_raw_halo(&u, y, dc);
		if (mc > st->max_d)
			st->max_d = mc;
		q0 = y ? (y - 1u) * MAIN_HALATION_RAW_CELL + MAIN_HALATION_RAW_HALF : 0;
		q1 = y * MAIN_HALATION_RAW_CELL + MAIN_HALATION_RAW_HALF;
		if (q1 > u.qrows)
			q1 = u.qrows;
		if (mp | mc)
			for (uint32_t qy = q0; qy < q1; qy++)
				st->quads += main_halation_raw_put_row(&u, qy, y ? dp : dc, dc,
								       y ? qy - q0 : 0);
		t = dp;
		dp = dc;
		dc = t;
		mp = mc;
	}
	/* below the last row's centres */
	if (mp)
		for (uint32_t qy = (u.gh - 1u) * MAIN_HALATION_RAW_CELL + MAIN_HALATION_RAW_HALF;
		     qy < u.qrows; qy++)
			st->quads += main_halation_raw_put_row(&u, qy, dp, dp, 0);
	return true;
}
