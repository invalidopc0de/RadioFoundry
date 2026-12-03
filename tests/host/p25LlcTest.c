// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data link control (core/p25/p25_llc.c): two stations on a channel that can wreck blocks or lose whole
// units, through the real packet coder (core/p25/p25_pdu.c). Unconfirmed and confirmed messages, fragments, lost
// responses and the duplicate they cause, selective and full retries, the transmission limit, and asymmetric
// addressing to and from a fixed station.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p25/p25_llc.h"
#include "air/air_syms.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rng_state = 0x11C25;
static uint32_t rng(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

#define A_ID	0x001001u
#define B_ID	0x002002u

static uint8_t unit[4800 / 4 + 8];
static uint32_t now;

// What the channel does to the next unit: wreck these blocks of it (bit 0 the header), or lose it
static uint64_t wreck;
static bool lose;
static unsigned units_on_air;

static void wreck_blocks(uint16_t nsyms)
{
	for (uint8_t j = 0; j < 64; j++) {
		if (!(wreck >> j & 1))
			continue;
		uint16_t a = p25_block_start_sym(j), e = p25_block_end_sym(j);

		if (e > nsyms)
			break;
		for (unsigned k = 0; k < 60; k++) {
			uint16_t s = (uint16_t)(a + rng() % (e - a));

			if (s % 36 != 35)
				air_sym_put(unit, s, (uint8_t)(air_sym_get(unit, s) ^ 3));
		}
	}
	wreck = 0;
}

// A unit of nsyms symbols at `unit` to a receiver (NULL: nobody listens); its verdict in out
static void deliver(p25_llc_rx_t *rx, uint16_t nsyms, p25_llc_rx_out_t *out)
{
	memset(out, 0, sizeof *out);
	units_on_air++;
	if (lose) {
		lose = false;
		return;
	}
	wreck_blocks(nsyms);
	if (!rx)
		return;
	p25_llc_rx_begin(rx);
	for (uint16_t at = 0; at < nsyms;) {
		uint8_t chunk[64];
		uint16_t n = (uint16_t)(1 + rng() % 250);

		if (n > nsyms - at)
			n = (uint16_t)(nsyms - at);
		air_syms_copy(chunk, 0, unit, at, n);
		p25_pdu_rx_syms(&rx->pdu, chunk, at, n);
		at = (uint16_t)(at + n);
	}
	if (rx->pdu.kind != P25_PDU_RX_NONE)
		p25_llc_rx_unit(rx, out);
}

static void send_data(p25_llc_tx_t *tx, p25_llc_rx_t *rx, p25_llc_rx_out_t *out)
{
	uint8_t chunk[64];
	uint16_t at = 0, n;

	while ((n = p25_pdu_tx_next(&tx->pkt, chunk, (uint16_t)(1 + rng() % 250))) != 0) {
		air_syms_copy(unit, at, chunk, 0, n);
		at = (uint16_t)(at + n);
	}
	deliver(rx, at, out);
	p25_llc_tx_sent(tx, now);
}

static void send_rsp(const p25_llc_rx_out_t *o, const p25_llc_link_t *link, p25_llc_rx_t *rx, p25_llc_rx_out_t *out)
{
	uint16_t n = p25_pdu_rsp_unit(unit, link->nac, link->ss, &o->rsp, o->flags);

	deliver(rx, n, out);
}

typedef struct {
	p25_llc_link_t link;
	p25_llc_tx_t tx;
	p25_llc_rx_t rx;
	unsigned msgs;
	uint16_t last_len;
	uint8_t last[P25_LLC_MSG_MAX];
	uint32_t last_from, last_to;
	uint8_t last_sap;
	uint8_t asm_buf[P25_LLC_MSG_MAX];
	uint16_t asm_len;
} station_t;

static station_t sa, sb;

static void station_init(station_t *s, uint32_t id, bool symmetric)
{
	memset(s, 0, sizeof *s);
	s->link.symmetric = symmetric;
	s->link.self = id;
	s->link.nac = 0x293;
	s->link.ss = P25_SS_UNKNOWN;
	p25_llc_tx_init(&s->tx, &s->link);
	p25_llc_rx_init(&s->rx, &s->link);
}

// Fragments into a message, as the data layer does
static void took(station_t *s, const p25_llc_rx_out_t *o)
{
	if (!o->fragment)
		return;
	if (o->frag_first)
		s->asm_len = 0;
	memcpy(s->asm_buf + s->asm_len, o->frag, o->frag_len);
	s->asm_len = (uint16_t)(s->asm_len + o->frag_len);
	if (!o->frag_last)
		return;
	s->msgs++;
	s->last_len = s->asm_len;
	memcpy(s->last, s->asm_buf, s->asm_len);
	s->last_from = o->from;
	s->last_to = o->to;
	s->last_sap = o->sap;
}

// Run a's sender until its message ends; b answers what it receives. The result, or -1 if it never ended
static int run(station_t *a, station_t *b)
{
	p25_llc_result_t res;

	for (int step = 0; step < 200; step++) {
		p25_llc_rx_out_t ob, oa;

		if (p25_llc_tx_result(&a->tx, &res))
			return (int)res;
		if (a->tx.state == P25_LLC_TX_READY) {
			send_data(&a->tx, &b->rx, &ob);
			took(b, &ob);
			if (ob.respond) {
				send_rsp(&ob, &b->link, &a->rx, &oa);
				if (oa.heard_rsp)
					p25_llc_tx_response(&a->tx, &oa.rsp_in, oa.rsp_flags);
			}
			continue;
		}
		now += 100;
		p25_llc_tx_tick(&a->tx, now);
	}
	return -1;
}

static void fill(uint8_t *m, uint16_t n, uint8_t seed)
{
	for (uint16_t i = 0; i < n; i++)
		m[i] = (uint8_t)(seed + i * 13);
}

static void test_unconfirmed(void)
{
	uint8_t m[400];

	station_init(&sa, A_ID, true);
	station_init(&sb, B_ID, true);
	fill(m, sizeof m, 1);
	CHECK(p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, false, m, sizeof m), "send");
	CHECK(!p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, false, m, sizeof m), "one at a time");
	units_on_air = 0;
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "sent");
	CHECK(units_on_air == 1, "one unit, no response (%u)", units_on_air);
	CHECK(sb.msgs == 1 && sb.last_len == sizeof m && memcmp(sb.last, m, sizeof m) == 0, "received");
	CHECK(sb.last_from == A_ID && sb.last_to == B_ID && sb.last_sap == P25_SAP_PACKET, "addresses");

	// To everyone
	CHECK(p25_llc_tx_send_buf(&sa.tx, P25_LLID_ALL, P25_SAP_ARP, false, m, 28), "to everyone");
	CHECK(run(&sa, &sb) == P25_LLC_SENT && sb.msgs == 2 && sb.last_to == P25_LLID_ALL && sb.last_sap == P25_SAP_ARP,
	      "everyone's");
	CHECK(!p25_llc_tx_send_buf(&sa.tx, P25_LLID_ALL, P25_SAP_ARP, true, m, 28), "never confirmed to everyone");
	{
		uint8_t big[P25_LLC_MSG_MAX];

		CHECK(!p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, false, big, P25_PDU_FRAG_MAX + 1),
		      "unconfirmed takes one packet");
	}
	// Someone else's: not taken
	CHECK(p25_llc_tx_send_buf(&sa.tx, 0x003003, P25_SAP_PACKET, false, m, 10), "to a third");
	run(&sa, &sb);
	CHECK(sb.msgs == 2 && sb.rx.stat_not_ours == 1, "not ours");
	// A block wrecked: the packet CRC fails, nothing is delivered
	CHECK(p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, false, m, 100), "send");
	wreck = 1u << 3;
	run(&sa, &sb);
	CHECK(sb.msgs == 2 && sb.rx.stat_crc_fail == 1, "a damaged unconfirmed packet");
}

