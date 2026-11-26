/* PPU: line timing, STAT and VBlank interrupts, and the line renderer (gb.h). */
#include "gb_opt.h"
#include "gb.h"

#define IO(reg) gb->hi[GB_IO(reg)]
#define LINES 154u
#define LINE_CYCLES 456u
#define MODE2_CYCLES 80u
#define MODE3_END 252u	/* mode 3 is taken as its shortest, 172 cycles */
#define ROW_WORDS (GB_ROW / 4)

/* The mode STAT shows now. Modes 2 and 3 are one CPU run with mode 2 stored: mode 3 begins
   MODE2_CYCLES into the line (line_clk is the line's end). */
unsigned int gb_ppu_mode_now(const struct gb *gb)
{
	unsigned int mode = gb->hi[GB_IO(GB_STAT)] & 3;

	if (mode == 2 && gb->clk - (gb->line_clk - LINE_CYCLES) >= MODE2_CYCLES)
		mode = 3;
	return mode;
}

/* Recomputes the LY = LYC flag and the STAT interrupt line; a rising edge requests the interrupt. */
void gb_ppu_stat_update(struct gb *gb)
{
	unsigned int stat = IO(GB_STAT) & ~4u, mode = gb_ppu_mode_now(gb);
	bool line;

	if (!(IO(GB_LCDC) & 0x80)) {
		gb->stat_line = 0;
		return;
	}
	if (IO(GB_LY) == IO(GB_LYC))
		stat |= 4;
	IO(GB_STAT) = (uint8_t)stat;
	line = (stat & 0x44) == 0x44 || ((stat & 0x08) && mode == 0) ||
	       ((stat & 0x10) && mode == 1) || ((stat & 0x20) && mode == 2);
	if (line && !gb->stat_line) {
		gb_irq(gb, GB_INT_STAT);
		gb->run_until = gb->clk;
	}
	gb->stat_line = line;
}

static void gb_ppu_mode(struct gb *gb, unsigned int mode)
{
	IO(GB_STAT) = (uint8_t)((IO(GB_STAT) & ~3u) | mode);
	gb_ppu_stat_update(gb);
}

void gb_ppu_lcdc_write(struct gb *gb, unsigned int value)
{
	unsigned int old = IO(GB_LCDC);

	IO(GB_LCDC) = (uint8_t)value;
	if (!((old ^ value) & 0x80))
		return;
	/* switched off or on: the PPU restarts at line 0 */
	IO(GB_LY) = 0;
	gb->win_line = 0;
	gb->stat_line = 0;
	gb_ppu_mode(gb, 0);
}

void gb_ppu_reset(struct gb *gb)
{
	gb->line_clk = gb->clk;
	gb->video_gen = 1; /* 0 marks a row never drawn */
	IO(GB_STAT) = 0x01;
	IO(GB_LY) = 0x90;
	gb_ppu_stat_update(gb);
}

/* --- line renderer --- */

/* bg_table for the current BGP: index (plane 1 nibble << 4 | plane 0 nibble) of four pixels, the
   leftmost in bit 3, gives their four shade bytes in memory order. */
static void gb_bg_table(struct gb *gb)
{
	uint32_t spread[16], shade[4];
	unsigned int bgp = IO(GB_BGP);
	uint32_t *t = gb->bg_table;

	for (unsigned int i = 0; i < 16; i++) {
		uint8_t *b = (uint8_t *)&spread[i];

		for (unsigned int k = 0; k < 4; k++)
			b[k] = i & (8u >> k) ? 0xFF : 0;
	}
	for (unsigned int c = 0; c < 4; c++)
		shade[c] = ((bgp >> (2 * c)) & 3) * 0x01010101u;
	for (unsigned int h = 0; h < 16; h++) {
		uint32_t sh = spread[h];

		for (unsigned int l = 0; l < 16; l++) {
			uint32_t sl = spread[l];

			*t++ = (~(sl | sh) & shade[0]) | (sl & ~sh & shade[1]) |
			       (sh & ~sl & shade[2]) | (sl & sh & shade[3]);
		}
	}
	gb->table_bgp = (uint8_t)bgp;
	gb->table_ok = 1;
}

/* Draws line `line` of `n` tiles of a tile map row (VRAM offset `map`), from tile column tx
   (wrapping), 8 bytes a tile. */
static void gb_tiles(struct gb *gb, uint32_t *dst, unsigned int map, unsigned int tx,
		     unsigned int line, unsigned int n)
{
	const uint8_t *vram = gb->vram, *row = vram + map, *data = vram + 2 * line;
	const uint32_t *table = gb->bg_table;
	bool high = !(IO(GB_LCDC) & 0x10); /* tiles 0..127 at 0x9000 */

	do {
		unsigned int t = row[tx++ & 31], lo, hi;
		const uint8_t *p;

		if (high)
			t = (t ^ 0x80) + 0x80;
		p = data + 16 * t;
		lo = p[0];
		hi = p[1];
		dst[0] = table[(hi & 0xF0) | lo >> 4];
		dst[1] = table[(hi & 0x0F) << 4 | (lo & 0x0F)];
		dst += 2;
	} while (--n);
}

