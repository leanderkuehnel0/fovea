/*
 * iswatch: the stage plans (sdk/docs/ibis.md 7.1, 7.4, 7.7, 7.12, 7.13), by the first file found on
 * the card: C:\ISRETAIL.TXT the retail mode (a short Fn press in live view: 2 s later an 8-frame
 * burst, IS on; any number per boot), C:\ISBURST.TXT the 16-frame burst capture (IS on), C:\ISPIX16.TXT the 16-shot pixel-shift
 * capture, C:\ISPIXEL.TXT the 4-shot one, C:\ISSHIFT.TXT the step-size experiment; none: nothing.
 *
 * With IS off, after each shot it moves one axis's centre by the plan's offset (iswatch_plan.c)
 * and lets the MCU go there, so consecutive stills differ by a known number of steps. At the start
 * it moves both axes ISW_SETTLE steps down and back up, so the first shot's position is reached
 * the same way as the others (before that the stage need not be where its counter says, 7.3). It
 * uses only what the camera itself does when IS is turned on and after every stabilized shot: the
 * IS power on (0x1C 01; with it off the MCU counts the steps but
 * the stage does not move, ibis.md 7.2), setprm (0x23) on a centre tag, the move to the centre
 * (0x05, one-sided approach), getprm (0x24) for the positions, all through the driver's
 * bc_command, and the power off again (0x1C 00) at the end. Nothing is persistent: the centres and
 * the power bit are MCU state, the plan's last move puts the stock values back, and the camera sets
 * both again at every power-on.
 *
 * bc_command waits on one global flag, so a move must not overlap a command of the camera's: a move
 * starts only after the camera's end-of-shot frame, once the link has been quiet for ISW_QUIET_US
 * with the shutter button up and no shot started (a self-timer countdown), and each command only
 * while the driver has none in flight (bc_ssc_active, bc_ssc_wait). A correction start (0x16: IS is on) or a 0x1C the camera sent
 * itself (IS turned on or off, sleep) stops the plan, puts the centres back and leaves the power
 * to the camera. The worker task makes the blocking calls, so the watch keeps logging.
 *
 * A plan with fire (the capture) takes its shots itself, so nobody touches the camera: half press,
 * full press and their release injected into the firmware's key ring (ui_key_inject_level), which
 * the key task handles as a real press. Only into an empty ring (a push into a full one loses
 * every pending record), only while the real button is up, each level checked in the trigger
 * snapshot, and always released again.
 *
 * The burst plan (IS on) moves the stage between the frames of one held burst. With IS on the
 * camera re-centres the stage (0x05) after every frame; a hook on bc_command sets the next plan
 * move (one setprm through the original) just before that re-centre, from the camera's own task,
 * so it never overlaps a command and the camera's re-centre moves the stage there. The plugin then
 * sends nothing of its own during the burst and leaves the IS power to the camera.
 */
#include <fenykl.h>
#include <key.h>
#include <log.h>
#include "iswatch_plan.h"
#include "iswatch_shift.h"

#define ISW_SHIFT_FILE "C:\\ISSHIFT.TXT"
#define ISW_PIXEL_FILE "C:\\ISPIXEL.TXT"
#define ISW_PIX16_FILE "C:\\ISPIX16.TXT"
#define ISW_BURST_FILE "C:\\ISBURST.TXT"
#define ISW_RETAIL_FILE "C:\\ISRETAIL.TXT"
#define ISW_RETAIL_DELAY_US 2000000u	/* Fn press -> the burst: the camera stops shaking */
#define ISW_BURST_FIRST_US 3000000u	/* full press -> the first re-centre, else IS off or not sequential */
#define ISW_BURST_STALL_US 2000000u	/* no further re-centre this long: the burst stopped */
#define ISW_QUIET_US 1500000u	/* link quiet and button up this long before a move */
#define ISW_START_US 3000000u	/* the first move not before this long after the start */
#define ISW_WORKER_STACK 0x7F0u	/* a small fw_malloc block (<= 2044 bytes) */
#define ISW_WORKER_PRIO 13	/* below the plugin task (11) and the log flusher (12) */
#define ISW_TRG_RELEASED 0x03u
#define ISW_CENTRE_MIN 20	/* a centre outside this range is not this stage's: refuse */
#define ISW_CENTRE_MAX 120
#define ISW_AXES_BOTH 3u	/* tag 0x6F: both axes enabled (0x05 moves only enabled axes) */
#define ISW_IDLE_WAIT_MS 2000u	/* how long a command waits for the driver to become idle */
#define ISW_BC_BUSY 0xFFFFu	/* isw_bc's status when it did not */
#define ISW_POWER_SETTLE_MS 100u	/* after 0x1C 01, before the first move (the camera waits 2 ms) */
#define ISW_KEY_HALF 0x100u	/* shutter half press (Trg1): trg_snapshot bit 0 */
#define ISW_KEY_FULL 0x101u	/* full press (Trg2): bit 1 */
#define ISW_LVL_PRESS 0u	/* ui_key_inject_level's levels */
#define ISW_LVL_RELEASE 1u
#define ISW_TRG_HALF 0x02u	/* trg_snapshot with the half press down */
#define ISW_TRG_FULL 0x00u	/* with both down */
#define ISW_KEY_WAIT_MS 300u	/* the ring empty before, the snapshot following after an injection */
#define ISW_HALF_MS 150u	/* half press held before the full press (MF, M: nothing to meter) */
#define ISW_FULL_MS 100u	/* full press held (single-frame drive: one picture) */
#define ISW_FIRE_FIRST_US 10000000u	/* ready -> shot 1: time to step away from the camera */
#define ISW_FIRE_QUIET_US 200000u	/* plans with fire: link quiet this long before a move or a
					   shot (with IS off the camera sends nothing after its
					   end-of-shot frame, 7.4; every command still waits for an idle
					   driver) */
