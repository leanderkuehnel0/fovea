/*
 * Camera body state for plugins that name no firmware symbol (projects/main): the GUI, the lens,
 * the battery, the firmware's AF statistics, the display and OSD buffers, the img_exec pass
 * layout, the peaking passes and overlay (E-PL3), the colour-matrix bases and the image-processing
 * module's pass parameters (E-M10 II). The API is the same on every
 * target; each target implements it in its own arch/<camera>/fovea_body.h (static inline, so a
 * call costs what the firmware read costs).
 * Every group but the GUI is a capability (target.toml): a target without it has no declarations,
 * and plugin.toml [capabilities.<name>] builds the plugin files that use it only where it exists.
 * The img_exec and peak groups mirror the E-PL3's encodings (IMG_CTRL offsets, display layers):
 * expect to reshape them with a second implementation. The shot group has two (E-PL3, E-M10 II).
 */
#ifndef _FOVEA_BODY_H
#define _FOVEA_BODY_H

#include <stdbool.h>
#include <fovea.h>

/* --- GUI, every target; CPU0 --- */

/* GUI super state << 8 | state, in the target's own encoding (for logs and target code). */
static inline uint16_t fovea_gui_state(void);
#define FOVEA_GUI_SUPER(gui) ((gui) >> 8)
/* The GUI shows a live-view screen (E-PL3: super state SS_REC). */
static inline bool fovea_gui_live_view(void);
/* The GUI shows single playback. */
static inline bool fovea_gui_playback(void);
/* The GUI shows the main menu (the plugin settings page included). */
static inline bool fovea_gui_menu(void);

/* The firmware's pool for its largest malloc blocks (E-PL3: 40 of 16 KiB, which HUD bitmaps and
   task stacks over 2 KiB share with the firmware): blocks in use and the peak since boot into
   *used and *peak, and the pool's size as the result; 0 (nothing written) where not known. */
static inline uint32_t fovea_mem_pool(uint32_t *used, uint32_t *peak);

/* --- lens: lens and exposure readings; CPU0 --- */
#if FOVEA_HAS_LENS
/* An electronic lens is attached. */
static inline bool fovea_lens_attached(void);
/* Object (focus) distance in mm, 0xFFFFFFFF = infinity; meaningless without a lens. */
static inline uint32_t fovea_lens_focus_mm(void);
/* Focal length in integer mm of the live lens state; without a lens the firmware's default
   (E-PL3) or 0 (E-M10 II). */
static inline uint32_t fovea_lens_focal_mm(void);
/* Shooting Av, APEX x 256; 0 while unset (also f/1.0). */
static inline uint32_t fovea_lens_av(void);
/* Live iris word, for logs only: APEX x 256 on the E-PL3 (not checked against the shooting Av),
   of unknown scale on the E-M10 II. */
static inline uint32_t fovea_lens_iris_av(void);
#endif

/* --- batt: battery voltage and power source; CPU0 task --- */
#if FOVEA_HAS_BATT
#define FOVEA_BATT_EBUSY (-1)		/* the battery check held the A/D too long: no read */
#define FOVEA_BATT_ESTANDBY (-2)	/* the stock check is off (standby): no read */

/* Battery voltage in the target's A/D counts into *v, read as the firmware's own checks do: 0 or
   FOVEA_BATT_E*. May block for a few ms (E-PL3: waits for an A/D request). */
static inline int fovea_batt_read(uint32_t *v);
/* Power source word, for logs: it changes when the source does. */
static inline uint32_t fovea_power_src(void);
/* src (fovea_power_src) is a battery, not an AC adapter or DC coupler. */
static inline bool fovea_power_src_batt(uint32_t src);
#endif

/* --- afc: the firmware's own contrast client, AF settings and the contrast driver; CPU0 --- */
#if FOVEA_HAS_AFC
#define FOVEA_AF_AREA_NONE (-1)

/* The firmware client's statistics grid: channels HPF1, HPF2, HPF3 (E-PL3: and HPFV), chan_words
   u32 apart. */
