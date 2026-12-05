/* E-M10 II: the main plugin's raw grain (sdk/projects/main/main_grain_raw.c) in the GDB simulator, with
   ../hooks_em10ii/sim_start.S. Images live at T_BUF, above the payload. plugin_main sets sim_exit_code
   to the failure bit mask (0 = pass; the exit status keeps 8 bits, so bits 256 and up are reported
   as bit 128 with the low bits kept: any failure is non-zero):
     1024 an E-M10 II-wide image: the probe reads L12 at width 4640 among 4608..4672, and every
          pixel of a random L12 image 4640 wide is grained as the formula gives (rows longer than
          the E-PL3 build's 4096-pixel limit)
     1   probe: a textured Bayer image packed L12 at width 544 reads as L12, 544
     2   probe: B12 at width 576 reads as B12, 576
     4   probe: L16 at width 512 reads as L16, 512
     8   probe: a flat image reads as NONE
     16  apply: k 0 changes nothing; at k 205 on a flat image (black 256, value 1256) with a test
         texture of sigma ~32 the moves have a mean under 10 and a sigma of 70..140 (10 % of
         1000), and bytes past w in each row stay as they were
     32  apply: the four pixels of a quad move by the same amount on a flat image (neutral grain)
     64  apply: pixels at or below black and at white do not move
     128 apply: the same seed gives the same grain, another seed another texture placement
     256 L12X16 (the E-PL3's raw: 10 px in 16-byte blocks, a zero byte last): the probe reads a
         textured image at width 520 as L12X16, 520; grain moves its pixels and leaves every
         block's last byte 0
     512 apply: every pixel of a random image is what the formula gives ((v - black) x texel x k
         / 65536, rounded away from 0 at a half, tapered near white, clamped), with the texel
         found through the tiles' offsets and flips: all four packings, k 255 and 143, texels
         over the whole int8 range, 16-bit values over 4095; also with the rows done in two
         parts (main_grain_raw_prepare, main_grain_raw_rows), the lower part first */
#include <stdbool.h>
#include <stdint.h>
#include "../../../sdk/projects/main/main_grain_raw.h"

#define T_BUF ((uint8_t *)0x61800000)	/* E-M10 II simulator DRAM, above the payload */
#define T_REF ((uint8_t *)0x61900000)
#define T_H 64u

uint32_t sim_exit_code = 99;

static const uint16_t t_widths[] = { 512, 520, 530, 544, 576 };
#define T_NW (sizeof(t_widths) / sizeof(t_widths[0]))
#define T_TEX 128u
static int8_t t_tex[T_TEX * T_TEX];	/* triangular noise, sigma ~32 */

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

static uint32_t t_tri(uint32_t t)
{
	t %= 560u;
	return t < 280u ? t : 560u - t;
}

/* A textured Bayer image: colour offsets by site, two crossing triangle waves. */
static void t_image(unsigned int pack, uint32_t w)
{
	uint32_t pitch = t_bytes(pack, w);

	for (uint32_t i = 0; i < pitch * T_H + 64u; i++)
		T_BUF[i] = 0;
	for (uint32_t y = 0; y < T_H; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t v = 700u + 2u * t_tri(x * 7u + y * 5u) + t_tri(y * 11u + x * 3u);

			v += (x & 1) == 0 && (y & 1) == 0 ? 300u : 0;	/* R */
			v -= (x & 1) && (y & 1) ? 200u : 0;		/* B */
			t_put(T_BUF + y * pitch, pack, x, v);
		}
}

static void t_flat(unsigned int pack, uint32_t w, uint32_t pitch, uint32_t v)
{
	for (uint32_t i = 0; i < pitch * T_H; i++)
		T_BUF[i] = 0x5A;
	for (uint32_t y = 0; y < T_H; y++)
		for (uint32_t x = 0; x < w; x++)
			t_put(T_BUF + y * pitch, pack, x, v);
}

