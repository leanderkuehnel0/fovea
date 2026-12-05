/*
 * HUD library, E-M10 II part (sdk/docs/hud.md 6): each element is a stock image widget (type 0x8003)
 * on the still live-view info panel (panel id 10, class vtable 0x60C9801C), so the GUI draws, clips
 * and repaints it with its own items and deletes it with the panel (movie, menu, playback). Three
 * slots, replaced all or nothing by fovea_hud_init and then resident:
 * - panel OnCreate: the stock builder, then one widget per element, made by the stock factory from
 *   a copy of the ISO item's record (parent = panel, so the panel's OnDestroy deletes it), appended
 *   to the panel's child list and attached, showing the image the element should show.
 *   An info panel on screen that has elements without a widget (built before fovea_hud_init, as at
 *   most power-ons, or elements added since its create) gets them at the next HUD_EVENT, once each.
 * - panel destroy: drops the widget pointers when the panel is ours (the next panel is created
 *   before the old one is destroyed). Never frees a widget.
 * - GUI app OnMessage: HUD_EVENT, posted by fovea_hud_tick, sets the widgets' image handles.
 * Each element has three image records: two for its content (the task encodes into the one the GUI
 * side neither holds as newest nor shows, and hands it over with `ready`) and an empty one (all
 * transparent), shown while the element is hidden or fovea_hud_visible is false. Widget calls run
 * in the GUI task only; the task encodes, flushes and posts. Also here: visibility, the output
 * device, the INFO screen, the GUI panel and colours from the live layer-1 palette.
 */
#include <body.h>
#include "hud_int.h"

#define HUD_LAYER1_HIDDEN 0x10u		/* gpi_hide_mask bit of layer 1 */
#define HUD_DISP_REQ_INFO 0xF001u	/* EVT_REQ_REC_DISP_INFO: the live-view info display */
#define HUD_DEV_LCD 1u			/* disp_device: rear LCD */
#define HUD_DEV_EVF 6u			/* built-in EVF */
#define HUD_PROP_INFO 0x8321u		/* s8 property: the live-view INFO screen */
#define HUD_PAL_ALPHA 3			/* osd_palette entry {R, G, B, alpha >> 3} */
#define HUD_PAL_OPAQUE 0x1Fu
#define HUD_APP_PANEL 0x19Cu		/* gui_app: the panel object on screen */
#define HUD_APP_RECTS 0x4Cu		/* gui_app: s16 rects per record */
#define HUD_APP_RECT 0x4Eu		/* gui_app: s16 rect used */
#define HUD_EVENT 0x7E47u		/* private GUI event code: no operand in the firmware uses it */
#define HUD_WIDGET_ID 0xF0u		/* + element index; >= 0x96: the panel's id lookup never returns it */
#define HUD_TYPE_IMAGE 0x8003u
#define HUD_ISO_ID 0x91u
#define HUD_LIST_IMAGE 1147u		/* stock "P" icon of the image list: shown until a handle is set */
#define HUD_IMG_TYPE 0x0Eu		/* stock image record type, 8 bpp */
#define HUD_REC_SIZE 0x58
#define HUD_RECTS 2			/* rects per record, as the stock records */
#define HUD_R_ID 0x02			/* record fields */
#define HUD_R_RECTS 0x04
#define HUD_R_MODE 0x34
#define HUD_R_COUNT 0x35
#define HUD_R_LIST 0x38
#define HUD_R_EXTRA 0x3C
#define HUD_W_POOL 0x1Cu		/* widget or panel: u8 pool, u8 sub */
#define HUD_VT_ATTACH 0x94u
#define HUD_EMPTY 2u			/* record index of the empty image */
#define HUD_NONE 0xFFu			/* no record */
#define HUD_STUCK_TICKS 5u		/* ticks without the posted event before it is posted again */
/* GUI heap descriptors {u8 pool, u8 sub, .., +4 base, +8 size, +0xC free tree}: pool 6 has two
   subs, one per panel slot; free blocks {.., +4 size, .., +0xC left, +0x10 right} */
