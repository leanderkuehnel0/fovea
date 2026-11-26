/* The main plugin's raw halation (sdk/projects/main/main_halation_raw.c) in the GDB simulator,
   with ../hooks/sim_start.S. Images live at T_BUF, their originals at T_REF, above the payload.
   plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   the source: 0 below MAIN_HALATION_RAW_T, never decreasing, 0.5 x^2 just under the clip
         ramp, about 8.0 from its top (16374 at MAX), never over 16384; both kernels sum to 32768
     2   nothing changes and nothing is counted with kr 0 (false), a width over 4096 (false) or an
         image with no pixel at MAIN_HALATION_RAW_T or above (true)
     4   every pixel of images with lights, bright edges and thin lines on a dark noisy ground is
         what the whole-image computation of main_halation_raw.h gives: L12X16 at 520 x 344
         (22 rows of cells: the ring wraps), L12 at 518 x 390 in rows of 800 bytes (cells cut at
         the right and the bottom), B12 with R in the other place, L16 with values over 4095,
         kg 0 and over 256, L12X16 and L12 with R in the right column, L12X16 starting 8 bytes
         and 1 byte past a 16-byte line (the loops for any packing); the counts (cells with a
         source, the largest halo, quads changed) as well
     8   colour: around a light on a dark ground R rises, each G by d x kg >> 8 of R's rise, B never
         moves, and the rise falls off along the row away from the light
     16  a pixel at MAX stays, none goes over MAX (12-bit packings)
     32  bytes past w in each row and every L12X16 block's zero byte stay as they were */
#include <stdbool.h>
#include <stdint.h>
#include "../../../sdk/projects/main/main_halation_raw.h"

static uint32_t t_off;	/* the image's place past 0x6EC00000 (0x6ED00000 for the original) */
#define T_BUF ((uint8_t *)0x6EC00000 + t_off)
#define T_REF ((uint8_t *)0x6ED00000 + t_off)
#define T_GW 40u
#define T_GH 32u

uint32_t sim_exit_code = 99;

static uint32_t t_seed = 12345;

static uint32_t t_rand(void)
{
	t_seed ^= t_seed << 13;
	t_seed ^= t_seed >> 17;
	t_seed ^= t_seed << 5;
	return t_seed;
}

static uint32_t t_bytes(unsigned int pack, uint32_t w)
{
	return pack == MAIN_GRAIN_PACK_L16	? 2u * w
	       : pack == MAIN_GRAIN_PACK_L12X16 ? w / 10u * 16u
						: w / 2u * 3u;
}

/* bytes before pixel x's pair */
static uint32_t t_pair(unsigned int pack, uint32_t x)
{
	uint32_t j = x / 2u;

	return pack == MAIN_GRAIN_PACK_L12X16 ? j / 5u * 16u + j % 5u * 3u : j * 3u;
}

static void t_put(uint8_t *row, unsigned int pack, uint32_t x, uint32_t v)
{
	if (pack == MAIN_GRAIN_PACK_L16) {
		row[2 * x] = (uint8_t)v;
		row[2 * x + 1] = (uint8_t)(v >> 8);
		return;
	}
	uint8_t *b = row + t_pair(pack, x);

	if (pack != MAIN_GRAIN_PACK_B12) {
		if (!(x & 1)) {
			b[0] = (uint8_t)v;
			b[1] = (uint8_t)((b[1] & 0xF0u) | (v >> 8));
		} else {
			b[1] = (uint8_t)((b[1] & 0x0Fu) | (v & 15u) << 4);
			b[2] = (uint8_t)(v >> 4);
		}
	} else {
		if (!(x & 1)) {
			b[0] = (uint8_t)(v >> 4);
			b[1] = (uint8_t)((b[1] & 0x0Fu) | (v & 15u) << 4);
		} else {
			b[1] = (uint8_t)((b[1] & 0xF0u) | (v >> 8));
			b[2] = (uint8_t)v;
		}
	}
}

static uint32_t t_get(const uint8_t *row, unsigned int pack, uint32_t x)
{
	if (pack == MAIN_GRAIN_PACK_L16)
		return row[2 * x] | (uint32_t)row[2 * x + 1] << 8;
	const uint8_t *b = row + t_pair(pack, x);

	if (pack != MAIN_GRAIN_PACK_B12)
		return x & 1 ? (uint32_t)b[1] >> 4 | (uint32_t)b[2] << 4
			     : b[0] | (uint32_t)(b[1] & 15u) << 8;
	return x & 1 ? (uint32_t)(b[1] & 15u) << 8 | b[2] : (uint32_t)b[0] << 4 | b[1] >> 4;
}

