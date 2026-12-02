// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Tier 1 location (p25_loc.h, docs/spec/p25-location.md 3).
#include "../config.h"
#if CONFIG_P25_LOCATION	// the whole file
#include "p25_loc.h"

#include <string.h>

#include "position/nmea.h"

size_t p25_loc_build(uint8_t out[P25_LOC_MAX], int32_t lat, int32_t lon, int32_t alt_m, uint32_t utc_hms,
		     uint32_t unit)
{
	char line[NMEA_LINE_MAX + 1];
	size_t n = nmea_build_gga(line, sizeof line, lat, lon, alt_m, utc_hms, 1);
	if (n == 0 || n > P25_LOC_MAX)
		return 0;
	memcpy(out, line, n);
	if (unit == 0)
		return n;
	// "$PP25,<unit>," (no user data): the unit as decimal digits, 7 at most for a P25 unit ID
	char body[6 + 10 + 2];
	size_t k = 0;
	memcpy(body, "PP25,", 5);
	k = 5;
	char d[10];
	size_t nd = 0;
	do {
		d[nd++] = (char)('0' + unit % 10u);
		unit /= 10u;
	} while (unit != 0u && nd < sizeof d);
	if (nd > P25_LOC_UID_MAX)
		return n;	// longer than the field takes: the position alone
	while (nd > 0)
		body[k++] = d[--nd];
	body[k++] = ',';
	body[k] = '\0';
	size_t m = nmea_build(line, sizeof line, body);
	if (m == 0 || n + m > P25_LOC_MAX)
		return n;
	memcpy(out + n, line, m);
	return n + m;
}

static void take(p25_loc_t *out, const nmea_fix_t *f)
{
	if (f->fix && (f->kind == NMEA_GGA || f->kind == NMEA_GLL || f->kind == NMEA_RMC)) {
		out->pos = true;
		out->lat = f->lat;
		out->lon = f->lon;
	}
	if (f->kind == NMEA_GGA && f->alt_dm != INT32_MIN)
		out->alt_dm = f->alt_dm;
	if (f->speed_kn10 != 0xFFFFu)
		out->speed_kn10 = f->speed_kn10;
	if (f->course10 != 0xFFFFu)
		out->course10 = f->course10;
	if (f->utc_valid && !out->utc_valid) {
		out->utc_hms = f->utc_hms;
		out->utc_valid = true;
	}
}

// "$PP25,<uid>,<user data>*hh": the unit identifier, if the line is one
static bool take_uid(p25_loc_t *out, const char *s, size_t n)
{
	const char *f[4];
	uint8_t fl[4];
	uint8_t nf = nmea_fields_any(s, n, f, fl, 4);
	if (nf < 2 || fl[0] != 4 || memcmp(f[0], "PP25", 4) != 0)
		return false;
	uint8_t l = fl[1] < P25_LOC_UID_MAX ? fl[1] : P25_LOC_UID_MAX;
	for (uint8_t i = 0; i < l; i++) {
		char c = f[1][i];
		out->uid[i] = c >= ' ' && c <= '~' ? c : '?';
	}
	out->uid[l] = '\0';
	return true;
}

bool p25_loc_parse(const uint8_t *data, uint16_t len, p25_loc_t *out)
{
	memset(out, 0, sizeof(*out));
	out->alt_dm = INT32_MIN;
	out->speed_kn10 = 0xFFFFu;
	out->course10 = 0xFFFFu;
	uint16_t i = 0;
	while (i < len) {
		// One line: from a '$' to CR, LF or the end (the five-letter address is checked by nmea_fields)
		while (i < len && data[i] != '$')
			i++;
		uint16_t s = i;
		while (i < len && data[i] != '\r' && data[i] != '\n')
			i++;
		if (s >= len)
			break;
		const char *line = (const char *)data + s;
		size_t n = (size_t)(i - s);
		nmea_fix_t f;
		if (nmea_parse(line, n, &f)) {
			take(out, &f);
			out->sentences++;
		} else if (take_uid(out, line, n)) {
			out->sentences++;
		} else {
			out->bad++;
		}
	}
	return out->pos;
}

void p25_loc_sched_begin(p25_loc_sched_t *s, uint32_t now)
{
	memset(s, 0, sizeof(*s));
	s->at = now;
}

void p25_loc_sched_drop(p25_loc_sched_t *s, uint32_t now)
{
	s->asked = s->after = false;
	s->at = now;
}

static bool moved(const p25_loc_sched_t *s, int32_t lat, int32_t lon)
{
	return !s->any || lat != s->lat || lon != s->lon;
}

uint8_t p25_loc_sched_due(p25_loc_sched_t *s, bool after_tx, uint8_t interval_min, bool pos, int32_t lat, int32_t lon,
			  uint32_t now)
{
	if (!after_tx)
		s->after = false;	// a transmission while the setting was off owes nothing
	bool every = interval_min != 0 && now - s->at >= (uint32_t)interval_min * 60000u;
	if (!s->asked && !s->after && !every)
		return P25_LOC_WAIT;
	if (!pos) {
		p25_loc_sched_drop(s, now);
		return P25_LOC_NO_POS;
	}
	if (!s->asked && !moved(s, lat, lon) && s->same >= P25_LOC_REPEATS) {
		p25_loc_sched_drop(s, now);
		return P25_LOC_STALE;
	}
	return P25_LOC_SEND;
}

void p25_loc_sched_sent(p25_loc_sched_t *s, int32_t lat, int32_t lon, uint32_t now)
{
	s->same = moved(s, lat, lon) ? 0u : (uint8_t)(s->same + 1u);
	s->any = true;
	s->lat = lat;
	s->lon = lon;
	p25_loc_sched_drop(s, now);
}
#endif
