/*
 * iswatch: the ring of IS link chunks (iswatch_cap.h). The hooks run this in interrupt context on
 * the interrupted task's stack, so frames are filled in place in the ring: no frame-sized locals.
 */
#include "iswatch_cap.h"

/* The next free slot, or NULL (counted lost) if the ring is full. */
static struct isw_frame *isw_slot(struct isw_cap *c)
{
	if (c->w - c->r >= ISW_RING) {
		c->lost++;
		return 0;
	}
	return &c->ring[c->w % ISW_RING];
}

static void isw_head(struct isw_frame *f, unsigned int kind, uint32_t t, bool bad, uint32_t left)
{
	f->t = t;
	f->kind = (uint8_t)kind;
	f->n = (uint8_t)(left < ISW_BYTES ? left : ISW_BYTES);
	f->bad = bad ? 1 : 0;
	f->rsv = 0;
}

/* f->b: the n bytes at p, zeros after them (all zeros without p). */
static void isw_bytes(struct isw_frame *f, const volatile uint8_t *p)
{
	for (unsigned int i = 0; i < ISW_BYTES; i++)
		f->b[i] = p && i < f->n ? p[i] : 0;
}

void isw_init(struct isw_cap *c)
{
	c->w = c->r = c->lost = c->tx = c->rx = 0;
	c->open.kind = ISW_NONE;
	c->open_p = 0;
}

void isw_tx(struct isw_cap *c, uint32_t t, const volatile uint8_t *p, uint32_t left)
{
	struct isw_frame *f;

	isw_rx_close(c);
	c->tx++;
	f = isw_slot(c);
	if (!f)
		return;
	isw_head(f, ISW_TX, t, !p, left);
	isw_bytes(f, p);
	c->w++;
}

void isw_rx(struct isw_cap *c, uint32_t t, const volatile uint8_t *p, uint32_t left)
{
	isw_rx_close(c);
	c->rx++;
	isw_head(&c->open, ISW_RX, t, !p, left);
	c->open_p = p;
}

void isw_rx_close(struct isw_cap *c)
{
	struct isw_frame *f;

	if (c->open.kind != ISW_RX)
		return;
	c->open.kind = ISW_NONE;
	f = isw_slot(c);
	if (!f)
		return;
	isw_head(f, ISW_RX, c->open.t, c->open.bad, c->open.n);
	isw_bytes(f, c->open_p);
	c->w++;
}

bool isw_rx_open(const struct isw_cap *c, uint32_t *t)
{
	if (c->open.kind != ISW_RX)
		return false;
	*t = c->open.t;
	return true;
}

bool isw_pop(struct isw_cap *c, struct isw_frame *f)
{
	if (c->r == c->w)
		return false;
	*f = c->ring[c->r % ISW_RING];
	c->r++;
	return true;
}

uint32_t isw_word(const struct isw_frame *f, unsigned int i)
{
	const uint8_t *b;

	if (i >= ISW_BYTES / 4u)
		return 0;
	b = f->b + 4u * i;
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
