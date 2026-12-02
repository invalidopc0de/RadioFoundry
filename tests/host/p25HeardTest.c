// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Calls heard on a P25 trunked channel (core/p25/p25_heard.c): one row per talker and talk group, newest first, a
// talker learned late going on its group's open row, grant updates refreshing the call in progress, the oldest row
// dropped when the table is full.
#include <stdio.h>
#include <string.h>

#include "p25/p25_heard.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool row_is(const p25_heard_t *h, unsigned i, uint16_t tg, uint32_t src, uint8_t flags, uint32_t ms)
{
	return i < h->n && h->row[i].tg == tg && h->row[i].src == src && h->row[i].flags == flags && h->row[i].ms == ms;
}

static void testOrder(void)
{
	static p25_heard_t h;
	uint16_t seq;

	p25_heard_clear(&h);
	CHECK(h.n == 0, "cleared: empty");
	seq = h.seq;
	p25_heard_note(&h, 201, 1001, 0, 10);
	CHECK(h.n == 1 && row_is(&h, 0, 201, 1001, 0, 10) && h.seq != seq, "first call");
	p25_heard_note(&h, 202, 1002, 0, 20);
	p25_heard_note(&h, 201, 1003, 0, 30);
	CHECK(h.n == 3 && row_is(&h, 0, 201, 1003, 0, 30) && row_is(&h, 1, 202, 1002, 0, 20) &&
	      row_is(&h, 2, 201, 1001, 0, 10), "a row per talker and group, newest first");
	// The same talker and group again: to the top, not repeated; its flags are the latest call's
	p25_heard_note(&h, 201, 1001, P25_HEARD_ENC, 40);
	CHECK(h.n == 3 && row_is(&h, 0, 201, 1001, P25_HEARD_ENC, 40) && row_is(&h, 1, 201, 1003, 0, 30) &&
	      row_is(&h, 2, 202, 1002, 0, 20), "the same again moves to the top: n %u", h.n);
	// Group 0 is no call
	seq = h.seq;
	p25_heard_note(&h, 0, 1, 0, 50);
	CHECK(h.n == 3 && h.seq == seq, "talk group 0 ignored");
	// Cleared: empty, and the change is seen
	p25_heard_clear(&h);
	CHECK(h.n == 0 && h.seq != seq, "cleared again");
}

static void testLateTalker(void)
{
	static p25_heard_t h;

	p25_heard_clear(&h);
	// A call followed on a grant update: the talker isn't known
	p25_heard_note(&h, 300, 0, 0, 10);
	CHECK(h.n == 1 && row_is(&h, 0, 300, 0, 0, 10), "open row");
	// Its link control names the talker: the same row
	p25_heard_note(&h, 300, 4444, 0, 12);
	CHECK(h.n == 1 && row_is(&h, 0, 300, 4444, 0, 12), "talker learned on the open row: n %u", h.n);
	// Updates of the call in progress refresh it and keep its talker
	p25_heard_note(&h, 300, 0, 0, 14);
	CHECK(h.n == 1 && row_is(&h, 0, 300, 4444, 0, 14), "update refreshes the newest row of the group");
	// Another group's update with no row yet: an open row of its own
	p25_heard_note(&h, 301, 0, P25_HEARD_MISSED, 16);
	CHECK(h.n == 2 && row_is(&h, 0, 301, 0, P25_HEARD_MISSED, 16), "update of a new group");
	// An update refreshes the group's newest row, wherever it is
	p25_heard_note(&h, 300, 0, 0, 18);
	CHECK(h.n == 2 && row_is(&h, 0, 300, 4444, 0, 18) && row_is(&h, 1, 301, 0, P25_HEARD_MISSED, 16), "update to top");
	// A talker who has a row already, learned for an open row: the open row goes, the talker's comes up
	p25_heard_note(&h, 302, 5555, 0, 20);
	p25_heard_note(&h, 302, 0, 0, 22);	// refreshes 5555's row (the group's newest)
	CHECK(h.n == 3 && row_is(&h, 0, 302, 5555, 0, 22), "update keeps the talker");
	p25_heard_note(&h, 303, 0, 0, 24);
	p25_heard_note(&h, 303, 7777, 0, 25);
	p25_heard_note(&h, 303, 0, 0, 26);
	CHECK(h.n == 4 && row_is(&h, 0, 303, 7777, 0, 26), "group 303: one row");
	// Group 301's open row, then its talker turns out to be one already listed for 301
	p25_heard_note(&h, 301, 6666, 0, 28);
	CHECK(h.n == 4 && row_is(&h, 0, 301, 6666, 0, 28), "open row of 301 named");
	p25_heard_note(&h, 301, 0, 0, 30);	// a new call of 301 on an update: refreshes 6666's row
	p25_heard_note(&h, 301, 8888, 0, 32);	// another talker: a row of its own
	CHECK(h.n == 5 && row_is(&h, 0, 301, 8888, 0, 32) && row_is(&h, 1, 301, 6666, 0, 30), "two talkers on 301");
	unsigned open = 0;
	for (unsigned i = 0; i < h.n; i++)
		open += h.row[i].src == 0;
	CHECK(open == 0, "no open row left: %u", open);
}

