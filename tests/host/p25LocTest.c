// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Tier 1 location (core/p25/p25_loc.c, docs/spec/p25-location.md 3): the radio's report built (GGA and $PP25,
// within 128 octets) and read back; reports as other radios may send them: the minimum GGA, GLL with VTG, RMC, the
// unit identifier with user data, lines without CR LF; bad checksums, other sentences and noise refused.
#include <stdio.h>
#include <string.h>

#include "p25/p25_loc.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool parse_str(const char *s, p25_loc_t *o)
{
	return p25_loc_parse((const uint8_t *)s, (uint16_t)strlen(s), o);
}

static void testBuild(void)
{
	uint8_t m[P25_LOC_MAX];
	p25_loc_t o;
	size_t n = p25_loc_build(m, 481173000, 115166666, 545, 123519, 1234567);
	const char *want = "$GPGGA,123519.000,4807.0380,N,01131.0000,E,1,,,545.0,M,,,,*2A\r\n$PP25,1234567,*37\r\n";
	CHECK(n == strlen(want) && memcmp(m, want, n) == 0, "built: %.*s", (int)n, (const char *)m);
	CHECK(n <= P25_LOC_MAX, "within the packet: %zu", n);
	CHECK(p25_loc_parse(m, (uint16_t)n, &o) && o.lat == 481173000 && o.lon == 115166666 && o.alt_dm == 5450 &&
	      o.utc_valid && o.utc_hms == 123519 && strcmp(o.uid, "1234567") == 0 && o.sentences == 2 && o.bad == 0,
	      "read back: %d %d uid %s", o.lat, o.lon, o.uid);
	// No unit: the position alone; no time and no altitude: empty fields
	n = p25_loc_build(m, -339999999, -1511999999, INT32_MIN, 0xFFFFFFFFu, 0);
	CHECK(n > 0 && memmem(m, n, "PP25", 4) == NULL && p25_loc_parse(m, (uint16_t)n, &o) && o.uid[0] == '\0' &&
	      !o.utc_valid && o.alt_dm == INT32_MIN && o.lat == -340000000, "no unit: %.*s", (int)n, (const char *)m);
	// A unit ID past 8 digits doesn't fit the field: left out
	n = p25_loc_build(m, 1, 1, 0, 0, 123456789u);
	CHECK(n > 0 && memmem(m, n, "PP25", 4) == NULL, "long unit left out");
}

static void testOthers(void)
{
	p25_loc_t o;
	// The minimum GGA a sender may send (BAJB-B table 2): time, position, quality, altitude
	CHECK(parse_str("$GPGGA,225444.000,4916.4500,N,12311.1200,W,1,,,12.5,M,,,,*0C\r\n", &o) && o.pos &&
	      o.lat == 492741666 && o.lon == -1231853333 && o.alt_dm == 125, "minimum gga %d %d %d bad %u", o.lat,
	      o.lon, o.alt_dm, o.bad);
	// GLL for the position, VTG for course and speed, the unit with user data, the last line without CR LF
	CHECK(parse_str("$GPGLL,4916.45,N,12311.12,W,225444,A,*1D\r\n$GPVTG,054.7,T,034.4,M,005.5,N,010.2,K*48\r\n"
			"$PP25,ENGINE7,Station 4*70", &o), "gll vtg pp25");
	CHECK(o.lat == 492741666 && o.course10 == 547 && o.speed_kn10 == 55 && strcmp(o.uid, "ENGINE7") == 0 &&
	      o.sentences == 3, "fields: course %u speed %u uid %s n %u bad %u", o.course10, o.speed_kn10, o.uid,
	      o.sentences, o.bad);
	// RMC alone
	CHECK(parse_str("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A", &o) &&
	      o.lat == 481173000 && o.speed_kn10 == 224, "rmc");
	// A fix lost: no position (the sentence is read)
	CHECK(!parse_str("$GNRMC,000000,V,,,,,,,010120,,,N*4F\r\n", &o) && o.sentences == 1 && o.bad == 0, "no fix");
	// A bad checksum, another sentence, noise: nothing taken, counted
	CHECK(!parse_str("$GPGGA,225444.000,4916.4500,N,12311.1200,W,1,,,12.5,M,,,,*0D\r\n", &o) && o.bad == 1,
	      "bad checksum");
	CHECK(!parse_str("$GPGSV,1,1,00*79\r\n", &o) && o.bad == 1 && o.sentences == 0, "other sentence");
	CHECK(!parse_str("hello\r\n\r\n", &o) && o.bad == 0 && o.sentences == 0, "no sentence");
	CHECK(!p25_loc_parse((const uint8_t *)"", 0, &o), "empty");
	// A good line after a bad one is still taken; a unit identifier longer than 8 is cut
	CHECK(parse_str("$GPGSV,1,1,00*78\r\n$GPGLL,4916.45,N,12311.12,W,225444,A,*1D\r\n$PP25,ABCDEFGHIJ,*0C\r\n",
			&o) && o.bad == 1 && strcmp(o.uid, "ABCDEFGH") == 0, "after a bad line: uid %s bad %u", o.uid, o.bad);
	// A unit identifier alone: no position
	CHECK(!parse_str("$PP25,1234567,*37\r\n", &o) && strcmp(o.uid, "1234567") == 0, "uid alone");
}

