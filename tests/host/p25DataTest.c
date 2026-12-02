// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data on a conventional channel (core/p25/p25_data.c): two radios on one channel, every unit through the
// real packet coder. IPv4 datagrams to a unit, to an address only ARP knows, back to a source learned from a datagram,
// in two fragments, to everyone; raw data; ARP that nobody answers.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p25/p25_data.h"
#include "air/air_syms.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define A_ID	0x00A001u
#define B_ID	0x00B002u
#define IP(a, b, c, d)	((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))
#define A_IP	IP(13, 0, 160, 1)	// the host behind A
#define B_IP	IP(10, 0, 0, 5)		// B's own address, as a commercial radio has one programmed

typedef struct {
	p25_data_t d;
	p25_data_stats_t st;
	uint32_t ours[2];
	unsigned dgrams, raws, locs;
	uint32_t last_to;
	bool last_group;
	uint32_t last_from;
	uint8_t buf[700];
	uint16_t len, asm_len;
	bool asm_on;
} radio_t;

static radio_t ra, rb;
static uint8_t unit[4800 / 4 + 8];
static uint32_t now;
static unsigned units;
static bool lose_next;

static bool hook_frag(bool first, bool last, bool group, uint32_t from, const uint8_t *data, uint16_t len, void *ctx)
{
	radio_t *r = ctx;

	if (first) {
		r->asm_len = 0;
		r->asm_on = true;
	}
	if (!r->asm_on)
		return false;
	memcpy(r->buf + r->asm_len, data, len);
	r->asm_len = (uint16_t)(r->asm_len + len);
	if (last) {
		r->asm_on = false;
		r->len = r->asm_len;
		r->dgrams++;
		r->last_group = group;
		r->last_from = from;
	}
	return true;
}

static void hook_raw(bool group, uint32_t from, const uint8_t *data, uint16_t len, void *ctx)
{
	radio_t *r = ctx;

	memcpy(r->buf, data, len);
	r->len = len;
	r->raws++;
	r->last_group = group;
	r->last_from = from;
}

static void hook_loc(uint32_t to, uint32_t from, const uint8_t *data, uint16_t len, void *ctx)
{
	radio_t *r = ctx;
	memcpy(r->buf, data, len);
	r->len = len;
	r->locs++;
	r->last_to = to;
	r->last_from = from;
}
static bool hook_ours(uint32_t ip, void *ctx)
{
	radio_t *r = ctx;

	return ip == r->ours[0] || ip == r->ours[1];
}

static void radio_init(radio_t *r, uint32_t id, uint32_t ip)
{
	p25_data_cfg_t cfg = { .link = { .symmetric = true, .self = id, .nac = 0x293, .ss = P25_SS_TALKAROUND },
			       .confirmed = true };
	p25_data_hooks_t h = { hook_frag, hook_raw, hook_ours, r, hook_loc };

	memset(r, 0, sizeof *r);
	r->ours[0] = ip;
	p25_data_begin(&r->d, &cfg, &h, now, &r->st);
}

// A unit from `from` to `to` (as the engine would feed it), unless the channel loses it
static void air(radio_t *to, uint16_t nsyms)
{
	units++;
	if (lose_next) {
		lose_next = false;
		return;
	}
	p25_pdu_rx_begin(&to->d.rx.pdu);
	p25_pdu_rx_syms(&to->d.rx.pdu, unit, 0, nsyms);
	if (to->d.rx.pdu.kind != P25_PDU_RX_NONE)
		p25_data_rx_ready(&to->d);
}

static uint16_t gen(p25_pdu_tx_t *t)
{
	uint8_t chunk[40];
	uint16_t at = 0, n;

	while ((n = p25_pdu_tx_next(t, chunk, 160)) != 0) {
		air_syms_copy(unit, at, chunk, 0, n);
		at = (uint16_t)(at + n);
	}
	return at;
}