// An open row of a group beside the talker's own row of it: an open row only comes while the group has no row, so this
// is a table made by hand. The talker named: its row comes up and the open one goes
static void testOpenRowMerge(void)
{
	static p25_heard_t h;

	p25_heard_clear(&h);
	p25_heard_note(&h, 500, 77, 0, 1);
	p25_heard_note(&h, 501, 78, 0, 2);
	h.row[0].tg = 500;
	h.row[0].src = 0;	// rows: 500/open, 500/77
	p25_heard_note(&h, 500, 77, 0, 3);
	CHECK(h.n == 1 && row_is(&h, 0, 500, 77, 0, 3), "open row dropped for the talker's own: n %u", h.n);
	// The same with the talker's row first
	p25_heard_clear(&h);
	p25_heard_note(&h, 500, 0, 0, 1);
	p25_heard_note(&h, 502, 79, 0, 2);
	h.row[0].tg = 500;
	h.row[0].src = 77;	// rows: 500/77, 500/open
	p25_heard_note(&h, 503, 80, 0, 3);	// rows: 503/80, 500/77, 500/open
	p25_heard_note(&h, 500, 77, 0, 4);
	CHECK(h.n == 2 && row_is(&h, 0, 500, 77, 0, 4) && row_is(&h, 1, 503, 80, 0, 3), "open row after it dropped: n %u", h.n);
}

static void testFull(void)
{
	static p25_heard_t h;

	p25_heard_clear(&h);
	for (unsigned i = 0; i < P25_HEARD_MAX + 3; i++)
		p25_heard_note(&h, (uint16_t)(100 + i), 1000 + i, 0, i);
	CHECK(h.n == P25_HEARD_MAX, "full: %u rows", h.n);
	CHECK(row_is(&h, 0, 100 + P25_HEARD_MAX + 2, 1000 + P25_HEARD_MAX + 2, 0, P25_HEARD_MAX + 2), "newest first");
	CHECK(row_is(&h, P25_HEARD_MAX - 1, 103, 1003, 0, 3), "the oldest three dropped");
	// A listed row coming up again in a full table drops nothing
	p25_heard_note(&h, 103, 1003, 0, 99);
	CHECK(h.n == P25_HEARD_MAX && row_is(&h, 0, 103, 1003, 0, 99) && row_is(&h, P25_HEARD_MAX - 1, 104, 1004, 0, 4),
	      "an old row to the top in a full table");
}

#if CONFIG_P25_LOCATION
// Positions from location reports (p25-location.md 6)
static void testPosition(void)
{
	static p25_heard_t h;

	p25_heard_clear(&h);
	p25_heard_note(&h, 201, 1001, 0, 10);
	p25_heard_note(&h, 202, 1002, 0, 20);
	// On the talker's newest row, moved to the top
	p25_heard_position(&h, 1001, 100, 200, 30);
	CHECK(h.n == 2 && h.row[0].src == 1001 && h.row[0].tg == 201 && h.row[0].pos && h.row[0].lat == 100 &&
	      h.row[0].lon == 200 && h.row[0].ms == 30, "on the call's row");
	// No call of the talker's: a row of its own, talk group 0
	p25_heard_position(&h, 1003, 300, 400, 40);
	CHECK(h.n == 3 && h.row[0].src == 1003 && h.row[0].tg == 0 && h.row[0].pos, "a row of its own");
	// ... which the talker's call takes over, keeping the position
	p25_heard_note(&h, 205, 1003, 0, 50);
	CHECK(h.n == 3 && h.row[0].src == 1003 && h.row[0].tg == 205 && h.row[0].pos && h.row[0].lat == 300,
	      "the call takes it over: n %u", h.n);
	// A new row for a talker who reported: starts with the last position
	p25_heard_note(&h, 206, 1001, 0, 60);
	CHECK(h.n == 4 && h.row[0].tg == 206 && h.row[0].pos && h.row[0].lat == 100, "a new row starts with it");
	// A talker never reported: no position
	p25_heard_note(&h, 207, 1009, 0, 70);
	CHECK(!h.row[0].pos, "none reported");
	// Talker 0 isn't one
	uint16_t seq = h.seq;
	p25_heard_position(&h, 0, 1, 1, 80);
	CHECK(h.seq == seq && h.n == 5, "src 0 ignored");
}
#endif

int main(void)
{
	testOrder();
	testLateTalker();
	testOpenRowMerge();
	testFull();
#if CONFIG_P25_LOCATION
	testPosition();
#endif
	printf("p25HeardTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
