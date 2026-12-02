// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data on a conventional channel: SCEP, its ARP, raw data (p25_data.h, docs/spec/p25-data.md 5). Clause
// numbers are TIA-102.BAEB-C's.
#include "../config.h"
#if CONFIG_P25_DATA	// the whole file
#include "p25_data.h"

#include <string.h>

enum {
	JOB_NONE,
	JOB_ARP,	// the datagram waits for its destination's ARP reply
	JOB_SEND,	// the link control has it
};

#define ARP_OP_REQUEST	1
#define ARP_OP_REPLY	2
// The protocol address type: the Packet Data SAP value (tables 4 and 5), not Ethernet's 0x0800 for IPv4
#define ARP_PROTO	P25_SAP_PACKET

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, (uint16_t)(v >> 16));
	put16(p + 2, (uint16_t)v);
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t get24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }

// ── ARP (3.3, 4.2): the Ethernet ARP payload with CAI hardware addresses (the 24-bit LLIDs) and the Packet Data SAP
// as the protocol type (tables 4, 5) ──
void p25_arp_build(uint8_t m[P25_ARP_BYTES], bool reply, uint32_t sha, uint32_t spa, uint32_t tha, uint32_t tpa)
{
	put16(m, P25_ARP_HW_CAI);
	put16(m + 2, ARP_PROTO);
	m[4] = 3;
	m[5] = 4;
	put16(m + 6, reply ? ARP_OP_REPLY : ARP_OP_REQUEST);
	put24(m + 8, sha);
	put32(m + 11, spa);
	put24(m + 15, tha);
	put32(m + 18, tpa);
}

bool p25_arp_parse(const uint8_t *m, uint16_t len, bool *reply, uint32_t *sha, uint32_t *spa, uint32_t *tha,
		   uint32_t *tpa)
{
	uint16_t op;

	if (len < P25_ARP_BYTES || get16(m) != P25_ARP_HW_CAI || get16(m + 2) != ARP_PROTO || m[4] != 3 || m[5] != 4)
		return false;
	op = get16(m + 6);
	if (op != ARP_OP_REQUEST && op != ARP_OP_REPLY)
		return false;
	*reply = op == ARP_OP_REPLY;
	*sha = get24(m + 8);
	*spa = get32(m + 11);
	*tha = get24(m + 15);
	*tpa = get32(m + 18);
	return true;
}

uint32_t p25_data_arp_lookup(const p25_data_t *d, uint32_t ip)
{
	for (unsigned i = 0; i < P25_ARP_ENTRIES; i++)
		if (d->arp[i].llid && d->arp[i].ip == ip)
			return d->arp[i].llid;
	return 0;
}

void p25_data_arp_learn(p25_data_t *d, uint32_t ip, uint32_t llid)
{
	p25_arp_entry_t *e = &d->arp[0];

	// Never an address no unit can have, nor a group LLID (a source is never everyone)
	if (ip == 0 || (ip >> 24) >= 224 || llid == 0 || llid >= 0x989680u)
		return;
	for (unsigned i = 0; i < P25_ARP_ENTRIES; i++) {
		if (d->arp[i].llid && d->arp[i].ip == ip) {
			e = &d->arp[i];
			break;
		}
		if (!d->arp[i].llid || (int32_t)(d->arp[i].at_ms - e->at_ms) < 0)
			e = &d->arp[i];	// a free entry, else the oldest
		if (!d->arp[i].llid)
			break;
	}
	e->ip = ip;
	e->llid = llid;
	e->at_ms = d->now;
}

// ── Set-up ──
void p25_data_begin(p25_data_t *d, const p25_data_cfg_t *cfg, const p25_data_hooks_t *hooks, uint32_t now_ms,
		    p25_data_stats_t *stats)
{
	memset(d, 0, sizeof *d);
	d->stats = stats;
	d->cfg = *cfg;
	d->hooks = *hooks;
	d->now = now_ms;
	d->ip_id = (uint16_t)(now_ms ^ cfg->link.self);
	p25_llc_tx_init(&d->tx, &cfg->link);
	p25_llc_rx_init(&d->rx, &cfg->link);
}