// One radio's turn on the channel: what it wants to send goes to the other
static bool turn(radio_t *me, radio_t *other)
{
	p25_data_tx_kind_t k = p25_data_next(&me->d, true);

	switch (k) {
	case P25_DATA_TX_RSP:
		air(other, p25_pdu_rsp_unit(unit, 0x293, P25_SS_TALKAROUND, &me->d.rsp, me->d.rsp_flags));
		break;
	case P25_DATA_TX_SIDE:
	case P25_DATA_TX_LOC:
		air(other, gen(&me->d.side));
		break;
	case P25_DATA_TX_DATA:
		air(other, gen(&me->d.tx.pkt));
		break;
	default:
		return false;
	}
	p25_data_sent(&me->d, k, true);
	return true;
}

// Both radios run until a's job is done, or the time is up
static void run(unsigned ms)
{
	for (unsigned t = 0; t < ms; t += 10) {
		now += 10;
		p25_data_tick(&ra.d, now);
		p25_data_tick(&rb.d, now);
		turn(&ra, &rb);
		turn(&rb, &ra);
		if (!p25_data_busy(&ra.d) && !p25_data_busy(&rb.d) && !ra.d.rsp_want && !rb.d.rsp_want &&
		    !ra.d.side_want && !rb.d.side_want && !ra.d.loc_want && !rb.d.loc_want && !ra.d.rx_ready &&
		    !rb.d.rx_ready)
			return;
	}
}

static uint16_t sum16(const uint8_t *p, unsigned n)
{
	uint32_t s = 0;

	for (unsigned i = 0; i + 1 < n; i += 2)
		s += (uint32_t)(p[i] << 8 | p[i + 1]);
	while (s >> 16)
		s = (s & 0xFFFF) + (s >> 16);
	return (uint16_t)s;
}

static void test_to_unit(void)
{
	uint8_t l4[100];

	for (unsigned i = 0; i < sizeof l4; i++)
		l4[i] = (uint8_t)(i ^ 0x5A);
	radio_init(&ra, A_ID, A_IP);
	radio_init(&rb, B_ID, B_IP);
	// By its unit ID (12.x / 13.x addresses): no ARP
	CHECK(p25_data_send_ip(&ra.d, false, B_ID, A_IP, IP(12, 0, 176, 2), 0, 17, l4, sizeof l4) == 1, "taken");
	CHECK(p25_data_send_ip(&ra.d, false, B_ID, A_IP, IP(12, 0, 176, 2), 0, 17, l4, sizeof l4) == 0, "one at a time");
	units = 0;
	run(5000);
	CHECK(p25_data_ok(&ra.d) && !p25_data_busy(&ra.d), "delivered");
	CHECK(units == 2, "a packet and its ACK (%u)", units);
	CHECK(rb.dgrams == 1 && rb.len == 120 && rb.last_from == A_ID && !rb.last_group, "B has it (%u)", rb.len);
	CHECK(rb.buf[0] == 0x45 && (rb.buf[2] << 8 | rb.buf[3]) == 120 && rb.buf[8] == P25_DATA_TTL && rb.buf[9] == 17,
	      "the IPv4 header");
	CHECK(sum16(rb.buf, 20) == 0xFFFF, "its checksum");
	CHECK(memcmp(rb.buf + 20, l4, sizeof l4) == 0, "the payload");
	// B learned A's host address from it: its answer needs no ARP
	CHECK(p25_data_arp_lookup(&rb.d, A_IP) == A_ID, "the source's binding learned");
	units = 0;
	CHECK(p25_data_send_ip(&rb.d, false, 0, B_IP, A_IP, 0, 1, l4, 8) == 1, "B answers by address");
	run(5000);
	CHECK(p25_data_ok(&rb.d) && ra.dgrams == 1 && units == 2, "no ARP for it (%u units)", units);
	// The counters are the caller's: a new start on another channel keeps them, and adds to them
	{
		p25_data_cfg_t cfg = rb.d.cfg;
		p25_data_hooks_t h = rb.d.hooks;
		uint32_t rx0 = rb.st.rx_datagrams, units0 = rb.st.units, rsp0 = rb.st.rsp_ok;

		CHECK(rx0 == 1 && units0 >= 2 && rsp0 == 1, "counted (%u %u %u)", (unsigned)rx0, (unsigned)units0,
		      (unsigned)rsp0);
		p25_data_begin(&rb.d, &cfg, &h, now, &rb.st);
		CHECK(rb.st.rx_datagrams == rx0 && rb.st.units == units0 && rb.st.rsp_ok == rsp0, "kept across a start");
		p25_data_send_ip(&ra.d, false, B_ID, A_IP, B_IP, 0, 17, l4, 20);
		run(5000);
		CHECK(rb.st.rx_datagrams == rx0 + 1 && rb.st.units > units0, "added to after it");
	}
}

