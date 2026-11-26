/* The gbemu line renderer (sdk/projects/gbemu/gb_ppu.c) and frame scaler (gb_blit.c) in the GDB
   simulator, with ../hooks/sim_start.S. Frames are compared pixel by pixel with a reference
   written here that works one pixel at a time from VRAM, OAM and the registers. plugin_main sets
   sim_exit_code to the failure bit mask (0 = pass):
     1  a program that builds a tile, places it twice and switches the LCD on: the frame, the
        frame after a palette change, and after the program stored into VRAM again
     2  random tiles, maps and 40 sprites: background scrolled by whole tiles and by pixels,
        wrapping, both tile data areas and both maps
     4  the same with the window (left edge, mid screen, WX below 7, bottom rows, off screen)
     8  the same with 8 x 16 sprites, the background off, sprites off, more than ten on a line
     16 LCD off draws white; a frame run without `render` leaves the frame as it was
     32 the scaler: a frame at 2.5 x 3 through the colour table, nothing outside the area
     64 the scaler's skipping of unchanged rows
     128 the renderer's own skipping: a row is drawn again after a changed byte of VRAM or OAM
        (bus write or DMA), a changed register, a frame that was not drawn, LCD off and on, and
        not otherwise; the frame always equals the reference */
#include "t_gb.h"
#include "../../../sdk/projects/gbemu/gb_blit.h"

static uint32_t t_seed = 2463534242u;

static uint32_t t_rand(void)
{
	t_seed ^= t_seed << 13;
	t_seed ^= t_seed >> 17;
	t_seed ^= t_seed << 5;
	return t_seed;
}

/* --- the reference --- */

static unsigned int t_reg(unsigned int reg)
{
	return gb.hi[GB_IO(reg)];
}

static unsigned int t_tile_color(unsigned int map, unsigned int px, unsigned int py)
{
	unsigned int t = gb.vram[map - 0x8000 + py / 8 * 32 + px / 8], addr, lo, hi, bit;

	if (t_reg(GB_LCDC) & 0x10)
		addr = 0x8000 + t * 16;
	else
		addr = t < 128 ? 0x9000 + t * 16 : 0x8800 + (t - 128) * 16;
	addr += py % 8 * 2;
	lo = gb.vram[addr - 0x8000];
	hi = gb.vram[addr - 0x8000 + 1];
	bit = 7 - px % 8;
	return ((lo >> bit) & 1) + 2 * ((hi >> bit) & 1);
}

static unsigned int t_ref_pixel(unsigned int x, unsigned int y)
{
	unsigned int lcdc = t_reg(GB_LCDC), color = 0, shade, height = lcdc & 4 ? 16 : 8, seen = 0;
	unsigned int best_x = 999, best_color = 0, best_attr = 0;

	if (lcdc & 1) {
		if ((lcdc & 0x20) && y >= t_reg(GB_WY) && x + 7 >= t_reg(GB_WX))
			color = t_tile_color(lcdc & 0x40 ? 0x9C00 : 0x9800, x + 7 - t_reg(GB_WX),
					     y - t_reg(GB_WY));
		else
			color = t_tile_color(lcdc & 0x08 ? 0x9C00 : 0x9800, (x + t_reg(GB_SCX)) % 256,
					     (y + t_reg(GB_SCY)) % 256);
	}
	/* a background that is off is white, whatever BGP says */
	shade = lcdc & 1 ? (t_reg(GB_BGP) >> (2 * color)) & 3 : 0;
	if (!(lcdc & 2))
		return shade;
	for (unsigned int i = 0; i < 40 && seen < 10; i++) {
		const uint8_t *o = gb.hi + 4 * i;
		unsigned int sy = o[0], sx = o[1], attr = o[3], line, col, tile = o[2], lo, hi, c;

		if (y + 16 < sy || y + 16 >= sy + height)
			continue;
		seen++;
		if (x + 8 < sx || x + 8 >= sx + 8)
			continue;
		line = y + 16 - sy;
		col = x + 8 - sx;
		if (attr & 0x40)
			line = height - 1 - line;
		if (attr & 0x20)
			col = 7 - col;
		if (height == 16)
			tile &= 0xFE;
		lo = gb.vram[tile * 16 + line * 2];
		hi = gb.vram[tile * 16 + line * 2 + 1];
		c = ((lo >> (7 - col)) & 1) + 2 * ((hi >> (7 - col)) & 1);
		if (c && sx < best_x) {
			best_x = sx;
			best_color = c;
			best_attr = attr;
		}
	}
	if (best_color && (!(best_attr & 0x80) || !color))
		shade = (t_reg(best_attr & 0x10 ? GB_OBP1 : GB_OBP0) >> (2 * best_color)) & 3;
	return shade;
}