#define HUD_HEAP_POOL6 (FW_GUI_HEAP_DESC + 0x50u)
#define HUD_HEAP_NODES 4096u
#define HUD_HEAP_DEPTH 48
/* The elements' bitmaps and image buffers: main's six take 63784 bytes (an element w x h takes
   about 5 w h bytes: two bitmaps and three encoded images). fw_malloc would give each buffer over
   0x800 bytes a block of the firmware's large class, which the firmware shares. */
#define HUD_POOL_WORDS (0x10000u / 4)

/* the stock image record */
struct hud_img {
	uint16_t type, w, h, bpp;
	uint32_t zero, size, bitmap, key;
};

/* One element's widget. Written by the task: rec..pub, ready (to a record); by the GUI task: cur,
   ready (to HUD_NONE), shown, obj. */
struct hud_widget {
	uint32_t rec[HUD_REC_SIZE / 4];
	uint16_t rects[HUD_RECTS][4];
	uint16_t list[8];
	uint16_t extra[1];
	struct hud_img img[3];		/* content 0 and 1, HUD_EMPTY */
	uint32_t handle[3];		/* -> img[i], what gui_image_set_handle takes */
	uint32_t *bits[3];		/* their bitmaps */
	uint32_t pub;			/* e->pub last encoded */
	volatile uint8_t ready;		/* content record encoded for the GUI task to take, HUD_NONE */
	volatile uint8_t cur;		/* content record with the newest content taken */
	volatile uint8_t shown;		/* record the widget shows, HUD_EMPTY without a widget */
	void *volatile obj;		/* the widget, NULL while the panel has none */
};

static struct {
	struct hud_widget w[FOVEA_HUD_ELEMS_MAX];
	void *volatile panel;		/* the panel holding the widgets */
	void *volatile made_in;		/* the panel widgets were last made in (create or top-up) */
	volatile unsigned int made_n;	/* elements 0..made_n - 1 had their widget made there */
	volatile bool posted;		/* HUD_EVENT posted, not yet received */
	unsigned int waits;		/* ticks since the post */
	uint32_t heap_stack[HUD_HEAP_DEPTH];	/* GUI task */
	unsigned int pool_used;		/* words of fovea_hud_pool given out */
	volatile struct fovea_hud_stats st;
} hn;

/* Weak, so that a simulator test can link a larger pool (both symbols). */
uint32_t fovea_hud_pool[HUD_POOL_WORDS] __attribute__((weak));
uint32_t fovea_hud_pool_words __attribute__((weak)) = HUD_POOL_WORDS;	/* not const: GCC folds a weak const */

int fovea_hud_output(void)
{
	uint32_t dev = fovea_rd32(FW_DISP_DEVICE);

	if (dev == HUD_DEV_LCD)
		return FOVEA_HUD_OUT_LCD;
	if (dev == HUD_DEV_EVF)
		return FOVEA_HUD_OUT_EVF;
	return FOVEA_HUD_OUT_NONE;
}

int fovea_hud_prop(unsigned int prop)
{
	uint32_t obj = fbody_prop_obj(prop);

	if (!fovea_dram_ptr(obj, 1))
		return -1;
	return (int8_t)fovea_rd8(obj);
}

int fovea_hud_info_screen(void)
{
	return fovea_hud_prop(HUD_PROP_INFO);
}

void fovea_hud_panel(struct fovea_hud_panel *p)
{
	uint32_t at = fovea_rd32(FW_GUI_APP) + HUD_APP_PANEL;

	p->id = (int16_t)fovea_rd16(FW_GUI_CUR_PANEL);
	p->lv_id = (int32_t)fovea_rd32(FW_GUI_LV_PANEL);
	p->obj = fovea_dram_ptr(at, 4) ? fovea_rd32(at) : 0;
	p->vtable = fovea_dram_ptr(p->obj, 4) ? fovea_rd32(p->obj) : 0;
}

bool fovea_hud_visible(void)
{
	if (fovea_rd16(FW_GPI_HIDE_MASK) & HUD_LAYER1_HIDDEN)
		return false;
	if (!fovea_gui_live_view() || fovea_rd32(FW_GUI_DISP_REQ) != HUD_DISP_REQ_INFO)
		return false;
	if (fovea_hud_output() == FOVEA_HUD_OUT_NONE)
		return false;
	int info = fovea_hud_info_screen();

	return info >= 0 && info < 32 && (hud.states & FOVEA_HUD_INFO(info));
}

