/*
 * Live-view HUD elements (sdk/docs/hud.md): text in the camera's 32 px UI font or in the style of the
 * stock live-view info items, copied into OSD layer 1 from the plugin's cw_updateDisplay hook, so
 * every shown frame contains it. Linked into every plugin. CPU0 only: the task calls init, add,
 * text, hide and tick; the hook calls fovea_hud_frame and then fw_orig_cw_updateDisplay.
 */
#ifndef _FOVEA_HUD_H
#define _FOVEA_HUD_H

#include <stdbool.h>
#include <fovea.h>

#define FOVEA_HUD_ELEMS_MAX 16u
#define FOVEA_HUD_TEXT_MAX 80		/* characters per element, '\n' included (layout buffer:
					   12 bytes a character on the caller's stack) */
#define FOVEA_HUD_MARGIN 2		/* text inset from the top, and from the side it is aligned to */
#define FOVEA_HUD_LINE_H 36		/* 32 px glyph cell + 2 * margin */
#define FOVEA_HUD_LV_MARGIN 1		/* FOVEA_HUD_LV: text inset from the side it is aligned to */
#define FOVEA_HUD_LV_LINE_H 23		/* FOVEA_HUD_LV: one line, outline included, no margin */
/* '\n' starts a line this much lower; n lines need h = (n - 1) * pitch + LINE_H */
#define FOVEA_HUD_PITCH 32		/* the glyph cell */
#define FOVEA_HUD_LV_PITCH 21		/* outlines of neighbouring lines abut, as in the stock ISO item */
#define FOVEA_HUD_BITMAP_MAX 0x3FFC	/* w * h: fw_malloc refuses more */

#if FOVEA_TARGET_EPL3
#define FOVEA_HUD_CANVAS_W 720
#define FOVEA_HUD_CANVAS_H 480

/* Layer-1 palette indices in live view [camera]. */
#define FOVEA_HUD_CLEAR 0xFF		/* transparent */
#define FOVEA_HUD_BLACK 0x10
#define FOVEA_HUD_TRANSLUCENT 0x11	/* black, alpha 8/15 */
#define FOVEA_HUD_FAINT 0x12		/* black, alpha 4/15 */
/* ink[] for white text: anti-alias greys 0x06, 0x05 and body 0x04 [camera] */
#define FOVEA_HUD_WHITE { 0x06, 0x05, 0x04 }
/* Coloured ink: ramps of body, 2/3 and 1/3 brightness in the live-view L1 palette (stock palette 4,
   matching the camera's L1 copy), like the white one. Yellow is the stock exposure-compensation
   text [camera]. Red 0x39 has no ramp; its darkest shade is the black outline colour. */
#define FOVEA_HUD_GREEN { 0x09, 0x08, 0x07 }
#define FOVEA_HUD_YELLOW { 0x03, 0x02, 0x01 }
#define FOVEA_HUD_RED { 0x10, 0x39, 0x39 }

/* Visible states: bit n = GUI state n of super state 0x02 (SS_REC). */
#define FOVEA_HUD_STATE(n) (1u << (n))
/* Basic, Histogram, Highlight&Shadow */
#define FOVEA_HUD_INFO_SCREENS \
	(FOVEA_HUD_STATE(0x03) | FOVEA_HUD_STATE(0x04) | FOVEA_HUD_STATE(0x05))
#elif FOVEA_TARGET_EM10II
/* The LCD shows the canvas 1:1; the EVF shows its left FOVEA_HUD_EVF_W columns, scaled
   (fovea_hud_output). */
#define FOVEA_HUD_CANVAS_W 720
#define FOVEA_HUD_CANVAS_H 480
#define FOVEA_HUD_EVF_W 640

/* Layer-1 palette indices: the E-PL3's colours at the same indices in the live-view layer-1
   palette [camera dump] and in 19 of the 59 stock GUI palettes (about every third). Only indices
   < FOVEA_HUD_PAL_ENTRIES reach the display (128-entry hardware palette). */
#define FOVEA_HUD_PAL_ENTRIES 0x80
#define FOVEA_HUD_CLEAR 0x00		/* transparent (alpha 0) */
#define FOVEA_HUD_BLACK 0x10
#define FOVEA_HUD_TRANSLUCENT 0x11	/* black, alpha 0x11/0x1F */
#define FOVEA_HUD_FAINT 0x12		/* black, alpha 8/0x1F */
#define FOVEA_HUD_WHITE { 0x06, 0x05, 0x04 }
#define FOVEA_HUD_GREEN { 0x09, 0x08, 0x07 }
#define FOVEA_HUD_YELLOW { 0x03, 0x02, 0x01 }
/* No fixed red: index 0x39 differs between the GUI palettes. Use fovea_hud_color. */

