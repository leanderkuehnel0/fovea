/*
 * main: grain on the raw (Bayer) image, its layout probe and the pixel work (main_grain_raw.h).
 */
#include <stdbool.h>
#include "main_grain_raw.h"

#define MAIN_GRAIN_RAW_ROWS 6u
#define MAIN_GRAIN_RAW_SPAN 256u

static uint32_t main_grain_raw_absd(uint32_t a, uint32_t b)
{
	return a > b ? a - b : b - a;
}

static uint32_t main_grain_raw_row_bytes(unsigned int pack, uint32_t w)
{
	return pack == MAIN_GRAIN_PACK_L16	? 2u * w
	       : pack == MAIN_GRAIN_PACK_L12X16 ? w / 10u * 16u
						: w / 2u * 3u;
}

/* w is a whole number of the packing's units */
static bool main_grain_raw_fits(unsigned int pack, uint32_t w)
{
	return pack == MAIN_GRAIN_PACK_L12X16 ? w % 10u == 0 : !(w & 1u);
}

static uint32_t main_grain_raw_px(const uint8_t *row, unsigned int pack, uint32_t x)
{
	uint32_t p0, p1;

	main_grain_raw_get2b(row + main_grain_raw_pair_at(pack, x / 2u), pack, &p0, &p1);
	return x & 1u ? p1 : p0;
}

unsigned int main_grain_raw_probe(const uint8_t *buf, uint32_t h, const uint16_t *widths,
				  unsigned int n, struct main_grain_raw_fmt *f)
{
	uint32_t min_w = 0xFFFFFFFFu, span_bytes, best = MAIN_GRAIN_PACK_NONE, sum = 0, cnt = 0;
	uint32_t s_best = 0xFFFFFFFFu, s_next = 0xFFFFFFFFu, v_best = 0xFFFFFFFFu,
		 v_next = 0xFFFFFFFFu, w_best = 0;

	*f = (struct main_grain_raw_fmt){ 0 };
	for (unsigned int i = 0; i < n; i++)
		if (widths[i] >= 512u && widths[i] <= MAIN_GRAIN_RAW_W_MAX && !(widths[i] & 1u) && widths[i] < min_w)
			min_w = widths[i];
	if (min_w == 0xFFFFFFFFu || h < 16u)
		return MAIN_GRAIN_PACK_NONE;
	/* the bytes every candidate layout surely has: h rows of the narrowest 12-bit width */
	span_bytes = h * main_grain_raw_row_bytes(MAIN_GRAIN_PACK_L12, min_w);

	/* packing: smooth same-colour neighbours within a run */
	for (unsigned int pack = MAIN_GRAIN_PACK_L12; pack < MAIN_GRAIN_PACK_N; pack++) {
		uint32_t s = 0;
		bool bad = false;

		for (unsigned int k = 1; k <= MAIN_GRAIN_RAW_ROWS && !bad; k++) {
			/* whole pixel pairs and 16-byte blocks */
			uint32_t off = span_bytes / 8u * k / 48u * 48u;
			const uint8_t *row = buf + off;

			for (uint32_t x = 0; x < MAIN_GRAIN_RAW_SPAN; x++) {
				uint32_t a = main_grain_raw_px(row, pack, x);
				uint32_t b = main_grain_raw_px(row, pack, x + 2u);

				if (a > MAIN_GRAIN_RAW_MAX || b > MAIN_GRAIN_RAW_MAX) {
					bad = true;
					break;
				}
				s += main_grain_raw_absd(a, b);
			}
		}
		f->s2[pack] = bad ? 0xFFFFFFFFu : s;
		if (f->s2[pack] < s_best) {
			s_next = s_best;
			s_best = f->s2[pack];
			best = pack;
		} else if (f->s2[pack] < s_next) {
			s_next = f->s2[pack];
		}
	}
	if (best == MAIN_GRAIN_PACK_NONE || s_next == 0 || s_best >= s_next / 2u)
		return MAIN_GRAIN_PACK_NONE;

	/* width: smooth same-colour pixels two rows down */
	for (unsigned int i = 0; i < n; i++) {
		uint32_t w = widths[i], pitch, v = 0;

		if (w < 512u || w > MAIN_GRAIN_RAW_W_MAX || !main_grain_raw_fits(best, w))
			continue;
		pitch = main_grain_raw_row_bytes(best, w);
		for (unsigned int k = 1; k <= MAIN_GRAIN_RAW_ROWS; k++) {
			uint32_t r = (h * k / 8u) & ~1u;
			const uint8_t *a = buf + r * pitch, *b = a + 2u * pitch;

			if (r + 2u >= h)
				continue;
			for (uint32_t x = w / 4u & ~1u, e = x + MAIN_GRAIN_RAW_SPAN; x < e && x < w;
			     x++)
				v += main_grain_raw_absd(main_grain_raw_px(a, best, x),
							 main_grain_raw_px(b, best, x));
		}
		if (v < v_best) {
			v_next = v_best;
			v_best = v;
			w_best = w;
		} else if (v < v_next) {
			v_next = v;
		}
	}
	f->v2_best = v_best;
	f->v2_next = v_next;
	if (!w_best || (v_next != 0xFFFFFFFFu && v_best * 3u >= v_next * 2u))
		return MAIN_GRAIN_PACK_NONE;
	/*
	 * At the right width the image is about as smooth two rows down as two pixels across (raw
	 * dump: 13737 against 12692); a wrong one shifts the row below and v2 grows well past s2. This
	 * also covers a single candidate width (L12X16 at 4080 on the E-PL3).
	 */
	if (v_best > 3u * s_best + MAIN_GRAIN_RAW_ROWS * MAIN_GRAIN_RAW_SPAN)
		return MAIN_GRAIN_PACK_NONE;
	f->pack = (uint8_t)best;
	f->w = w_best;
	f->pitch = main_grain_raw_row_bytes(best, w_best);
	for (unsigned int k = 1; k <= MAIN_GRAIN_RAW_ROWS; k++) {
		const uint8_t *row = buf + ((h * k / 8u) & ~1u) * f->pitch;

		for (uint32_t x = 0; x < f->w; x += 64u, cnt++)
			sum += main_grain_raw_px(row, best, x);
	}
	f->mean = cnt ? sum / cnt : 0;
	return f->pack;
}