static void test_arp(void)
{
	uint8_t l4[40] = { 1, 2, 3 };

	radio_init(&ra, A_ID, A_IP);
	radio_init(&rb, B_ID, B_IP);
	units = 0;
	CHECK(p25_data_send_ip(&ra.d, false, 0, A_IP, B_IP, 5, 6, l4, sizeof l4) == 1, "to an address");
	CHECK(p25_data_busy(&ra.d) && ra.d.side_want, "an ARP request first");
	run(5000);
	CHECK(p25_data_ok(&ra.d) && rb.dgrams == 1, "delivered after ARP");
	CHECK(units == 4, "request, reply, packet, ACK (%u)", units);
	CHECK(ra.d.stats->arp_req_tx == 1 && rb.d.stats->arp_req_rx == 1 && rb.d.stats->arp_rep_tx == 1 &&
	      ra.d.stats->arp_rep_rx == 1, "the ARP counters");
	CHECK(p25_data_arp_lookup(&ra.d, B_IP) == B_ID, "cached");
	CHECK(p25_data_arp_lookup(&rb.d, A_IP) == A_ID, "the requester's binding learned from its request");
	units = 0;
	p25_data_send_ip(&ra.d, false, 0, A_IP, B_IP, 5, 6, l4, sizeof l4);
	run(5000);
	CHECK(units == 2 && rb.dgrams == 2, "the second goes at once (%u)", units);

	// Nobody has it: two requests, then the datagram fails
	units = 0;
	CHECK(p25_data_send_ip(&ra.d, false, 0, A_IP, IP(10, 9, 9, 9), 5, 6, l4, sizeof l4) == 1, "to nobody");
	run(10000);
	CHECK(!p25_data_busy(&ra.d) && !p25_data_ok(&ra.d), "failed");
	CHECK(units == P25_ARP_TRIES, "the requests (%u)", units);

	// The ARP message itself, against figure 4
	uint8_t m[P25_ARP_BYTES];
	bool reply;
	uint32_t sha, spa, tha, tpa;

	p25_arp_build(m, true, 0x123456, IP(10, 1, 2, 3), 0x654321, IP(10, 3, 2, 1));
	// Protocol type: the Packet Data SAP (TIA-102.BAEB-C tables 4, 5), as an XTS 2500 sends it, not Ethernet's 0x0800
	CHECK(m[0] == 0 && m[1] == 33 && m[2] == 0 && m[3] == 4 && m[4] == 3 && m[5] == 4 && m[7] == 2, "header octets");
	CHECK(m[8] == 0x12 && m[10] == 0x56 && m[11] == 10 && m[14] == 3 && m[15] == 0x65 && m[21] == 1, "addresses");
	CHECK(p25_arp_parse(m, sizeof m, &reply, &sha, &spa, &tha, &tpa) && reply && sha == 0x123456 &&
	      spa == IP(10, 1, 2, 3) && tha == 0x654321 && tpa == IP(10, 3, 2, 1), "parsed");
	m[1] = 1;
	CHECK(!p25_arp_parse(m, sizeof m, &reply, &sha, &spa, &tha, &tpa), "Ethernet hardware type refused");
	m[1] = 33;
	m[2] = 8;
	m[3] = 0;
	CHECK(!p25_arp_parse(m, sizeof m, &reply, &sha, &spa, &tha, &tpa), "Ethernet's protocol type refused");
	{
		// A request as an XTS 2500 sent it on air: unit 1234567 at 12.18.214.135 asks for 13.48.115.39
		static const uint8_t xts[22] = { 0x00, 0x21, 0x00, 0x04, 0x03, 0x04, 0x00, 0x01, 0x12, 0xd6, 0x87,
						 0x0c, 0x12, 0xd6, 0x87, 0x00, 0x00, 0x00, 0x0d, 0x30, 0x73, 0x27 };

		CHECK(p25_arp_parse(xts, sizeof xts, &reply, &sha, &spa, &tha, &tpa) && !reply && sha == 1234567 &&
		      spa == IP(12, 18, 214, 135) && tpa == IP(13, 48, 115, 39), "an XTS 2500's request");
	}
}