#define ISW_FIRE_GAP_US 200000u	/* a move done -> the next shot: the stage settles */
#define ISW_SHOT_WAIT_US 20000000u	/* fired -> its end-of-shot frame (covers the 12 s self-timer) */

/* READY and ARMED are the retail mode's: waiting for Fn, settled and waiting out the delay */
enum { ISW_SH_OFF, ISW_SH_INIT, ISW_SH_WAIT, ISW_SH_RESTORE, ISW_SH_DONE, ISW_SH_READY, ISW_SH_ARMED };
enum { ISW_REQ_NONE, ISW_REQ_INIT, ISW_REQ_MOVE, ISW_REQ_RESTORE, ISW_REQ_FIRE, ISW_REQ_BURST,
       ISW_REQ_SETTLE };

/* bc_command's request (firmware.toml): the fields the commands used here read and write. */
struct isw_bcreq {
	uint32_t waker;		/* +0: bc_command stores its waker here */
	uint32_t rsv4;
	uint8_t cmd;		/* +8 */
	uint8_t status;		/* +9: the MCU's status from a done message (0x05) */
	uint8_t rsv10[2];
	uint16_t n;		/* +12: tags (0x23, 0x24); 0x1C's on/off in the low byte */
	uint16_t rsv14;
	const uint8_t *tags;	/* +16 */
	uint16_t *vals;		/* +20: values to set (0x23) or read (0x24) */
	uint32_t rsv24[10];	/* room: the raw path reads up to +28 */
};
_Static_assert(__builtin_offsetof(struct isw_bcreq, cmd) == 8, "bc_command +8");
_Static_assert(__builtin_offsetof(struct isw_bcreq, status) == 9, "bc_command +9");
_Static_assert(__builtin_offsetof(struct isw_bcreq, n) == 12, "bc_command +12");
_Static_assert(__builtin_offsetof(struct isw_bcreq, tags) == 16, "bc_command +16");
_Static_assert(__builtin_offsetof(struct isw_bcreq, vals) == 20, "bc_command +20");

static struct {
	unsigned int state;		/* plugin task only */
	volatile unsigned int req;	/* plugin task -> worker; the worker clears it when done */
	unsigned int pending;		/* the request the worker is on, for its result */
	volatile int result;		/* the worker's: 0 done, else stopped */
	unsigned int move;		/* the next plan move */
	unsigned int shots;		/* end-of-shot frames seen */
	unsigned int fired;		/* shots the plugin fired (plans with fire) */
	uint32_t t_ready;		/* the stage became ready for the next shot */
	uint32_t t_fired;
	bool shot_end;			/* a shot ended since the last move */
	bool in_shot;			/* between a shot's start and end frames (self-timer) */
	volatile bool camera_is;	/* a correction start or a 0x1C of the camera's was seen */
	volatile bool powered;		/* the worker sent 0x1C 01 */
	volatile bool dirty;		/* the worker may have changed the power or the centres */
	volatile unsigned int own_power;	/* 0x1C frames the worker sent (it counts first) */
	unsigned int seen_power;	/* of those, seen by isw_shift_frame */
	int16_t c1, c2;			/* the stock centres (worker writes them in INIT) */
	uint32_t t0;
	const struct isw_plan *plan;	/* set before the worker starts */
} isw_sh;

static struct isw_bcreq isw_req;	/* the worker's; bc_command is synchronous */

/* The burst: the hook writes in the camera's task, the worker and the plugin task read. */
static struct {
	volatile bool armed;		/* the worker holds the burst's press: the hook acts */
	volatile unsigned int done;	/* plan moves the hook has set, one per camera re-centre */
	volatile unsigned int failed;	/* of those, setprm calls that did not return 0 */
	unsigned int exposures;		/* plugin task: correction starts (0x16) seen since the burst */
	bool counting;
} isw_burst;
static struct isw_bcreq isw_hreq;	/* the hook's setprm of both centres */
static const uint8_t isw_htags[2] = { ISW_TAG_CENTRE1, ISW_TAG_CENTRE2 };
static uint16_t isw_hvals[2];

/* The retail mode: the Fn handler (in the event hook) counts presses, the plugin task the rest. */
static struct {
	bool on;
	volatile unsigned int req;	/* short Fn presses in live view */
	unsigned int seen;
	unsigned int captures;
	uint32_t t_press;
} isw_retail;
FENYKL_SHARED uint32_t isw_bc_cpu1;	/* bc_command calls on CPU1 (passed through) */