/*
 * The pixel loop runs 12 million times a still on a CPU with four data and four address registers,
 * so it is built for few instructions a pixel (the numbers are at main_grain_raw_apply):
 *  - a quad row's texels x k go into the caller's line buffer first (main_grain_raw_line), so the pixel loop
 *    knows nothing of tiles, flips or the texture;
 *  - the part of a move that depends on the pixel only, its tapered distance from black, comes
 *    from a table over the 4096 values (main_grain_raw_taper);
 *  - one copy of the loop per packing, inlined at -O2, so the unpacking has no branches; L12X16
 *    goes a 16-byte block at a time;
 *  - a quad with a zero texel is skipped, and a pair moving down needs no clamp.
 * The table is static: one image at a time, though both cores may run main_grain_raw_rows on
 * it at once, each with a line buffer of its own.
 */
#define MAIN_GRAIN_RAW_HOT __attribute__((optimize("O2")))
#define MAIN_GRAIN_RAW_K_MAX 255u	/* |texel x k| <= 128 x 255 fits the line buffer's int16 */

static uint16_t main_grain_raw_tab[MAIN_GRAIN_RAW_MAX + 1];	/* by pixel value */

/* The table: v's distance from black, tapered to 4 x its distance from white; 0 up to black. */
static void main_grain_raw_taper(uint32_t black)
{
	for (uint32_t v = 0; v <= MAIN_GRAIN_RAW_MAX; v++) {
		uint32_t d = v > black ? v - black : 0u, room = (MAIN_GRAIN_RAW_MAX - v) * 4u;

		main_grain_raw_tab[v] = (uint16_t)(d > room ? room : d);
	}
}

/*
 * One pixel's move: (v - black) x n x k / 65536, rounded symmetrically, tapered near white; nk is
 * n x k. For a v of any size (16-bit packing): the table only covers 0..MAIN_GRAIN_RAW_MAX.
 */
MAIN_GRAIN_RAW_INLINE uint32_t main_grain_raw_px_move(uint32_t v, int32_t nk, uint32_t black)
{
	uint32_t d, room;

	if (v <= black)
		return v;
	d = v - black;
	room = (MAIN_GRAIN_RAW_MAX - v) * 4u;
	if (d > room)
		d = room;
	if (nk < 0) {
		d = (d * (uint32_t)-nk + 32768u) >> 16;
		v = d > v ? 0u : v - d;
	} else {
		v += (d * (uint32_t)nk + 32768u) >> 16;
	}
	return v > MAIN_GRAIN_RAW_MAX ? MAIN_GRAIN_RAW_MAX : v;
}

/*
 * The 12-bit pixel pair at b moved by nk (not 0). Down, a pixel stays above 0 without a clamp:
 * its move is at most (v x 32640 + 32768) >> 16 < v.
 */