static void test_big_and_group(void)
{
	static uint8_t l4[576];

	for (unsigned i = 0; i < sizeof l4; i++)
		l4[i] = (uint8_t)(i * 3);
	radio_init(&ra, A_ID, A_IP);
	radio_init(&rb, B_ID, B_IP);
	units = 0;
	CHECK(p25_data_send_ip(&ra.d, false, B_ID, A_IP, B_IP, 0, 17, l4, sizeof l4) == 1, "596 octets");
	run(8000);
	CHECK(p25_data_ok(&ra.d) && rb.dgrams == 1 && rb.len == 596, "two fragments put together (%u)", rb.len);
	CHECK(memcmp(rb.buf + 20, l4, sizeof l4) == 0, "intact");
	CHECK(units == 4, "two packets, two ACKs (%u)", units);
	CHECK(p25_data_send_ip(&ra.d, false, B_ID, A_IP, B_IP, 0, 17, l4, P25_LLC_MSG_MAX) == -1, "too long");

	// To everyone: unconfirmed, TTL 1
	units = 0;
	CHECK(p25_data_send_ip(&ra.d, true, 0, A_IP, IP(225, 0, 0, 9), 64, 17, l4, 100) == 1, "to everyone");
	run(3000);
	CHECK(p25_data_ok(&ra.d) && units == 1, "one unit (%u)", units);
	CHECK(rb.dgrams == 2 && rb.last_group && rb.buf[8] == 1, "B has it as a group datagram, TTL 1");
	CHECK(p25_data_send_ip(&ra.d, true, 0, A_IP, IP(225, 0, 0, 9), 64, 17, l4, 500) == -1, "to everyone: one packet");

	// Raw user data
	CHECK(p25_data_send_raw(&ra.d, false, B_ID, (const uint8_t *)"hello", 5) == 1, "raw");
	run(3000);
	CHECK(rb.raws == 1 && rb.len == 5 && memcmp(rb.buf, "hello", 5) == 0 && rb.last_from == A_ID, "raw received");
}

// A lost ACK: the packet goes again and is not delivered twice
static void test_lost_ack(void)
{
	uint8_t l4[30] = { 9 };

	radio_init(&ra, A_ID, A_IP);
	radio_init(&rb, B_ID, B_IP);
	p25_data_send_ip(&ra.d, false, B_ID, A_IP, B_IP, 0, 17, l4, sizeof l4);	// (the SYN packet)
	run(3000);
	p25_data_send_ip(&ra.d, false, B_ID, A_IP, B_IP, 0, 17, l4, sizeof l4);
	now += 10;
	p25_data_tick(&ra.d, now);
	turn(&ra, &rb);			// the packet
	p25_data_tick(&rb.d, now);
	lose_next = true;
	turn(&rb, &ra);			// its ACK, lost
	run(8000);
	CHECK(p25_data_ok(&ra.d) && rb.dgrams == 2 && rb.d.rx.stat_dups == 1, "one copy delivered (%u)", rb.dgrams);
}