static bool t_frame_is_ref(void)
{
	for (unsigned int y = 0; y < GB_H; y++) {
		const uint8_t *row = gb_row(&gb, y);

		for (unsigned int x = 0; x < GB_W; x++)
			if (row[x] != t_ref_pixel(x, y))
				return false;
	}
	return true;
}

/* --- 1: a program draws --- */

static const uint8_t t_draw[] = {
	/* 0100 */ 0xF3,		/* DI */
	/* 0101 */ 0xAF,		/* XOR A */
	/* 0102 */ 0xE0, 0x40,		/* LDH (LCDC),A	LCD off */
	/* 0104 */ 0x21, 0x10, 0x80,	/* LD HL,8010	tile 1 */
	/* 0107 */ 0x06, 0x08,		/* LD B,8 */
	/* 0109 */ 0x3E, 0xF0,		/* LD A,F0	plane 0 */
	/* 010B */ 0x22,		/* LD (HL+),A */
	/* 010C */ 0x3E, 0xCC,		/* LD A,CC	plane 1: colours 3 3 1 1 2 2 0 0 */
	/* 010E */ 0x22,		/* LD (HL+),A */
	/* 010F */ 0x05,		/* DEC B */
	/* 0110 */ 0x20, 0xF7,		/* JR NZ,0109 */
	/* 0112 */ 0x3E, 0x01,		/* LD A,1 */
	/* 0114 */ 0xEA, 0x00, 0x98,	/* LD (9800),A	tile 1 at map 0,0 */
	/* 0117 */ 0xEA, 0x21, 0x98,	/* LD (9821),A	and at 1,1 */
	/* 011A */ 0x3E, 0xE4,		/* LD A,E4 */
	/* 011C */ 0xE0, 0x47,		/* LDH (BGP),A	shade = colour */
	/* 011E */ 0x3E, 0x91,		/* LD A,91 */
	/* 0120 */ 0xE0, 0x40,		/* LDH (LCDC),A	LCD and background on */
	/* 0122 */ 0x76,		/* HALT */
};

/* later, run by the test one after the other: two more places, the second through a 0xCB
   store */
static const uint8_t t_draw_more[] = {
	/* 0150 */ 0x3E, 0x01,		/* LD A,1 */
	/* 0152 */ 0xEA, 0x42, 0x98,	/* LD (9842),A	tile 1 at map 2,2 */
	/* 0155 */ 0x76,		/* HALT */
	/* 0156 */ 0x21, 0x43, 0x98,	/* LD HL,9843 */
	/* 0159 */ 0xCB, 0xC6,		/* SET 0,(HL)	and at 3,2 */
	/* 015B */ 0x76,		/* HALT */
};

/* The frame shows the tile at map cells 0,0 and 1,1, at the first `more` of 2,2 and 3,2, and
   shade `rest` elsewhere. */
static bool t_draw_is(const uint8_t tile[8], unsigned int rest, unsigned int more)
{
	for (unsigned int y = 0; y < GB_H; y++) {
		const uint8_t *row = gb_row(&gb, y);

		for (unsigned int x = 0; x < GB_W; x++) {
			unsigned int cx = x / 8, cy = y / 8;
			bool in = (cx == 0 && cy == 0) || (cx == 1 && cy == 1) ||
				  (cy == 2 && cx >= 2 && cx < 2 + more);

			if (row[x] != (in ? tile[x % 8] : rest))
				return false;
		}
	}
	return true;
}

static bool t_draw_test(void)
{
	static const uint8_t plain[8] = { 3, 3, 1, 1, 2, 2, 0, 0 };
	static const uint8_t swapped[8] = { 0, 0, 2, 2, 1, 1, 3, 3 };

	t_put(0x150, t_draw_more, sizeof(t_draw_more));
	if (T_BOOT(t_draw))
		return false;
	gb_run_frame(&gb, true);
	gb_run_frame(&gb, true);
	if (!gb.halted || !t_draw_is(plain, 0, 0))
		return false;
	gb_write(&gb, 0xFF47, 0x1B); /* colours 0..3 -> shades 3..0 */
	gb_run_frame(&gb, true);
	if (!t_draw_is(swapped, 3, 0))
		return false;
	/* stores of the program into VRAM while the picture stands */
	for (unsigned int k = 0; k < 2; k++) {
		gb.pc = k ? 0x156 : 0x150;
		gb.halted = 0;
		gb_run_frame(&gb, true);
		if (!gb.halted || gb.lines_drawn != GB_H || !t_draw_is(swapped, 3, k + 1))
			return false;
	}
	return true;
}

