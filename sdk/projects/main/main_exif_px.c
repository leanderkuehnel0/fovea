/*
 * main: a still's EXIF values, pure arithmetic and text (main_exif_px.h). Integer only.
 */
#include "main_exif_px.h"

/* log2(x) in Q15 for x >= 1 in Q15: the integer part by shifts, the fraction by squaring (x < 2^16
   there, so x * x stays within 32 bits) */
static uint32_t main_exif_log2_q15(uint32_t x)
{
	uint32_t r = 0;

	while (x >= 2u << 15) {
		x >>= 1;
		r += 1u << 15;
	}
	for (uint32_t bit = 1u << 14; bit; bit >>= 1) {
		x = x * x >> 15;
		if (x >= 2u << 15) {
			x >>= 1;
			r += bit;
		}
	}
	return r;
}

uint32_t main_exif_apex256(uint32_t f100)
{
	if (f100 <= 100 || f100 > 100000u)
		return 0;
	/* N in Q15 (f100 << 15 < 2^32), then 512 log2(N) = Q15 >> 6, rounded */
	return (main_exif_log2_q15((f100 << 15) / 100u) + 32u) >> 6;
}

void main_exif_rational(uint8_t *p, uint32_t num, uint32_t den)
{
	for (unsigned int i = 0; i < 4; i++) {
		p[i] = (uint8_t)(num >> (8 * i));
		p[4 + i] = (uint8_t)(den >> (8 * i));
	}
}

void main_exif_u16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

void main_exif_text(uint8_t *p, uint32_t n, const char *s, char pad)
{
	uint32_t i = 0;

	if (!n)
		return;
	for (; i + 1 < n && s[i]; i++)
		p[i] = (uint8_t)s[i];
	for (; i + 1 < n; i++)
		p[i] = (uint8_t)pad;
	p[n - 1] = 0;
}

struct main_exif_out {
	char *p;
	uint32_t n, len;
};

static void main_exif_put(struct main_exif_out *o, char c)
{
	if (o->len + 1 < o->n)
		o->p[o->len++] = c;
}

static void main_exif_puts(struct main_exif_out *o, const char *s)
{
	while (*s)
		main_exif_put(o, *s++);
}

static void main_exif_putu(struct main_exif_out *o, uint32_t v)
{
	char d[10];
	unsigned int k = 0;

	do {
		d[k++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v);
	while (k)
		main_exif_put(o, d[--k]);
}

/* v / scale with its decimals, trailing zeros dropped: 425/10 "42.5", 95/100 "0.95", 200/100 "2" */
static void main_exif_putfix(struct main_exif_out *o, uint32_t v, uint32_t scale)
{
	main_exif_putu(o, v / scale);
	v %= scale;
	if (!v)
		return;
	main_exif_put(o, '.');
	for (scale /= 10u; v; scale /= 10u) {
		main_exif_put(o, (char)('0' + v / scale));
		v %= scale;
	}
}

static uint32_t main_exif_end(struct main_exif_out *o)
{
	if (o->n)
		o->p[o->len] = 0;
	return o->len;
}

uint32_t main_exif_lens_name(char *out, uint32_t n, uint32_t focal10, uint32_t f100)
{
	struct main_exif_out o = { out, n, 0 };

	main_exif_puts(&o, "Manual ");
	main_exif_putfix(&o, focal10, 10);
	main_exif_puts(&o, "mm");
	if (f100) {
		main_exif_puts(&o, " F");
		main_exif_putfix(&o, f100, 100);
	}
	return main_exif_end(&o);
}

uint32_t main_exif_look_name(char *out, uint32_t n, const char *label, uint32_t pct)
{
	struct main_exif_out o = { out, n, 0 };

	main_exif_puts(&o, label);
	if (pct < 100) {
		main_exif_put(&o, ' ');
		main_exif_putu(&o, pct);
		main_exif_put(&o, '%');
	}
	return main_exif_end(&o);
}