void p25_data_set(p25_data_t *d, const p25_data_cfg_t *cfg)
{
	d->cfg = *cfg;
	p25_llc_tx_link(&d->tx, &cfg->link);
	p25_llc_rx_link(&d->rx, &cfg->link);
}

// ── Sending ──
static void ip_header(p25_data_t *d, uint32_t src, uint32_t dst, uint8_t ttl, uint8_t protocol, uint16_t l4_len)
{
	uint8_t *h = d->iphdr;
	uint32_t sum = 0;

	memset(h, 0, sizeof d->iphdr);
	h[0] = 0x45;
	put16(h + 2, (uint16_t)(20 + l4_len));
	put16(h + 4, d->ip_id++);
	h[8] = ttl ? ttl : P25_DATA_TTL;
	h[9] = protocol;
	put32(h + 12, src);
	put32(h + 16, dst);
	for (unsigned i = 0; i < 20; i += 2)
		sum += get16(h + i);
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	put16(h + 10, (uint16_t)~sum);
}

static void job_end(p25_data_t *d, bool ok)
{
	d->job = JOB_NONE;
	d->job_ok = ok;
	if (ok)
		d->stats->tx_ok++;
	else
		d->stats->tx_failed++;
}

// The datagram in d->msg to llid: to the link control
static void job_go(p25_data_t *d, uint32_t llid, bool group)
{
	uint16_t len = (uint16_t)(d->msg.n[0] + d->msg.n[1]);
	bool cnf = !group && (d->cfg.confirmed || len > P25_PDU_FRAG_MAX);

	if (!p25_llc_tx_send(&d->tx, group ? P25_LLID_ALL : llid, P25_SAP_PACKET, cnf, &d->msg)) {
		job_end(d, false);
		return;
	}
	d->job = JOB_SEND;
}

static void arp_request(p25_data_t *d)
{
	p25_arp_build(d->side_buf, false, d->cfg.link.self, get32(d->iphdr + 12), 0, d->job_ip);
	d->side_want = true;
	d->arp_at = d->now;
	d->arp_tries++;
	d->stats->arp_req_tx++;
}

int p25_data_send_ip(p25_data_t *d, bool group, uint32_t dst_llid, uint32_t src_ip, uint32_t dst_ip, uint8_t ttl,
		     uint8_t protocol, const uint8_t *l4, uint16_t len)
{
	uint32_t llid = dst_llid;

	if ((uint32_t)len + 20 > P25_LLC_MSG_MAX || (group && len + 20 > P25_PDU_FRAG_MAX))
		return -1;	// (to everyone it goes unconfirmed: one packet)
	if (d->job != JOB_NONE || d->tx.state != P25_LLC_TX_IDLE)
		return 0;
	d->stats->tx_datagrams++;
	ip_header(d, src_ip, dst_ip, group ? 1 : ttl, protocol, len);
	d->msg.p[0] = d->iphdr;
	d->msg.n[0] = 20;
	d->msg.p[1] = l4;
	d->msg.n[1] = len;
	d->job_ok = false;
	if (!group && !llid) {
		llid = p25_data_arp_lookup(d, dst_ip);
		if (!llid) {
			// Not known: ask everyone, and hold the datagram until the answer (3.3)
			d->stats->arp_miss++;
			d->job = JOB_ARP;
			d->job_ip = dst_ip;
			d->arp_tries = 0;
			arp_request(d);
			return 1;
		}
	}
	job_go(d, llid, group);
	return 1;
}

#if CONFIG_P25_LOCATION
int p25_data_send_loc(p25_data_t *d, uint32_t dst, const uint8_t *data, uint16_t len)
{
	// Tier 1 is direct and repeated data only (BAJB-B 2.1.3): the packet names its source
	if (len == 0 || len > P25_LOC_MAX || !d->cfg.link.symmetric || dst == 0)
		return -1;
	if (d->loc_want)
		return 0;
	memcpy(d->loc_buf, data, len);
	d->loc_len = (uint8_t)len;
	d->loc_dst = dst;
	d->loc_want = true;
	return 1;
}
#endif