static FENYKL_LOG_MODULE(isw_shlog, "isshift", FENYKL_LOG_INFO);

/* No BC command in flight (nothing being sent or received, no command waiting for its message)
   and the shutter button up (a full press makes the camera send its own command). */
static bool isw_bc_idle(void)
{
	return !fenykl_rd32(FW_BC_SSC_ACTIVE) && !fenykl_rd32(FW_BC_SSC_WAIT) &&
	       !fenykl_rd32(FW_BC_SSC_WAIT + 8u) && fenykl_rd8(FW_TRG_SNAPSHOT) == ISW_TRG_RELEASED;
}

/* One command through bc_command, once the driver is idle (bc_command's waiter is global);
   ISW_BC_BUSY if it did not become idle within ISW_IDLE_WAIT_MS. */
static unsigned int isw_bc(unsigned int cmd, unsigned int n, const uint8_t *tags, uint16_t *vals)
{
	unsigned int waited = 0;

	while (!isw_bc_idle()) {
		if (waited >= ISW_IDLE_WAIT_MS) {
			fenykl_log_err(&isw_shlog, "BC driver busy or shutter pressed for %u ms: command %02x not sent",
				       waited, cmd);
			return ISW_BC_BUSY;
		}
		fenykl_task_sleep(10);
		waited += 10u;
	}
	memset(&isw_req, 0, sizeof isw_req);
	isw_req.cmd = (uint8_t)cmd;
	isw_req.n = (uint16_t)n;
	isw_req.tags = tags;
	isw_req.vals = vals;
	return fw_bc_command(&isw_req);
}

/* Positions of both axes into *p1, *p2; the driver's status. */
static unsigned int isw_pos(int16_t *p1, int16_t *p2)
{
	static const uint8_t tags[2] = { 0x0E, 0x0F };
	uint16_t v[2] = { 0, 0 };
	unsigned int s = isw_bc(0x24, 2, tags, v);

	*p1 = (int16_t)v[0];
	*p2 = (int16_t)v[1];
	return s;
}

/* The IS power bit (0x1C): what the camera sends when IS is turned on (1) or off (0). */
static unsigned int isw_power(unsigned int on)
{
	unsigned int s;

	isw_sh.own_power++;	/* before the frame goes out: isw_shift_frame counts it as ours */
	s = isw_bc(ISW_CMD_POWER, on, 0, 0);
	if (s == ISW_BC_BUSY)
		isw_sh.own_power--;	/* nothing was sent */
	else if (on)
		isw_sh.powered = true;
	fenykl_log_info(&isw_shlog, "IS power %s (1C %02x): status %x", on ? "on" : "off", on, s);
	return s;
}

/* Powers off again what isw_power(1) powered on, unless the camera has taken the power over
   (camera_is): then it is the camera's. */
static int isw_power_off(void)
{
	if (!isw_sh.powered)
		return 0;
	isw_sh.powered = false;
	if (isw_sh.camera_is) {
		fenykl_log_info(&isw_shlog, "IS power left to the camera");
		return 0;
	}
	return isw_power(0) ? -1 : 0;
}

/* Sets tag to value, then moves both axes to their centres; 0 if both were done. */
static int isw_set_and_centre(uint8_t tag, int16_t value)
{
	uint8_t t = tag;
	uint16_t v = (uint16_t)value;
	unsigned int s = isw_bc(0x23, 1, &t, &v), st;

	if (s) {
		fenykl_log_err(&isw_shlog, "setprm %02x = %d: status %x", tag, value, s);
		return -1;
	}
	s = isw_bc(ISW_CMD_CENTRE, 0, 0, 0);
	st = isw_req.status;
	if (s || st) {
		fenykl_log_err(&isw_shlog, "move to the centre: status %x, MCU %x", s, st);
		return -1;
	}
	return 0;
}

/* Sets both centre tags, then moves both axes to them; 0 if both were done. */
static int isw_centres(int16_t v1, int16_t v2)
{
	static const uint8_t tags[2] = { ISW_TAG_CENTRE1, ISW_TAG_CENTRE2 };
	uint16_t v[2] = { (uint16_t)v1, (uint16_t)v2 };
	unsigned int s = isw_bc(0x23, 2, tags, v), st;

	if (s) {
		fenykl_log_err(&isw_shlog, "setprm centres %d/%d: status %x", v1, v2, s);
		return -1;
	}
	s = isw_bc(ISW_CMD_CENTRE, 0, 0, 0);
	st = isw_req.status;
	if (s || st) {
		fenykl_log_err(&isw_shlog, "move to the centre: status %x, MCU %x", s, st);
		return -1;
	}
	return 0;
}

/* Down ISW_SETTLE steps and back up: the one-sided approach then ends upward on both axes, as
   every later move to a centre does. */
static int isw_do_settle(void)
{
	int16_t p1, p2;
	unsigned int s;

	if (isw_centres((int16_t)(isw_sh.c1 - ISW_SETTLE), (int16_t)(isw_sh.c2 - ISW_SETTLE)) ||
	    isw_centres(isw_sh.c1, isw_sh.c2))
		return -1;
	s = isw_pos(&p1, &p2);
	fenykl_log_info(&isw_shlog, "settled (down %d and back): positions %d/%d (status %x)", ISW_SETTLE,
			p1, p2, s);
	return 0;
}

