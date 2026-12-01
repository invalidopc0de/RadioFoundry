// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 data packets (core/p25/p25_pdu.c, core/p25/p25_block.c): the CRCs against their polynomials worked by hand, the
// header and response blocks field by field, and packets of every shape from the transmit generator into the
// receiver in chunks of random length, clean, with bit errors the trellis corrects, and with blocks lost and sent
// again in a selective retry.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p25/p25_pdu.h"
#include "air/air_syms.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng_state = 0x25DA7A;
static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

// x^w M(x) mod G(x), plus the inversion polynomial (all w bits set), M(x) the n bits of `bits` first bit first
static uint32_t crc_hand(const uint8_t *bits, unsigned n, unsigned w, uint64_t g)
{
	uint64_t r = 0;

	for (unsigned i = 0; i < n + w; i++) {
		r = r << 1 | (i < n ? bits[i] : 0u);
		if (r >> w)
			r ^= g;
	}
	return (uint32_t)(r ^ ((1ull << w) - 1));
}

static unsigned octets_bits(const uint8_t *b, unsigned n, uint8_t *bits)
{
	for (unsigned i = 0; i < 8 * n; i++)
		bits[i] = (b[i / 8] >> (7 - i % 8)) & 1;
	return 8 * n;
}

static void test_crcs(void)
{
	static const uint8_t check[9] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
	uint8_t bits[1200], b[16];

	// The catalog's check values for these parameters: CRC-16 x^16+x^12+x^5+1 from 0, inverted (CRC-16/GSM 0xCE3C);
	// CRC-32 0x04C11DB7 from 0, inverted (CRC-32/POSIX without the length, 0x765E7680)
	CHECK(p25_packet_crc(check, 9) == 0x765E7680u, "crc32 %08x", (unsigned)p25_packet_crc(check, 9));
	for (int t = 0; t < 200; t++) {
		unsigned n = 1 + rng() % 140;
		uint8_t d[140], blk[12];

		for (unsigned i = 0; i < n; i++)
			d[i] = (uint8_t)rng();
		CHECK(p25_packet_crc(d, n) == crc_hand(bits, octets_bits(d, n, bits), 32, 0x104C11DB7ull), "crc32 hand");
		memcpy(blk, d, 10);
		CHECK(p25_tsbk_crc(blk) == crc_hand(bits, octets_bits(blk, 10, bits), 16, 0x11021ull), "crc16 hand");
		// CRC-9: the serial's 7 bits, then 16 octets (5.4.2)
		uint8_t serial = (uint8_t)(rng() & 0x7F);

		for (unsigned i = 0; i < 16; i++)
			b[i] = (uint8_t)rng();
		for (unsigned i = 0; i < 7; i++)
			bits[i] = (serial >> (6 - i)) & 1;
		octets_bits(b, 16, bits + 7);
		CHECK(p25_crc9(serial, b) == crc_hand(bits, 135, 9, 0x259ull), "crc9 hand");
	}
	{
		uint8_t blk[12] = { 0 };

		memcpy(blk, check, 9);
		// (ten octets: the check string and a zero)
		blk[9] = 0;
		CHECK(p25_tsbk_crc(blk) == crc_hand(bits, octets_bits(blk, 10, bits), 16, 0x11021ull), "crc16 ten");
	}
}