int p25_data_send_raw(p25_data_t *d, bool group, uint32_t dst_llid, const uint8_t *data, uint16_t len)
{
	if (len > P25_PDU_FRAG_MAX)
		return -1;
	if (d->job != JOB_NONE || d->tx.state != P25_LLC_TX_IDLE)
		return 0;
	d->msg.p[0] = data;
	d->msg.n[0] = len;
	d->msg.p[1] = NULL;
	d->msg.n[1] = 0;
	d->job_ok = false;
	d->stats->tx_raw++;
	if (!p25_llc_tx_send(&d->tx, group ? P25_LLID_ALL : dst_llid, P25_SAP_USER, false, &d->msg))
		return -1;
	d->job = JOB_SEND;
	return 1;
}

bool p25_data_busy(const p25_data_t *d)
{
	return d->job != JOB_NONE;
}

bool p25_data_ok(const p25_data_t *d)
{
	return d->job_ok;
}

// ── Receiving ──
void p25_data_rx_ready(p25_data_t *d)
{
	d->rx_ready = true;
}

static void got_arp(p25_data_t *d, const p25_llc_rx_out_t *o)
{
	bool reply;
	uint32_t sha, spa, tha, tpa;

	d->stats->arp_raw_len = (uint8_t)(o->frag_len < sizeof d->stats->arp_raw ? o->frag_len : sizeof d->stats->arp_raw);
	memcpy(d->stats->arp_raw, o->frag, d->stats->arp_raw_len);
	if (o->frag_first != o->frag_last || !p25_arp_parse(o->frag, o->frag_len, &reply, &sha, &spa, &tha, &tpa)) {
		d->stats->arp_bad++;
		return;
	}
	// The sender's binding, from a request or a reply (an answer to someone else's request is worth knowing too)
	p25_data_arp_learn(d, spa, sha);
	if (reply) {
		d->stats->arp_rep_rx++;
		return;
	}
	d->stats->arp_req_rx++;
	if (d->hooks.is_ours && d->hooks.is_ours(tpa, d->hooks.ctx) && !d->side_want) {
		p25_arp_build(d->side_buf, true, d->cfg.link.self, tpa, sha, spa);
		d->side_want = true;
		d->stats->arp_rep_tx++;
	}
}

// A datagram's first fragment: a plausible IPv4 header, and the source's binding (symmetric addressing carries the
// source unit)
static bool got_ip_head(p25_data_t *d, const p25_llc_rx_out_t *o)
{
	const uint8_t *h = o->frag;

	if (o->frag_len < 20 || (h[0] >> 4) != 4 || (h[0] & 15) < 5) {
		d->stats->rx_bad_ip++;
		return false;
	}
	if (o->from && o->to != P25_LLID_ALL)
		p25_data_arp_learn(d, get32(h + 12), o->from);
	return true;
}