static void test_confirmed(void)
{
	uint8_t m[P25_LLC_MSG_MAX];

	station_init(&sa, A_ID, true);
	station_init(&sb, B_ID, true);
	fill(m, 100, 7);
	CHECK(p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, 100), "send");
	CHECK(sa.tx.pkt.hdr.syn && sa.tx.pkt.hdr.ns == 0, "the first packet resynchronizes");
	units_on_air = 0;
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "acknowledged");
	CHECK(units_on_air == 2, "packet and ACK (%u)", units_on_air);
	CHECK(sb.msgs == 1 && sb.last_len == 100 && memcmp(sb.last, m, 100) == 0 && sb.last_from == A_ID, "received");

	// The next is N(S) 1, no SYN
	fill(m, 50, 9);
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, 50);
	CHECK(!sa.tx.pkt.hdr.syn && sa.tx.pkt.hdr.ns == 1, "N(S) 1");
	CHECK(run(&sa, &sb) == P25_LLC_SENT && sb.msgs == 2, "second");

	// Two fragments: 512 then 88
	fill(m, P25_LLC_MSG_MAX, 3);
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, P25_LLC_MSG_MAX);
	CHECK(sa.tx.frag == P25_PDU_FRAG_MAX && sa.tx.pkt.hdr.fsnf == 0, "first in chain");
	units_on_air = 0;
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "chain acknowledged");
	CHECK(units_on_air == 4, "two packets, two ACKs (%u)", units_on_air);
	CHECK(sb.msgs == 3 && sb.last_len == P25_LLC_MSG_MAX && memcmp(sb.last, m, P25_LLC_MSG_MAX) == 0, "reassembled");
}

