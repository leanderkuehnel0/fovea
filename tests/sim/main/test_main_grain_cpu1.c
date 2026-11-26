/* The main plugin's grain worker (sdk/projects/main/main_grain_cpu1.c, a cpu1_sources file) in the
   GDB simulator, with ../hooks/sim_start.S and grain_cpu1_fw.S. The worker runs as a plain call;
   the test plays CPU0 from the OlyTaskSleep mock, one step per sleep (main_grain_cpu1.h has the
   protocol). plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   the worker reports ready and its core, and leaves a request older than itself alone
     2   a request is taken and done with result DONE, between two D-cache purges, and with CPU0's
         rows the image is byte for byte main_grain_raw_apply's
     4   a request cancelled before the worker saw it is taken, done with result ABANDONED, and
         the image stays as it was
     8   the worker returns on the stop flag and clears ready
     16  the test's steps all ran */
#include <fenykl.h>
#include "../../../sdk/projects/main/main_grain_cpu1.h"
#include "../../../sdk/projects/main/main_grain_raw.h"

#define T_BUF ((uint8_t *)0x6EC00000)
#define T_REF ((uint8_t *)0x6ED00000)
#define T_H 64u
#define T_W 520u
#define T_PITCH 832u
#define T_SPLIT 38u
#define T_TEX 128u
#define T_BLACK 64u
#define T_K 205u
#define T_SEED 9u

uint32_t sim_exit_code = 99;
volatile uint32_t t_purges;
FENYKL_SHARED struct main_grain_job main_grain_job;
void main_grain_worker(void *arg);

static int8_t t_tex[T_TEX * T_TEX];
static int16_t t_nk[MAIN_GRAIN_RAW_LINE];
static struct main_grain_raw_fmt t_f = { .pack = MAIN_GRAIN_PACK_L12X16, .w = T_W,
					 .pitch = T_PITCH };
static uint32_t t_step, t_fail, t_purges0;

static uint32_t t_rand(uint32_t *s)
{
	*s ^= *s << 13;
	*s ^= *s >> 17;
	*s ^= *s << 5;
	return *s;
}

static void t_image(uint8_t *b)
{
	uint32_t s = 4242;

	for (uint32_t i = 0; i < T_PITCH * T_H; i++)
		b[i] = (i & 15u) == 15u ? 0 : (uint8_t)t_rand(&s);
}

static bool t_same(void)
{
	for (uint32_t i = 0; i < T_PITCH * T_H; i++)
		if (T_BUF[i] != T_REF[i])
			return false;
	return true;
}

static void t_post(volatile struct main_grain_job *j, uint32_t seq, uint32_t cancel)
{
	j->buf = (uint32_t)T_BUF;
	j->y0 = T_SPLIT;
	j->y1 = T_H;
	j->pack = t_f.pack;
	j->w = t_f.w;
	j->pitch = t_f.pitch;
	j->black = T_BLACK;
	j->k = T_K;
	j->tex = (uint32_t)t_tex;
	j->side = T_TEX;
	j->seed = T_SEED;
	j->cancel = cancel;
	j->req = seq;
}

/* CPU0's part, called by the OlyTaskSleep mock: the worker sleeps once per poll (the timer
   region reads 0, so never inside the work). */
void t_on_sleep(void)
{
	volatile struct main_grain_job *j = FENYKL_SHARED_PTR(main_grain_job);

	switch (t_step++) {
	case 0:	/* the first poll: request 7 was there before the worker and is not taken */
		if (!j->ready || j->core != FENYKL_CORE_ID() || j->beats != 1 || j->taken || j->done)
			t_fail |= 1;
		t_image(T_BUF);
		t_purges0 = t_purges;
		t_post(j, 8, 0);
		break;
	case 1:	/* request 8 is done: CPU0's rows, then the whole image against the reference */
		if (j->taken != 8 || j->done != 8 || j->result != MAIN_GRAIN_JOB_DONE ||
		    t_purges != t_purges0 + 2)
			t_fail |= 2;
		main_grain_raw_rows(T_BUF, &t_f, 0, T_SPLIT, T_BLACK, T_K, t_tex, T_TEX, T_SEED, t_nk);
		if (!t_same())
			t_fail |= 2;
		t_post(j, 9, 9);	/* cancelled before the worker sees it */
		break;
	case 2:
		if (j->taken != 9 || j->done != 9 || j->result != MAIN_GRAIN_JOB_ABANDONED ||
		    !t_same() || t_purges != t_purges0 + 2)
			t_fail |= 4;
		FENYKL_SHARED_PTR(fenykl_cpu1_ctl)->stop = 1;
		break;
	default:
		t_fail |= 8;	/* a poll after the stop flag */
		break;
	}
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	volatile struct main_grain_job *j = FENYKL_SHARED_PTR(main_grain_job);
	uint32_t s = 12345, k = T_K;

	(void)load_base;
	(void)image_size;
	for (uint32_t i = 0; i < T_TEX * T_TEX; i++)
		t_tex[i] = (int8_t)t_rand(&s);
	t_image(T_REF);
	main_grain_raw_apply(T_REF, &t_f, T_H, T_BLACK, T_K, t_tex, T_TEX, T_SEED);
	if (!main_grain_raw_prepare(&t_f, T_BLACK, &k, T_TEX))
		t_fail |= 2;
	t_image(T_BUF);
	t_post(j, 7, 0);
	main_grain_worker(0);
	if (j->ready)
		t_fail |= 8;
	if (t_step != 3)
		t_fail |= 16;
	sim_exit_code = t_fail;
}