static void got_unit(p25_data_t *d)
{
	p25_llc_rx_out_t o;

	// (the header of a data packet, before the link control is done with the unit and clears it)
	if (d->rx.pdu.kind == P25_PDU_RX_DATA)
		memcpy(d->stats->last_data_hdr, d->rx.pdu.last_hdr, sizeof d->stats->last_data_hdr);
	p25_llc_rx_unit(&d->rx, &o);
	if (o.fragment)
		d->stats->last_data_sap = o.sap;
	if (o.fragment && d->caps != NULL) {
		p25_data_cap_t *c = &d->caps->pkt[d->caps->next];
		c->from = o.from;
		c->to = o.to;
		c->sap = o.sap;
		c->first = o.frag_first;
		c->last = o.frag_last;
		c->len = o.frag_len;
		memcpy(c->b, o.frag, o.frag_len < P25_DATA_CAP_BYTES ? o.frag_len : P25_DATA_CAP_BYTES);
		d->caps->next = (uint8_t)((d->caps->next + 1u) % P25_DATA_CAP_N);
		d->caps->count++;
	}
	if (o.heard_rsp) {
		d->stats->rsp_rx++;
		d->stats->last_rsp_kind = o.rsp_in.kind;
		d->stats->last_rsp_status = o.rsp_in.status;
		d->stats->last_rsp_x = o.rsp_in.x;
		d->stats->last_rsp_io = o.rsp_in.outbound;
		d->stats->last_rsp_llid = o.rsp_in.llid;
		d->stats->last_rsp_src = o.rsp_in.src;
	}
	if (o.respond) {
		d->rsp_want = true;
		d->rsp = o.rsp;
		d->rsp_flags = o.flags;
	}
	if (o.heard_rsp)
		p25_llc_tx_response(&d->tx, &o.rsp_in, o.rsp_flags);
	if (!o.fragment)
		return;
	switch (o.sap) {
	case P25_SAP_PACKET:
		if (o.frag_first && !got_ip_head(d, &o))
			return;
		if (o.frag_last)
			d->stats->rx_datagrams++;
		if (d->hooks.frag &&
		    !d->hooks.frag(o.frag_first, o.frag_last, o.to == P25_LLID_ALL, o.from, o.frag, o.frag_len, d->hooks.ctx))
			d->stats->rx_host_refused++;
		break;
	case P25_SAP_ARP:
		got_arp(d, &o);
		break;
#if CONFIG_P25_LOCATION
	case P25_SAP_LOCATION:
		if (o.frag_first && o.frag_last && d->hooks.loc) {
			d->stats->rx_loc++;
			d->hooks.loc(o.to, o.from, o.frag, o.frag_len, d->hooks.ctx);
		}
		break;
#endif
	case P25_SAP_USER:
		if (o.frag_first && o.frag_last && d->hooks.raw) {
			d->stats->rx_raw++;
			d->hooks.raw(o.to == P25_LLID_ALL, o.from, o.frag, o.frag_len, d->hooks.ctx);
		}
		break;
	default:
		d->stats->rx_other_sap++;
		d->stats->last_other_sap = o.sap;
		break;
	}
}

// What a counter that restarts with the channel moved since it was last added to the total
static void add(uint32_t *total, uint32_t *seen, uint32_t now)
{
	*total += now - *seen;
	*seen = now;
}

// The link control's and the packet receiver's counters into the caller's
static void count(p25_data_t *d)
{
	p25_data_stats_t *st = d->stats;
	uint32_t heads = d->rx.pdu.heads;

	add(&st->units, &d->seen_units, d->rx.stat_units);
	add(&st->units_bad, &d->seen_bad, d->rx.stat_bad);
	add(&st->not_ours, &d->seen_not_ours, d->rx.stat_not_ours);
	add(&st->rx_crc_fail, &d->seen_crc, d->rx.stat_crc_fail);
	add(&st->rx_dups, &d->seen_dups, d->rx.stat_dups);
	add(&st->rx_chain_lost, &d->seen_chain, d->rx.stat_chain_lost);
	add(&st->rsp_ok, &d->seen_rsp_ok, d->tx.stat_rsp_ok);
	add(&st->rsp_ignored, &d->seen_rsp_ign, d->tx.stat_rsp_ignored);
	add(&st->heads_bad, &d->seen_heads_bad, d->rx.pdu.heads_bad);
	if (heads != d->seen_heads) {
		// (the provider's task writes these: a header that came in meanwhile shows at the next tick)
		st->last_hdr_ok = d->rx.pdu.last_hdr_ok;
		memcpy(st->last_hdr, d->rx.pdu.last_hdr, sizeof st->last_hdr);
	}
	add(&st->heads, &d->seen_heads, heads);
}