static void t_copy(uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		T_REF[i] = T_BUF[i];
}

/* A dark ground (black 64, noise up to 2300, some pixels between 2048 and T), padding bytes 0x5A
   (0 for an L12X16 block's last byte), max the brightest value lights get. */
static void t_ground(unsigned int pack, uint32_t w, uint32_t pitch, uint32_t h)
{
	for (uint32_t i = 0; i < pitch * h; i++)
		T_BUF[i] = pack == MAIN_GRAIN_PACK_L12X16 && i % 16u == 15u ? 0 : 0x5A;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t r = t_rand();

			t_put(T_BUF + y * pitch, pack, x,
			      (r & 0xFFu) < 3u ? 2048u + (r >> 8) % 500u : 64u + (r >> 8) % 400u);
		}
}

static void t_rect(unsigned int pack, uint32_t pitch, uint32_t x0, uint32_t y0, uint32_t w,
		   uint32_t h, uint32_t v)
{
	for (uint32_t y = y0; y < y0 + h; y++)
		for (uint32_t x = x0; x < x0 + w; x++)
			t_put(T_BUF + y * pitch, pack, x, v);
}

/* Lights, a bright gradient, thin lines, one-channel lights and lone bright pixels. */
static void t_scene(unsigned int pack, uint32_t w, uint32_t pitch, uint32_t h, uint32_t max)
{
	t_ground(pack, w, pitch, h);
	t_rect(pack, pitch, 20, 30, 24, 24, max);			/* a clipped light */
	t_rect(pack, pitch, w - 9, h - 40, 9, 12, max);		/* at the right edge */
	t_rect(pack, pitch, 300, 0, 40, 6, 3700);		/* at the top, on the clip ramp */
	t_rect(pack, pitch, 100, h - 3, 200, 3, max);		/* a line along the bottom */
	t_rect(pack, pitch, 180, h / 4u, 2, h / 2u, 4000);	/* a thin vertical line */
	for (uint32_t x = 0; x < 160; x++)			/* a gradient across T and the ramp */
		t_rect(pack, pitch, 340 + x, h / 2u, 1, h / 8u, 2400u + x * 11u);
	for (uint32_t i = 0; i < 40; i++) {			/* lone pixels of one colour */
		uint32_t r = t_rand();

		t_put(T_BUF + (r % h) * pitch, pack, (r >> 12) % w, 2560u + (r >> 20) % 1536u);
	}
}

static uint32_t t_isqrt(uint32_t n)
{
	uint32_t r = 0;

	while ((r + 1u) * (r + 1u) <= n)
		r++;
	return r;
}

static uint32_t t_add(uint32_t v, uint32_t d)
{
	return v >= MAIN_GRAIN_RAW_MAX ? v : v + d > MAIN_GRAIN_RAW_MAX ? MAIN_GRAIN_RAW_MAX : v + d;
}

static uint32_t t_e[T_GH][T_GW], t_a1[T_GH][T_GW], t_a2[T_GH][T_GW], t_d[T_GH][T_GW];

/* The cell rows (or columns) j0, j1 and the place i of quad q between their centres. */
static void t_between(uint32_t q, uint32_t n, uint32_t *j0, uint32_t *j1, uint32_t *i)
{
	if (q < 4u) {
		*j0 = *j1 = 0;
		*i = 0;
		return;
	}
	*j0 = (q - 4u) / 8u;
	*j1 = *j0 + 1u < n ? *j0 + 1u : *j0;
	*i = (q - 4u) % 8u;
}