/* The formula of main_grain_raw.h, a pixel at a time. */
static uint32_t t_move(uint32_t v, int32_t n, uint32_t black, uint32_t k)
{
	int32_t d, p, nv;
	uint32_t room;

	if (v <= black)
		return v;
	d = (int32_t)(v - black);
	room = (MAIN_GRAIN_RAW_MAX - v) * 4u;
	if ((uint32_t)d > room)
		d = (int32_t)room;
	p = d * n * (int32_t)k;
	nv = (int32_t)v + (p >= 0 ? (p + 32768) >> 16 : -((-p + 32768) >> 16));
	return nv < 0 ? 0u : nv > MAIN_GRAIN_RAW_MAX ? MAIN_GRAIN_RAW_MAX : (uint32_t)nv;
}

static uint32_t t_mix(uint32_t x)
{
	x ^= x >> 16;
	x *= 0x7FEB352Du;
	x ^= x >> 15;
	x *= 0x846CA68Bu;
	x ^= x >> 16;
	return x;
}

/* The texel of quad (qx, qy): its tile's window of the texture, flipped or not. */
static int32_t t_texel(const int8_t *tex, uint32_t side, uint32_t seed, uint32_t qx, uint32_t qy)
{
	uint32_t span = side - MAIN_GRAIN_RAW_TILE + 1u, ix = qx % MAIN_GRAIN_RAW_TILE,
		 iy = qy % MAIN_GRAIN_RAW_TILE;
	uint32_t h1 = t_mix(seed ^ qx / MAIN_GRAIN_RAW_TILE * 0x9E3779B1u ^
			    qy / MAIN_GRAIN_RAW_TILE * 0x85EBCA77u);
	uint32_t h2 = t_mix(h1 + 0x6A09E667u);

	if (h2 & 0x80000000u)
		ix = MAIN_GRAIN_RAW_TILE - 1u - ix;
	if (h2 & 0x40000000u)
		iy = MAIN_GRAIN_RAW_TILE - 1u - iy;
	return tex[(h2 % span + iy) * side + h1 % span + ix];
}

/* Random pixels (wide: 16-bit values, some over 4095) grained, against the formula; split: in two
   parts, rows split.. and then rows 0..split (0: main_grain_raw_apply). */
static bool t_exact(unsigned int pack, uint32_t w, uint32_t black, uint32_t k, const int8_t *tex,
		    uint32_t seed, bool wide, uint32_t split)
{
	struct main_grain_raw_fmt f = { .pack = (uint8_t)pack, .w = w, .pitch = t_bytes(pack, w) };
	uint32_t r = seed * 2654435761u + 1u;

	for (uint32_t i = 0; i < f.pitch * T_H; i++)
		T_BUF[i] = 0;
	for (uint32_t y = 0; y < T_H; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t v;

			r ^= r << 13;
			r ^= r >> 17;
			r ^= r << 5;
			/* a quarter of the pixels within 64 of black, a quarter within 64 of white */
			v = (r >> 12 & 3u) == 0	  ? (black - 32u + (r >> 16 & 63u))
			    : (r >> 12 & 3u) == 1 ? MAIN_GRAIN_RAW_MAX - (r >> 16 & 63u)
						  : r >> 16 & (wide ? 0x1FFFu : 0xFFFu);
			t_put(T_BUF + y * f.pitch, pack, x, v);
		}
	for (uint32_t i = 0; i < f.pitch * T_H; i++)
		T_REF[i] = T_BUF[i];
	if (split) {
		/* as two cores do it: the lower rows first, each part with its own line buffer */
		static int16_t nk0[MAIN_GRAIN_RAW_LINE], nk1[MAIN_GRAIN_RAW_LINE];
		uint32_t kk = k;

		if (!main_grain_raw_prepare(&f, black, &kk, T_TEX))
			return false;
		main_grain_raw_rows(T_BUF, &f, split, T_H, black, kk, tex, T_TEX, seed, nk1);
		main_grain_raw_rows(T_BUF, &f, 0, split, black, kk, tex, T_TEX, seed, nk0);
	} else {
		main_grain_raw_apply(T_BUF, &f, T_H, black, k, tex, T_TEX, seed);
	}
	for (uint32_t y = 0; y < T_H; y++)
		for (uint32_t x = 0; x < w; x++) {
			int32_t n = t_texel(tex, T_TEX, seed, x / 2u, y / 2u);

			if (t_get(T_BUF + y * f.pitch, pack, x) !=
			    t_move(t_get(T_REF + y * f.pitch, pack, x), n, black, k))
				return false;
		}
	return true;
}