static void test_lost_ack(void)
{
	uint8_t m[60];
	p25_llc_rx_out_t ob, oa;

	station_init(&sa, A_ID, true);
	station_init(&sb, B_ID, true);
	fill(m, sizeof m, 5);
	// A resynchronizing packet turns duplicate detection off (3.2.2): its copy after a lost ACK is delivered again
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m);
	CHECK(sa.tx.pkt.hdr.syn, "SYN");
	send_data(&sa.tx, &sb.rx, &ob);
	took(&sb, &ob);
	lose = true;
	send_rsp(&ob, &sb.link, &sa.rx, &oa);
	now += P25_LLC_TRETRY_MS;
	p25_llc_tx_tick(&sa.tx, now);
	CHECK(run(&sa, &sb) == P25_LLC_SENT && sb.msgs == 2 && sb.rx.stat_dups == 0, "a SYN copy is not a duplicate");

	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m);
	CHECK(!sa.tx.pkt.hdr.syn, "no SYN once answered");
	send_data(&sa.tx, &sb.rx, &ob);
	took(&sb, &ob);
	CHECK(sb.msgs == 3 && ob.respond && ob.rsp.kind == P25_RSP_ACK, "taken and ACKed");
	lose = true;
	send_rsp(&ob, &sb.link, &sa.rx, &oa);
	CHECK(!oa.heard_rsp, "the ACK is lost");
	now += P25_LLC_TRETRY_MS - 100;
	p25_llc_tx_tick(&sa.tx, now);
	CHECK(sa.tx.state == P25_LLC_TX_WAIT, "still waiting");
	now += 100;
	p25_llc_tx_tick(&sa.tx, now);
	CHECK(sa.tx.state == P25_LLC_TX_READY && sa.tx.stat_timeouts == 2, "sent again after TRETRY");
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "acknowledged the second time");
	CHECK(sb.msgs == 3 && sb.rx.stat_dups == 1, "the copy is a duplicate, not delivered twice");
}

static void test_selective(void)
{
	uint8_t m[400];

	station_init(&sa, A_ID, true);
	station_init(&sb, B_ID, true);
	fill(m, sizeof m, 11);
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m);
	wreck = 1u << 4 | 1u << 9;	// data blocks 3 and 8
	units_on_air = 0;
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "delivered");
	CHECK(sa.tx.stat_retry_sel == 1, "one selective retry (%u)", (unsigned)sa.tx.stat_retry_sel);
	CHECK(units_on_air == 4, "packet, SACK, retry, ACK (%u)", units_on_air);
	CHECK(sb.msgs == 1 && sb.last_len == sizeof m && memcmp(sb.last, m, sizeof m) == 0, "intact");

	// The first data block (its source) wrecked: the SACK goes to the peer heard last
	fill(m, 200, 12);
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, 200);
	wreck = 1u << 1;
	CHECK(run(&sa, &sb) == P25_LLC_SENT && sb.msgs == 2, "the source block lost and resent");
}

