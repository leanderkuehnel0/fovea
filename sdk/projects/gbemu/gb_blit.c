/* Frame scaler (gb_blit.h). */
#include "gb_opt.h"
#include "gb_blit.h"

#define ROW_WORDS (GB_ROW / 4)
#define LINE_WORDS (GB_BLIT_W / 4)

void gb_blit_init(struct gb_blit *b, const uint8_t color[4])
{
	for (unsigned int i = 0; i < 4; i++)
		b->color[i] = color[i];
	b->valid = false;
}

/* Two pixels a, b become a a a b b. */
static void gb_blit_line(struct gb_blit *b, const uint8_t *src)
{
	uint8_t *out = (uint8_t *)b->line;
	const uint8_t *color = b->color;

	for (unsigned int n = GB_W / 2; n; n--) {
		uint8_t p = color[src[0]], q = color[src[1]];

		out[0] = p;
		out[1] = p;
		out[2] = p;
		out[3] = q;
		out[4] = q;
		src += 2;
		out += 5;
	}
}

/* Draws frame row y into its three surface rows at d0 and remembers it as drawn. */
static void gb_blit_row(struct gb_blit *b, const struct gb *gb, uint32_t *d0, unsigned int step,
			unsigned int y, unsigned int from)
{
	const uint32_t *row = gb->frame + y * ROW_WORDS;
	uint32_t *last = b->last + y * ROW_WORDS, *d1 = d0 + step, *d2 = d1 + step;

	for (unsigned int i = from; i < ROW_WORDS; i++)
		last[i] = row[i];
	b->last_xoff[y] = gb->xoff[y];
	gb_blit_line(b, gb_row(gb, y));
	for (unsigned int i = 0; i < LINE_WORDS; i++) {
		uint32_t w = b->line[i];

		d0[i] = w;
		d1[i] = w;
		d2[i] = w;
	}
}

unsigned int gb_blit_frame(struct gb_blit *b, const struct gb *gb, uint32_t *dst, unsigned int pitch,
			   bool full)
{
	unsigned int drawn = 0, step = pitch / 4;

	if (!b->valid)
		full = true;
	for (unsigned int y = 0; y < GB_H; y++, dst += 3 * step) {
		const uint32_t *row = gb->frame + y * ROW_WORDS;
		const uint32_t *last = b->last + y * ROW_WORDS;
		unsigned int i = 0;

		/* the raw row with its spare bytes: equal rows and offsets are equal pixels */
		if (!full && b->last_xoff[y] == gb->xoff[y])
			while (i < ROW_WORDS && row[i] == last[i])
				i++;
		if (i == ROW_WORDS)
			continue;
		gb_blit_row(b, gb, dst, step, y, i);
		drawn++;
	}
	b->valid = true;
	return drawn;
}

void gb_blit_rows(struct gb_blit *b, const struct gb *gb, uint32_t *dst, unsigned int pitch,
		  unsigned int from, unsigned int n)
{
	unsigned int step = pitch / 4;

	if (!b->valid) /* nothing of the frame is there yet: gb_blit_frame first */
		return;
	for (; n; n--, from++) {
		unsigned int y = from % GB_H;

		gb_blit_row(b, gb, dst + 3 * step * y, step, y, 0);
	}
}
