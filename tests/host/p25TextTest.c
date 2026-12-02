// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 text messages in user data (core/p25/p25_text.c, docs/spec/p25-data.md 10): built as radios of another make send
// them (the two received on the air, docs/spec/p25-data.md 10), read back; other user data refused.
#include <stdio.h>
#include <string.h>

#include "p25/p25_text.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
	// The two received on the air: "HELLO 123" to one unit, then to everyone
	static const uint8_t unit[] = { 0x01, 0x48, 0x45, 0x4c, 0x4c, 0x4f, 0x20, 0x31, 0x32, 0x33, 0x00 };
	static const uint8_t all[] = { 0x02, 0x48, 0x45, 0x4c, 0x4c, 0x4f, 0x20, 0x31, 0x32, 0x33, 0x00 };
	uint8_t b[P25_TEXT_MAX + 2];
	char t[P25_TEXT_MAX + 1];
	bool group = true;

	size_t n = p25_text_build(b, false, "HELLO 123");
	CHECK(n == sizeof unit && memcmp(b, unit, n) == 0, "built to a unit: %zu", n);
	n = p25_text_build(b, true, "HELLO 123");
	CHECK(n == sizeof all && memcmp(b, all, n) == 0, "built to everyone");
	CHECK(p25_text_parse(unit, sizeof unit, &group, t, sizeof t) && !group && strcmp(t, "HELLO 123") == 0, "read: unit");
	CHECK(p25_text_parse(all, sizeof all, &group, t, sizeof t) && group && strcmp(t, "HELLO 123") == 0, "read: all");
	// No NUL at the end: the text to the end of the data
	CHECK(p25_text_parse(unit, sizeof unit - 1, &group, t, sizeof t) && strcmp(t, "HELLO 123") == 0, "no NUL");
	// Latin-1 kept
	static const uint8_t latin[] = { 0x01, 'S', 0xE9, 'a', 0x00 };
	CHECK(p25_text_parse(latin, sizeof latin, &group, t, sizeof t) && (uint8_t)t[1] == 0xE9, "latin-1");
	// Cut to the caller's room
	char small[4];
	CHECK(p25_text_parse(unit, sizeof unit, &group, small, sizeof small) && strcmp(small, "HEL") == 0, "cut");
	// Not text: another type, a control character, nothing after the type, empty
	static const uint8_t other[] = { 0x03, 'A', 0x00 };
	static const uint8_t ctrl[] = { 0x01, 'A', 0x05, 'B', 0x00 };
	static const uint8_t none[] = { 0x01, 0x00 };
	CHECK(!p25_text_parse(other, sizeof other, &group, t, sizeof t), "another type");
	CHECK(!p25_text_parse(ctrl, sizeof ctrl, &group, t, sizeof t), "control character");
	CHECK(!p25_text_parse(none, sizeof none, &group, t, sizeof t), "no text");
	CHECK(!p25_text_parse(unit, 0, &group, t, sizeof t), "empty");
	// Building: nothing for an empty text; a long one cut to P25_TEXT_MAX
	CHECK(p25_text_build(b, false, "") == 0, "empty text");
	char lng[200];
	memset(lng, 'x', sizeof lng - 1);
	lng[sizeof lng - 1] = '\0';
	n = p25_text_build(b, false, lng);
	CHECK(n == P25_TEXT_MAX + 2 && b[P25_TEXT_MAX + 1] == 0, "cut to %d: %zu", P25_TEXT_MAX, n);
	printf("p25TextTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
