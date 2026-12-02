// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Calls heard on a P25 channel (docs/spec/p25-trunking.md 10): one row per talker and talk group, newest first, as
// "unit @ talk group". On a trunked channel the follower's heard hook (p25_follow.h) fills it with the calls to the
// groups it follows; on a conventional one the radio core, with every group call on the NAC. Build switch
// CONFIG_P25_HEARD.
//
// Pure: no RTOS call, no codeplug. Names are the radio core's to add. The caller places the table and keeps one task
// at a time in it.
#ifndef RFOUNDRY_P25_HEARD_H
#define RFOUNDRY_P25_HEARD_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"	// the row's position (CONFIG_P25_LOCATION)

#define P25_HEARD_MAX		12

// The heard hook's flags and a row's
#define P25_HEARD_ENC		0x01u	// the call is encrypted: not played
#define P25_HEARD_MISSED	0x02u	// granted on a channel this radio can't follow (TDMA, an unknown identifier)
#define P25_HEARD_OTHER		0x04u	// conventional: to a talk group the channel doesn't play

typedef struct {
	uint32_t src;		// the talker's unit ID, 0 not known yet
	uint32_t ms;		// when last heard (the caller's clock)
	uint16_t tg;		// 0: a row for a position report alone (no call heard from src)
	uint8_t flags;		// P25_HEARD_* of the latest call
#if CONFIG_P25_LOCATION
	bool pos;		// a location report gave src's position (p25-location.md 6)
	int32_t lat, lon;	// 1e-7 degree, with pos
#endif
} p25_heard_row_t;

typedef struct {
	uint16_t seq;		// moves on with every change
	uint8_t n;
	p25_heard_row_t row[P25_HEARD_MAX];	// newest first
} p25_heard_t;

void p25_heard_clear(p25_heard_t *h);
// A call to group tg from src (0: not known yet) at now. The same talker and group again moves its row to the top. A
// talker learned later (link control after a late entry) goes on the group's row that had none. src 0 refreshes the
// group's newest row: a grant update is the call in progress
void p25_heard_note(p25_heard_t *h, uint16_t tg, uint32_t src, uint8_t flags, uint32_t now);
#if CONFIG_P25_LOCATION
// A location report from src at now (docs/spec/p25-location.md 6): on src's newest row, moved to the top; without
// one, a row of its own (talk group 0) that src's next call takes over. A new row for a call of src's starts with
// the last position src reported
void p25_heard_position(p25_heard_t *h, uint32_t src, int32_t lat, int32_t lon, uint32_t now);
#endif

#endif