static int isw_do_init(void)
{
	static const uint8_t tags[5] = { 0x6F, ISW_TAG_CENTRE1, ISW_TAG_CENTRE2, 0x0E, 0x0F };
	uint16_t v[5] = { 0, 0, 0, 0, 0 };
	unsigned int s = isw_bc(0x24, 5, tags, v);

	if (s) {
		fenykl_log_err(&isw_shlog, "getprm: status %x", s);
		return -1;
	}
	fenykl_log_info(&isw_shlog, "axes %x, centres %d/%d", v[0], (int16_t)v[1], (int16_t)v[2]);
	fenykl_log_info(&isw_shlog, "positions %d/%d", (int16_t)v[3], (int16_t)v[4]);
	if (v[0] != ISW_AXES_BOTH) {
		fenykl_log_err(&isw_shlog, "not both axes enabled: experiment off");
		return -1;
	}
	for (unsigned int i = 1; i <= 2; i++)
		if ((int16_t)v[i] < ISW_CENTRE_MIN || (int16_t)v[i] > ISW_CENTRE_MAX) {
			fenykl_log_err(&isw_shlog, "centre %d outside %d..%d: experiment off",
				       (int16_t)v[i], ISW_CENTRE_MIN, ISW_CENTRE_MAX);
			return -1;
		}
	isw_sh.c1 = (int16_t)v[1];
	isw_sh.c2 = (int16_t)v[2];
	if (isw_sh.camera_is && !isw_retail.on) {
		fenykl_log_err(&isw_shlog, "camera's IS active: experiment off");
		return -1;
	}
	isw_sh.dirty = true;	/* a failure from here on restores and powers off */
	if (!isw_sh.plan->burst) {	/* with IS on (burst) the power is the camera's */
		if (isw_power(1))
			return -1;
		fenykl_task_sleep(ISW_POWER_SETTLE_MS);
	}
	return isw_do_settle();
}

static int isw_do_move(unsigned int i)
{
	struct isw_move m;
	int16_t p1, p2;
	unsigned int s;

	if (!isw_plan_move(isw_sh.plan, i, isw_sh.c1, isw_sh.c2, &m))
		return -1;
	if (isw_set_and_centre(m.tag, m.value))
		return -1;
	s = isw_pos(&p1, &p2);
	fenykl_log_info(&isw_shlog, "move %u: tag %02x = %d, positions %d", i + 1, m.tag, m.value, p1);
	fenykl_log_info(&isw_shlog, "   axis 2 position %d (status %x)", p2, s);
	if (i + 1u == isw_sh.plan->moves && isw_power_off())
		fenykl_log_err(&isw_shlog, "power off failed: power the camera off and on");
	return 0;
}

static int isw_do_restore(void)
{
	int r = isw_centres(isw_sh.c1, isw_sh.c2);
	int16_t p1, p2;
	unsigned int s;

	if (r) {
		isw_power_off();
		return -1;
	}
	s = isw_pos(&p1, &p2);
	fenykl_log_info(&isw_shlog, "centres restored to %d/%d, positions %d/%d", isw_sh.c1, isw_sh.c2,
			p1, p2);
	return s || isw_power_off() ? -1 : 0;
}

static bool isw_ring_empty(void)
{
	return fenykl_rd32(FW_KEY_RING_WR) == fenykl_rd32(FW_KEY_RING_RD);
}

/* One level of a shutter key through the key ring once it is empty, then until the key task shows
   want in the trigger snapshot; 0 if it did. */
static int isw_key(unsigned int code, unsigned int level, unsigned int want)
{
	unsigned int waited = 0, r;

	while (!isw_ring_empty()) {
		if (waited >= ISW_KEY_WAIT_MS) {
			fenykl_log_err(&isw_shlog, "key ring busy for %u ms: %x level %u not injected", waited,
				       code, level);
			return -1;
		}
		fenykl_task_sleep(10);
		waited += 10u;
	}
	r = fw_ui_key_inject_level(code, level);
	if (r) {
		fenykl_log_err(&isw_shlog, "inject %x level %u: %x", code, level, r);
		return -1;
	}
	for (waited = 0; fenykl_rd8(FW_TRG_SNAPSHOT) != want; waited += 10u) {
		if (waited >= ISW_KEY_WAIT_MS) {
			fenykl_log_err(&isw_shlog, "trigger %02x, not %02x, after %x level %u",
				       fenykl_rd8(FW_TRG_SNAPSHOT), want, code, level);
			return -1;
		}
		fenykl_task_sleep(10);
	}
	return 0;
}

/* Releases what the plugin holds, the full press first as a real release does; a bit the real
   button holds down (trg_shadow) is left to it. 0 if the snapshot shows the keys up. */