// When reports go (p25_loc_sched_*, p25-location.md 4)
static void testSched(void)
{
	p25_loc_sched_t s;
	uint32_t t = 1000;
	const int32_t A = 337490000, B = -843880000;

	p25_loc_sched_begin(&s, t);
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t) == P25_LOC_WAIT, "nothing due at the start");
	// Our transmission ended: one report, with the setting on
	p25_loc_sched_tx_end(&s);
	CHECK(p25_loc_sched_due(&s, false, 0, true, A, B, t) == P25_LOC_WAIT, "setting off: owed nothing");
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t) == P25_LOC_WAIT, "and not owed later");
	p25_loc_sched_tx_end(&s);
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t) == P25_LOC_SEND, "after a transmission");
	// Not handed over yet: due again
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 10) == P25_LOC_SEND, "still due until sent");
	p25_loc_sched_sent(&s, A, B, t + 10);
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 20) == P25_LOC_WAIT, "sent: nothing due");
	// The same position after more transmissions: four more times, then not
	for (int k = 0; k < P25_LOC_REPEATS; k++) {
		p25_loc_sched_tx_end(&s);
		CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 30) == P25_LOC_SEND, "repeat %d", k);
		p25_loc_sched_sent(&s, A, B, t + 30);
	}
	p25_loc_sched_tx_end(&s);
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 40) == P25_LOC_STALE, "stale: not sent");
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 50) == P25_LOC_WAIT, "and spent");
	// Asked for: sent anyway
	p25_loc_sched_ask(&s);
	CHECK(p25_loc_sched_due(&s, false, 0, true, A, B, t + 60) == P25_LOC_SEND, "asked: sent even stale");
	p25_loc_sched_sent(&s, A, B, t + 60);
	// Moved: sent, the count starts over
	p25_loc_sched_tx_end(&s);
	CHECK(p25_loc_sched_due(&s, true, 0, true, A + 1000, B, t + 70) == P25_LOC_SEND, "moved");
	p25_loc_sched_sent(&s, A + 1000, B, t + 70);
	CHECK(s.same == 0, "count starts over: %u", s.same);
	// No position: the trigger is spent, nothing waits for one
	p25_loc_sched_tx_end(&s);
	CHECK(p25_loc_sched_due(&s, true, 0, false, 0, 0, t + 80) == P25_LOC_NO_POS, "no position");
	CHECK(p25_loc_sched_due(&s, true, 0, true, A, B, t + 90) == P25_LOC_WAIT, "spent");

	// The interval: from the start, then from each report
	t = 50000;
	p25_loc_sched_begin(&s, t);
	CHECK(p25_loc_sched_due(&s, false, 2, true, A, B, t + 119999) == P25_LOC_WAIT, "not before 2 min");
	CHECK(p25_loc_sched_due(&s, false, 2, true, A, B, t + 120000) == P25_LOC_SEND, "at 2 min");
	p25_loc_sched_sent(&s, A, B, t + 120500);
	CHECK(p25_loc_sched_due(&s, false, 2, true, A, B, t + 240000) == P25_LOC_WAIT, "counted from the report");
	CHECK(p25_loc_sched_due(&s, false, 2, true, A, B, t + 240500) == P25_LOC_SEND, "2 min after it");
	// A wrapping clock
	p25_loc_sched_begin(&s, 0xFFFFF000u);
	CHECK(p25_loc_sched_due(&s, false, 1, true, A, B, 0x0000D000u) == P25_LOC_WAIT, "wrap: 57.3 s");
	CHECK(p25_loc_sched_due(&s, false, 1, true, A, B, 0x0000E000u) == P25_LOC_SEND, "wrap: 61.4 s");
	// A report dropped (nowhere to go): spent, the interval counts from then
	p25_loc_sched_drop(&s, 0x0000E000u);
	CHECK(p25_loc_sched_due(&s, false, 1, true, A, B, 0x0000E100u) == P25_LOC_WAIT && !s.any, "dropped");
}

int main(void)
{
	testBuild();
	testOthers();
	testSched();
	printf("p25LocTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