struct fovea_af_grid {
	const volatile uint32_t *buf;	/* DMA buffer, uncached */
	uint32_t chan_words;
	uint8_t cols, rows;
	uint8_t pattern;		/* grid pattern */
	uint16_t cut3;			/* HPF3 cut-off: differs between framing and scan */
};

/* Manual focus is set. */
static inline bool fovea_af_mf(void);
/* The shutter button is half or fully pressed. */
static inline bool fovea_af_half(void);
/* Grid area of the selected AF target, FOVEA_AF_AREA_NONE without one. */
static inline int fovea_af_target_area(void);
/* The AF area mode is "all targets". */
static inline bool fovea_af_all_targets(void);
/* The firmware client's grid into *g; false while it has none (MF, or freed). Values unchecked. */
static inline bool fovea_af_grid(struct fovea_af_grid *g);

/*
 * The contrast driver's client protocol, for the own client (lib/afc.c). Also from fovea_body.h:
 * FOVEA_CNT_SET_SIZE (contrast_setting bytes), FOVEA_CNT_SET_INFO (its leading parameter part;
 * the driver writes the rest), FOVEA_CNT_SET_NUMBER (offset of its u16 frame count: 0xFFFF
 * endless, 0 = detach at the next frame), FOVEA_CNT_REQ_SIZE (cam_request object bytes),
 * FOVEA_CNT_EV_ST, FOVEA_CNT_EV_CP, FOVEA_CNT_EV_ERR (frame callback events: frame start, data
 * complete, error; 0 if the body has none), FOVEA_CNT_DMA_WORDS and FOVEA_CNT_DMA_ALIGN (the
 * client's DMA buffer), FOVEA_CNT_DMA_STATS (word offset in it of the statistics a plugin reads)
 * and FOVEA_CNT_STATS_CHANNELS (their HPF channels, from HPF1).
 */
/* fcs's contrast_setting while fcs runs a grid the own client may copy (stills framing through AF,
   no half-press); its grid pattern, cols and rows into *pat, *cols, *rows. 0 otherwise. */
static inline uint32_t fovea_cnt_fcs_setting(uint8_t *pat, uint8_t *cols, uint8_t *rows);
/* Readies set, a copy of fcs's, for an attach writing into dma (uncached): endless, every update
   bit fcs uses. */
static inline void fovea_cnt_setting_prep(uint8_t *set, uint32_t dma);
/* Fills the zeroed request req for an attach of set with the callbacks; arg where the body has
   a callback argument. */
static inline void fovea_cnt_req_prep(void *req, uint32_t set, uint32_t frame_cb, uint32_t done_cb,
				       uint32_t arg);
/* The driver has a client linked other than the one of set. */
static inline bool fovea_cnt_foreign(uint32_t set);
/* The GUI shows a stills live-view screen the own client may run on. */
static inline bool fovea_cnt_lv(void);
/* Movie mode, or another live-view mode the own client must avoid (true without take_focus). */
static inline bool fovea_cnt_movie(void);
/* The driver runs a debug mode (false on a body without one). */
static inline bool fovea_cnt_drv_dbg(void);
#endif