int fovea_hud_color(uint32_t rgb)
{
	const volatile uint8_t *pal = (const volatile uint8_t *)FW_OSD_PALETTE;
	uint32_t best = 0xFFFFFFFFu;
	int pick = -1;

	for (int i = 0; i < FOVEA_HUD_PAL_ENTRIES; i++) {
		const volatile uint8_t *e = pal + 4 * i;

		if (e[HUD_PAL_ALPHA] < HUD_PAL_OPAQUE)
			continue;
		int dr = e[0] - (int)(rgb >> 16 & 0xFF);
		int dg = e[1] - (int)(rgb >> 8 & 0xFF);
		int db = e[2] - (int)(rgb & 0xFF);
		uint32_t d = (uint32_t)(dr * dr + dg * dg + db * db);

		if (d < best) {
			best = d;
			pick = i;
		}
	}
	return pick;
}

/* --- GUI task --- */

static bool hud_on_cpu1(void)
{
	if (FOVEA_CORE_ID() == 0)
		return false;
	hn.st.cpu1++;
	return true;
}

/* Free bytes of a GUI heap descriptor, the sizes in its free tree (alloc and free take no lock). */
static uint32_t hud_heap_free(uint32_t desc)
{
	uint32_t base = fovea_rd32(desc + 4), end = base + fovea_rd32(desc + 8);
	uint32_t free = 0, blocks = 0;
	int sp = 0;

	if (fovea_rd32(desc + 0xC))
		hn.heap_stack[sp++] = fovea_rd32(desc + 0xC);
	while (sp) {
		uint32_t b = hn.heap_stack[--sp];

		if (b < base || b >= end || b & 3u || ++blocks > HUD_HEAP_NODES)
			continue;
		free += fovea_rd32(b + 4);
		for (uint32_t off = 0xC; off <= 0x10; off += 4) {
			uint32_t next = fovea_rd32(b + off);

			if (next && sp < HUD_HEAP_DEPTH)
				hn.heap_stack[sp++] = next;
		}
	}
	return free;
}

/* Takes element i's newly encoded content and returns the record it should show. */
static uint8_t hud_want(unsigned int i, bool visible)
{
	struct hud_widget *w = &hn.w[i];
	uint8_t r = w->ready;

	if (r != HUD_NONE) {
		w->cur = r;
		__asm__ volatile("" ::: "memory");	/* the task sees cur before ready */
		w->ready = HUD_NONE;
	}
	return visible && (hud.elem[i]->pub & HUD_PUB_SHOWN) ? w->cur : HUD_EMPTY;
}

static void hud_make_widget(void *app, void *panel, unsigned int i, bool visible)
{
	struct hud_widget *w = &hn.w[i];
	void *obj = fw_gui_widget_create(app, HUD_TYPE_IMAGE, (uint32_t)panel, w->rec);

	/* a widget not in the child list is never deleted: one 300-byte block lost */
	if (!obj || !fw_gui_container_append(panel, obj)) {
		hn.st.failed++;
		return;
	}
	fw_call_gui_attach(fovea_rd32(fovea_rd32((uint32_t)obj) + HUD_VT_ATTACH), obj, panel);
	uint8_t want = hud_want(i, visible);

	fw_gui_image_set_handle(obj, &w->handle[want], 0);
	w->shown = want;
	w->obj = obj;
	hn.st.made++;
}

/* GUI task: panel holds the widgets; elements from..count - 1 get theirs (one attempt per element
   and panel, failures counted), showing what they should. */
