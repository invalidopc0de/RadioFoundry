// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// NMEA 0183 position sentences (RMC, GGA, GLL, VTG, any talker: GP, GN, GL, GA, BD) for the position sources
// (docs/spec/aprs.md 6): a board GPS, or a phone / PC feeding its GPS over the USB link; and for P25 location reports
// (docs/spec/p25-location.md), which also take GLL and VTG and are built with nmea_build_gga. The checksum is required
// (not in nmea_parse_unchecked, for DMR APRS).
#ifndef RFOUNDRY_POSITION_NMEA_H
#define RFOUNDRY_POSITION_NMEA_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define NMEA_LINE_MAX		88	// 82 by the standard, a little slack

typedef enum { NMEA_NONE, NMEA_RMC, NMEA_GGA, NMEA_GLL, NMEA_VTG } nmea_kind_t;

typedef struct {
	uint8_t kind;		// nmea_kind_t
	bool fix;		// RMC / GLL status A, GGA quality > 0 (VTG: never, it has no position)
	int32_t lat, lon;	// 1e-7 degree
	uint16_t speed_kn10;	// RMC, VTG: knots x 10, 0xFFFF unknown
	uint16_t course10;	// RMC, VTG (true): degrees x 10 (0..3599), 0xFFFF unknown
	int32_t alt_dm;		// GGA: decimeters above mean sea level, INT32_MIN unknown
	uint8_t sats;		// GGA: satellites used
	uint16_t hdop10;	// GGA: horizontal dilution of precision x 10, 0xFFFF unknown
	uint32_t utc_hms;	// hhmmss
	bool utc_valid;
	uint32_t date;		// RMC: ddmmyy, 0 unknown
	bool date_valid;
} nmea_fix_t;

// One sentence ("$GPRMC,...*hh", trailing CR / LF allowed). False for a bad checksum, another sentence or a malformed
// field
bool nmea_parse(const char *s, size_t n, nmea_fix_t *out);
// The same for a sentence a link's own CRC already checked (DMR APRS on UDP 10110, docs/spec/aprs.md 8.2): the
// checksum may be left out, NULs in it are skipped, it ends at the first CR / LF
bool nmea_parse_unchecked(const uint8_t *s, size_t n, nmea_fix_t *out);

// Check a sentence's checksum and split it at the commas: f[0] is the address ("GPGSV"), each field's length in fl.
// Returns the field count (at most max), 0 for a bad sentence
uint8_t nmea_fields(const char *s, size_t n, const char **f, uint8_t *fl, uint8_t max);
// The same for any address, a proprietary sentence's included ("PP25": P, then the maker's three letters)
uint8_t nmea_fields_any(const char *s, size_t n, const char **f, uint8_t *fl, uint8_t max);
// A decimal field ("12.5") x 10^scale; false when empty or malformed
bool nmea_number(const char *s, size_t n, uint8_t scale, uint32_t *out);
// A GGA sentence ("$GPGGA,hhmmss.000,ddmm.mmmm,N,dddmm.mmmm,E,q,,,a.a,M,,,,*hh" and CR LF) for a position in 1e-7
// degree: utc_hms 0xFFFFFFFF leaves the time empty, alt_m INT32_MIN the altitude, quality 0 no fix. The length
// without a NUL, 0 when cap (at least NMEA_LINE_MAX + 1) is too small
size_t nmea_build_gga(char *out, size_t cap, int32_t lat, int32_t lon, int32_t alt_m, uint32_t utc_hms,
		      uint8_t quality);
// Any sentence with its checksum and CR LF: body is what goes between '$' and '*' ("PP25,1234,"). The length, 0
// when it doesn't fit cap
size_t nmea_build(char *out, size_t cap, const char *body);

#endif
