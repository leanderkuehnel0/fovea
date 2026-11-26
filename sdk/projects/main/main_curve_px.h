/*
 * main: the tone curve of a look (main_curve.c), pure arithmetic for the simulator test
 * (tests/sim/main/test_main_curve_px.c).
 *
 * The camera's tone curves are 256 x u16, 8-bit index to 10-bit output (sdk/docs/imgparam.md).
 * A look reshapes the curve the camera selected with an adjustment of its output, Fuji's
 * Highlight and Shadow: y' = y + K (h B_hi(y) - s B_lo(y)), y in 0..1, B_lo(y) = 27/4 y (1-y)^2
 * (peak 1 at y = 1/3), B_hi(y) = 27/4 y^2 (1-y) (peak 1 at y = 2/3), K = 3 % of the full scale per
 * step. Highlight + brightens the upper tones, Shadow + darkens the lower ones (harder), minus
 * softens; 0 and full scale stay where they are, and the result is kept non-decreasing.
 *
 * Color Chrome lifts the R, G and B curves before it (main_rgb_px.h); the brightness curve then
 * reads the camera's at the lift's inverse, so that greys come out as without the lift: an input
 * map in[i], Q6 positions in the camera's curve (main_curve_in).
 */
#ifndef _MAIN_CURVE_PX_H
#define _MAIN_CURVE_PX_H

#include <stdint.h>

#define MAIN_CURVE_N 256u		/* entries of a camera tone curve */
#define MAIN_CURVE_MAX 0x3FFu		/* its full scale (10 bits) */
#define MAIN_CURVE_ADJ_N (MAIN_CURVE_MAX + 1u)
#define MAIN_CURVE_IN_Q 6		/* in[]: positions in the camera's curve, 1/64 of an entry */

/* adj[y] for every 10-bit output y, from Highlight and Shadow in tenths of a step (h10 = -20 is
   Highlight -2); both 0 give the identity. */
void main_curve_adj(uint16_t *adj, int32_t h10, int32_t s10);
/* in[i] for every curve index i: where to read the camera's curve so that a grey lifted by lift
   (MAIN_CURVE_ADJ_N entries, 10-bit to 10-bit, never decreasing) maps as without it, i.e. the
   lift's inverse at index i's value; i << 6 for the identity. */
void main_curve_in(uint16_t *in, const uint16_t *lift);
/* out[i] = adj[stock at in[i]] (linear between entries; in NULL: stock[i]), the camera's curve
   read through in and reshaped (stock values above full scale clamp). */
void main_curve_compose(uint16_t *out, const uint16_t *stock, const uint16_t *adj,
			const uint16_t *in);

#endif