static int isw_keys_up(void)
{
	unsigned int t = fenykl_rd8(FW_TRG_SNAPSHOT), real = fenykl_rd8(FW_TRG_SHADOW);
	int r = 0;

	if (!(t & 0x02u) && (real & 0x02u)) {
		r |= isw_key(ISW_KEY_FULL, ISW_LVL_RELEASE, t | 0x02u);
		t = fenykl_rd8(FW_TRG_SNAPSHOT);
	}
	if (!(t & 0x01u) && (real & 0x01u))
		r |= isw_key(ISW_KEY_HALF, ISW_LVL_RELEASE, t | 0x01u);
	return r || fenykl_rd8(FW_TRG_SNAPSHOT) != ISW_TRG_RELEASED ? -1 : 0;
}

/* Takes one picture: half press, full press and the release, as on the shutter button. */
static int isw_do_fire(void)
{
	unsigned int t = fenykl_rd8(FW_TRG_SNAPSHOT), real = fenykl_rd8(FW_TRG_SHADOW);
	int r = -1;

	if (t != ISW_TRG_RELEASED || real != ISW_TRG_RELEASED) {
		fenykl_log_err(&isw_shlog, "shutter button in use (trigger %02x, real %02x): not fired", t, real);
		return -1;
	}
	if (!isw_key(ISW_KEY_HALF, ISW_LVL_PRESS, ISW_TRG_HALF)) {
		fenykl_task_sleep(ISW_HALF_MS);
		if (!isw_key(ISW_KEY_FULL, ISW_LVL_PRESS, ISW_TRG_FULL)) {
			fenykl_task_sleep(ISW_FULL_MS);
			r = 0;
		}
	}
	if (isw_keys_up()) {
		fenykl_log_err(&isw_shlog, "shutter keys not released (trigger %02x): press and release the shutter button",
			       fenykl_rd8(FW_TRG_SNAPSHOT));
		return -1;
	}
	if (!r)
		fenykl_log_info(&isw_shlog, "fired shot %u (half, full, released)", isw_sh.fired);
	return r;
}

/* The camera's bc_command calls. While a burst is armed, its re-centre after each frame gets the
   next plan move first: one setprm through the original, in the camera's own task. */
static unsigned isw_on_bc_command(void *req)
{
	int k;

	if (FENYKL_CORE_ID() != 0) {
		(*FENYKL_SHARED_PTR(isw_bc_cpu1))++;
		return FENYKL_ORIG(bc_command)(req);
	}
	if (!isw_burst.armed || req == &isw_req)
		return FENYKL_ORIG(bc_command)(req);
	k = isw_burst_next(isw_sh.plan, isw_burst.done, ((const volatile uint8_t *)req)[8]);
	if (k >= 0) {
		int16_t v1, v2;

		if (isw_plan_centres(isw_sh.plan, (unsigned int)k, isw_sh.c1, isw_sh.c2, &v1, &v2)) {
			memset(&isw_hreq, 0, sizeof isw_hreq);
			isw_hvals[0] = (uint16_t)v1;
			isw_hvals[1] = (uint16_t)v2;
			isw_hreq.cmd = 0x23;
			isw_hreq.n = 2;
			isw_hreq.tags = isw_htags;
			isw_hreq.vals = isw_hvals;
			if (FENYKL_ORIG(bc_command)(&isw_hreq))
				isw_burst.failed++;
		}
		isw_burst.done = (unsigned int)k + 1u;
	}
	return FENYKL_ORIG(bc_command)(req);
}
FENYKL_HOOK(bc_command, isw_on_bc_command);

/* One burst: half press, then the full press held while the camera takes frames and the hook sets
   a plan move before each of its re-centres; released once every move is set (the last puts the
   stock centres back), when none came within ISW_BURST_FIRST_US (IS off, or not sequential
   drive), or when they stopped coming. */
static int isw_do_burst(void)
{
	unsigned int t = fenykl_rd8(FW_TRG_SNAPSHOT), real = fenykl_rd8(FW_TRG_SHADOW), done = 0, last = 0;
	uint32_t t0, tl, now;
	int r = -1;

	if (t != ISW_TRG_RELEASED || real != ISW_TRG_RELEASED) {
		fenykl_log_err(&isw_shlog, "shutter button in use (trigger %02x, real %02x): no burst", t, real);
		return -1;
	}
	isw_burst.done = 0;
	isw_burst.failed = 0;
	isw_burst.armed = true;
	if (!isw_key(ISW_KEY_HALF, ISW_LVL_PRESS, ISW_TRG_HALF)) {
		fenykl_task_sleep(ISW_HALF_MS);
		if (!isw_key(ISW_KEY_FULL, ISW_LVL_PRESS, ISW_TRG_FULL)) {
			t0 = tl = FENYKL_TIMER_NOW();
			for (;;) {
				fenykl_task_sleep(10);
				now = FENYKL_TIMER_NOW();
				done = isw_burst.done;
				if (done != last) {
					last = done;
					tl = now;
				}
				if (done >= isw_sh.plan->moves) {
					r = 0;
					break;
				}
				if (!done && FENYKL_TIMER_ELAPSED(t0, now) >= ISW_BURST_FIRST_US) {
					fenykl_log_err(&isw_shlog, "no re-centre %u s after the full press: IS must be on (I.S.1), the drive sequential",
						       ISW_BURST_FIRST_US / 1000000u);
					break;
				}
				if (done && FENYKL_TIMER_ELAPSED(tl, now) >= ISW_BURST_STALL_US) {
					fenykl_log_err(&isw_shlog, "burst stopped after %u of %u moves", done,
						       isw_sh.plan->moves);
					break;
				}
			}
		}
	}
	isw_burst.armed = false;
	if (isw_keys_up()) {
		fenykl_log_err(&isw_shlog, "shutter keys not released (trigger %02x): press and release the shutter button",
			       fenykl_rd8(FW_TRG_SNAPSHOT));
		return -1;
	}
	fenykl_log_info(&isw_shlog, "burst released: %u of %u moves set, %u setprm failed, %u CPU1 calls",
			isw_burst.done, isw_sh.plan->moves, isw_burst.failed, *FENYKL_SHARED_PTR(isw_bc_cpu1));
	return r || isw_burst.failed ? -1 : 0;
}

