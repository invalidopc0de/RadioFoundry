// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 text messages in user data (p25_text.h, docs/spec/p25-data.md 10).
#include "../config.h"
#if CONFIG_P25_TEXT	// the whole file
#include "p25_text.h"

#include <string.h>

size_t p25_text_build(uint8_t *out, bool group, const char *text)
{
	size_t n = strlen(text);
	if (n == 0)
		return 0;
	if (n > P25_TEXT_MAX)
		n = P25_TEXT_MAX;
	out[0] = group ? P25_TEXT_ALL : P25_TEXT_UNIT;
	memcpy(out + 1, text, n);
	out[1 + n] = '\0';
	return n + 2;
}

bool p25_text_parse(const uint8_t *data, uint16_t len, bool *group, char *text, size_t cap)
{
	if (len < 2 || cap == 0 || (data[0] != P25_TEXT_UNIT && data[0] != P25_TEXT_ALL))
		return false;
	size_t k = 0;
	for (uint16_t i = 1; i < len && data[i] != '\0'; i++) {
		uint8_t c = data[i];
		// Printable ASCII and Latin-1; a control character is not text: another use of the user data SAP
		if (c < 0x20u || c == 0x7Fu || (c >= 0x80u && c < 0xA0u))
			return false;
		if (k + 1 < cap)
			text[k++] = (char)c;
	}
	if (k == 0)
		return false;
	text[k] = '\0';
	*group = data[0] == P25_TEXT_ALL;
	return true;
}
#endif