/* --- shot: display, OSD layers and a buffer lent for the screenshot; CPU0 task --- */
#if FOVEA_HAS_SHOT
/*
 * Also from fovea_body.h: FOVEA_DISP_W_MAX, FOVEA_DISP_H_MAX (the largest canvas),
 * FOVEA_OSD_LAYERS, FOVEA_OSD_PLANE_W, FOVEA_OSD_PLANE_H (an OSD buffer) and, per layer,
 * initializers FOVEA_OSD_BPP, FOVEA_OSD_PAL_ENTRIES and FOVEA_OSD_PAL_FIRST (its entries in
 * fovea_osd_palettes(), FOVEA_OSD_PAL_TOTAL in all); FOVEA_OSD_PAL_YCC (1: palette entries are
 * {Y, Cb, Cr, alpha}, 0: {R, G, B, alpha}), FOVEA_OSD_ALPHA_MAX (the opaque palette alpha),
 * FOVEA_OSD_SHADOW_LAGS (1: after the GUI's flip the display keeps showing the old buffer until
 * its commit), FOVEA_OSD_STACK (layers bottom to top), FOVEA_FRAMES_PITCH, FOVEA_FRAMES_H and
 * FOVEA_FRAMES_PAL (the face/AF frame layer); for the screenshot FOVEA_SHOT_STRIP_ROWS and
 * FOVEA_SHOT_STRIP_LENT (rows per written strip; 1 = the strip is at the end of the lent buffer,
 * 0 = in .bss) and FOVEA_SHOT_REGS (struct fovea_shot_reg initializers: the registers each
 * attempt logs at DEBUG and a raw dump records).
 */

/* What the panel shows. */
struct fovea_disp_geom {
	uint16_t w, h;			/* the canvas: panel pixels */
	uint16_t square_w;		/* canvas width at square pixels: the file's */
	uint16_t osd_w, osd_h;		/* visible OSD region from the plane origin, scaled to w x h */
	uint16_t osd_alpha[3];		/* global alpha per OSD layer, 0x100 = opaque */
	uint32_t lv_pitch, lv_bytes;	/* the live-view buffers */
};

/* The camera state the screenshot's start and abort rules read (fovea_shot_gate). */
struct fovea_shot_cond {
	bool ready;			/* fovea_disp_ready(): needed to start */
	bool movie;			/* movie mode, or no shooting state */
	bool playback;			/* the GUI in playback */
	bool still_shared;		/* stills go to a pool over the lent memory */
	uint32_t mode;			/* changes with the display output */
	int buf_free;			/* free blocks of the lent pool, for the log */
	uint32_t pool_used;		/* blocks of the lent pool in use, a mask: a start needs none */
	uint32_t other_used;		/* pools over the lent memory in use, a mask of the body's list */
};

/* A register for the raw dump's sidecar. */
struct fovea_shot_reg {
	const char *name;
	uint32_t addr;
	uint8_t bytes;			/* 1, 2 or 4 */
};

/* a is a word-aligned DRAM address whose next bytes lie in the firmware's RAM (any alias). */
static inline bool fovea_dram(uint32_t a, uint32_t bytes);
/* Cached alias of a DRAM address. */
static inline uint32_t fovea_cached(uint32_t a);
/* The display's registers are live (not switching between output devices). */
static inline bool fovea_disp_ready(void);
/* What the panel shows into *g; false on an output the screenshot does not support. */
static inline bool fovea_disp_geom(struct fovea_disp_geom *g);
/* The live-view buffer the display shows (any alias), 0 = none. */
static inline uint32_t fovea_disp_lv(void);
/* Where buffer lv is placed on the display; false (*x, *y untouched) if it is not a live-view
   display buffer. */
static inline bool fovea_disp_lv_pos(uint32_t lv, uint32_t *x, uint32_t *y);
/* Display controller registers, for logs: img1 x and y (start << 16 | size), OSD mix order. */
static inline uint32_t fovea_disp_img1_x(void);
static inline uint32_t fovea_disp_img1_y(void);
static inline uint32_t fovea_disp_mix(void);
/* Bits per pixel of layer l's buffers. */
static inline unsigned int fovea_osd_bpp(unsigned int l);
/* Buffer index the GUI draws into; between frames the shown one is this ^ 1. */
static inline uint32_t fovea_osd_draw_buf(void);
/* Hidden layers: bit 4 * l for layer l. */
static inline uint32_t fovea_osd_hide_mask(void);
/* Pixels of buffer b of layer l, 0 if its descriptor is not a FOVEA_OSD_PLANE_W x _H plane. */
static inline uint32_t fovea_osd_buf(unsigned int l, unsigned int b);
/* The buffer of layer l the display shows (any alias). */
static inline uint32_t fovea_osd_shown(unsigned int l);
/* All layer palettes, 4 bytes per entry (FOVEA_OSD_PAL_YCC). */
static inline const uint8_t *fovea_osd_palettes(void);
/* The firmware's face/AF frame layer (FOVEA_FRAMES_PITCH x FOVEA_FRAMES_H palette indices): the
   buffer the display shows (any alias, 0 = none), its source size w x h scaled to to_w x to_h from
   the canvas origin, and its FOVEA_FRAMES_PAL colours {R, G, B, pad}. */