/* --- 2, 4, 8: random scenes --- */

static const uint8_t t_halt[] = { 0xF3, 0x76 };

struct t_scene {
	uint8_t lcdc, scx, scy, wx, wy;
};

static void t_scene_fill(bool crowded)
{
	for (unsigned int i = 0; i < sizeof(gb.vram); i++)
		gb.vram[i] = (uint8_t)(t_rand() >> 8);
	/* some blank tiles and rows, as real tile sets have */
	for (unsigned int i = 0; i < 0x1800; i += 16)
		if (t_rand() % 4 == 0)
			for (unsigned int k = 0; k < 16; k++)
				gb.vram[i + k] = 0;
	for (unsigned int i = 0; i < 40; i++) {
		uint8_t *o = gb.hi + 4 * i;

		o[0] = (uint8_t)(crowded ? 60 + t_rand() % 12 : t_rand() % 176);
		o[1] = (uint8_t)(t_rand() % 176);
		o[2] = (uint8_t)t_rand();
		o[3] = (uint8_t)(t_rand() & 0xF0);
	}
	/* equal x: the first in OAM wins */
	gb.hi[4 * 7 + 0] = gb.hi[4 * 3 + 0];
	gb.hi[4 * 7 + 1] = gb.hi[4 * 3 + 1];
	gb_video_changed(&gb); /* not written through the bus */
	gb_write(&gb, 0xFF47, 0x93);
	gb_write(&gb, 0xFF48, 0x1E);
	gb_write(&gb, 0xFF49, 0xE1);
}

static bool t_scenes(const struct t_scene *s, unsigned int n, bool crowded)
{
	if (T_BOOT(t_halt))
		return false;
	for (unsigned int i = 0; i < n; i++) {
		gb_write(&gb, 0xFF40, 0x00);
		t_scene_fill(crowded);
		gb_write(&gb, 0xFF43, s[i].scx);
		gb_write(&gb, 0xFF42, s[i].scy);
		gb_write(&gb, 0xFF4B, s[i].wx);
		gb_write(&gb, 0xFF4A, s[i].wy);
		gb_write(&gb, 0xFF40, s[i].lcdc);
		gb_run_frame(&gb, true);
		if (!t_frame_is_ref())
			return false;
	}
	return true;
}

static const struct t_scene t_bg[] = {
	{ 0x93, 0, 0, 0, 0 },	      /* map 9800, tiles 8000 */
	{ 0x83, 8, 16, 0, 0 },	      /* tiles 8800/9000 */
	{ 0x9B, 3, 77, 0, 0 },	      /* map 9C00, pixel scroll */
	{ 0x8B, 250, 250, 0, 0 },     /* wraps both ways */
	{ 0x93, 133, 201, 0, 0 },
	{ 0x83, 7, 1, 0, 0 },
};
static const struct t_scene t_win[] = {
	{ 0xB3, 5, 9, 7, 0 },	      /* whole screen */
	{ 0xF3, 21, 40, 7, 96 },      /* a bar at the bottom, map 9C00 */
	{ 0xB3, 2, 3, 50, 10 },	      /* from mid screen */
	{ 0xE3, 6, 0, 3, 20 },	      /* WX below 7: the window's first columns are cut */
	{ 0xBB, 100, 100, 166, 0 },   /* one column */
	{ 0xB3, 1, 1, 167, 0 },	      /* off screen */
	{ 0xB3, 1, 1, 91, 143 },      /* the last row only */
	{ 0xB3, 1, 1, 91, 144 },      /* never */
	{ 0xA3, 4, 4, 0, 5 },
};
static const struct t_scene t_obj[] = {
	{ 0x97, 3, 5, 0, 0 },	      /* 8 x 16 sprites */
	{ 0x87, 0, 0, 0, 0 },
	{ 0xB7, 9, 9, 80, 70 },	      /* with the window */
	{ 0x92, 0, 0, 0, 0 },	      /* background off: sprites over white */
	{ 0x91, 12, 34, 0, 0 },	      /* sprites off */
	{ 0xB2, 0, 0, 7, 0 },	      /* background off switches the window off too */
};

/* --- 16: LCD off and frame skip --- */