static void test_blocks(void)
{
	p25_pdu_hdr_t h = { .format = P25_PDU_FMT_CNF, .outbound = false, .sap = P25_SAP_PACKET, .mfid = 0,
			    .llid = 0x123456, .fmf = true, .btf = 5, .pad = 13, .syn = true, .ns = 5, .fsnf = 0x0B, .dho = 0 };
	p25_pdu_hdr_t g;
	p25_pdu_rsp_t r = { .outbound = true, .kind = P25_RSP_SACK, .status = 3, .mfid = 0, .llid = 0xABCDEF, .x = false,
			    .btf = 1, .src = 0x010203 }, q;
	uint8_t blk[12];
	uint64_t got;

	p25_pdu_hdr_build(&h, blk);
	// Octet by octet, as figure 18 lays them out
	CHECK(blk[0] == 0x56, "cnf octet 0 %02x", blk[0]);
	CHECK(blk[1] == 0xC4, "octet 1 %02x", blk[1]);
	CHECK(blk[3] == 0x12 && blk[4] == 0x34 && blk[5] == 0x56, "llid");
	CHECK(blk[6] == 0x85, "octet 6 %02x", blk[6]);
	CHECK(blk[7] == 13, "pad");
	CHECK(blk[8] == (0x80 | 5 << 4 | 0x0B), "octet 8 %02x", blk[8]);
	CHECK(p25_pdu_hdr_parse(blk, &g) && memcmp(&g, &h, sizeof g) == 0, "cnf round trip");
	blk[4] ^= 0x10;
	CHECK(!p25_pdu_hdr_parse(blk, &g), "a header CRC that fails");

	h.format = P25_PDU_FMT_UNC;
	h.outbound = true;
	p25_pdu_hdr_build(&h, blk);
	CHECK(blk[0] == 0x35 && blk[6] == 0x85 && blk[8] == 0, "unc octets %02x %02x %02x", blk[0], blk[6], blk[8]);
	CHECK(p25_pdu_hdr_parse(blk, &g) && g.format == P25_PDU_FMT_UNC && g.fmf && g.outbound && g.btf == 5, "unc parse");

	p25_pdu_rsp_build(&r, blk);
	CHECK(blk[0] == 0x23 && blk[1] == (0x10 << 3 | 3) && blk[6] == 0x01, "rsp octets %02x %02x %02x", blk[0], blk[1],
	      blk[6]);
	CHECK(blk[7] == 0x01 && blk[8] == 0x02 && blk[9] == 0x03, "rsp source");
	CHECK(p25_pdu_rsp_parse(blk, &q) && memcmp(&q, &r, sizeof q) == 0, "rsp round trip");
	CHECK(p25_pdu_hdr_format(blk) == P25_PDU_FMT_RSP, "format of a response");
	r.x = true;
	r.kind = P25_RSP_ACK;
	p25_pdu_rsp_build(&r, blk);
	CHECK(blk[1] == (0x01 << 3 | 3) && (blk[6] & 0x80) && blk[7] == 0 && blk[9] == 0, "ack, X set: no source");

	p25_pdu_sack_build(0xF0F0000000000005ull, blk);
	CHECK(blk[0] == 0x05 && blk[7] == 0xF0, "flag octets %02x %02x", blk[0], blk[7]);
	CHECK(p25_pdu_sack_parse(blk, &got) && got == 0xF0F0000000000005ull, "flags round trip");
	blk[2] ^= 1;
	CHECK(!p25_pdu_sack_parse(blk, &got), "flags CRC");
}

// The transmitter's symbols of a whole unit, in chunks of random length
static uint16_t tx_unit(p25_pdu_tx_t *t, uint8_t *unit)
{
	uint8_t chunk[64];
	uint16_t at = 0, n;

	while ((n = p25_pdu_tx_next(t, chunk, (uint16_t)(1 + rng() % 200))) != 0) {
		air_syms_copy(unit, at, chunk, 0, n);
		at = (uint16_t)(at + n);
	}
	return at;
}

// Flip `n` random information bits of block j of a unit
static void hit(uint8_t *unit, uint8_t j, unsigned n)
{
	while (n--) {
		uint16_t a = p25_block_start_sym(j), s = (uint16_t)(a + rng() % (p25_block_end_sym(j) - a));

		if (s % 36 == 35)
			continue;
		air_sym_put(unit, s, (uint8_t)(air_sym_get(unit, s) ^ (1u << (rng() & 1))));
	}
}

// Into the receiver in chunks of random length, from the unit's start; the length it said
static uint16_t rx_unit(p25_pdu_rx_t *r, const uint8_t *unit, uint16_t nsyms)
{
	uint8_t chunk[80];
	uint16_t at = 0, len = 0;

	p25_pdu_rx_begin(r);
	while (at < nsyms && r->kind == P25_PDU_RX_NONE) {
		uint16_t n = (uint16_t)(1 + rng() % 300);

		if (n > nsyms - at)
			n = (uint16_t)(nsyms - at);
		air_syms_copy(chunk, 0, unit, at, n);
		len = p25_pdu_rx_syms(r, chunk, at, n);
		at = (uint16_t)(at + n);
		if (r->kind == P25_PDU_RX_BAD)
			break;
	}
	return len;
}