/* What a line shows behind the sprites. */
struct gb_line {
	unsigned int ly;
	int win_x;		/* screen x where the window starts, GB_W = no window */
	unsigned int win_line;
};

/* Colour number 0..3 of the background or window at screen x. */
static unsigned int gb_bg_color(const struct gb *gb, const struct gb_line *ln, int x)
{
	unsigned int lcdc = gb->hi[GB_IO(GB_LCDC)], px, py, map, t, bit;
	const uint8_t *p;

	if (!(lcdc & 0x01))
		return 0;
	if (x >= ln->win_x) {
		px = (unsigned int)(x - ln->win_x);
		py = ln->win_line;
		map = lcdc & 0x40 ? 0x1C00 : 0x1800;
	} else {
		px = ((unsigned int)x + gb->hi[GB_IO(GB_SCX)]) & 0xFF;
		py = (ln->ly + gb->hi[GB_IO(GB_SCY)]) & 0xFF;
		map = lcdc & 0x08 ? 0x1C00 : 0x1800;
	}
	t = gb->vram[map + (py >> 3) * 32 + (px >> 3)];
	if (!(lcdc & 0x10))
		t = (t ^ 0x80) + 0x80;
	p = gb->vram + 16 * t + 2 * (py & 7);
	bit = 7 - (px & 7);
	return ((p[0] >> bit) & 1) | ((p[1] >> bit) & 1) << 1;
}

static void gb_sprites(struct gb *gb, const struct gb_line *ln, uint8_t *px)
{
	const uint8_t *oam = gb->hi;
	unsigned int height = IO(GB_LCDC) & 0x04 ? 16 : 8, n = 0, row = ln->ly + 16;
	uint8_t list[10];

	/* the first ten in OAM order on this line, kept sorted by x (stable) */
	for (unsigned int i = 0; i < 0xA0 && n < 10; i += 4) {
		unsigned int k;

		if (row - oam[i] >= height)
			continue;
		for (k = n; k && oam[list[k - 1] + 1] > oam[i + 1]; k--)
			list[k] = list[k - 1];
		list[k] = (uint8_t)i;
		n++;
	}
	/* lowest priority first: the leftmost, then the first in OAM, ends on top */
	while (n--) {
		const uint8_t *o = oam + list[n], *p;
		unsigned int attr = o[3], line = row - o[0], tile = o[2], lo, hi, pal;
		int x = (int)o[1] - 8;

		if (attr & 0x40)
			line = height - 1 - line;
		if (height == 16)
			tile &= 0xFE;
		p = gb->vram + 16 * tile + 2 * line;
		lo = p[0];
		hi = p[1];
		if (!(lo | hi) || x >= (int)GB_W)
			continue;
		pal = attr & 0x10 ? IO(GB_OBP1) : IO(GB_OBP0);
		for (unsigned int b = 0; b < 8; b++, x++) {
			unsigned int bit = attr & 0x20 ? b : 7 - b;
			unsigned int c = ((lo >> bit) & 1) | ((hi >> bit) & 1) << 1;

			if (!c || (unsigned int)x >= GB_W)
				continue;
			if (attr & 0x80) {
				unsigned int bg = gb_bg_color(gb, ln, x);

				if (bg) { /* the background covers the sprite */
					px[x] = (IO(GB_BGP) >> (2 * bg)) & 3;
					continue;
				}
			}
			px[x] = (pal >> (2 * c)) & 3;
		}
	}
}