static void test_fail(void)
{
	uint8_t m[30] = { 0 };

	station_init(&sa, A_ID, true);
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m);
	units_on_air = 0;
	// Nobody answers
	for (int i = 0; i < 100 && !sa.tx.done; i++) {
		p25_llc_rx_out_t o;

		if (sa.tx.state == P25_LLC_TX_READY)
			send_data(&sa.tx, NULL, &o);
		now += 500;
		p25_llc_tx_tick(&sa.tx, now);
	}
	p25_llc_result_t res;

	CHECK(p25_llc_tx_result(&sa.tx, &res) && res == P25_LLC_FAILED, "failed");
	CHECK(units_on_air == P25_LLC_TXMAX, "TXMAX transmissions (%u)", units_on_air);
	CHECK(!p25_llc_tx_result(&sa.tx, &res), "the result once");

	// A NACK for the packet CRC: a full retry; a NACK undeliverable: refused. A response with another N(R), or from
	// another unit, is ignored
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m);
	{
		p25_llc_rx_out_t o;

		send_data(&sa.tx, NULL, &o);
	}
	p25_pdu_rsp_t r = { .outbound = true, .kind = P25_RSP_NACK_CRC, .status = (uint8_t)((sa.tx.vs + 1) & 7),
			    .llid = A_ID, .src = B_ID };

	p25_llc_tx_response(&sa.tx, &r, 0);
	CHECK(sa.tx.state == P25_LLC_TX_WAIT, "another N(R): ignored");
	r.status = sa.tx.vs;
	r.src = 0x009999;
	p25_llc_tx_response(&sa.tx, &r, 0);
	CHECK(sa.tx.state == P25_LLC_TX_WAIT, "another unit's: ignored");
	r.src = B_ID;
	p25_llc_tx_response(&sa.tx, &r, 0);
	CHECK(sa.tx.state == P25_LLC_TX_READY && sa.tx.pkt.nsel == sa.tx.pkt.btf_full && sa.tx.stat_retry_full == 1,
	      "full retry");
	{
		p25_llc_rx_out_t o;

		send_data(&sa.tx, NULL, &o);
	}
	r.kind = P25_RSP_KIND(1, 4);	// NACK undeliverable
	p25_llc_tx_response(&sa.tx, &r, 0);
	CHECK(p25_llc_tx_result(&sa.tx, &res) && res == P25_LLC_REFUSED, "refused");
}

// Address qualification (TIA-102.BAED-A 3.1.3): an inbound packet (I/O clear) carries its sender's LLID, so a unit
// with that LLID doesn't take it; a confirmed packet to everyone is taken without an answer
static void test_qualify(void)
{
	uint8_t m[40];
	p25_llc_rx_out_t o;
	p25_pdu_tx_hdr_t h = { .confirmed = true, .ea = true, .sap = P25_SAP_PACKET, .mfid = P25_MFID_STD,
			       .dst = P25_LLID_ALL, .src = A_ID, .syn = true, .fsnf = P25_FSNF_ONLY };

	station_init(&sa, A_ID, false);
	station_init(&sb, A_ID, false);	// (a unit with the sender's ID)
	fill(m, sizeof m, 33);
	CHECK(p25_llc_tx_send_buf(&sa.tx, 0, P25_SAP_PACKET, false, m, sizeof m), "inbound packet");
	send_data(&sa.tx, &sb.rx, &o);
	CHECK(!o.fragment && sb.rx.stat_not_ours == 1, "an inbound packet's LLID is its sender's: not ours");

	station_init(&sa, A_ID, true);
	station_init(&sb, B_ID, true);
	CHECK(p25_pdu_tx_build_buf(&sa.tx.pkt, &h, m, sizeof m), "a confirmed packet to everyone");
	p25_pdu_tx_start(&sa.tx.pkt, 0x293, P25_SS_UNKNOWN, 0);
	send_data(&sa.tx, &sb.rx, &o);
	CHECK(o.fragment && o.frag_len == sizeof m && !o.respond, "taken, not answered");
}