/* Visible INFO screens: bit n = value n of the live-view INFO screen (fovea_hud_info_screen). */
#define FOVEA_HUD_INFO(n) (1u << (n))
#define FOVEA_HUD_INFO_IMAGE 0		/* image only */
#define FOVEA_HUD_INFO_BASIC 1
#define FOVEA_HUD_INFO_CUSTOM1 0x11	/* histogram by default */
#define FOVEA_HUD_INFO_CUSTOM2 0x12	/* level gauge by default */
#define FOVEA_HUD_INFO_SCREENS \
	(FOVEA_HUD_INFO(FOVEA_HUD_INFO_BASIC) | FOVEA_HUD_INFO(FOVEA_HUD_INFO_CUSTOM1))

enum fovea_hud_output {
	FOVEA_HUD_OUT_NONE,		/* display 0 closed or on another device */
	FOVEA_HUD_OUT_LCD,		/* canvas 720 x 480 visible */
	FOVEA_HUD_OUT_EVF,		/* canvas 640 x 480 visible */
};

/* Output device of display 0 (enum fovea_hud_output). */
int fovea_hud_output(void);
/* The live-view INFO screen (FOVEA_HUD_INFO_*), or -1 if its property is not registered. */
int fovea_hud_info_screen(void);
/* An s8 property's value (the INFO screen is 0x8321), or -1 if it is not registered. */
int fovea_hud_prop(unsigned int prop);
/* Index < FOVEA_HUD_PAL_ENTRIES of the opaque live layer-1 palette entry nearest to rgb (0xRRGGBB,
   sum of squared differences), or -1 if none is opaque. */
int fovea_hud_color(uint32_t rgb);
#else
#error "hud: no canvas for this target"
#endif

enum fovea_hud_align {
	FOVEA_HUD_LEFT,
	FOVEA_HUD_CENTER,
	FOVEA_HUD_RIGHT,
};

/*
 * FOVEA_HUD_LV looks like the stock live-view info items (sdk/docs/hud.md 3): "0"-"9", "+", "-",
 * ":" and "." are the GUI's own outlined images (their white in ink[]), a space is 11 px, any other
 * character is the UI font glyph scaled to 2/3, made bold and given the stock outline (0x10) and
 * shadow (0x11, 0x12), on the images' baseline.
 */
enum fovea_hud_style {
	FOVEA_HUD_PLAIN,
	FOVEA_HUD_LV,
};

#define FOVEA_HUD_EHANDLE (-1)		/* layer-1 buffer handle is not a DRAM pointer */
#define FOVEA_HUD_EPLANE (-2)		/* unexpected plane or size */
#define FOVEA_HUD_EPDATA (-3)		/* implausible buffer address */
#define FOVEA_HUD_EOVERLAP (-4)	/* the two buffers overlap */
#define FOVEA_HUD_EBPP (-5)		/* layer 1 is not 8 bpp */
#define FOVEA_HUD_ERECT (-6)		/* element rectangle outside the canvas or not word aligned */
#define FOVEA_HUD_EFULL (-7)		/* FOVEA_HUD_ELEMS_MAX elements already added */
#define FOVEA_HUD_ENOMEM (-8)		/* fw_malloc failed */
#define FOVEA_HUD_ENOFONT (-9)		/* no language font loaded yet */
#define FOVEA_HUD_EGLYPH (-10)		/* a glyph or stock image is missing, or the text is too long */
#define FOVEA_HUD_EINIT (-11)		/* fovea_hud_init has not succeeded */

/* An element: a fixed rectangle the text is rendered into. The caller sets the public fields and
   keeps the struct alive; fovea_hud_add fills the rest. */
struct fovea_hud_elem {
	int16_t x, y;		/* canvas, x % 4 == 0 */
	int16_t w, h;		/* w % 4 == 0; h = FOVEA_HUD_LINE_H (FOVEA_HUD_LV_LINE_H) for one line,
				   + FOVEA_HUD_PITCH (FOVEA_HUD_LV_PITCH) per further line */
	uint8_t bg;		/* FOVEA_HUD_CLEAR (only glyph pixels show) or a box colour */
	uint8_t align;		/* enum fovea_hud_align: where the text sits in the box */
	uint8_t style;		/* enum fovea_hud_style */
	uint8_t ink[3];		/* glyph codes 1..3 (two anti-alias shades, body), FOVEA_HUD_WHITE */
	bool lazy;		/* bitmaps only while drawn: taken by fovea_hud_text/draw, given back
				   after fovea_hud_hide (large elements shown now and then) */
	/* private */
	uint32_t *bmp[2];	/* w * h bytes each, rendered text */
	volatile uint32_t pub;	/* bits 2.. sequence, bit 1 shown, bit 0 bmp index */
	volatile uint32_t written[2];	/* pub last copied into each layer-1 buffer */
	volatile uint8_t stale;	/* the hook copied while pub changed */
	uint8_t clears;		/* hide: clears left for fovea_hud_tick */
};