FENYKL_TASK(isw_worker);
void isw_worker(void)
{
	for (;;) {
		unsigned int req = isw_sh.req;
		int r;

		if (req == ISW_REQ_NONE) {
			fenykl_task_sleep(20);
			continue;
		}
		r = req == ISW_REQ_INIT	   ? isw_do_init()
		    : req == ISW_REQ_MOVE  ? isw_do_move(isw_sh.move)
		    : req == ISW_REQ_FIRE  ? isw_do_fire()
		    : req == ISW_REQ_BURST ? isw_do_burst()
		    : req == ISW_REQ_SETTLE ? isw_do_settle()
					   : isw_do_restore();
		isw_sh.result = r;
		isw_sh.req = ISW_REQ_NONE;
	}
}

static bool isw_card_file(const char *name)
{
	void *fp = fw_rpc_fopen(name, "r");

	if (!fp)
		return false;
	fw_rpc_fclose(fp);
	return true;
}

/* Retail mode: a short Fn press in live view starts a capture; a long one keeps the stock Fn. */
static bool isw_fn_claim(enum fenykl_key key, uint16_t gui, void *arg)
{
	(void)key;
	(void)gui;
	(void)arg;
	return fenykl_gui_live_view();
}

static void isw_fn_on(const struct fenykl_key_event *ev, void *arg)
{
	(void)arg;
	if (ev->kind == FENYKL_KEY_SHORT)
		isw_retail.req++;
}

static struct fenykl_key_handler isw_fn_key = {
	.name = "pxshift", .keys = FENYKL_KEY_BIT(FENYKL_KEY_FN), .claim = isw_fn_claim,
	.on = isw_fn_on, .long_stock = true, .enabled = true,
};

void isw_shift_poll(void)
{
	if (isw_retail.on)
		fenykl_key_tick();
}

bool isw_shift_quiet(void)
{
	return isw_retail.on;
}

bool isw_shift_start(uint32_t now)
{
	int id;

	if (!fenykl_card_io_allowed())
		return false;
	if (isw_card_file(ISW_RETAIL_FILE)) {
		isw_sh.plan = &isw_plan_burst8;
		isw_retail.on = true;
	} else if (isw_card_file(ISW_BURST_FILE))
		isw_sh.plan = &isw_plan_burst16;
	else if (isw_card_file(ISW_PIX16_FILE))
		isw_sh.plan = &isw_plan_pixel16;
	else if (isw_card_file(ISW_PIXEL_FILE))
		isw_sh.plan = &isw_plan_pixel;
	else if (isw_card_file(ISW_SHIFT_FILE))
		isw_sh.plan = &isw_plan_shift;
	else
		return false;
	if (isw_sh.plan->burst) {
		int r = fenykl_hook_install(&fenykl_hook_bc_command);

		if (r) {
			fenykl_log_err(&isw_shlog, "bc_command hook not installed (%d): burst capture off", r);
			isw_retail.on = false;
			return false;
		}
	}
	if (isw_retail.on) {
		int r = fenykl_key_add(&isw_fn_key);

		if (!r)
			r = fenykl_key_install();
		if (r) {
			fenykl_log_err(&isw_shlog, "Fn key not installed (%d): retail mode off", r);
			isw_retail.on = false;
			return false;
		}
	}
	id = fenykl_task_create("ISSHIFT", isw_worker_task, ISW_WORKER_PRIO, ISW_WORKER_STACK);
	if (id < 0) {
		fenykl_log_err(&isw_shlog, "worker task not created (%d): experiment off", id);
		return false;
	}
	isw_sh.state = ISW_SH_INIT;
	isw_sh.t0 = now;
	if (isw_retail.on)
		fenykl_log_info(&isw_shlog, "pixel-shift retail mode on (%s): IS on (I.S.1), sequential drive; a short Fn press in live view, %u s later a burst of %u frames",
				ISW_RETAIL_FILE, ISW_RETAIL_DELAY_US / 1000000u, isw_plan_burst8.shots);
	else if (isw_sh.plan == &isw_plan_burst16)
		fenykl_log_info(&isw_shlog, "burst capture on (%s): IS must be on (I.S.1), sequential drive; %u frames, grid of %d/%d steps",
				ISW_BURST_FILE, isw_plan_burst16.shots, ISW_GRID1, ISW_GRID2);
	else if (isw_sh.plan == &isw_plan_pixel16)
		fenykl_log_info(&isw_shlog, "pixel-shift capture on (%s): IS must be off; %u shots fired by the plugin, grid of %d/%d steps",
				ISW_PIX16_FILE, isw_plan_pixel16.shots, ISW_GRID1, ISW_GRID2);
	else if (isw_sh.plan == &isw_plan_pixel)
		fenykl_log_info(&isw_shlog, "pixel-shift capture on (%s): IS must be off; %u shots fired by the plugin, offsets +%d/+%d steps",
				ISW_PIXEL_FILE, isw_plan_pixel.shots, ISW_PIXEL1, ISW_PIXEL2);
	else
		fenykl_log_info(&isw_shlog, "shift experiment on (%s): IS must be off; %u moves of %d steps",
				ISW_SHIFT_FILE, isw_plan_shift.moves, ISW_SHIFT);
	return true;
}