static bool t_probe(unsigned int pack, uint32_t w)
{
	struct main_grain_raw_fmt f;

	t_image(pack, w);
	return main_grain_raw_probe(T_BUF, T_H, t_widths, T_NW, &f) == pack && f.w == w &&
	       f.pitch == t_bytes(pack, w);
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct main_grain_raw_fmt f;
	uint32_t seed;
	int fail = 0;

	(void)load_base;
	(void)image_size;
	seed = 12345;
	for (uint32_t i = 0; i < T_TEX * T_TEX; i++) {
		int32_t n;

		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		n = (int32_t)(seed & 0xFFu) + (int32_t)((seed >> 8) & 0xFFu) - 255;
		t_tex[i] = (int8_t)(n * 80 / 256);
	}

	if (!t_probe(MAIN_GRAIN_PACK_L12, 544))
		fail |= 1;
	if (!t_probe(MAIN_GRAIN_PACK_B12, 576))
		fail |= 2;
	if (!t_probe(MAIN_GRAIN_PACK_L16, 512))
		fail |= 4;
	t_flat(MAIN_GRAIN_PACK_L12, 576, 864, 0x123);
	if (main_grain_raw_probe(T_BUF, T_H, t_widths, T_NW, &f) != MAIN_GRAIN_PACK_NONE)
		fail |= 8;

	/* 16, 32: a flat image, 512 pixels in rows of 800 bytes (32 bytes of padding) */
	f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_L12, .w = 512, .pitch = 800 };
	t_flat(MAIN_GRAIN_PACK_L12, 512, 800, 1256);
	for (uint32_t i = 0; i < 800u * T_H; i++)
		T_REF[i] = T_BUF[i];
	seed = 77;
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 0, t_tex, T_TEX, seed);
	for (uint32_t i = 0; i < 800u * T_H; i++)
		if (T_BUF[i] != T_REF[i])
			fail |= 16;
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 205, t_tex, T_TEX, seed);
	{
		int32_t sum = 0, sq = 0;
		uint32_t cnt = 0;

		for (uint32_t y = 0; y < T_H; y++) {
			const uint8_t *row = T_BUF + y * 800u;

			for (uint32_t x = 0; x < 512; x++, cnt++) {
				int32_t d = (int32_t)t_get(row, MAIN_GRAIN_PACK_L12, x) - 1256;

				sum += d;
				sq += d * d / 16;
			}
			for (uint32_t i = 768; i < 800; i++)
				if (row[i] != 0x5A)
					fail |= 16;
		}
		/* mean within 10; sigma^2 / 16 within 70^2 / 16 .. 140^2 / 16 */
		if (sum > 10 * (int32_t)cnt || -sum > 10 * (int32_t)cnt ||
		    sq / (int32_t)cnt < 306 || sq / (int32_t)cnt > 1225)
			fail |= 16;
		for (uint32_t y = 0; y < T_H; y += 2)
			for (uint32_t x = 0; x < 512; x += 2) {
				const uint8_t *r0 = T_BUF + y * 800u, *r1 = r0 + 800u;
				uint32_t a = t_get(r0, MAIN_GRAIN_PACK_L12, x);

				if (t_get(r0, MAIN_GRAIN_PACK_L12, x + 1) != a ||
				    t_get(r1, MAIN_GRAIN_PACK_L12, x) != a ||
				    t_get(r1, MAIN_GRAIN_PACK_L12, x + 1) != a)
					fail |= 32;
			}
	}

	/* 64: black and white stay */
	t_flat(MAIN_GRAIN_PACK_B12, 512, 768, 200);
	for (uint32_t y = 0; y < T_H; y++)
		t_put(T_BUF + y * 768u, MAIN_GRAIN_PACK_B12, 5, MAIN_GRAIN_RAW_MAX);
	f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_B12, .w = 512, .pitch = 768 };
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 205, t_tex, T_TEX, seed);
	for (uint32_t y = 0; y < T_H; y++)
		for (uint32_t x = 0; x < 512; x++)
			if (t_get(T_BUF + y * 768u, MAIN_GRAIN_PACK_B12, x) !=
			    (x == 5 ? MAIN_GRAIN_RAW_MAX : 200u))
				fail |= 64;

	/* 128: the seed places the texture */
	f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_L16, .w = 512, .pitch = 1024 };
	t_flat(MAIN_GRAIN_PACK_L16, 512, 1024, 1256);
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 205, t_tex, T_TEX, 1);
	for (uint32_t i = 0; i < 1024u * T_H; i++)
		T_REF[i] = T_BUF[i];
	t_flat(MAIN_GRAIN_PACK_L16, 512, 1024, 1256);
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 205, t_tex, T_TEX, 1);
	for (uint32_t i = 0; i < 1024u * T_H; i++)
		if (T_BUF[i] != T_REF[i])
			fail |= 128;
	t_flat(MAIN_GRAIN_PACK_L16, 512, 1024, 1256);
	main_grain_raw_apply(T_BUF, &f, T_H, 256, 205, t_tex, T_TEX, 2);
	{
		uint32_t same = 0;

		for (uint32_t i = 0; i < 1024u * T_H; i += 2)
			same += T_BUF[i] == T_REF[i] && T_BUF[i + 1] == T_REF[i + 1];
		if (same > 1024u * T_H / 4u)
			fail |= 128;
	}

	/* 256: L12X16 */
	if (!t_probe(MAIN_GRAIN_PACK_L12X16, 520))
		fail |= 256;
	f = (struct main_grain_raw_fmt){ .pack = MAIN_GRAIN_PACK_L12X16, .w = 520, .pitch = 832 };
	t_flat(MAIN_GRAIN_PACK_L12X16, 520, 832, 1064);
	for (uint32_t i = 15; i < 832u * T_H; i += 16)
		T_BUF[i] = 0;
	main_grain_raw_apply(T_BUF, &f, T_H, 64, 205, t_tex, T_TEX, seed);
	{
		uint32_t moved = 0;

		for (uint32_t i = 15; i < 832u * T_H; i += 16)
			if (T_BUF[i])
				fail |= 256;
		for (uint32_t y = 0; y < T_H; y++)
			for (uint32_t x = 0; x < 520; x++)
				moved += t_get(T_BUF + y * 832u, MAIN_GRAIN_PACK_L12X16, x) != 1064;
		if (moved < 520u * T_H / 2u)
			fail |= 256;
	}

	/* 512: every pixel against the formula; texels over the whole int8 range */
	for (uint32_t i = 0; i < T_TEX * T_TEX; i++) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		t_tex[i] = (seed & 0x300u) ? (int8_t)seed : (seed & 0x400u) ? -128 : 127;
	}
	if (!t_exact(MAIN_GRAIN_PACK_L12X16, 520, 64, 255, t_tex, 3, false, 0) ||
	    !t_exact(MAIN_GRAIN_PACK_L12X16, 530, 64, 143, t_tex, 4, false, 26) ||
	    !t_exact(MAIN_GRAIN_PACK_L12, 518, 256, 255, t_tex, 5, false, 0) ||
	    !t_exact(MAIN_GRAIN_PACK_B12, 512, 64, 205, t_tex, 6, false, 2) ||
	    !t_exact(MAIN_GRAIN_PACK_L16, 514, 64, 255, t_tex, 7, true, 62))
		fail |= 512;

	/* 1024: an E-M10 II-wide row (the sensor is about 4640 pixels): the probe reads L12 at 4640
	   among neighbouring widths, and every pixel past the old 4096 limit is grained exactly */
	{
		static const uint16_t wide[] = { 4608, 4624, 4640, 4656, 4672 };

		t_image(MAIN_GRAIN_PACK_L12, 4640);
		if (main_grain_raw_probe(T_BUF, T_H, wide, 5, &f) != MAIN_GRAIN_PACK_L12 ||
		    f.w != 4640 || f.pitch != 6960)
			fail |= 1024;
		if (!t_exact(MAIN_GRAIN_PACK_L12, 4640, 256, 143, t_tex, 8, false, 0))
			fail |= 1024;
	}

	/* the exit status keeps 8 bits: report bits 256 and up folded into bit 128 too */
	sim_exit_code = fail > 255 ? (uint32_t)(fail & 0x7F) | 0x80u : (uint32_t)fail;
}
