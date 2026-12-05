/*
 * main: the RGB curves of a still pass (main_rgb.c), pure arithmetic for the simulator test
 * (tests/sim/main/test_main_rgb_px.c).
 *
 * The pass loads 256 x u32 from its block +0x39C, three 10-bit curves packed as the firmware packs
 * them (0x6E7659A2, sdk/docs/imgparam.md "The RGB gamma"): entry i = t2[i] << 20 | t1[i] << 10 |
 * t0[i], t0..t2 the gamma state's tables at +0x14, +0x18, +0x1C (u16[256], 0..0x3FF), each masked
 * to 10 bits: t0 R, t1 G, t2 B [camera 2026-11-18, the RGB test].
 *
 * Color Chrome Effect (a look's, main_film_chrome): the camera's R, G and B curves all go through
 * the same lift, adj(x) = x + k x (1-x)^2 (x 0..1 of the full scale; slope 1 + k at black, 1 at
 * white, never below 1 - k/3), and the brightness curve takes the lift back for greys
 * (main_curve_in). A grey's three channels stay equal, so it keeps its value; a saturated colour's
 * luminance, made of a high and a low channel, comes out lower, as a lift is concave where most
 * channels of saturated colours lie. Estimates at k = 0.5 on display values: saturated red -10 %,
 * deep blue -6 %, skin and pastels about 0, with chroma x0.86 in light skin.
 *
 * Toning (a look's, main_film_toning): after the lift, each channel gets its own offsets in the
 * shadows and the highlights, s B_lo(x) + h B_hi(x) with the bumps of main_curve_px.h (peak 1 at
 * x = 1/3 and 2/3, 0 at black and white), s and h in per mille of the full scale. A tint on
 * purpose: greys take it too (the look generator keeps each tint's luminance at 0), black and
 * white stay neutral.
 *
 * Maps (a look fitted to a Lightroom preset, main_film_maps): last, each channel goes through its
 * own map, MAIN_RGB_MAP_N points at x = 16 i (10-bit; the last at 1023), linear between them. A map holds the whole
 * tone and tint of such a look (lifted blacks, tinted greys); the brightness curve gets one too.
 */
#ifndef _MAIN_RGB_PX_H
#define _MAIN_RGB_PX_H

#include <stdint.h>

#define MAIN_RGB_N 256u			/* entries of a channel curve and of the packed table */
#define MAIN_RGB_MAX 0x3FFu		/* a field's full scale (10 bits) */
#define MAIN_RGB_ADJ_N (MAIN_RGB_MAX + 1u)
#define MAIN_RGB_FIELDS 3u
#define MAIN_RGB_K_MAX 4095		/* Q12, below 1.0 */
#define MAIN_RGB_TONE_MAX 100		/* per mille: the curves stay rising */
#define MAIN_RGB_MAP_N 65u		/* points of a map: x = 16 i, the last at 1023 */

/* What the R, G and B curves get on top of the camera's. */
struct main_rgb_adj {
	const uint16_t *lift;		/* MAIN_RGB_ADJ_N entries, all three channels; NULL: none */
	int16_t shadow[MAIN_RGB_FIELDS];	/* toning per channel, per mille at x = 1/3 */
	int16_t high[MAIN_RGB_FIELDS];		/* ... at x = 2/3 */
	const uint16_t *map[MAIN_RGB_FIELDS];	/* MAIN_RGB_MAP_N points each; NULL: none */
};

/* out[i] packed from t0..t2 as the firmware does: each value through adj's lift, its channel's
   toning and its channel's map (adj NULL: unchanged), then field k with bit k of invert set is
   MAIN_RGB_MAX minus it. */
void main_rgb_pack(uint32_t *out, const uint16_t *t0, const uint16_t *t1, const uint16_t *t2,
		   const struct main_rgb_adj *adj, uint32_t invert);
/* v (10 bits) toned: v + s B_lo(v) + h B_hi(v) in per mille of the full scale (s, h clamped to
   +-MAIN_RGB_TONE_MAX), within 0..MAIN_RGB_MAX; 0 and full scale stay. */
uint32_t main_rgb_toned(uint32_t v, int32_t s, int32_t h);
/* v (10 bits) through map m (MAIN_RGB_MAP_N points at x = 16 i, the last at 1023, linear between
   them), within
   0..MAIN_RGB_MAX. */
uint32_t main_rgb_map(const uint16_t *m, uint32_t v);
/* adj[v] for every 10-bit v: the Color Chrome lift for k in Q12 (0: identity; clamped to
   0..MAIN_RGB_K_MAX). 0 and full scale stay; never decreasing. */
void main_rgb_chrome(uint16_t *adj, int32_t k_q12);

#endif