MAIN_GRAIN_RAW_INLINE void main_grain_raw_pair12(uint8_t *b, int32_t nk, unsigned int pack)
{
	const uint16_t *tab = main_grain_raw_tab;
	uint32_t v0, v1;

	/*
	 * GDB simulator 2026-11-25, 4640-pixel L12X16 rows: 32.9 instructions a pixel. Taking |nk|
	 * first and one direction branch after both multiplies came to 38.6 (more spills: four data
	 * and four address registers), unpacking whole 16-byte blocks in registers to 35.0.
	 */
	main_grain_raw_get2b(b, pack, &v0, &v1);
	if (nk < 0) {
		uint32_t m = (uint32_t)-nk;

		v0 -= (tab[v0] * m + 32768u) >> 16;
		v1 -= (tab[v1] * m + 32768u) >> 16;
	} else {
		v0 += (tab[v0] * (uint32_t)nk + 32768u) >> 16;
		if (v0 > MAIN_GRAIN_RAW_MAX)
			v0 = MAIN_GRAIN_RAW_MAX;
		v1 += (tab[v1] * (uint32_t)nk + 32768u) >> 16;
		if (v1 > MAIN_GRAIN_RAW_MAX)
			v1 = MAIN_GRAIN_RAW_MAX;
	}
	main_grain_raw_put2b(b, pack, v0, v1);
}

/* A 32-bit mix (lowbias32): per-tile texture placement from the seed and the tile. */
static uint32_t main_grain_raw_mix(uint32_t x)
{
	x ^= x >> 16;
	x *= 0x7FEB352Du;
	x ^= x >> 15;
	x *= 0x846CA68Bu;
	x ^= x >> 16;
	return x;
}

/* Tile (tx, ty)'s window: its first texel row's start and the step along x (+1 or -1). */
struct main_grain_raw_tile {
	const int8_t *row;
	int32_t dx;
};

static void main_grain_raw_tile_at(struct main_grain_raw_tile *t, const int8_t *tex,
				   uint32_t side, uint32_t seed, uint32_t tx, uint32_t ty,
				   uint32_t iy)
{
	uint32_t span = side - MAIN_GRAIN_RAW_TILE + 1u;
	uint32_t h1 = main_grain_raw_mix(seed ^ tx * 0x9E3779B1u ^ ty * 0x85EBCA77u);
	uint32_t h2 = main_grain_raw_mix(h1 + 0x6A09E667u);
	uint32_t ox = h1 % span, oy = h2 % span;
	bool fx = h2 & 0x80000000u, fy = h2 & 0x40000000u;
	uint32_t row = oy + (fy ? MAIN_GRAIN_RAW_TILE - 1u - iy : iy);

	t->row = tex + row * side + ox + (fx ? MAIN_GRAIN_RAW_TILE - 1u : 0);
	t->dx = fx ? -1 : 1;
}

/* Quad row qy's texel x k for each of its quads, tile by tile. */
static MAIN_GRAIN_RAW_HOT void main_grain_raw_line(int16_t *nk, uint32_t quads, uint32_t qy,
						   int32_t k, const int8_t *tex, uint32_t side,
						   uint32_t seed)
{
	for (uint32_t j = 0; j < quads; j += MAIN_GRAIN_RAW_TILE) {
		const int16_t *end = nk + (quads - j < MAIN_GRAIN_RAW_TILE ? quads - j
									    : MAIN_GRAIN_RAW_TILE);
		struct main_grain_raw_tile t;
		const int8_t *p;

		main_grain_raw_tile_at(&t, tex, side, seed, j / MAIN_GRAIN_RAW_TILE,
				       qy / MAIN_GRAIN_RAW_TILE, qy & (MAIN_GRAIN_RAW_TILE - 1u));
		p = t.row;
		if (t.dx > 0)
			while (nk != end)
				*nk++ = (int16_t)(*p++ * k);
		else
			while (nk != end)
				*nk++ = (int16_t)(*p-- * k);
	}
}