static p25_pdu_tx_t tx;
static p25_pdu_rx_t rx;
static uint8_t unit[4800 / 4 + 8];

static void test_round_trips(void)
{
	static const uint16_t lens[] = { 0, 1, 7, 8, 11, 12, 13, 20, 28, 29, 40, 100, 300, 499, 500, 508, 511, 512 };

	for (unsigned c = 0; c < 4; c++) {
		bool cnf = c & 1, ea = c & 2;

		for (unsigned li = 0; li < sizeof lens / sizeof lens[0]; li++) {
			uint8_t data[P25_PDU_FRAG_MAX];
			uint16_t len = lens[li], nsyms;
			p25_pdu_tx_hdr_t h = { .confirmed = cnf, .ea = ea, .outbound = false, .sap = P25_SAP_PACKET,
					       .mfid = 0, .dst = 0x00BEEF, .src = 0x00CAFE, .syn = false,
					       .ns = (uint8_t)(li & 7), .fsnf = P25_FSNF_ONLY };
			const uint8_t *got;
			uint16_t glen;
			uint32_t src;
			uint8_t sap;

			for (unsigned i = 0; i < len; i++)
				data[i] = (uint8_t)rng();
			CHECK(p25_pdu_tx_build_buf(&tx, &h, data, len), "build %u", len);
			p25_pdu_tx_start(&tx, 0x293, P25_SS_UNKNOWN, 0);
			nsyms = tx_unit(&tx, unit);
			CHECK(nsyms == p25_blocks_syms((uint8_t)(1 + tx.btf_full)), "unit length");
			CHECK(nsyms % 36 == 0, "ends at a status symbol (%u)", nsyms);
			// Errors in every block the trellis always takes: two at rate 1/2, one at rate 3/4 (which misses about
			// one block in fourteen with two: the selective retry is there for that)
			hit(unit, 0, 2);
			for (uint8_t j = 1; j <= tx.btf_full; j++)
				hit(unit, j, cnf ? 1 : 2);
			p25_pdu_rx_reset(&rx);
			CHECK(rx_unit(&rx, unit, nsyms) == nsyms, "the receiver's length c%u len %u", c, len);
			CHECK(rx.kind == P25_PDU_RX_DATA, "kind %u c%u len %u", rx.kind, c, len);
			CHECK(rx.hdr.format == (cnf ? P25_PDU_FMT_CNF : P25_PDU_FMT_UNC), "format");
			CHECK(rx.hdr.sap == (ea ? P25_SAP_EA : P25_SAP_PACKET), "sap in the header");
			CHECK(rx.hdr.llid == 0x00BEEF, "llid");
			CHECK(!cnf || rx.hdr.ns == (li & 7), "N(S)");
			CHECK(p25_pdu_rx_complete(&rx), "complete c%u len %u got %llx", c, len, (unsigned long long)rx.got);
			CHECK(p25_pdu_rx_fragment(&rx, &got, &glen, &src, &sap), "fragment c%u len %u", c, len);
			CHECK(glen == len && memcmp(got, data, len) == 0, "data c%u len %u (%u)", c, len, glen);
			CHECK(sap == P25_SAP_PACKET && src == (ea ? 0x00CAFEu : 0u), "sap %u src %06x", sap, (unsigned)src);
		}
	}
	{
		uint8_t data[P25_PDU_FRAG_MAX + 1] = { 0 };
		p25_pdu_tx_hdr_t h = { .confirmed = true, .ea = true, .sap = P25_SAP_PACKET };

		CHECK(!p25_pdu_tx_build_buf(&tx, &h, data, P25_PDU_FRAG_MAX + 1), "a fragment too long");
	}
}