static void hud_fill(void *panel, unsigned int from, bool visible)
{
	uint32_t app = fovea_rd32(FW_GUI_APP);
	int rects = (int16_t)fovea_rd16(app + HUD_APP_RECTS);
	int rect = (int16_t)fovea_rd16(app + HUD_APP_RECT);
	unsigned int n = hud.count;

	hn.panel = panel;
	hn.made_in = panel;
	hn.made_n = n;
	for (unsigned int i = from; i < n; i++) {
		hn.w[i].obj = NULL;
		hn.w[i].shown = HUD_EMPTY;
	}
	/* the records hold HUD_RECTS rects */
	if (rects > HUD_RECTS || rect < 0 || rect >= HUD_RECTS) {
		hn.st.failed += n - from;
		return;
	}
	for (unsigned int i = from; i < n; i++)
		hud_make_widget((void *)app, panel, i, visible);
	hn.st.heap_free = hud_heap_free(HUD_HEAP_POOL6 +
					0x10u * (fovea_rd16((uint32_t)panel + HUD_W_POOL) >> 8 & 1u));
}

static int hud_panel_create(void *panel)
{
	int r = fw_orig_info_panel_create(panel);

	if (hud_on_cpu1() || !r)
		return r;
	hn.st.creates++;
	hud_fill(panel, 0, fovea_hud_visible());
	return r;
}
FOVEA_CALLBACK(gui_panel_create, hud_panel_create);

static void hud_panel_destroy(void *panel)
{
	/* also on CPU1: the panel objects reuse two addresses, a kept pointer could match again */
	hud_on_cpu1();
	if (panel == hn.made_in)
		hn.made_in = NULL;
	if (panel == hn.panel) {
		hn.st.destroys++;
		for (unsigned int i = 0; i < FOVEA_HUD_ELEMS_MAX; i++) {
			hn.w[i].obj = NULL;
			hn.w[i].shown = HUD_EMPTY;
		}
		hn.panel = NULL;
	}
	fw_orig_info_panel_destroy(panel);
}
FOVEA_CALLBACK(gui_obj_method, hud_panel_destroy);

/* The info panel on screen, NULL while another panel (or none) is. The panel in the app's +0x19C is
   alive: the loader swaps a new panel in before it destroys the old one. Any task. */
static void *hud_info_on_screen(void)
{
	uint32_t panel = fovea_rd32(fovea_rd32(FW_GUI_APP) + HUD_APP_PANEL);

	return fovea_dram_ptr(panel, 4) && fovea_rd32(panel) == FW_GUI_INFO_PANEL_VT ?
	       (void *)panel : NULL;
}

/* The info panel on screen has elements whose widget was never made there, and it holds the
   widgets or none does. Any task. */
static bool hud_top_up_wanted(void *screen)
{
	unsigned int done = screen && hn.made_in == screen ? hn.made_n : 0;

	return screen && (!hn.panel || hn.panel == screen) && done < hud.count;
}

/* GUI task: the widgets the info panel on screen lacks, as a create would make them (one attempt
   per element and panel, failures counted). At power-on the GUI usually builds the panel before
   fovea_hud_init replaces its OnCreate, so without this the HUD waited for the next panel (menu,
   playback). */
static void hud_top_up(bool visible)
{
	void *panel = hud_info_on_screen();

	if (!hud_top_up_wanted(panel))
		return;
	hn.st.top_ups++;
	hud_fill(panel, hn.made_in == panel ? hn.made_n : 0, visible);
}

/* The panel holding the widgets is the one on screen: only then are they touched (a widget freed
   by another path must not be). */
static bool hud_live(void)
{
	void *screen = (void *)fovea_rd32(fovea_rd32(FW_GUI_APP) + HUD_APP_PANEL);

	return hn.panel && hn.panel == screen;
}

static int hud_app_message(void *app, unsigned int code, unsigned int p1, void *p2)
{
	if ((code & 0xFFFFu) != HUD_EVENT || hud_on_cpu1())
		return fw_orig_gui_app_message(app, code, p1, p2);
	bool visible = fovea_hud_visible();

	hud_top_up(visible);
	bool live = hud_live();

	hn.posted = false;
	hn.st.messages++;
	/* hud_want takes new records also without a widget on screen, so the task can encode the next
	   ones; the next create shows the newest */
	for (unsigned int i = 0; i < hud.count; i++) {
		struct hud_widget *w = &hn.w[i];
		uint8_t want = hud_want(i, visible);

		if (!live || !w->obj || w->shown == want)
			continue;
		fw_gui_image_set_handle(w->obj, &w->handle[want], 0);
		w->shown = want;
		hn.st.swaps++;
	}
	return 0;
}
FOVEA_CALLBACK(gui_on_message, hud_app_message);