static bool t_off_test(void)
{
	uint32_t sum = 0, sum2 = 0;

	if (T_BOOT(t_halt))
		return false;
	gb_write(&gb, 0xFF40, 0x00);
	t_scene_fill(false);
	gb_write(&gb, 0xFF40, 0x93);
	gb_run_frame(&gb, true);
	for (unsigned int y = 0; y < GB_H; y++)
		for (unsigned int x = 0; x < GB_W; x++)
			sum = sum * 31 + gb_row(&gb, y)[x];
	gb_write(&gb, 0xFF43, 5);
	gb_run_frame(&gb, false);
	for (unsigned int y = 0; y < GB_H; y++)
		for (unsigned int x = 0; x < GB_W; x++)
			sum2 = sum2 * 31 + gb_row(&gb, y)[x];
	if (sum != sum2)
		return false;
	gb_write(&gb, 0xFF40, 0x13);
	gb_run_frame(&gb, true);
	for (unsigned int y = 0; y < GB_H; y++)
		for (unsigned int x = 0; x < GB_W; x++)
			if (gb_row(&gb, y)[x])
				return false;
	return true;
}

/* --- 128: rows are drawn again exactly when they can differ --- */

/* Runs a drawn frame; the rows drawn are `rows` and the frame is the reference's. */
static bool t_drawn(unsigned int rows)
{
	gb_run_frame(&gb, true);
	return gb.lines_drawn == rows && t_frame_is_ref();
}

static bool t_rows_test(void)
{
	if (T_BOOT(t_halt))
		return false;
	gb_write(&gb, 0xFF40, 0x00);
	t_scene_fill(false);
	gb_write(&gb, 0xFF43, 3);
	gb_write(&gb, 0xFF42, 5);
	gb_write(&gb, 0xFF4B, 7);
	gb_write(&gb, 0xFF4A, 120);
	gb_write(&gb, 0xFF40, 0x93);
	if (!t_drawn(GB_H) || !t_drawn(0) || !t_drawn(0))
		return false;
	/* a byte of tile data or of a map through the bus; the same value again changes nothing */
	gb_write(&gb, 0x8123, gb.vram[0x123] ^ 0x5A);
	if (!t_drawn(GB_H))
		return false;
	gb_write(&gb, 0x8123, gb.vram[0x123]);
	gb_write(&gb, 0x9805, gb.vram[0x1805]);
	if (!t_drawn(0))
		return false;
	gb_write(&gb, 0x9805, gb.vram[0x1805] + 1);
	if (!t_drawn(GB_H))
		return false;
	/* a sprite moved; OAM copied by DMA with the same bytes, then with one changed */
	gb_write(&gb, 0xFE00 + 4 * 5 + 1, gb.hi[4 * 5 + 1] ^ 0x08);
	if (!t_drawn(GB_H))
		return false;
	for (unsigned int i = 0; i < 0xA0; i++)
		gb.wram[0x300 + i] = gb.hi[i];
	gb_write(&gb, 0xFF46, 0xC3);
	if (!t_drawn(0))
		return false;
	gb.wram[0x300 + 4 * 2] ^= 0x04;
	gb_write(&gb, 0xFF46, 0xC3);
	if (!t_drawn(GB_H))
		return false;
	/* registers: scroll, a sprite palette, the window switched on (a bar from row 120) */
	gb_write(&gb, 0xFF43, 4);
	if (!t_drawn(GB_H) || !t_drawn(0))
		return false;
	gb_write(&gb, 0xFF48, 0x2D);
	if (!t_drawn(GB_H))
		return false;
	gb_write(&gb, 0xFF40, 0xB3);
	if (!t_drawn(GB_H) || !t_drawn(0))
		return false;
	/* the window moved down, then right; the background palette */
	gb_write(&gb, 0xFF4A, 100);
	if (!t_drawn(GB_H) || !t_drawn(0))
		return false;
	gb_write(&gb, 0xFF4B, 87);
	if (!t_drawn(GB_H))
		return false;
	gb_write(&gb, 0xFF47, 0x6C);
	if (!t_drawn(GB_H) || !t_drawn(0))
		return false;
	/* a frame that is not drawn keeps its change for the next drawn one */
	gb_write(&gb, 0xFF42, 9);
	gb_run_frame(&gb, false);
	if (gb.lines_drawn || !t_drawn(GB_H) || !t_drawn(0))
		return false;
	/* LCD off: blanked once; on again: drawn */
	gb_write(&gb, 0xFF40, 0x33);
	gb_run_frame(&gb, true);
	if (gb.lines_drawn != GB_H)
		return false;
	gb_run_frame(&gb, true);
	if (gb.lines_drawn)
		return false;
	gb_write(&gb, 0xFF40, 0xB3);
	if (!t_drawn(GB_H) || !t_drawn(0))
		return false;
	/* the test switch draws every row */
	gb.redraw_all = 1;
	if (!t_drawn(GB_H))
		return false;
	gb.redraw_all = 0;
	return t_drawn(0);
}