static void gb_ppu_line(struct gb *gb, unsigned int ly)
{
	unsigned int lcdc = IO(GB_LCDC), xoff = 0;
	uint32_t *row = gb->frame + ly * ROW_WORDS, *sig = gb->line_sig[ly], s0, s1, s2 = 0x100;
	struct gb_line ln = { .ly = ly, .win_x = (int)GB_W };

	if ((lcdc & 0x21) == 0x21 && IO(GB_WY) <= ly && IO(GB_WX) < GB_W + 7) {
		ln.win_x = (int)IO(GB_WX) - 7;
		ln.win_line = gb->win_line++;
		s2 = ln.win_line;
	}
	/* everything the row depends on besides VRAM and OAM */
	s0 = lcdc | IO(GB_SCX) << 8 | IO(GB_SCY) << 16 | (uint32_t)IO(GB_WX) << 24;
	s1 = IO(GB_WY) | IO(GB_BGP) << 8 | IO(GB_OBP0) << 16 | (uint32_t)IO(GB_OBP1) << 24;
	if (gb->line_gen[ly] == gb->video_gen && sig[0] == s0 && sig[1] == s1 && sig[2] == s2 &&
	    !gb->redraw_all)
		return; /* it would come out as it is */
	gb->line_gen[ly] = gb->video_gen;
	sig[0] = s0;
	sig[1] = s1;
	sig[2] = s2;
	gb->lines_drawn++;
	if (!gb->table_ok || gb->table_bgp != IO(GB_BGP))
		gb_bg_table(gb);
	if (ln.win_x == 0) {
		/* the window covers the line */
		gb_tiles(gb, row, (lcdc & 0x40 ? 0x1C00 : 0x1800) + (ln.win_line >> 3) * 32, 0,
			 ln.win_line & 7, GB_W / 8);
	} else if (lcdc & 0x01) {
		unsigned int scx = IO(GB_SCX), y = (ly + IO(GB_SCY)) & 0xFF;

		xoff = scx & 7;
		gb_tiles(gb, row, (lcdc & 0x08 ? 0x1C00 : 0x1800) + (y >> 3) * 32, scx >> 3, y & 7,
			 GB_W / 8 + 1);
		if (ln.win_x < (int)GB_W) {
			/* window pixels from `skip` go to screen x `from` */
			unsigned int skip = ln.win_x < 0 ? (unsigned int)-ln.win_x : 0;
			unsigned int from = ln.win_x < 0 ? 0 : (unsigned int)ln.win_x;
			unsigned int count = GB_W - from;
			const uint8_t *src = (const uint8_t *)gb->win_row + skip;
			uint8_t *dst = (uint8_t *)row + xoff + from;

			gb_tiles(gb, gb->win_row,
				 (lcdc & 0x40 ? 0x1C00 : 0x1800) + (ln.win_line >> 3) * 32, 0,
				 ln.win_line & 7, (skip + count + 7) / 8);
			while (count--)
				*dst++ = *src++;
			ln.win_x = (int)from - (int)skip;
		}
	} else {
		for (unsigned int i = 0; i < ROW_WORDS; i++)
			row[i] = 0;
	}
	gb->xoff[ly] = (uint8_t)xoff;
	if (lcdc & 0x02)
		gb_sprites(gb, &ln, (uint8_t *)row + xoff);
}

static void gb_ppu_blank(struct gb *gb, unsigned int y)
{
	uint32_t *row = gb->frame + y * ROW_WORDS;

	if (!gb->line_gen[y] && !gb->line_sig[y][0] && !gb->redraw_all)
		return; /* blank already (a drawn row has LCDC in its line_sig) */
	gb->line_gen[y] = 0;
	gb->line_sig[y][0] = 0;
	gb->lines_drawn++;
	for (unsigned int i = 0; i < ROW_WORDS; i++)
		row[i] = 0;
	gb->xoff[y] = 0;
}

static inline bool gb_lcd_on(const struct gb *gb)
{
	return gb->hi[GB_IO(GB_LCDC)] & 0x80;
}

void gb_run_frame(struct gb *gb, bool render)
{
	gb->lines_drawn = 0;
	if (gb->clk - gb->line_clk > LINE_CYCLES) /* gb_run_cycles ran in between */
		gb->line_clk = gb->clk;
	for (unsigned int n = 0; n < LINES; n++) {
		uint32_t start = gb->line_clk;
		unsigned int ly;

		gb->line_clk = start + LINE_CYCLES;
		if (!gb_lcd_on(gb)) {
			/* an LCD that is off shows white */
			if (render && n < GB_H)
				gb_ppu_blank(gb, n);
			gb_run_to(gb, gb->line_clk);
			continue;
		}
		ly = IO(GB_LY);
		if (ly < GB_H) {
			/* modes 2 and 3 in one run (gb_ppu_mode_now), then the line is drawn */
			gb_ppu_mode(gb, 2);
			gb_run_to(gb, start + MODE3_END);
			if (gb_lcd_on(gb)) {
				if (render && IO(GB_LY) < GB_H)
					gb_ppu_line(gb, IO(GB_LY));
				gb_ppu_mode(gb, 3); /* the interrupt line of mode 2 falls */
				gb_ppu_mode(gb, 0);
			}
		} else if (ly == GB_H) {
			gb_irq(gb, GB_INT_VBLANK);
			gb_ppu_mode(gb, 1);
		}
		gb_run_to(gb, gb->line_clk);
		if (gb_lcd_on(gb)) {
			ly = IO(GB_LY) + 1u;
			if (ly >= LINES) {
				ly = 0;
				gb->win_line = 0;
			}
			IO(GB_LY) = (uint8_t)ly;
			gb_ppu_stat_update(gb);
		}
	}
}