// Confirmed: blocks lost to errors, then a selective retry of them; a retry of another N(S) is not taken
static void test_selective_retry(void)
{
	uint8_t data[300];
	p25_pdu_tx_hdr_t h = { .confirmed = true, .ea = true, .sap = P25_SAP_PACKET, .dst = 1001, .src = 2002, .ns = 3,
			       .fsnf = P25_FSNF_ONLY };
	const uint8_t *got;
	uint16_t glen, nsyms;
	uint32_t src;
	uint8_t sap;

	for (unsigned i = 0; i < sizeof data; i++)
		data[i] = (uint8_t)(i * 7);
	CHECK(p25_pdu_tx_build_buf(&tx, &h, data, sizeof data), "build");
	p25_pdu_tx_start(&tx, 0x293, P25_SS_UNKNOWN, 0);
	nsyms = tx_unit(&tx, unit);
	hit(unit, 3, 60);	// data blocks 2 and 5 wrecked
	hit(unit, 6, 60);
	p25_pdu_rx_reset(&rx);
	rx_unit(&rx, unit, nsyms);
	CHECK(rx.kind == P25_PDU_RX_DATA && !p25_pdu_rx_complete(&rx), "two blocks missing");
	CHECK(!(rx.got & 1ull << 2) && !(rx.got & 1ull << 5), "the wrecked ones: got %llx", (unsigned long long)rx.got);
	CHECK(!p25_pdu_rx_fragment(&rx, &got, &glen, &src, &sap), "no fragment yet");
	uint64_t want = ((1ull << tx.btf_full) - 1) & ~rx.got;

	// A retry of another packet's N(S) adds nothing
	{
		p25_pdu_tx_t other = tx;

		other.hdr.ns = 4;
		p25_pdu_tx_start(&other, 0x293, P25_SS_UNKNOWN, want);
		nsyms = tx_unit(&other, unit);
		rx_unit(&rx, unit, nsyms);
		CHECK(rx.kind == P25_PDU_RX_DATA && !rx.merged && !rx.hdr.fmf, "another N(S): not merged");
		CHECK(!p25_pdu_rx_complete(&rx), "still incomplete");
	}
	p25_pdu_tx_start(&tx, 0x293, P25_SS_UNKNOWN, want);
	CHECK(tx.nsel == 2, "two blocks in the retry");
	nsyms = tx_unit(&tx, unit);
	CHECK(nsyms == p25_blocks_syms(3), "a short unit");
	rx_unit(&rx, unit, nsyms);
	CHECK(rx.kind == P25_PDU_RX_DATA && rx.merged && !rx.hdr.fmf && rx.hdr.btf == 2, "the retry");
	CHECK(p25_pdu_rx_complete(&rx) && p25_pdu_rx_fragment(&rx, &got, &glen, &src, &sap), "complete after it");
	CHECK(glen == sizeof data && memcmp(got, data, glen) == 0 && src == 2002, "the data");

	// A full packet in the middle starts over (BAED-A 3.2.6 step 10.1)
	p25_pdu_tx_start(&tx, 0x293, P25_SS_UNKNOWN, 0);
	nsyms = tx_unit(&tx, unit);
	hit(unit, 2, 60);
	rx_unit(&rx, unit, nsyms);
	CHECK(!p25_pdu_rx_complete(&rx), "a new full packet drops what was stored");
}

// Unconfirmed: one block wrecked fails the packet CRC
static void test_unconfirmed_loss(void)
{
	uint8_t data[100] = { 1, 2, 3 };
	p25_pdu_tx_hdr_t h = { .confirmed = false, .ea = true, .sap = P25_SAP_PACKET, .dst = 1, .src = 2 };
	const uint8_t *got;
	uint16_t glen, nsyms;
	uint32_t src;
	uint8_t sap;

	p25_pdu_tx_build_buf(&tx, &h, data, sizeof data);
	p25_pdu_tx_start(&tx, 0x293, P25_SS_TALKAROUND, 0);
	nsyms = tx_unit(&tx, unit);
	CHECK(air_sym_get(unit, 35) == P25_SS_TALKAROUND && air_sym_get(unit, 71) == P25_SS_TALKAROUND, "status symbols");
	hit(unit, 4, 80);
	p25_pdu_rx_reset(&rx);
	rx_unit(&rx, unit, nsyms);
	CHECK(rx.kind == P25_PDU_RX_DATA && !p25_pdu_rx_fragment(&rx, &got, &glen, &src, &sap), "packet CRC fails");
}