/* --- 32, 64: the scaler --- */

#define T_PITCH 448u
#define T_GUARD 2u /* rows above and below */
#define T_FILL 0xEEu

static uint32_t t_surface[(GB_BLIT_H + 2 * T_GUARD) * T_PITCH / 4];
static struct gb_blit t_blit;

static unsigned int t_blit_check(void)
{
	static const uint8_t color[4] = { 0x04, 0x05, 0x06, 0x10 };
	const uint8_t *s = (const uint8_t *)t_surface;
	uint32_t *dst = t_surface + T_GUARD * T_PITCH / 4;
	unsigned int fail = 0;

	if (T_BOOT(t_halt))
		return 32;
	gb_write(&gb, 0xFF40, 0x00);
	t_scene_fill(false);
	/* sprite 0: off screen for now, opaque, in front, in a palette with a shade of its own */
	gb.hi[0] = 0;
	gb.hi[1] = 40;
	gb.hi[3] = 0;
	for (unsigned int k = 0; k < 16; k++)
		gb.vram[16 * gb.hi[2] + k] = 0xFF;
	gb_video_changed(&gb);
	gb_write(&gb, 0xFF47, 0x50); /* background: shades 0 and 1 only */
	gb_write(&gb, 0xFF48, 0xC0); /* sprite colour 3: shade 3 */
	gb_write(&gb, 0xFF49, 0x00);
	gb_write(&gb, 0xFF43, 3);
	gb_write(&gb, 0xFF40, 0x93);
	gb_run_frame(&gb, true);
	for (unsigned int i = 0; i < sizeof(t_surface); i++)
		((uint8_t *)t_surface)[i] = T_FILL;
	gb_blit_init(&t_blit, color);
	if (gb_blit_frame(&t_blit, &gb, dst, T_PITCH, false) != GB_H)
		fail |= 32;
	for (unsigned int y = 0; y < GB_BLIT_H + 2 * T_GUARD; y++)
		for (unsigned int x = 0; x < T_PITCH; x++) {
			unsigned int want = T_FILL;

			if (y >= T_GUARD && y < GB_BLIT_H + T_GUARD && x < GB_BLIT_W)
				want = color[gb_row(&gb, (y - T_GUARD) / 3)[x * 2 / 5]];
			if (s[y * T_PITCH + x] != want)
				fail |= 32;
		}
	/* nothing changed: nothing drawn (the surface is scribbled on to see it) */
	t_surface[T_GUARD * T_PITCH / 4] ^= 0xFFFFFFFFu;
	if (gb_blit_frame(&t_blit, &gb, dst, T_PITCH, false) != 0 ||
	    s[T_GUARD * T_PITCH] == color[gb_row(&gb, 0)[0]])
		fail |= 64;
	/* sprite 0 moves into rows 50..57: only rows among those are redrawn, and the surface is
	   the new frame */
	gb_write(&gb, 0xFE00, 66);
	gb_run_frame(&gb, true);
	{
		unsigned int rows = gb_blit_frame(&t_blit, &gb, dst, T_PITCH, false);

		if (rows < 1 || rows > 8)
			fail |= 64;
	}
	for (unsigned int y = 0; y < GB_BLIT_H; y++)
		for (unsigned int x = 0; x < GB_BLIT_W; x++)
			if (y / 3 != 0 && s[(y + T_GUARD) * T_PITCH + x] != color[gb_row(&gb, y / 3)[x * 2 / 5]])
				fail |= 64;
	if (gb_blit_frame(&t_blit, &gb, dst, T_PITCH, true) != GB_H ||
	    s[T_GUARD * T_PITCH] != color[gb_row(&gb, 0)[0]])
		fail |= 64;
	return fail;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	unsigned int fail = 0;

	(void)load_base;
	(void)image_size;
	if (!t_draw_test())
		fail |= 1;
	if (!t_scenes(t_bg, sizeof(t_bg) / sizeof(t_bg[0]), false))
		fail |= 2;
	if (!t_scenes(t_win, sizeof(t_win) / sizeof(t_win[0]), false))
		fail |= 4;
	if (!t_scenes(t_obj, sizeof(t_obj) / sizeof(t_obj[0]), false) ||
	    !t_scenes(t_obj, 3, true))
		fail |= 8;
	if (!t_off_test())
		fail |= 16;
	if (!t_rows_test())
		fail |= 128;
	fail |= t_blit_check();
	sim_exit_code = fail;
}