/* --- task --- */

/* Encodes e's bitmap of pub p into the content record element i's GUI side neither holds as its
   newest nor shows; false while there is none (the last one not yet taken). */
static bool hud_encode(unsigned int i, const struct fovea_hud_elem *e, uint32_t p)
{
	struct hud_widget *w = &hn.w[i];

	if (w->ready != HUD_NONE)
		return false;
	uint8_t back = w->cur ^ 1u;

	if (back == w->shown)
		return false;
	int size = hud_rle_encode((const uint8_t *)e->bmp[p & HUD_PUB_INDEX], e->w, e->h,
				  w->bits[back], HUD_RLE_WORDS(e->w, e->h));

	if (size < 0)
		return false;
	w->img[back].size = (uint32_t)size;
	w->pub = p;
	return true;
}

void fovea_hud_tick(void)
{
	bool visible = fovea_hud_visible(), want_post = false;
	uint8_t encoded[FOVEA_HUD_ELEMS_MAX];
	unsigned int n = hud.count, k = 0;

	for (unsigned int i = 0; i < n; i++) {
		const struct fovea_hud_elem *e = hud.elem[i];
		struct hud_widget *w = &hn.w[i];
		uint32_t p = e->pub;
		bool content = visible && (p & HUD_PUB_SHOWN);

		if (content && p != w->pub && hud_encode(i, e, p))
			encoded[k++] = (uint8_t)i;
		else if (w->obj && (w->ready != HUD_NONE ||
				    w->shown != (content ? w->cur : HUD_EMPTY)))
			want_post = true;
	}
	if (k) {
		/* the GUI reads the bitmaps through the uncached alias, as the stock ones */
		fovea_dcache_flush();
		for (unsigned int j = 0; j < k; j++) {
			struct hud_widget *w = &hn.w[encoded[j]];

			w->ready = w->cur ^ 1u;
			want_post = want_post || w->obj;
		}
	}
	/* a top-up is made by the event's handler (widget calls run in the GUI task only) */
	if ((!want_post || !hud_live()) && !hud_top_up_wanted(hud_info_on_screen())) {
		hn.waits = 0;
		return;
	}
	/* GESetEvent can report a post it did not queue */
	if (hn.posted && ++hn.waits < HUD_STUCK_TICKS)
		return;
	if (hn.posted)
		hn.st.unstuck++;
	hn.waits = 0;
	hn.posted = true;
	hn.st.posts++;
	if (fw_gui_post(HUD_EVENT))
		return;
	hn.st.post_fail++;
	hn.posted = false;
}

void hud_show(struct fovea_hud_elem *e, uint32_t idx)
{
	hud_publish(e, HUD_PUB_SHOWN | idx);
}

void fovea_hud_hide(struct fovea_hud_elem *e)
{
	hud_publish(e, e->pub & HUD_PUB_INDEX);
}

/* --- setup (task) --- */

/* The widget record: the ISO item's with our id, rects, image list and mode. */
static void hud_prepare_record(struct hud_widget *w, const struct fovea_hud_elem *e,
			       unsigned int index)
{
	uint8_t *rec = (uint8_t *)w->rec;

	memcpy(rec, (const void *)FW_GUI_INFO_ISO_RECORD, HUD_REC_SIZE);
	for (unsigned int i = 0; i < HUD_RECTS; i++) {
		w->rects[i][0] = (uint16_t)e->x;
		w->rects[i][1] = (uint16_t)e->y;
		w->rects[i][2] = (uint16_t)e->w;
		w->rects[i][3] = (uint16_t)e->h;
	}
	/* {no background, .., image id, 0} as the ISO item's entry */
	memset(w->list, 0, sizeof(w->list));
	w->list[0] = 0xFFFF;
	w->list[6] = HUD_LIST_IMAGE;
	w->extra[0] = 0;
	*(uint16_t *)(rec + HUD_R_ID) = (uint16_t)(HUD_WIDGET_ID + index);
	*(uint32_t *)(rec + HUD_R_RECTS) = (uint32_t)w->rects;
	rec[HUD_R_MODE] = 2;
	rec[HUD_R_COUNT] = 1;
	*(uint32_t *)(rec + HUD_R_LIST) = (uint32_t)w->list;
	*(uint32_t *)(rec + HUD_R_EXTRA) = (uint32_t)w->extra;
}