static void test_responses(void)
{
	p25_pdu_rsp_t r = { .outbound = true, .kind = P25_RSP_ACK, .status = 6, .llid = 2002, .x = false, .src = 1001 };
	uint16_t n = p25_pdu_rsp_unit(unit, 0x293, P25_SS_UNKNOWN, &r, 0);

	CHECK(n == p25_blocks_syms(1), "an ACK is one block");
	hit(unit, 0, 3);
	p25_pdu_rx_reset(&rx);
	CHECK(rx_unit(&rx, unit, n) == n && rx.kind == P25_PDU_RX_RSP, "an ACK received");
	CHECK(rx.rsp.kind == P25_RSP_ACK && rx.rsp.status == 6 && rx.rsp.llid == 2002 && rx.rsp.src == 1001, "its fields");
	r.kind = P25_RSP_SACK;
	n = p25_pdu_rsp_unit(unit, 0x293, P25_SS_UNKNOWN, &r, ~0ull & ~(1ull << 4));
	CHECK(n == p25_blocks_syms(2), "a SACK has its flags");
	rx_unit(&rx, unit, n);
	CHECK(rx.kind == P25_PDU_RX_RSP && rx.rsp.kind == P25_RSP_SACK && rx.rsp.btf == 1, "a SACK received");
	CHECK(rx.rsp_got == (~0ull & ~(1ull << 4)), "its flags %llx", (unsigned long long)rx.rsp_got);
}

// Random symbols never crash the receiver and rarely pass for a packet
static void test_noise(void)
{
	unsigned data = 0;

	for (int t = 0; t < 2000; t++) {
		uint16_t n = (uint16_t)(57 + rng() % 4000);

		for (unsigned i = 0; i < sizeof unit; i++)
			unit[i] = (uint8_t)rng();
		p25_pdu_rx_reset(&rx);
		rx_unit(&rx, unit, n);
		data += rx.kind == P25_PDU_RX_DATA && p25_pdu_rx_crc_ok(&rx);
	}
	CHECK(data == 0, "%u noise units passed", data);
}

// A fragment in two pieces (a header made apart, then the payload in place), split anywhere, and a fragment from the
// middle of a message: the same packet as from one buffer
static void test_pieces(void)
{
	uint8_t msg[600], one[600];
	p25_pdu_tx_hdr_t h = { .confirmed = true, .ea = true, .sap = P25_SAP_PACKET, .dst = 5, .src = 6,
			       .fsnf = P25_FSNF_ONLY };
	static p25_pdu_tx_t a, b;
	static uint8_t ua[4800 / 4 + 8];

	for (unsigned i = 0; i < sizeof msg; i++)
		msg[i] = (uint8_t)rng();
	for (uint16_t split = 0; split <= 120; split = (uint16_t)(split + 7)) {
		p25_pdu_src_t src = { { msg, msg + split }, { split, (uint16_t)(sizeof msg - split) } };
		uint16_t off = (uint16_t)(rng() % 88), len = 512;

		memcpy(one, msg + off, len);
		h.confirmed = split & 1;
		CHECK(p25_pdu_tx_build(&a, &h, &src, off, len) && p25_pdu_tx_build_buf(&b, &h, one, len), "build");
		CHECK(a.crc == b.crc, "same CRC split %u", split);
		p25_pdu_tx_start(&a, 0x293, P25_SS_UNKNOWN, 0);
		p25_pdu_tx_start(&b, 0x293, P25_SS_UNKNOWN, 0);
		uint16_t na = tx_unit(&a, ua), nb = tx_unit(&b, unit);

		CHECK(na == nb && memcmp(ua, unit, (size_t)(na + 3) / 4) == 0, "same symbols split %u", split);
	}
	{
		p25_pdu_src_t src = { { msg, msg + 20 }, { 20, 100 } };

		CHECK(!p25_pdu_tx_build(&a, &h, &src, 100, 30), "past the source's end");
	}
}

int main(void)
{
	test_crcs();
	test_blocks();
	test_round_trips();
	test_selective_retry();
	test_unconfirmed_loss();
	test_responses();
	test_noise();
	test_pieces();
	printf("p25PduTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