/* main_halation_raw_apply on T_BUF (original copied to T_REF) against the whole-image formula. */
static bool t_exact(unsigned int pack, uint32_t w, uint32_t pitch, uint32_t h, uint32_t kr,
		    uint32_t kg, unsigned int red)
{
	struct main_grain_raw_fmt f = { .pack = (uint8_t)pack, .w = w, .pitch = pitch };
	struct main_halation_raw_stat st;
	uint32_t qw = w / 2u, qh = h / 2u, gw = (qw + 7u) / 8u, gh = (qh + 7u) / 8u;
	uint32_t cells = 0, max_d = 0, quads = 0, kr_ = kr > 1023u ? 1023u : kr,
		 kg_ = kg > 256u ? 256u : kg;
	static uint32_t acc[T_GH][T_GW];

	if (gw > T_GW || gh > T_GH)
		return false;
	t_copy(f.pitch * h);
	if (!main_halation_raw_apply(T_BUF, &f, h, kr, kg, red, &st))
		return false;

	for (uint32_t j = 0; j < gh; j++)
		for (uint32_t c = 0; c < gw; c++)
			acc[j][c] = 0;
	for (uint32_t qy = 0; qy < qh; qy++)
		for (uint32_t qx = 0; qx < qw; qx++) {
			const uint8_t *r0 = T_REF + 2u * qy * f.pitch, *r1 = r0 + f.pitch;
			uint32_t m = t_get(r0, pack, 2u * qx);

			if (t_get(r0, pack, 2u * qx + 1u) > m)
				m = t_get(r0, pack, 2u * qx + 1u);
			if (t_get(r1, pack, 2u * qx) > m)
				m = t_get(r1, pack, 2u * qx);
			if (t_get(r1, pack, 2u * qx + 1u) > m)
				m = t_get(r1, pack, 2u * qx + 1u);
			acc[qy / 8u][qx / 8u] += main_halation_raw_src(m);
		}
	for (uint32_t j = 0; j < gh; j++)
		for (uint32_t c = 0; c < gw; c++) {
			uint32_t e = t_isqrt(4u * (acc[j][c] >> 6));

			t_e[j][c] = e > 255u ? 255u : e;
			cells += t_e[j][c] != 0;
		}
	for (uint32_t j = 0; j < gh; j++)
		for (uint32_t c = 0; c < gw; c++) {
			uint32_t s1 = 0, s2 = 0;

			for (int32_t d = -10; d <= 10; d++) {
				int32_t r = (int32_t)j + d;
				uint32_t ad = (uint32_t)(d < 0 ? -d : d), e2;

				if (r < 0 || r >= (int32_t)gh)
					continue;
				e2 = t_e[r][c] * t_e[r][c];
				s2 += main_halation_raw_k2[ad] * e2;
				if (ad <= 3u)
					s1 += main_halation_raw_k1[ad] * e2;
			}
			t_a1[j][c] = s1 >> 15;
			t_a2[j][c] = s2 >> 15;
		}
	for (uint32_t j = 0; j < gh; j++)
		for (uint32_t c = 0; c < gw; c++) {
			uint32_t s1 = 0, s2 = 0, hv;

			for (int32_t d = -10; d <= 10; d++) {
				int32_t k = (int32_t)c + d;
				uint32_t ad = (uint32_t)(d < 0 ? -d : d);

				if (k < 0 || k >= (int32_t)gw)
					continue;
				s2 += main_halation_raw_k2[ad] * t_a2[j][k];
				if (ad <= 3u)
					s1 += main_halation_raw_k1[ad] * t_a1[j][k];
			}
			hv = (102u * (s1 >> 15) + 154u * (s2 >> 15)) >> 8;
			t_d[j][c] = hv * kr_ >> 13;
			if (t_d[j][c] > max_d)
				max_d = t_d[j][c];
		}
	for (uint32_t qy = 0; qy < qh; qy++) {
		uint32_t j0, j1, iy;

		t_between(qy, gh, &j0, &j1, &iy);
		for (uint32_t qx = 0; qx < qw; qx++) {
			uint32_t c0, c1, ix, l0, l1, d, g;

			t_between(qx, gw, &c0, &c1, &ix);
			l0 = (t_d[j0][c0] * (15u - 2u * iy) + t_d[j1][c0] * (2u * iy + 1u)) >> 4;
			l1 = (t_d[j0][c1] * (15u - 2u * iy) + t_d[j1][c1] * (2u * iy + 1u)) >> 4;
			d = (l0 * (15u - 2u * ix) + l1 * (2u * ix + 1u)) >> 4;
			g = d * kg_ >> 8;
			quads += d != 0;
			for (uint32_t k = 0; k < 4u; k++) {
				uint32_t dy = k >> 1, dx = k & 1u, y = 2u * qy + dy, x = 2u * qx + dx;
				uint32_t v = t_get(T_REF + y * f.pitch, pack, x);
				uint32_t want = k == red ? t_add(v, d) : k == (red ^ 3u) ? v : t_add(v, g);

				if (t_get(T_BUF + y * f.pitch, pack, x) != want)
					return false;
			}
		}
	}
	return st.src_cells == cells && st.max_d == max_d && st.quads == quads && cells && quads;
}