/* words from the pool; the caller checked that they fit */
static uint32_t *hud_take(unsigned int words)
{
	uint32_t *p = &fovea_hud_pool[hn.pool_used];

	hn.pool_used += words;
	return p;
}

/* Every element's bitmaps are taken from the pool by hud_add: e->lazy has no effect here. */
int hud_bmp_ready(struct fovea_hud_elem *e)
{
	(void)e;
	return 0;
}

int hud_add(struct fovea_hud_elem *e, unsigned int index)
{
	struct hud_widget *w = &hn.w[index];
	const int words[3] = { HUD_RLE_WORDS(e->w, e->h), HUD_RLE_WORDS(e->w, e->h),
			       HUD_RLE_FLAT_WORDS(e->w, e->h) };
	unsigned int bmp_words = ((unsigned int)(e->w * e->h) + 3u) / 4u;

	if (2u * bmp_words + (unsigned int)(words[0] + words[1] + words[2]) >
	    fovea_hud_pool_words - hn.pool_used)
		return FOVEA_HUD_ENOMEM;
	e->bmp[0] = hud_take(bmp_words);
	e->bmp[1] = hud_take(bmp_words);
	for (unsigned int i = 0; i < 3; i++)
		w->bits[i] = hud_take((unsigned int)words[i]);
	hud_prepare_record(w, e, index);
	/* every record starts empty; bmp[0] is not published yet */
	memset(e->bmp[0], FOVEA_HUD_CLEAR, (size_t)e->w * e->h);
	for (unsigned int i = 0; i < 3; i++) {
		int size = hud_rle_encode((const uint8_t *)e->bmp[0], e->w, e->h, w->bits[i], words[i]);

		if (size < 0)
			return FOVEA_HUD_ENOMEM;
		w->img[i] = (struct hud_img){ HUD_IMG_TYPE, (uint16_t)e->w, (uint16_t)e->h, 8, 0,
					      (uint32_t)size, (uint32_t)FOVEA_UNCACHED(w->bits[i]), 0 };
		w->handle[i] = (uint32_t)&w->img[i];
	}
	fovea_dcache_flush();
	w->pub = 0;
	w->ready = HUD_NONE;
	w->cur = 0;
	w->shown = HUD_EMPTY;
	w->obj = NULL;
	return 0;
}

int fovea_hud_init(uint32_t states)
{
	if (fovea_rd16(FW_GUI_INFO_ISO_RECORD) != HUD_TYPE_IMAGE ||
	    fovea_rd16(FW_GUI_INFO_ISO_RECORD + HUD_R_ID) != HUD_ISO_ID)
		return FOVEA_HUD_ESTOCK;
	hud.states = states;
	/* OnCreate last: no widget before the other two are in place */
	int d = FOVEA_SLOT_REPLACE(info_panel_destroy, hud_panel_destroy);
	int m = d ? 0 : FOVEA_SLOT_REPLACE(gui_app_message, hud_app_message);
	int c = d || m ? 0 : FOVEA_SLOT_REPLACE(info_panel_create, hud_panel_create);

	if (d || m || c) {
		fovea_slot_restore(&fovea_slot_info_panel_create);
		fovea_slot_restore(&fovea_slot_gui_app_message);
		fovea_slot_restore(&fovea_slot_info_panel_destroy);
		return FOVEA_HUD_ESLOT;
	}
	hud.ready = true;
	return 0;
}

void fovea_hud_get_stats(struct fovea_hud_stats *st)
{
	*st = hn.st;
	st->nofont = hud.nofont;
	st->glyph_miss = hud.glyph_miss;
}
