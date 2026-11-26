/*
 * iswatch: the ring of IS link chunks (iswatch_cap.c). Pure code, simulator-tested
 * (tests/sim/iswatch/test_iswatch_cap.c): no firmware calls. The hooks pass the time and the
 * chunk's data; the caller masks interrupts around every call that touches a struct isw_cap.
 */
#ifndef ISWATCH_CAP_H
#define ISWATCH_CAP_H

#include <stdbool.h>
#include <stdint.h>

#define ISW_BYTES 16u	/* a bc_scpu chunk moves at most 16 bytes */
#define ISW_RING 64u	/* frames; a power of two */

enum isw_kind { ISW_NONE, ISW_TX, ISW_RX };

struct isw_frame {
	uint32_t t;		/* timer (us) when the chunk started */
	uint8_t kind;		/* enum isw_kind */
	uint8_t n;		/* bytes the chunk moves: min(16, left) */
	uint8_t bad;		/* 1: the data pointer was not in DRAM, no bytes copied */
	uint8_t rsv;
	uint8_t b[ISW_BYTES];	/* the bytes; 0 past n */
};

struct isw_cap {
	uint32_t w, r;		/* frames pushed, frames popped */
	uint32_t lost;		/* frames refused because the ring was full */
	uint32_t tx, rx;	/* chunks seen */
	struct isw_frame open;	/* the RX chunk in flight (open.kind == ISW_RX) */
	const volatile uint8_t *open_p;	/* where its bytes arrive */
	struct isw_frame ring[ISW_RING];
};

void isw_init(struct isw_cap *c);

/* A TX chunk of min(16, left) bytes at p (NULL: not readable): its bytes are copied now, before the
   send. An RX chunk still open is closed first, so frames keep their order. */
void isw_tx(struct isw_cap *c, uint32_t t, const volatile uint8_t *p, uint32_t left);

/* An RX chunk into p (NULL: not readable): its bytes arrive later, so it stays open until
   isw_rx_close. An RX chunk still open is closed first. */
void isw_rx(struct isw_cap *c, uint32_t t, const volatile uint8_t *p, uint32_t left);

/* Copies the open RX chunk's bytes into the ring; nothing if none is open. */
void isw_rx_close(struct isw_cap *c);

/* true while an RX chunk is open; *t its start. */
bool isw_rx_open(const struct isw_cap *c, uint32_t *t);

/* The oldest frame into *f; false if the ring is empty. */
bool isw_pop(struct isw_cap *c, struct isw_frame *f);

/* Bytes 4i..4i+3 of f as a big-endian word, so that %08x prints them in wire order. */
uint32_t isw_word(const struct isw_frame *f, unsigned int i);

#endif