static inline uint32_t fovea_frames_shown(void);
static inline void fovea_frames_geom(uint16_t *w, uint16_t *h, uint16_t *to_w, uint16_t *to_h);
static inline const uint8_t *fovea_frames_palette(void);
/* The state the screenshot's gate reads, into *c. */
static inline void fovea_shot_cond(struct fovea_shot_cond *c);
/* Lends bytes of firmware memory, uncached, without blocking (E-PL3: a RECFILE run, E-M10 II: PRIM
   block 0); 0 = none. fovea_shot_buf_free(*handle) gives it back: the firmware's
   status, 0 = freed. */
static inline uint32_t fovea_shot_buf_alloc(uint32_t bytes, uint32_t *handle);
static inline uint32_t fovea_shot_buf_free(uint32_t handle);
#endif

/* --- img_exec: the layout an img_exec hook reads; any core --- */
#if FOVEA_HAS_IMG_EXEC
/*
 * Also from fovea_body.h, offsets into IMG_CTRL (img_exec's argument) and IMG_PARAM:
 * FOVEA_IMG_CTRL_FLAG (u32), FOVEA_IMG_CTRL_PARAM (IMG_PARAM *), FOVEA_IMG_CTRL_MODE (u8 mode),
 * FOVEA_IMG_FLAG_ENGINE2 (flag bit: engine 2), FOVEA_IMG_PARAM_MAT (s16 colour matrix, row major,
 * 0x80 = 1.0) and FOVEA_IMG_MAT_N (its entries); the picture-mode tone the pass applies, s8 each:
 * FOVEA_IMG_PARAM_SHARP, _CONTRAST, _SATURATION (FOVEA_IMG_TONE_MIN..MAX, as the menu's -2..+2)
 * and _NF (noise filter; FOVEA_IMG_NF_OFF is the only value known).
 */

/* The pass class of mode: 0 and 1 apply the colour matrix, 2 and 3 do not. */
static inline unsigned int fovea_img_mode_class(unsigned int mode);

/* Output 1 of pass ctrl as IMG_CTRL describes it (read after the pass ran): its buffer (any
   alias, 0 = none), whole size, and the step between Y samples (1: a Y plane, 2: YUYV). */
struct fovea_img_out {
	uint32_t addr;
	uint16_t w, h;
	uint8_t y_step;
};
static inline void fovea_img_out1(const void *ctrl, struct fovea_img_out *o);
/* Other IMG_CTRL words for a diagnostic log: output 2 and the work buffer (0 = none). */
static inline uint32_t fovea_img_out2_addr(const void *ctrl);
static inline uint32_t fovea_img_work_addr(const void *ctrl);

/*
 * A still's tone curves, from an img_finish_build hook after the original: blk, ctrl and state are
 * its A0, A1 and D1. A curve is FOVEA_IMG_CURVE_N x u16, 8-bit index to 10-bit value
 * (FOVEA_IMG_CURVE_MAX). The pass applies the R, G and B curves to linear RGB (after white balance
 * and the colour matrix), then the brightness curve to Y. A written curve is loaded by this pass
 * and stays in the image processor for later still passes that do not rebuild theirs; live view is
 * not affected.
 */
/* blk is the block a still pass loads its curves from (ctrl is a still build). */
static inline bool fovea_img_still_build(const void *ctrl, const void *blk);
/* The block's brightness curve pointer; whether p is one of the camera's curves. */
static inline uint32_t fovea_img_ycurve(const void *blk);
static inline bool fovea_img_ycurve_stock(uint32_t p);
/* Points the block's brightness curve at curve (in DRAM by the time the pass runs: write it
   back) and has the pass load it. */
