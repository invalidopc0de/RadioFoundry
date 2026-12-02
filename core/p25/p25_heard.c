// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Calls heard on a P25 trunked channel (p25_heard.h, docs/spec/p25-trunking.md 10).
#include "../config.h"
#if CONFIG_P25_HEARD	// the whole file
#include "p25_heard.h"

#include <string.h>

void p25_heard_clear(p25_heard_t *h)
{
	uint16_t seq = h->seq;

	memset(h, 0, sizeof(*h));
	h->seq = (uint16_t)(seq + 1u);
}

static int find(const p25_heard_t *h, uint16_t tg, uint32_t src)
{
	for (uint8_t i = 0; i < h->n; i++)
		if (h->row[i].tg == tg && h->row[i].src == src)
			return i;
	return -1;
}

static int find_group(const p25_heard_t *h, uint16_t tg)
{
	for (uint8_t i = 0; i < h->n; i++)
		if (h->row[i].tg == tg)
			return i;
	return -1;
}

static void drop(p25_heard_t *h, int i)
{
	h->n--;
	memmove(&h->row[i], &h->row[i + 1], (size_t)(h->n - i) * sizeof(h->row[0]));
}

void p25_heard_note(p25_heard_t *h, uint16_t tg, uint32_t src, uint8_t flags, uint32_t now)
{
	int i;

	if (tg == 0)
		return;
	if (src == 0) {
		i = find_group(h, tg);
	} else {
		i = find(h, tg, src);
		int open = find(h, tg, 0);	// the group's row whose talker wasn't known: this one's call
		if (i < 0) {
			i = open;
		} else if (open >= 0) {
			drop(h, open);		// the talker has a row already: the open one was its call
			if (open < i)
				i--;
		}
	}
	p25_heard_row_t r = { 0 };

	if (i >= 0) {
		r = h->row[i];		// src 0 keeps the row's talker
	} else {
		if (h->n < P25_HEARD_MAX)
			h->n++;
		i = h->n - 1;		// a new row; with the table full, the oldest goes
	}
	memmove(&h->row[1], &h->row[0], (size_t)i * sizeof(h->row[0]));
	if (src != 0)
		r.src = src;
	r.tg = tg;
	r.ms = now;
	r.flags = flags;
	h->row[0] = r;
	h->seq++;
}
#endif
