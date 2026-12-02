// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 text messages in user data (docs/spec/p25-data.md 10): one unconfirmed packet on the user data SAP (0), its data
// a type octet (1 to one unit, 2 to everyone), the text in 8-bit characters, and a NUL. The format as radios of
// another make send it on conventional channels; build switch CONFIG_P25_TEXT.
//
// Pure: no RTOS call; the caller sends and receives the packets (p25_data.h).
#ifndef RFOUNDRY_P25_TEXT_H
#define RFOUNDRY_P25_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define P25_TEXT_UNIT		0x01u	// the type octet: to one unit
#define P25_TEXT_ALL		0x02u	// ... to everyone
#define P25_TEXT_MAX		143	// characters we send (the UI's message length)

// The packet's data for text to one unit or (group) everyone: its length, 0 when the text is empty. Text past
// P25_TEXT_MAX is cut; out holds P25_TEXT_MAX + 2
size_t p25_text_build(uint8_t *out, bool group, const char *text);

// A packet's data as text: true when it is one (a known type, then printable characters up to a NUL or the end).
// *group: sent to everyone. text gets the characters (cut to cap - 1) and a NUL
bool p25_text_parse(const uint8_t *data, uint16_t len, bool *group, char *text, size_t cap);

#endif