static inline void fovea_img_set_ycurve(void *blk, const uint16_t *curve);
/* The camera's R, G and B curves this build packed (from state) into t[3]; false if they are not
   the camera's or not readable. */
static inline bool fovea_img_rgb_curves(uint32_t state, const uint16_t **t);
/* The block's RGB curve unit is on. */
static inline bool fovea_img_rgb_on(const void *blk);
/* The block's packed RGB table, FOVEA_IMG_CURVE_N x u32, entry i = B[i] << 20 | G[i] << 10 |
   R[i] (10 bits each); after writing it, fovea_img_rgb_reload has the pass load it. */
static inline uint32_t *fovea_img_rgb_table(void *blk);
static inline void fovea_img_rgb_reload(void);
/* Has the next pass that uses these curves load its own (both curves), e.g. after a still whose
   curves were written, before a pass whose build kept its block as it was. */
static inline void fovea_img_reload(void);
#endif

/* --- exif: a still's EXIF record, from an exif_serialize hook before the original --- */
#if FOVEA_HAS_EXIF
/*
 * The record holds the values of the file's tags; what it holds when exif_serialize is called is
 * what the file gets (put the firmware's values back after the original). Also from
 * fovea_body.h, offsets into the record: FOVEA_EXIF_DESC (ImageDescription, FOVEA_EXIF_TEXT_N
 * chars, space padded, NUL last), FOVEA_EXIF_MAXAP, _FOCAL, _FNUMBER (rationals: u32 numerator,
 * u32 denominator), FOVEA_EXIF_LENS_MODEL (the maker note's lens name, FOVEA_EXIF_TEXT_N chars,
 * NUL padded), FOVEA_EXIF_MAXAP_MIN, _MAXAP_MAX, _MAXAP_LENS (u16, 256 x APEX) and
 * FOVEA_EXIF_FOCAL_MIN, _FOCAL_MAX (u16 mm), FOVEA_EXIF_REC_BYTES (the record's size).
 */
/* rec is a record the hook may read and write. */
static inline bool fovea_exif_rec(const void *rec);
#endif

/* --- wb_base: the colour-matrix bases in the property registry; CPU0 task --- */
#if FOVEA_HAS_WB_BASE
/*
 * Every live-view and still colour matrix is B x M (3 x 3 s16, row major) with M per light source
 * and FOVEA_WB_BASE_N bases B; a base with rows 0 and 2 exchanged swaps R and B in every pass. A
 * base is changed by storing the uncached address of a copy (FOVEA_SHARED) in its registry word,
 * never by writing the stock object. Also from fovea_body.h: FOVEA_WB_BASE_N and FOVEA_WB_MAT_N
 * (entries of a matrix).
 */

/* Uncached address of the registry word that holds base i's object address (i < FOVEA_WB_BASE_N),
   in the firmware's lookup order. */
static inline uint32_t fovea_wb_base_slot(unsigned int i);
/* The other word of slot's registry entry, for logs. */
static inline uint32_t fovea_wb_base_head(uint32_t slot);
/* slot's registry entry is base i's: its other word names the base's property and size. */
static inline bool fovea_wb_base_entry_ok(unsigned int i, uint32_t slot);
/* The WB setting in the target's encoding, for logs; -1 if unreadable. */
static inline int fovea_wb_mode(void);
/* The live-view colour matrix the firmware last computed into m (FOVEA_WB_MAT_N), for logs. */
static inline void fovea_wb_lv_matrix(int16_t *m);
#endif