void isw_shift_frame(const struct isw_frame *f)
{
	if (isw_sh.state == ISW_SH_OFF || isw_sh.state == ISW_SH_DONE)
		return;
	if (isw_is_shot_start(f))
		isw_sh.in_shot = true;
	if (isw_is_shot_end(f)) {
		isw_sh.shots++;
		isw_sh.shot_end = true;
		isw_sh.in_shot = false;
		fenykl_log_info(&isw_shlog, "shot %u ended", isw_sh.shots);
	}
	if (isw_is_cmd(f, ISW_CMD_CORRECT)) {
		if (!isw_sh.plan->burst)
			isw_sh.camera_is = true;	/* IS on: not this plan's */
		else if (isw_burst.counting)
			isw_burst.exposures++;
	}
	if (isw_is_cmd(f, ISW_CMD_POWER)) {
		if (isw_sh.seen_power < isw_sh.own_power) {
			isw_sh.seen_power++;
		} else {
			isw_sh.camera_is = true;
			fenykl_log_info(&isw_shlog, "camera sent 1C %02x (IS turned on or off, or sleep)", f->b[2]);
		}
	}
}

static void isw_issue(unsigned int req)
{
	isw_sh.pending = req;
	isw_sh.req = req;
}

/* The worker finished isw_sh.pending with isw_sh.result. */
static void isw_finished(uint32_t now)
{
	unsigned int done = isw_sh.pending;

	isw_sh.pending = ISW_REQ_NONE;
	if (done == ISW_REQ_RESTORE) {
		if (isw_sh.result)
			fenykl_log_err(&isw_shlog, "restore failed: power the camera off and on");
		else if (isw_sh.plan->burst)
			fenykl_log_info(&isw_shlog, "burst capture %u done: %u frames exposed, %u moves set; merge the first %u",
					isw_retail.captures, isw_burst.exposures, isw_burst.done, isw_sh.plan->shots);
		isw_sh.state = isw_retail.on && !isw_sh.result ? ISW_SH_READY : ISW_SH_DONE;
		return;
	}
	if (done == ISW_REQ_SETTLE) {
		isw_sh.state = isw_sh.result ? ISW_SH_RESTORE : ISW_SH_ARMED;
		return;
	}
	if (done == ISW_REQ_BURST) {
		/* every move set or not: once the camera is done, make sure the stock centres are back */
		isw_sh.state = ISW_SH_RESTORE;
		if (isw_sh.result)
			fenykl_log_err(&isw_shlog, "burst stopped, restoring");
		return;
	}
	if (isw_sh.result) {
		isw_sh.state = isw_sh.dirty ? ISW_SH_RESTORE : ISW_SH_DONE;
		fenykl_log_err(&isw_shlog, "stopped%s", isw_sh.dirty ? ", restoring" : "");
		return;
	}
	if (done == ISW_REQ_FIRE)
		return;	/* the shot's frames follow */
	isw_sh.t_ready = now;
	if (done == ISW_REQ_INIT && isw_retail.on) {
		isw_sh.state = ISW_SH_READY;
		fenykl_log_info(&isw_shlog, "ready: short-press Fn in live view for a %u-frame pixel-shift burst",
				isw_sh.plan->shots);
		return;
	}
	if (done == ISW_REQ_INIT) {
		isw_sh.shot_end = false;
		isw_sh.state = ISW_SH_WAIT;
		if (isw_sh.plan->burst)
			fenykl_log_info(&isw_shlog, "ready: the plugin starts a burst of %u frames in %u s: keep clear of the camera",
					isw_sh.plan->shots, ISW_FIRE_FIRST_US / 1000000u);
		else if (isw_sh.plan->fire)
			fenykl_log_info(&isw_shlog, "ready: the plugin fires shot 1 of %u in %u s: keep clear of the camera",
					isw_sh.plan->shots, ISW_FIRE_FIRST_US / 1000000u);
		else
			fenykl_log_info(&isw_shlog, "ready: take shot 1 of %u", isw_sh.plan->shots);
		return;
	}
	isw_sh.move++;
	if (isw_sh.move >= isw_sh.plan->moves) {
		isw_sh.state = ISW_SH_DONE;
		if (isw_sh.plan->shots > isw_sh.plan->moves)
			fenykl_log_info(&isw_shlog, "plan done (stock centres back): take the last shot, %u (optional)",
					isw_sh.plan->shots);
		else
			fenykl_log_info(&isw_shlog, "capture done: %u shots, stock centres back", isw_sh.plan->shots);
		return;
	}
	if (!isw_sh.plan->fire)
		fenykl_log_info(&isw_shlog, "take shot %u of %u", isw_sh.move + 1u, isw_sh.plan->shots);
}

