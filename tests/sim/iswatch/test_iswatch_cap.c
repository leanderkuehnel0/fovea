/* The IS link watch's capture ring (sdk/projects/iswatch/iswatch_cap.c) in the GDB simulator, with
   ../hooks/sim_start.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   a TX chunk copies min(16, left) bytes at once; isw_word packs them big-endian; zeros past n
     2   an RX chunk's bytes are read when it is closed, not when it starts
     4   a new chunk closes an open RX first: frames keep wire order and their start times
     8   a full ring refuses new frames and counts them lost; the oldest are kept in order
     16  a chunk without readable data is marked bad and copies nothing (TX and RX)
     32  isw_rx_open reports the open RX and its start; closing without an open RX does nothing
     64  tx/rx count every chunk, also the ones the ring lost
     128 the counters run past many ring lengths without reordering or losing frames */
#include <stdint.h>
#include "../../../sdk/projects/iswatch/iswatch_cap.h"

uint32_t sim_exit_code = 99;

static struct isw_cap t_cap;
static uint8_t t_buf[40];

static void t_fill(uint8_t base)
{
	for (unsigned int i = 0; i < sizeof t_buf; i++)
		t_buf[i] = (uint8_t)(base + i);
}

static int t_frame(const struct isw_frame *f, unsigned int kind, uint32_t t, unsigned int n,
		   uint8_t base)
{
	if (f->kind != kind || f->t != t || f->n != n || f->bad)
		return 0;
	for (unsigned int i = 0; i < ISW_BYTES; i++)
		if (f->b[i] != (i < n ? (uint8_t)(base + i) : 0))
			return 0;
	return 1;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct isw_frame f;
	uint32_t t;
	int fail = 0;

	(void)load_base;
	(void)image_size;

	/* 1 */
	isw_init(&t_cap);
	t_fill(0x10);
	isw_tx(&t_cap, 100, t_buf, 6);
	t_fill(0x80);	/* changed after the hook: the frame keeps the bytes it saw */
	isw_tx(&t_cap, 200, t_buf, 40);
	if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_TX, 100, 6, 0x10) ||
	    isw_word(&f, 0) != 0x10111213u || isw_word(&f, 1) != 0x14150000u ||
	    isw_word(&f, 2) != 0 || isw_word(&f, 4) != 0)
		fail |= 1;
	if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_TX, 200, 16, 0x80) ||
	    isw_word(&f, 3) != 0x8c8d8e8fu || isw_pop(&t_cap, &f))
		fail |= 1;

	/* 2 */
	isw_init(&t_cap);
	t_fill(0x20);
	isw_rx(&t_cap, 300, t_buf, 5);
	if (isw_pop(&t_cap, &f))
		fail |= 2;
	t_fill(0x40);	/* the reply arrives */
	isw_rx_close(&t_cap);
	if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_RX, 300, 5, 0x40))
		fail |= 2;

	/* 4 */
	isw_init(&t_cap);
	t_fill(0x30);
	isw_rx(&t_cap, 400, t_buf, 3);
	t_fill(0x50);
	isw_tx(&t_cap, 450, t_buf + 8, 2);	/* closes the RX first, with the bytes there now */
	isw_rx(&t_cap, 500, t_buf, 16);
	isw_rx(&t_cap, 520, t_buf + 4, 4);	/* closes the first */
	isw_rx_close(&t_cap);
	if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_RX, 400, 3, 0x50) ||
	    !isw_pop(&t_cap, &f) || !t_frame(&f, ISW_TX, 450, 2, 0x58) ||
	    !isw_pop(&t_cap, &f) || !t_frame(&f, ISW_RX, 500, 16, 0x50) ||
	    !isw_pop(&t_cap, &f) || !t_frame(&f, ISW_RX, 520, 4, 0x54) || isw_pop(&t_cap, &f))
		fail |= 4;

	/* 8, 64 */
	isw_init(&t_cap);
	t_fill(0);
	for (unsigned int i = 0; i < ISW_RING + 5; i++)
		isw_tx(&t_cap, 1000 + i, t_buf + (i & 7), 1);
	isw_rx(&t_cap, 2000, t_buf, 1);
	isw_rx_close(&t_cap);
	if (t_cap.lost != 6 || t_cap.tx != ISW_RING + 5 || t_cap.rx != 1)
		fail |= t_cap.lost != 6 ? 8 : 64;
	for (unsigned int i = 0; i < ISW_RING; i++)
		if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_TX, 1000 + i, 1, (uint8_t)(i & 7)))
			fail |= 8;
	if (isw_pop(&t_cap, &f))
		fail |= 8;

	/* 16 */
	isw_init(&t_cap);
	isw_tx(&t_cap, 10, 0, 7);
	isw_rx(&t_cap, 20, 0, 30);
	isw_rx_close(&t_cap);
	if (!isw_pop(&t_cap, &f) || f.kind != ISW_TX || !f.bad || f.n != 7 || isw_word(&f, 0) ||
	    !isw_pop(&t_cap, &f) || f.kind != ISW_RX || !f.bad || f.n != 16 || isw_word(&f, 3))
		fail |= 16;

	/* 32 */
	isw_init(&t_cap);
	t = 0;
	isw_rx_close(&t_cap);
	if (isw_rx_open(&t_cap, &t) || isw_pop(&t_cap, &f))
		fail |= 32;
	isw_rx(&t_cap, 0x3FFFFFF0u, t_buf, 2);
	if (!isw_rx_open(&t_cap, &t) || t != 0x3FFFFFF0u)
		fail |= 32;
	isw_rx_close(&t_cap);
	if (isw_rx_open(&t_cap, &t))
		fail |= 32;

	/* 128 */
	isw_init(&t_cap);
	t_fill(0);
	for (unsigned int i = 0; i < 5u * ISW_RING + 3u; i++) {
		isw_tx(&t_cap, i, t_buf + (i & 15), 1);
		if (!isw_pop(&t_cap, &f) || !t_frame(&f, ISW_TX, i, 1, (uint8_t)(i & 15)))
			fail |= 128;
	}
	if (t_cap.lost || isw_pop(&t_cap, &f))
		fail |= 128;

	sim_exit_code = (uint32_t)fail;
}