/* --- peak: a line image pass after the live-view pass and an alpha overlay layer; CPU0 --- */
#if FOVEA_HAS_PEAK
/*
 * Needs the shot and img_exec groups. Also from fovea_body.h: FOVEA_PEAK_CTRL_SIZE (bytes of
 * an img_exec argument copy), FOVEA_PEAK_LN_W, FOVEA_PEAK_LN_H (line image: 1 B/px, row pitch,
 * rows), FOVEA_PEAK_LUM_BYTES (the pass's statistics scratch), FOVEA_PEAK_LUT_N (u16 entries of
 * a Y LUT), FOVEA_PEAK_SHADOW_N (words a shadow patch saves), FOVEA_OVL_RED (an opaque red
 * overlay pixel, 4 B/px) and struct fovea_ovl (the overlay's firmware request and saved
 * registers, kept by the caller).
 */
struct fovea_ovl;

struct fovea_peak_layout {
	uint32_t out1_bytes;		/* the pass's display output buffer */
	uint16_t ln_w, ln_h;		/* line image area from 0,0 */
	uint16_t x, y, w, h;		/* live-view area in the display output buffer */
};

/* ctrl (img_exec's argument) is a still live-view pass a line pass may follow. */
static inline bool fovea_peak_lv_pass(const void *ctrl);
/* Live-view passes a and b have the same output layout. */
static inline bool fovea_peak_same_layout(const void *a, const void *b);
/* The layout of live-view pass ctrl into *l; NULL, or why a line pass cannot follow it. */
static inline const char *fovea_peak_layout(const void *ctrl, struct fovea_peak_layout *l);
/* Turns copy (FOVEA_PEAK_CTRL_SIZE bytes of a live-view pass) into its line pass: display output
   to out1 (l->out1_bytes), line image to line, statistics to lum (uncached), other outputs off. */
static inline void fovea_peak_line_ctrl(void *copy, const struct fovea_peak_layout *l,
					 uint32_t out1, uint32_t line, uint32_t lum);
/* Display output buffer of pass ctrl, physical. */
static inline uint32_t fovea_peak_out1(const void *ctrl);
/* In img_hw_start of a line pass, around the original: the Y LUTs to lut_zero (all 0), the edge
   coring to coring, edge gain and limits to their maximum; the stock words into saved. */
static inline void fovea_peak_shadow_patch(uint32_t *saved, uint32_t coring,
					    const uint16_t *lut_zero);
static inline void fovea_peak_shadow_restore(const uint32_t *saved);

/* The display is the rear LCD. */
static inline bool fovea_disp_rear(void);
/* The live view is magnified (magnify, MF assist). */
static inline bool fovea_lv_magnified(void);
/* The GUI shows a still live-view screen (no menu, panel or movie screen). */
static inline bool fovea_gui_still_lv(void);
/* Physical address of the live-view buffer the display latched for the frame shown. */
static inline uint32_t fovea_disp_lv_latched(void);

/* The firmware shows nothing on the overlay layer. */
static inline bool fovea_ovl_free(void);
/* Shows buf (w x h of a FOVEA_PEAK_LN_W pitch, 4 B/px) scaled to to_w x to_h at to_x, to_y of the
   display, opaque; the stock layer setup into o. The firmware's status, 0 = shown; on any other
   the caller calls fovea_ovl_hide. */
static inline unsigned int fovea_ovl_show(struct fovea_ovl *o, uint32_t buf, uint16_t w,
					   uint16_t h, uint16_t to_x, uint16_t to_y, uint16_t to_w,
					   uint16_t to_h);
/* Points the shown overlay at buf; interrupts masked (fovea_irq_save, fovea.h). */
static inline void fovea_ovl_flip(uint32_t buf);
/* Physical address of the overlay buffer the display latched. */
static inline uint32_t fovea_ovl_latched(void);
/* Takes the overlay down and puts the stock layer setup back: the firmware's status, 0 = ok. */
static inline unsigned int fovea_ovl_hide(struct fovea_ovl *o);

#endif