// Location reports (CONFIG_P25_LOCATION, docs/spec/p25-location.md 4): one unconfirmed packet on the Location Service
// SAP to everyone, to a unit, to a talk group's address; taken by its addressees only, never answered
static void test_location(void)
{
	static const char rep[] = "$GPGGA,123519.000,4807.0380,N,01131.0000,E,1,,,545.0,M,,,,*2A\r\n$PP25,1001,*07\r\n";
	uint8_t big[P25_LOC_MAX + 1];
	radio_init(&ra, A_ID, A_IP);
	radio_init(&rb, B_ID, B_IP);
	CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, (const uint8_t *)rep, sizeof rep - 1) == 1, "taken");
	CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, (const uint8_t *)rep, sizeof rep - 1) == 0, "one at a time");
	units = 0;
	run(2000);
	CHECK(rb.locs == 1 && rb.len == sizeof rep - 1 && memcmp(rb.buf, rep, rb.len) == 0 && rb.last_from == A_ID &&
	      rb.last_to == P25_LLID_ALL, "to everyone: %u %u", rb.locs, rb.len);
	CHECK(units == 1 && ra.st.tx_loc == 1 && rb.st.rx_loc == 1 && !rb.d.rsp_want, "one packet, no answer (%u)", units);
	CHECK(!p25_data_busy(&ra.d) && rb.raws == 0 && rb.dgrams == 0, "nothing else");
	// To B alone, and to a unit that isn't B: not B's
	CHECK(p25_data_send_loc(&ra.d, B_ID, (const uint8_t *)rep, sizeof rep - 1) == 1, "to B");
	run(2000);
	CHECK(rb.locs == 2 && rb.last_to == B_ID, "B has it");
	CHECK(p25_data_send_loc(&ra.d, 4242, (const uint8_t *)rep, sizeof rep - 1) == 1, "to another unit");
	run(2000);
	CHECK(rb.locs == 2 && rb.st.not_ours >= 1, "not B's");
	// To talk group 201's address (BAAC-D 2.4: 0xFEF000 + 201): B takes it only while it listens to that group
	CHECK(p25_data_send_loc(&ra.d, 0xFEF000u + 201u, (const uint8_t *)rep, sizeof rep - 1) == 1, "to a group");
	run(2000);
	CHECK(rb.locs == 2, "a group B doesn't listen to");
	{
		p25_data_cfg_t cfg = rb.d.cfg;
		cfg.link.group = 0xFEF000u + 201u;
		p25_data_set(&rb.d, &cfg);
	}
	CHECK(p25_data_send_loc(&ra.d, 0xFEF000u + 201u, (const uint8_t *)rep, sizeof rep - 1) == 1, "again");
	run(2000);
	CHECK(rb.locs == 3 && rb.last_to == 0xFEF000u + 201u, "B listens to it");
	// What came in is kept as it came, newest first (the debug link's p25_data_diag)
	{
		static p25_data_caps_t caps;
		rb.d.caps = &caps;
		CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, (const uint8_t *)rep, sizeof rep - 1) == 1, "kept: taken");
		run(2000);
		const p25_data_cap_t *c = &caps.pkt[(caps.next + P25_DATA_CAP_N - 1u) % P25_DATA_CAP_N];
		CHECK(caps.count == 1 && c->from == A_ID && c->to == P25_LLID_ALL && c->sap == P25_SAP_LOCATION && c->first &&
		      c->last && c->len == sizeof rep - 1 && memcmp(c->b, rep, P25_DATA_CAP_BYTES) == 0, "kept as it came");
		rb.d.caps = NULL;
	}
	// Too long, no destination, or not direct / repeated: never
	memset(big, 'x', sizeof big);
	CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, big, sizeof big) == -1, "too long");
	CHECK(p25_data_send_loc(&ra.d, 0, (const uint8_t *)rep, sizeof rep - 1) == -1, "no destination");
	ra.d.cfg.link.symmetric = false;
	CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, (const uint8_t *)rep, sizeof rep - 1) == -1, "FNE data: no Tier 1");
	ra.d.cfg.link.symmetric = true;
	// Refused by the radio (inhibited, out of band): dropped, not sent later
	CHECK(p25_data_send_loc(&ra.d, P25_LLID_ALL, (const uint8_t *)rep, sizeof rep - 1) == 1, "taken");
	p25_data_refused(&ra.d);
	run(1000);
	CHECK(rb.locs == 4 && ra.st.tx_loc == 6, "dropped (%u)", (unsigned)ra.st.tx_loc);
}

int main(void)
{
	test_to_unit();
	test_arp();
	test_big_and_group();
	test_lost_ack();
	test_location();
	printf("p25DataTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