void p25_data_tick(p25_data_t *d, uint32_t now_ms)
{
	p25_llc_result_t res;

	d->now = now_ms;
	if (d->rx_ready) {
		got_unit(d);
		d->rx_ready = false;	// (after: the provider's task may start the next one in rx.pdu from here)
	}
	p25_llc_tx_tick(&d->tx, now_ms);
	if (d->job == JOB_SEND && p25_llc_tx_result(&d->tx, &res))
		job_end(d, res == P25_LLC_SENT);
	if (d->job == JOB_ARP) {
		uint32_t llid = p25_data_arp_lookup(d, d->job_ip);

		if (llid) {
			job_go(d, llid, false);
		} else if (!d->side_want && (uint32_t)(now_ms - d->arp_at) >= P25_ARP_WAIT_MS) {
			if (d->arp_tries >= P25_ARP_TRIES)
				job_end(d, false);	// (no answer: the ARP procedure failed)
			else
				arp_request(d);
		}
	}
	count(d);
}

p25_data_tx_kind_t p25_data_next(p25_data_t *d, bool channel_free)
{
	if (d->rsp_want)
		return P25_DATA_TX_RSP;
	if (!channel_free)
		return P25_DATA_TX_NONE;
	if (d->side_want) {
		// Its packet is built here: the request's or the reply's message is final now
		p25_pdu_tx_hdr_t h = { .confirmed = false, .ea = d->cfg.link.symmetric, .sap = P25_SAP_ARP,
				       .mfid = P25_MFID_STD, .src = d->cfg.link.self };
		bool reply = get16(d->side_buf + 6) == ARP_OP_REPLY;

		h.dst = !d->cfg.link.symmetric ? d->cfg.link.self : reply ? get24(d->side_buf + 15) : P25_LLID_ALL;
		p25_pdu_tx_build_buf(&d->side, &h, d->side_buf, P25_ARP_BYTES);
		p25_pdu_tx_start(&d->side, d->cfg.link.nac, d->cfg.link.ss, 0);
		return P25_DATA_TX_SIDE;
	}
#if CONFIG_P25_LOCATION
	if (d->loc_want) {
		// The ARP message's packet is free (that one went, or none waits)
		p25_pdu_tx_hdr_t h = { .confirmed = false, .ea = true, .sap = P25_SAP_LOCATION, .mfid = P25_MFID_STD,
				       .src = d->cfg.link.self, .dst = d->loc_dst };

		p25_pdu_tx_build_buf(&d->side, &h, d->loc_buf, d->loc_len);
		p25_pdu_tx_start(&d->side, d->cfg.link.nac, d->cfg.link.ss, 0);
		return P25_DATA_TX_LOC;
	}
#endif
	if (d->tx.state == P25_LLC_TX_READY)
		return P25_DATA_TX_DATA;
	return P25_DATA_TX_NONE;
}

void p25_data_sent(p25_data_t *d, p25_data_tx_kind_t kind, bool on_air)
{
	switch (kind) {
	case P25_DATA_TX_RSP:
		// Not resent if it never went: the sender retries, and we answer that
		d->rsp_want = false;
		if (on_air)
			d->stats->rsp_tx++;
		break;
	case P25_DATA_TX_SIDE:
		if (on_air)
			d->side_want = false;
		break;
	case P25_DATA_TX_DATA:
		if (on_air)
			p25_llc_tx_sent(&d->tx, d->now);
		break;
#if CONFIG_P25_LOCATION
	case P25_DATA_TX_LOC:
		// Not sent again if it never went: the next trigger sends a fresh one
		d->loc_want = false;
		if (on_air)
			d->stats->tx_loc++;
		break;
#endif
	default:
		break;
	}
	if (kind == P25_DATA_TX_SIDE && on_air && d->job == JOB_ARP)
		d->arp_at = d->now;	// the reply's wait counts from when the request went
}

void p25_data_refused(p25_data_t *d)
{
	d->rsp_want = false;
	d->side_want = false;
#if CONFIG_P25_LOCATION
	d->loc_want = false;
#endif
	if (d->job != JOB_NONE) {
		p25_llc_tx_abort(&d->tx);
		job_end(d, false);
	}
}

#endif
