// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Tier 1 location (docs/spec/p25-location.md, TIA-102.BAJB-B): a position as NMEA 0183 text in one unconfirmed
// data packet on the Location Service SAP. p25_loc_build makes the radio's report, a GGA sentence and the P25 unit
// identifier sentence ($PP25); p25_loc_parse reads one another radio sent. Build switch CONFIG_P25_LOCATION.
//
// Pure: no RTOS call, no position service; the caller gives the position and sends the bytes (p25_data.h).
#ifndef RFOUNDRY_P25_LOC_H
#define RFOUNDRY_P25_LOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define P25_LOC_MAX		128	// the message, every sentence with its CR LF (BAJB-B 3.2.1)
#define P25_LOC_UID_MAX		8	// the $PP25 unit identifier (BAJB-B table 3)

// The radio's report: GGA (quality 1, or 0 without a fix: never sent then) and "$PP25,<unit>,". utc_hms 0xFFFFFFFF
// leaves the time empty, alt_m INT32_MIN the altitude; unit 0 leaves the $PP25 sentence out. The length, 0 when it
// doesn't fit P25_LOC_MAX
size_t p25_loc_build(uint8_t out[P25_LOC_MAX], int32_t lat, int32_t lon, int32_t alt_m, uint32_t utc_hms,
		     uint32_t unit);

// What a received report says
typedef struct {
	bool pos;		// a position: GGA, GLL or RMC with a fix
	int32_t lat, lon;	// 1e-7 degree, with pos
	int32_t alt_dm;		// GGA: decimeters above mean sea level, INT32_MIN unknown
	uint16_t speed_kn10;	// RMC, VTG: knots x 10, 0xFFFF unknown
	uint16_t course10;	// RMC, VTG: degrees x 10, 0xFFFF unknown
	uint32_t utc_hms;	// hhmmss of the position
	bool utc_valid;
	char uid[P25_LOC_UID_MAX + 1];	// $PP25's unit identifier, "" without one (a number or up to 8 characters)
	uint8_t sentences;	// sentences taken (checksum good, one of the five)
	uint8_t bad;		// lines refused: a bad checksum, a malformed field, another sentence
} p25_loc_t;

// Every line of data (sentences separated by CR LF, the last one's optional). True when it carried a position
bool p25_loc_parse(const uint8_t *data, uint16_t len, p25_loc_t *out);

// When the radio reports (docs/spec/p25-location.md 4): asked for; our transmission ended, with the setting on; the
// interval over, counted from the start (a channel taken, a scan stop: none sent for that). The two automatic triggers
// send only a position that moved, or one that didn't at most P25_LOC_REPEATS times more (BAJB-B 2.1.3.1.3)
#define P25_LOC_REPEATS		4
typedef struct {
	bool after;		// our transmission ended: a report owed if the setting says so
	bool asked;		// asked for: sent whether the position moved or not
	bool any;		// a report went since the start
	uint32_t at;		// the interval counts from here (the start, the last report, a trigger spent)
	int32_t lat, lon;	// what the last report said
	uint8_t same;		// reports since the position last changed
} p25_loc_sched_t;
enum {
	P25_LOC_WAIT,		// nothing due
	P25_LOC_SEND,		// send a report now: p25_loc_sched_sent once it is handed over (not yet: due again next time)
	P25_LOC_NO_POS,		// due, but there is no position: the triggers are spent
	P25_LOC_STALE,		// due, but the position didn't move and went often enough: the triggers are spent
};
void p25_loc_sched_begin(p25_loc_sched_t *s, uint32_t now);
static inline void p25_loc_sched_tx_end(p25_loc_sched_t *s) { s->after = true; }
static inline void p25_loc_sched_ask(p25_loc_sched_t *s) { s->asked = true; }
// after_tx, interval_min: the settings. pos: a position now (lat, lon, 1e-7 degree)
uint8_t p25_loc_sched_due(p25_loc_sched_t *s, bool after_tx, uint8_t interval_min, bool pos, int32_t lat, int32_t lon,
			  uint32_t now);
// The report due went to packet data with this position
void p25_loc_sched_sent(p25_loc_sched_t *s, int32_t lat, int32_t lon, uint32_t now);
// It can't go anywhere (no destination, refused for good): the triggers are spent
void p25_loc_sched_drop(p25_loc_sched_t *s, uint32_t now);

#endif