// Asymmetric: we are a subscriber talking to a fixed station. Inbound packets carry our LLID only; the station's
// outbound packets carry ours as the destination
static void test_asymmetric(void)
{
	uint8_t m[120];
	p25_llc_rx_out_t of, os;
	station_t *su = &sa;
	p25_llc_rx_t fne_rx;
	p25_llc_link_t fne = { .symmetric = false, .fne = true, .self = 0x999, .nac = 0x293, .ss = P25_SS_UNKNOWN };

	station_init(su, A_ID, false);
	p25_llc_rx_init(&fne_rx, &fne);	// (the fixed station's receiver: an inbound packet's one LLID is its sender's)
	fill(m, sizeof m, 21);
	p25_llc_tx_send_buf(&su->tx, 0, P25_SAP_PACKET, true, m, sizeof m);
	CHECK(su->tx.pkt.hdr.llid == A_ID && su->tx.pkt.hdr.sap == P25_SAP_PACKET && !su->tx.pkt.hdr.outbound,
	      "inbound: our LLID, the real SAP");
	send_data(&su->tx, &fne_rx, &of);
	CHECK(of.fragment && of.frag_first && of.frag_last && of.frag_len == sizeof m && memcmp(of.frag, m, sizeof m) == 0 &&
	      of.from == A_ID, "the station has it, from our LLID");

	// The station's outbound packet to us; our ACK is inbound with our LLID and X set
	{
		p25_pdu_tx_hdr_t h = { .confirmed = true, .ea = false, .outbound = true, .sap = P25_SAP_PACKET,
				       .dst = A_ID, .syn = true, .ns = 0, .fsnf = P25_FSNF_ONLY };
		uint8_t chunk[64];
		uint16_t at = 0, n;
		p25_pdu_tx_t pkt;

		p25_pdu_tx_build_buf(&pkt, &h, m, 40);
		p25_pdu_tx_start(&pkt, 0x293, P25_SS_UNKNOWN, 0);
		while ((n = p25_pdu_tx_next(&pkt, chunk, 64)) != 0) {
			air_syms_copy(unit, at, chunk, 0, n);
			at = (uint16_t)(at + n);
		}
		deliver(&su->rx, at, &os);
		CHECK(os.fragment && os.frag_last && os.frag_len == 40 && os.to == A_ID, "outbound packet taken");
		CHECK(os.respond && os.rsp.kind == P25_RSP_ACK && os.rsp.llid == A_ID && os.rsp.x && !os.rsp.outbound,
		      "inbound ACK");
	}
}

// We are the fixed station (link.fne): outbound to a unit with its LLID, its inbound ACK with its own; and its inbound
// packet taken from any unit, our outbound ACK to it
static void test_as_fixed_station(void)
{
	uint8_t m[90];
	p25_llc_rx_out_t ob, oa;

	station_init(&sa, A_ID, false);
	sa.link.fne = true;
	p25_llc_tx_link(&sa.tx, &sa.link);
	p25_llc_rx_link(&sa.rx, &sa.link);
	station_init(&sb, B_ID, false);	// the unit, asymmetric
	fill(m, sizeof m, 31);
	CHECK(p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, true, m, sizeof m), "send");
	CHECK(sa.tx.pkt.hdr.llid == B_ID && sa.tx.pkt.hdr.outbound && sa.tx.pkt.hdr.sap == P25_SAP_PACKET,
	      "outbound, the unit's LLID, no second header");
	CHECK(run(&sa, &sb) == P25_LLC_SENT, "the unit acknowledged");
	CHECK(sb.msgs == 1 && sb.last_len == sizeof m && memcmp(sb.last, m, sizeof m) == 0, "the unit has it");
	CHECK(sa.tx.stat_rsp_ok == 1 && sa.tx.stat_rsp_ignored == 0, "its inbound ACK taken");

	// The unit's inbound packet: ours whatever its LLID, from that unit, our ACK outbound to it
	p25_llc_tx_send_buf(&sb.tx, 0, P25_SAP_PACKET, true, m, 40);
	CHECK(sb.tx.pkt.hdr.llid == B_ID && !sb.tx.pkt.hdr.outbound, "inbound with its own LLID");
	send_data(&sb.tx, &sa.rx, &oa);
	took(&sa, &oa);
	CHECK(sa.msgs == 1 && sa.last_from == B_ID && sa.last_to == A_ID && sa.last_len == 40, "taken from the unit");
	CHECK(oa.respond && oa.rsp.outbound && oa.rsp.x && oa.rsp.llid == B_ID, "our ACK: outbound to the unit");
	send_rsp(&oa, &sa.link, &sb.rx, &ob);
	CHECK(ob.heard_rsp, "it hears the ACK");
	p25_llc_tx_response(&sb.tx, &ob.rsp_in, ob.rsp_flags);
	p25_llc_result_t res;

	p25_llc_tx_tick(&sb.tx, now);
	CHECK(p25_llc_tx_result(&sb.tx, &res) && res == P25_LLC_SENT, "the unit's packet acknowledged");
	// An outbound packet from another fixed station is not ours to take
	p25_llc_tx_send_buf(&sa.tx, B_ID, P25_SAP_PACKET, false, m, 20);
	send_data(&sa.tx, &sa.rx, &oa);
	CHECK(!oa.fragment && sa.rx.stat_not_ours == 1, "outbound refused as the fixed station");
}

int main(void)
{
	test_unconfirmed();
	test_confirmed();
	test_lost_ack();
	test_selective();
	test_fail();
	test_qualify();
	test_asymmetric();
	test_as_fixed_station();
	printf("p25LlcTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