/* A plan with fire in WAIT: the next shot once the stage is ready and the link quiet; a stop if a
   fired shot never ends. */
static void isw_fire_tick(uint32_t now, bool quiet)
{
	if (isw_sh.fired < isw_sh.shots)
		isw_sh.fired = isw_sh.shots;	/* the user took one too: do not repeat it */
	if (isw_sh.fired > isw_sh.shots) {
		if (FENYKL_TIMER_ELAPSED(isw_sh.t_fired, now) >= ISW_SHOT_WAIT_US) {
			isw_sh.state = isw_sh.dirty ? ISW_SH_RESTORE : ISW_SH_DONE;
			fenykl_log_err(&isw_shlog, "shot %u fired but not taken within %u s: stopped%s", isw_sh.fired,
				       ISW_SHOT_WAIT_US / 1000000u, isw_sh.dirty ? ", restoring" : "");
		}
		return;
	}
	if (isw_sh.fired >= isw_sh.plan->shots || isw_sh.shot_end || !quiet ||
	    FENYKL_TIMER_ELAPSED(isw_sh.t_ready, now) < (isw_sh.fired ? ISW_FIRE_GAP_US : ISW_FIRE_FIRST_US))
		return;
	isw_sh.fired++;
	isw_sh.t_fired = now;
	isw_issue(ISW_REQ_FIRE);
}

void isw_shift_tick(uint32_t now, uint32_t quiet_us, uint32_t trg)
{
	bool idle = trg == ISW_TRG_RELEASED && !isw_sh.in_shot;
	bool quiet = quiet_us >= ISW_QUIET_US && idle;
	bool quiet_fast = quiet_us >= ISW_FIRE_QUIET_US && idle;	/* plans with fire */

	if (isw_sh.state == ISW_SH_OFF || isw_sh.state == ISW_SH_DONE || isw_sh.req)
		return;
	if (isw_sh.pending)
		isw_finished(now);
	if (isw_retail.on) {
		isw_sh.camera_is = false;	/* sleep and wake, IS on and off: the retail mode carries on */
		if (isw_retail.req != isw_retail.seen && isw_sh.state != ISW_SH_READY) {
			isw_retail.seen = isw_retail.req;
			fenykl_log_info(&isw_shlog, "Fn ignored: a capture is running");
		}
	}
	if (isw_sh.camera_is && (isw_sh.state == ISW_SH_INIT || isw_sh.state == ISW_SH_WAIT)) {
		isw_sh.state = isw_sh.dirty ? ISW_SH_RESTORE : ISW_SH_DONE;
		fenykl_log_err(&isw_shlog, "camera's IS active (correction or 1C seen): experiment stopped%s",
			       isw_sh.dirty ? ", restoring" : "");
	}
	switch (isw_sh.state) {
	case ISW_SH_INIT:
		if (quiet && FENYKL_TIMER_ELAPSED(isw_sh.t0, now) >= ISW_START_US)
			isw_issue(ISW_REQ_INIT);
		break;
	case ISW_SH_WAIT:
		if (isw_sh.plan->burst) {
			if (!isw_sh.fired && quiet_fast && FENYKL_TIMER_ELAPSED(isw_sh.t_ready, now) >= ISW_FIRE_FIRST_US) {
				isw_sh.fired = 1;
				isw_burst.exposures = 0;
				isw_burst.counting = true;
				isw_issue(ISW_REQ_BURST);
			}
		} else if (isw_sh.shot_end && (isw_sh.plan->fire ? quiet_fast : quiet)) {
			isw_sh.shot_end = false;
			isw_issue(ISW_REQ_MOVE);
		} else if (isw_sh.plan->fire) {
			isw_fire_tick(now, quiet_fast);
		}
		break;
	case ISW_SH_RESTORE:
		if (quiet)
			isw_issue(ISW_REQ_RESTORE);
		break;
	case ISW_SH_READY:
		if (isw_retail.req != isw_retail.seen) {
			isw_retail.seen = isw_retail.req;
			isw_retail.t_press = now;
			isw_retail.captures++;
			fenykl_log_info(&isw_shlog, "Fn: capture %u starts in %u s", isw_retail.captures,
					ISW_RETAIL_DELAY_US / 1000000u);
			isw_issue(ISW_REQ_SETTLE);
		}
		break;
	case ISW_SH_ARMED:
		if (quiet_fast && FENYKL_TIMER_ELAPSED(isw_retail.t_press, now) >= ISW_RETAIL_DELAY_US) {
			isw_burst.exposures = 0;
			isw_burst.counting = true;
			isw_issue(ISW_REQ_BURST);
		}
		break;
	default:
		break;
	}
}