/* 32: bytes past w and the L12X16 zero bytes as in T_REF */
static bool t_padding(unsigned int pack, uint32_t w, uint32_t pitch, uint32_t h)
{
	uint32_t used = pack == MAIN_GRAIN_PACK_L12X16 ? t_bytes(pack, w) : t_pair(pack, w);

	if (pack == MAIN_GRAIN_PACK_L16)
		used = 2u * w;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t i = 0; i < pitch; i++)
			if ((i >= used || (pack == MAIN_GRAIN_PACK_L12X16 && i % 16u == 15u)) &&
			    T_BUF[y * pitch + i] != T_REF[y * pitch + i])
				return false;
	return true;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct main_grain_raw_fmt f;
	struct main_halation_raw_stat st;
	int fail = 0;

	(void)load_base;
	(void)image_size;

	/* 1: the source and the kernels */
	{
		uint32_t last = 0, k1 = main_halation_raw_k1[0], k2 = main_halation_raw_k2[0];

		for (uint32_t v = 0; v <= 4200u; v++) {
			uint32_t s = main_halation_raw_src(v);

			if ((v < MAIN_HALATION_RAW_T && s) || s < last || s > 16384u)
				fail |= 1;
			last = s;
		}
		/* 0.5 x^2 at x = 1016 / 1535 under the ramp: 448; 7.5 more at MAX */
		if (main_halation_raw_src(MAIN_HALATION_RAW_CLIP0 - 16u) != 448u ||
		    main_halation_raw_src(MAIN_HALATION_RAW_CLIP1 + 8u) < 16000u ||
		    main_halation_raw_src(MAIN_GRAIN_RAW_MAX) != 16374u)
			fail |= 1;
		for (uint32_t k = 1; k <= MAIN_HALATION_RAW_R1; k++)
			k1 += 2u * main_halation_raw_k1[k];
		for (uint32_t k = 1; k <= MAIN_HALATION_RAW_R2; k++)
			k2 += 2u * main_halation_raw_k2[k];
		if (k1 != 32768u || k2 != 32768u)
			fail |= 1;
	}

	/* 2: nothing to do */
	f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_L12X16, .w = 520, .pitch = 832 };
	t_scene(MAIN_GRAIN_PACK_L12X16, 520, 832, 120, MAIN_GRAIN_RAW_MAX);
	t_copy(832u * 120u);
	if (main_halation_raw_apply(T_BUF, &f, 120, 0, 51, 2, &st) || st.quads || st.src_cells)
		fail |= 2;
	f.w = 4100;
	if (main_halation_raw_apply(T_BUF, &f, 120, 600, 51, 2, &st))
		fail |= 2;
	f.w = 520;
	t_ground(MAIN_GRAIN_PACK_L12X16, 520, 832, 120);
	t_copy(832u * 120u);
	if (!main_halation_raw_apply(T_BUF, &f, 120, 1023, 256, 2, &st) || st.quads ||
	    st.src_cells || st.max_d)
		fail |= 2;
	for (uint32_t i = 0; i < 832u * 120u; i++)
		if (T_BUF[i] != T_REF[i])
			fail |= 2;

	/* 4, 32: against the formula */
	t_scene(MAIN_GRAIN_PACK_L12X16, 520, 832, 344, MAIN_GRAIN_RAW_MAX);
	if (!t_exact(MAIN_GRAIN_PACK_L12X16, 520, 832, 344, 600, 51, 2))
		fail |= 4;
	if (!t_padding(MAIN_GRAIN_PACK_L12X16, 520, 832, 344))
		fail |= 32;
	t_scene(MAIN_GRAIN_PACK_L12, 518, 800, 390, MAIN_GRAIN_RAW_MAX);	/* 23 bytes of padding */
	if (!t_exact(MAIN_GRAIN_PACK_L12, 518, 800, 390, 380, 300, 0))
		fail |= 4;
	if (!t_padding(MAIN_GRAIN_PACK_L12, 518, 800, 390))
		fail |= 32;
	t_scene(MAIN_GRAIN_PACK_B12, 512, 768, 200, 3900);
	if (!t_exact(MAIN_GRAIN_PACK_B12, 512, 768, 200, 2000, 0, 1))
		fail |= 4;
	t_scene(MAIN_GRAIN_PACK_L16, 514, 1028, 160, 5000);
	if (!t_exact(MAIN_GRAIN_PACK_L16, 514, 1028, 160, 200, 51, 3))
		fail |= 4;
	t_scene(MAIN_GRAIN_PACK_L12X16, 520, 832, 120, MAIN_GRAIN_RAW_MAX);
	if (!t_exact(MAIN_GRAIN_PACK_L12X16, 520, 832, 120, 600, 51, 3))
		fail |= 4;
	t_scene(MAIN_GRAIN_PACK_L12, 518, 777, 120, MAIN_GRAIN_RAW_MAX);
	if (!t_exact(MAIN_GRAIN_PACK_L12, 518, 777, 120, 600, 51, 1))
		fail |= 4;
	for (t_off = 8; t_off; t_off = t_off == 8 ? 1 : 0) {
		t_scene(MAIN_GRAIN_PACK_L12X16, 520, 832, 120, MAIN_GRAIN_RAW_MAX);
		if (!t_exact(MAIN_GRAIN_PACK_L12X16, 520, 832, 120, 600, 51, t_off == 8 ? 2 : 1))
			fail |= 4;
		if (!t_padding(MAIN_GRAIN_PACK_L12X16, 520, 832, 120))
			fail |= 32;
	}

	/* 8: colour and fall-off, a light in the middle of a flat dark ground */
	{
		const uint32_t w = 520, pitch = 832, h = 200;

		f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_L12X16, .w = w,
						 .pitch = pitch };
		t_rect(MAIN_GRAIN_PACK_L12X16, pitch, 0, 0, w, h, 200);
		t_rect(MAIN_GRAIN_PACK_L12X16, pitch, 248, 88, 24, 24, MAIN_GRAIN_RAW_MAX);
		t_copy(pitch * h);
		main_halation_raw_apply(T_BUF, &f, h, 600, 51, 2, &st);
		for (uint32_t y = 0; y < h; y += 2)
			for (uint32_t x = 0; x < w; x += 2) {
				const uint8_t *a = T_BUF + y * pitch, *b = a + pitch;
				const uint8_t *ra = T_REF + y * pitch, *rb = ra + pitch;
				uint32_t dr = t_get(b, MAIN_GRAIN_PACK_L12X16, x) -
					      t_get(rb, MAIN_GRAIN_PACK_L12X16, x);

				if (t_get(ra, MAIN_GRAIN_PACK_L12X16, x) == MAIN_GRAIN_RAW_MAX)
					continue;
				if (t_get(a, MAIN_GRAIN_PACK_L12X16, x + 1) !=
					    t_get(ra, MAIN_GRAIN_PACK_L12X16, x + 1) ||
				    t_get(a, MAIN_GRAIN_PACK_L12X16, x) -
						    t_get(ra, MAIN_GRAIN_PACK_L12X16, x) !=
					    dr * 51u >> 8 ||
				    t_get(b, MAIN_GRAIN_PACK_L12X16, x + 1) -
						    t_get(rb, MAIN_GRAIN_PACK_L12X16, x + 1) !=
					    dr * 51u >> 8)
					fail |= 8;
			}
		{
			/* R along quad row 50 (pixel row 101) right of the light: 0 < next <= this */
			const uint8_t *b = T_BUF + 101u * pitch, *rb = T_REF + 101u * pitch;
			uint32_t last = 0xFFFFu;

			for (uint32_t x = 272; x <= 360; x += 2) {
				uint32_t dr = t_get(b, MAIN_GRAIN_PACK_L12X16, x) -
					      t_get(rb, MAIN_GRAIN_PACK_L12X16, x);

				if (dr > last || (x == 272 && dr < 100u))
					fail |= 8;
				last = dr;
			}
			if (last == 0 || last > 60u)
				fail |= 8;
		}
		/* 16: the light stays at MAX, nothing over it */
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++) {
				uint32_t v = t_get(T_BUF + y * pitch, MAIN_GRAIN_PACK_L12X16, x);

				if (v > MAIN_GRAIN_RAW_MAX ||
				    (x >= 248 && x < 272 && y >= 88 && y < 112 && v != MAIN_GRAIN_RAW_MAX))
					fail |= 16;
			}
	}

	sim_exit_code = fail;
}