/* --- imgpro: the image-processing module's per-pass parameter block; hooks, any core --- */
#if FOVEA_HAS_IMGPRO
/*
 * Each still and live-view development pass reads its picture mode, picture-mode tone (sharpness,
 * contrast, gradation, saturation, noise filter: s8 menu values) and effective WB gains from a
 * parameter block P that the module rebuilds from scratch for the pass (hook imgpro_p_build: P is
 * complete after the original), and takes its Y curve (256 x u16, 0..0x3FF) from the picker (hook
 * imgpro_curve: its result). Stills run on CPU0, live view on CPU2: hook code reads and writes only
 * FOVEA_SHARED data. Offsets FOVEA_IMGP_* from fovea_body.h. Static analysis, not yet run on
 * the camera.
 */
/* The live-view WB gains WB_MOV last wrote (FOVEA_IMGP_LV_GAINS_N entries), for logs. */
static inline void fovea_imgpro_lv_gains(uint16_t *g);

/* The source image of the module context ctx's record index (the builder hook's ctx and index):
   a still's raw (Bayer) image before its develop passes. */
struct fovea_imgpro_raw {
	uint32_t addr;			/* the buffer, as the firmware holds it (uncached alias) */
	uint16_t fmt;			/* FOVEA_IMGP_FMT_BAYER12: 12-bit Bayer */
	uint16_t mem_w;			/* pixels a row in memory */
	uint16_t use_w, use_h;		/* the pixels the pass reads */
	uint16_t area_w, area_h;	/* the picture's area */
	uint8_t bayer;			/* Bayer phase and flags, the firmware's encoding */
	uint16_t ob[4];			/* black levels (optical black), >> FOVEA_IMGP_OB_SHIFT for
					   the raw's own scale */
};
/* False when ctx or index is no record or its address is no DRAM buffer. */
static inline bool fovea_imgpro_raw(const void *ctx, unsigned int index,
				     struct fovea_imgpro_raw *r);

/*
 * Runs fn (FOVEA_CB(cpucall_fn, ...)) with arg in the CPUCALL task of core (1 or 2), in task
 * context; CPU0 task only. 0 when queued: no result and no completion signal, and a full queue loses
 * the post silently, so the caller needs a protocol of its own (main_grain.c). < 0: refused.
 * Code run there may call only CPU1-safe firmware (firmware.toml cores) and must use FOVEA_SHARED
 * data for anything the other cores see.
 */
static inline int fovea_core_post(uint32_t fn, void *arg, unsigned int core);

/*
 * Pausing the live view briefly (TAKE_FUNC's through pause and restart), to install code hooks on
 * functions the live view runs on CPU2. The camera's own control layer is not told, so keep the
 * pause short and do it while no user action runs. That the imgpro passes stop while paused is
 * inferred: check fovea_lv_frame before writing. CPU0 task only; the commands block until the
 * live-view task replies (no time-out).
 */
/* The live view runs, unpaused, and no still is being taken. */
static inline bool fovea_lv_running_idle(void);
/* What fovea_lv_running_idle reads, for logs. */
struct fovea_lv_idle {
	uint32_t through;	/* the live-view task's state: running and not paused & 0xE0 == 0x20 */
	uint32_t shooting;	/* black-out state, 0 */
	uint16_t take;		/* the take task's state, 0 idle */
	uint16_t inflight;	/* frames in flight, 0 */
	uint8_t pause_flag;	/* 0 */
};
static inline void fovea_lv_idle_state(struct fovea_lv_idle *s);
/* Paused (by fovea_lv_pause or anyone else). */
static inline bool fovea_lv_paused(void);
/* The commands' status (the firmware's u16), < 0 when refused (unexpected queue id, not CPU0). */
static inline int fovea_lv_pause(void);
static inline int fovea_lv_restart(void);
/* The live-view buffer on screen: it stops changing while no frame is made. */
static inline uint32_t fovea_lv_frame(void);
/* Image-processing hardware slots of core in use (another core's state may be stale: logs only),
   < 0 when unreadable. */
static inline int fovea_imgpro_busy(unsigned int core);
#endif

#include "fovea_body.h"

#endif