/* One row of pixel pairs moved by nk[0..quads), in the packing pack (a constant where inlined). */
MAIN_GRAIN_RAW_INLINE void main_grain_raw_row(uint8_t *r, const int16_t *nk, uint32_t quads,
					       unsigned int pack, uint32_t black)
{
	const int16_t *end = nk + quads;


	if (pack == MAIN_GRAIN_PACK_L16) {
		for (; nk != end; nk++, r += 4) {
			int32_t n = *nk;
			uint32_t v0, v1;

			/* a zero texel too: a value over white still comes down to it */
			main_grain_raw_get2b(r, pack, &v0, &v1);
			main_grain_raw_put2b(r, pack, main_grain_raw_px_move(v0, n, black),
					     main_grain_raw_px_move(v1, n, black));
		}
		return;
	}
	if (pack == MAIN_GRAIN_PACK_L12X16) {
		/* whole 16-byte blocks of five pairs; a row is nothing else (w is a multiple of 10) */
		for (const int16_t *e5 = end - quads % 5u; nk != e5; nk += 5, r += 16) {
			if (nk[0])
				main_grain_raw_pair12(r, nk[0], pack);
			if (nk[1])
				main_grain_raw_pair12(r + 3, nk[1], pack);
			if (nk[2])
				main_grain_raw_pair12(r + 6, nk[2], pack);
			if (nk[3])
				main_grain_raw_pair12(r + 9, nk[3], pack);
			if (nk[4])
				main_grain_raw_pair12(r + 12, nk[4], pack);
		}
	}
	for (; nk != end; nk++, r += 3)
		if (*nk)
			main_grain_raw_pair12(r, *nk, pack);
}

#define MAIN_GRAIN_RAW_ROW(name, pack) \
	static MAIN_GRAIN_RAW_HOT __attribute__((noinline)) void name(uint8_t *r, const int16_t *nk, \
								      uint32_t quads, uint32_t black) \
	{ \
		main_grain_raw_row(r, nk, quads, pack, black); \
	}

MAIN_GRAIN_RAW_ROW(main_grain_raw_row_l12, MAIN_GRAIN_PACK_L12)
MAIN_GRAIN_RAW_ROW(main_grain_raw_row_b12, MAIN_GRAIN_PACK_B12)
MAIN_GRAIN_RAW_ROW(main_grain_raw_row_l16, MAIN_GRAIN_PACK_L16)
MAIN_GRAIN_RAW_ROW(main_grain_raw_row_l12x16, MAIN_GRAIN_PACK_L12X16)

/*
 * GDB simulator, instructions a pixel on an L12X16 image 4080 pixels wide: 32, against 75 for the
 * first version (one loop for all packings, a call a pixel, two multiplies and the taper worked
 * out a pixel). Instructions, not time: the camera's gain is not measured yet (the log's "us").
 */
bool main_grain_raw_prepare(const struct main_grain_raw_fmt *f, uint32_t black, uint32_t *k,
			    uint32_t side)
{
	if (!*k || side < MAIN_GRAIN_RAW_TILE || f->w / 2u > MAIN_GRAIN_RAW_LINE ||
	    f->pack == MAIN_GRAIN_PACK_NONE || f->pack >= MAIN_GRAIN_PACK_N)
		return false;
	if (*k > MAIN_GRAIN_RAW_K_MAX)
		*k = MAIN_GRAIN_RAW_K_MAX;
	main_grain_raw_taper(black);
	return true;
}

typedef void (*main_grain_raw_row_fn)(uint8_t *r, const int16_t *nk, uint32_t quads,
				      uint32_t black);

static main_grain_raw_row_fn main_grain_raw_row_of(unsigned int pack)
{
	switch (pack) {
	case MAIN_GRAIN_PACK_L12:
		return main_grain_raw_row_l12;
	case MAIN_GRAIN_PACK_B12:
		return main_grain_raw_row_b12;
	case MAIN_GRAIN_PACK_L16:
		return main_grain_raw_row_l16;
	case MAIN_GRAIN_PACK_L12X16:
		return main_grain_raw_row_l12x16;
	default:
		return 0;
	}
}

void main_grain_raw_rows(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t y0,
			 uint32_t y1, uint32_t black, uint32_t k, const int8_t *tex, uint32_t side,
			 uint32_t seed, int16_t *nk)
{
	main_grain_raw_row_fn row = main_grain_raw_row_of(f->pack);
	uint32_t quads = f->w / 2u;

	if (!row)
		return;
	buf += y0 * f->pitch;
	for (uint32_t y = y0; y + 1u < y1; y += 2u, buf += 2u * f->pitch) {
		main_grain_raw_line(nk, quads, y / 2u, (int32_t)k, tex, side, seed);
		row(buf, nk, quads, black);
		row(buf + f->pitch, nk, quads, black);
	}
}

void main_grain_raw_apply(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t h,
			  uint32_t black, uint32_t k, const int8_t *tex, uint32_t side,
			  uint32_t seed)
{
	static int16_t nk[MAIN_GRAIN_RAW_LINE];

	if (main_grain_raw_prepare(f, black, &k, side))
		main_grain_raw_rows(buf, f, 0, h, black, k, tex, side, seed, nk);
}
