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

#if CONFIG_P25_LOCATION
	if (i < 0 && src != 0)
		i = find(h, 0, src);	// a row src's position report made: the call takes it over
#endif
	if (i >= 0) {
		r = h->row[i];		// src 0 keeps the row's talker
	} else {
#if CONFIG_P25_LOCATION
		// src's last position, where another row has it
		for (uint8_t k = 0; src != 0 && k < h->n; k++) {
			if (h->row[k].src == src && h->row[k].pos) {
				r.pos = true;
				r.lat = h->row[k].lat;
				r.lon = h->row[k].lon;
				break;
			}
		}
#endif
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

#if CONFIG_P25_LOCATION
void p25_heard_position(p25_heard_t *h, uint32_t src, int32_t lat, int32_t lon, uint32_t now)
{
	if (src == 0)
		return;
	int i = -1;
	for (uint8_t k = 0; k < h->n && i < 0; k++)
		if (h->row[k].src == src)
			i = k;		// src's newest row
	p25_heard_row_t r = { 0 };
	if (i >= 0) {
		r = h->row[i];
	} else {
		r.src = src;	// talk group 0: no call of src's heard
		if (h->n < P25_HEARD_MAX)
			h->n++;
		i = h->n - 1;
	}
	memmove(&h->row[1], &h->row[0], (size_t)i * sizeof(h->row[0]));
	r.pos = true;
	r.lat = lat;
	r.lon = lon;
	r.ms = now;
	h->row[0] = r;
	h->seq++;
}
#endif
#endif