/* What fovea_hud_init read for one layer-1 buffer (for the plugin's log). */
struct fovea_hud_buf {
	uint32_t handle;	/* struct osd_vram * */
	uint32_t plane;
	uint16_t width, height;
	uint32_t pdata;
};

struct fovea_hud_stats {
	uint32_t updates;	/* hook calls */
	uint32_t shows;		/* of those, show_front == 0 */
	uint32_t drawn;		/* element copies into the shown buffer */
	uint32_t hidden;	/* element copies skipped: state not visible or layer 1 masked */
	uint32_t erased;	/* the GUI had painted over an element copied earlier into that buffer */
	uint32_t overrides;	/* the one-layer override chose the shown buffer */
	uint32_t stale;		/* repaints by fovea_hud_tick after a race with the hook */
	uint32_t cpu1;		/* hook calls on CPU1 (skipped) */
	uint32_t nofont;	/* renders refused: no font */
	uint32_t glyph_miss;	/* renders refused: missing glyph or text too long */
};

/* Checks the layer-1 buffers (buf[2] receives what was read) and sets the states in which elements
   are shown (FOVEA_HUD_STATE bits; E-M10 II: FOVEA_HUD_INFO bits). 0 or FOVEA_HUD_E*. */
int fovea_hud_init(uint32_t states, struct fovea_hud_buf buf[2]) FOVEA_CPU0_ONLY("fovea_hud_init");
/* After fovea_hud_init: checks e's rectangle and allocates its bitmaps (e->lazy: at the first
   draw); e is not shown until fovea_hud_text. 0 or FOVEA_HUD_E*. */
int fovea_hud_add(struct fovea_hud_elem *e) FOVEA_CPU0_ONLY("fovea_hud_add");
/* Renders s, publishes it to the hook and paints it into both buffers if visible. 0, or
   FOVEA_HUD_ENOFONT / EGLYPH / ENOMEM (e->lazy) (the element is unchanged). */
int fovea_hud_text(struct fovea_hud_elem *e, const char *s) FOVEA_CPU0_ONLY("fovea_hud_text");
/* Clears e's spare bitmap to e->bg and calls fn(box, e->w, e->h, arg) to draw into it (row-major
   layer-1 indices, FOVEA_HUD_CLEAR transparent); then publishes and paints it as fovea_hud_text.
   fn's nonzero return is returned and leaves e unchanged. */
int fovea_hud_draw(struct fovea_hud_elem *e,
		    int (*fn)(uint8_t *box, int w, int h, void *arg), void *arg)
	FOVEA_CPU0_ONLY("fovea_hud_draw");
/* Decodes stock image id (fmt 0x03, 8 bpp layer-1 indices, as images 1095-1098) from the firmware's
   common resource into px, row-major, 0 = transparent; sets *w, *h. 0, or FOVEA_HUD_EGLYPH if the
   image is missing, not fmt 0x03 or larger than max pixels. */
int fovea_hud_image(uint16_t id, uint8_t *px, int max, int *w, int *h);
/* Unpublishes e and, if visible, clears its rectangle to FOVEA_HUD_CLEAR in both buffers, now
   and at the next two fovea_hud_tick calls; the second frees a lazy element's bitmaps. */
void fovea_hud_hide(struct fovea_hud_elem *e) FOVEA_CPU0_ONLY("fovea_hud_hide");
/* Call every ~100 ms from the task: repaints after a race with the hook, repeats hide clears. */
void fovea_hud_tick(void) FOVEA_CPU0_ONLY("fovea_hud_tick");
/* Width of s (its widest line) in pixels in style (enum fovea_hud_style) with the current font,
   or FOVEA_HUD_ENOFONT / EGLYPH. */
int fovea_hud_text_width(uint8_t style, const char *s) FOVEA_CPU0_ONLY("fovea_hud_text_width");
/* Font id of the loaded language (15 for English), 0 while the GUI has not loaded one. */
uint32_t fovea_hud_font(void);
/* Layer 1 is not masked and the GUI is in one of the states given to fovea_hud_init. E-M10 II:
   live view with its info display on the LCD or the EVF, on one of the INFO screens given. */
bool fovea_hud_visible(void);
/* From the plugin's cw_updateDisplay hook, before the original: copies the published elements
   into the buffer about to be shown (show_front == 0 only). Counts and skips CPU1 calls. */
void fovea_hud_frame(int show_front);
void fovea_hud_get_stats(struct fovea_hud_stats *st);

#endif
