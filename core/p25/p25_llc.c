// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data link control (p25_llc.h, docs/spec/p25-data.md 4). Clause numbers are TIA-102.BAED-A's.
#include "../config.h"
#if CONFIG_P25_DATA	// the whole file
#include "p25_llc.h"

#include <string.h>

#define RSP_CLASS(kind)	((kind) >> 3)

// ── Sender (3.2.5, 3.3.4) ──
void p25_llc_tx_init(p25_llc_tx_t *t, const p25_llc_link_t *link)
{
	memset(t, 0, sizeof *t);
	t->link = *link;
	t->syn = true;		// the first packet after start-up resynchronizes (3.2.2)
}

void p25_llc_tx_link(p25_llc_tx_t *t, const p25_llc_link_t *link)
{
	t->link = *link;
	t->syn = true;		// ... and the first after a channel change
}

static void finish(p25_llc_tx_t *t, p25_llc_result_t result)
{
	t->state = P25_LLC_TX_IDLE;
	t->done = true;
	t->result = (uint8_t)result;
}

// The next fragment of the message as a data packet, ready to go
static void next_fragment(p25_llc_tx_t *t)
{
	uint16_t left = (uint16_t)(t->len - t->msg_done);
	bool first = t->msg_done == 0, last;
	p25_pdu_tx_hdr_t h;

	t->frag = left > P25_PDU_FRAG_MAX ? P25_PDU_FRAG_MAX : left;
	last = t->msg_done + t->frag == t->len;
	memset(&h, 0, sizeof h);
	h.confirmed = t->confirmed;
	h.ea = t->link.symmetric;
	h.outbound = t->link.fne;	// a subscriber's are inbound, the fixed station's outbound (asymmetric)
	h.sap = t->sap;
	h.mfid = P25_MFID_STD;
	// Asymmetric: the one LLID is the unit's: the source of an inbound packet, the destination of an outbound one
	// (2.1.2)
	h.dst = t->link.symmetric || t->link.fne ? t->dst : t->link.self;
	h.src = t->link.self;
	if (t->confirmed) {
		// Fragment sequence numbers: 0 for the first, then 1..7, 1.. (3.2.3)
		t->fsn = first ? 0 : (uint8_t)(t->fsn == 7 ? 1 : t->fsn + 1);
		h.fsnf = (uint8_t)((last ? P25_FSNF_LIC : 0) | t->fsn);
		// Sequence numbers (3.2.5 step 2.5)
		if (t->syn) {
			t->vs = 0;
			h.syn = true;
		} else {
			t->vs = (uint8_t)((t->vs + 1) & 7);
		}
		h.ns = t->vs;
	}
	p25_pdu_tx_build(&t->pkt, &h, &t->msg, t->msg_done, t->frag);
	p25_pdu_tx_start(&t->pkt, t->link.nac, t->link.ss, 0);
	t->txnum = 0;
	t->state = P25_LLC_TX_READY;
}

bool p25_llc_tx_send(p25_llc_tx_t *t, uint32_t dst, uint8_t sap, bool confirmed, const p25_pdu_src_t *msg)
{
	uint16_t len = (uint16_t)(msg->n[0] + msg->n[1]);

	if (t->state != P25_LLC_TX_IDLE || len > P25_LLC_MSG_MAX || (!confirmed && len > P25_PDU_FRAG_MAX) ||
	    (confirmed && dst == P25_LLID_ALL))
		return false;
	t->msg = *msg;
	t->len = len;
	t->msg_done = 0;
	t->dst = dst;
	t->sap = sap;
	t->confirmed = confirmed;
	t->done = false;
	next_fragment(t);
	return true;
}

bool p25_llc_tx_send_buf(p25_llc_tx_t *t, uint32_t dst, uint8_t sap, bool confirmed, const uint8_t *msg, uint16_t len)
{
	p25_pdu_src_t s = { { msg, NULL }, { len, 0 } };

	return p25_llc_tx_send(t, dst, sap, confirmed, &s);
}

void p25_llc_tx_sent(p25_llc_tx_t *t, uint32_t now_ms)
{
	if (t->state != P25_LLC_TX_READY)
		return;
	t->stat_tx++;
	t->txnum++;
	if (!t->confirmed) {
		finish(t, P25_LLC_SENT);
		return;
	}
	t->t_sent = now_ms;
	t->state = P25_LLC_TX_WAIT;
}

// Send the packet again: in full (sel 0) or the blocks in sel. False, and the message failed, once TXMAX is reached
// (step 3.1.1)
static void again(p25_llc_tx_t *t, uint64_t sel)
{
	if (t->txnum >= P25_LLC_TXMAX) {
		finish(t, P25_LLC_FAILED);
		return;
	}
	p25_pdu_tx_start(&t->pkt, t->link.nac, t->link.ss, sel);
	t->state = P25_LLC_TX_READY;
}

void p25_llc_tx_response(p25_llc_tx_t *t, const p25_pdu_rsp_t *r, uint64_t flags)
{
	// Valid (step 3.2.1): about the packet in hand, N(R) = V(S); addressed to us; from the destination when it says
	// (as the fixed station the response is inbound from the unit: its LLID)
	uint32_t llid = !t->link.symmetric && t->link.fne ? t->dst : t->link.self;

	if (t->state != P25_LLC_TX_WAIT || r->status != t->vs || r->llid != llid ||
	    (t->link.symmetric && !r->x && r->src != t->dst)) {
		t->stat_rsp_ignored++;
		return;
	}
	t->stat_rsp_ok++;
	if (r->kind == P25_RSP_ACK) {
		t->syn = false;		// a resynchronization holds once answered (3.2.2)
		t->msg_done = (uint16_t)(t->msg_done + t->frag);
		if (t->msg_done >= t->len)
			finish(t, P25_LLC_SENT);
		else
			next_fragment(t);
	} else if (r->kind == P25_RSP_NACK_CRC) {
		t->stat_retry_full++;
		again(t, 0);
	} else if (r->kind == P25_RSP_SACK) {
		uint64_t all = (t->pkt.btf_full >= 64 ? ~0ull : (1ull << t->pkt.btf_full) - 1), want = ~flags & all;

		// Flags that say nothing is missing, or whose CRC failed (0 then): the blocks of the last transmission
		// (step 6.1.1)
		if (!want || !flags)
			want = t->pkt.sel;
		t->stat_retry_sel++;
		again(t, want);
	} else if (RSP_CLASS(r->kind) == 1) {
		finish(t, P25_LLC_REFUSED);
	}
	// (any other meaning: discarded, step 3.2.4)
}

void p25_llc_tx_tick(p25_llc_tx_t *t, uint32_t now_ms)
{
	if (t->state == P25_LLC_TX_WAIT && (uint32_t)(now_ms - t->t_sent) >= P25_LLC_TRETRY_MS) {
		t->stat_timeouts++;
		again(t, t->pkt.sel);	// the last data packet sent, as it was (step 3.2.5)
	}
}

bool p25_llc_tx_result(p25_llc_tx_t *t, p25_llc_result_t *result)
{
	if (!t->done)
		return false;
	t->done = false;
	*result = (p25_llc_result_t)t->result;
	return true;
}

void p25_llc_tx_abort(p25_llc_tx_t *t)
{
	t->state = P25_LLC_TX_IDLE;
	t->done = false;
}

// ── Receiver (3.1, 3.2.6, 3.3.5) ──
void p25_llc_rx_init(p25_llc_rx_t *r, const p25_llc_link_t *link)
{
	memset(r, 0, sizeof *r);
	r->link = *link;
	p25_pdu_rx_reset(&r->pdu);
}

void p25_llc_rx_link(p25_llc_rx_t *r, const p25_llc_link_t *link)
{
	r->link = *link;
	r->vr_valid = r->crclast_valid = false;
	r->chain = false;
	p25_pdu_rx_reset(&r->pdu);
}

void p25_llc_rx_begin(p25_llc_rx_t *r)
{
	p25_pdu_rx_begin(&r->pdu);
}

// Our response to the packet in hand: to its source, from us
static void respond(p25_llc_rx_t *r, p25_llc_rx_out_t *out, uint8_t kind, uint8_t status, uint32_t src, uint64_t flags)
{
	p25_pdu_rsp_t *q = &out->rsp;

	// A confirmed packet to everyone is taken without an answer: every unit's would collide
	if ((r->pdu.pkt && r->pdu.pkt_llid == P25_LLID_ALL) || r->pdu.hdr.llid == P25_LLID_ALL)
		return;

	memset(q, 0, sizeof *q);
	q->kind = kind;
	q->status = status;
	q->mfid = P25_MFID_STD;
	if (r->link.symmetric) {
		// Enhanced addressing: the destination (the packet's source) in the header, X clear and our LLID after it
		// (5.5). I/O set: the header's address is a destination, as on an enhanced addressing data packet (5.7)
		q->outbound = true;
		q->llid = src;
		q->x = false;
		q->src = r->link.self;
	} else if (r->link.fne) {
		// As the fixed station: outbound, to the unit (its LLID the one address)
		q->outbound = true;
		q->llid = src;
		q->x = true;
	} else {
		// To the fixed station: inbound, our LLID the one address
		q->llid = r->link.self;
		q->x = true;
	}
	out->respond = true;
	out->flags = flags;
}

// A fragment accepted (step 12): to the caller when it is in sequence. An out of sequence one, or one from another
// source, ends the chain in hand: its message is incomplete and goes (step 13.2)
static void fragment(p25_llc_rx_t *r, p25_llc_rx_out_t *out, uint8_t fsnf, const uint8_t *data, uint16_t len,
		     uint32_t src, uint8_t sap)
{
	uint8_t fsn = fsnf & 7;
	bool lic = (fsnf & P25_FSNF_LIC) != 0;

	if (fsn != 0 && (!r->chain || fsn != r->fsn_next || src != r->chain_from)) {
		if (r->chain)
			r->stat_chain_lost++;
		r->chain = false;
		return;
	}
	out->fragment = true;
	out->frag_first = fsn == 0;
	out->frag_last = lic;
	out->frag = data;
	out->frag_len = len;
	out->from = src;
	out->to = !r->link.symmetric && r->link.fne ? r->link.self : r->pdu.pkt_llid;	// (the fixed station's own)
	out->sap = sap;
	r->chain = !lic;
	r->chain_from = src;
	r->fsn_next = (uint8_t)(fsn == 7 ? 1 : fsn + 1);
	if (lic)
		r->stat_msgs++;
}

void p25_llc_rx_unit(p25_llc_rx_t *r, p25_llc_rx_out_t *out)
{
	p25_pdu_rx_t *p = &r->pdu;
	const uint8_t *data;
	uint16_t len;
	uint32_t src;
	uint8_t sap;

	memset(out, 0, sizeof *out);
	r->stat_units++;
	if (p->kind == P25_PDU_RX_RSP) {
		out->heard_rsp = true;
		out->rsp_in = p->rsp;
		out->rsp_flags = p->rsp_got;
		return;
	}
	if (p->kind != P25_PDU_RX_DATA) {
		r->stat_bad++;
		return;
	}
	// Qualification (3.1.2, 3.1.3): a standard MFID, and addressed to us or to everyone (or, unconfirmed, to the
	// group we listen to); as the fixed station, an inbound packet with one LLID (the unit's) from anyone. A unit
	// reads the address as a destination only with I/O set (outbound, or enhanced addressing): an inbound packet's
	// one LLID is its sender's (TIA-102.BAAA-B 5.4.1, 5.7)
	bool fne = !r->link.symmetric && r->link.fne;
	bool ours = fne ? !p->hdr.outbound && p->hdr.sap != P25_SAP_EA :
			  p->hdr.outbound &&
			  (p->hdr.llid == r->link.self || p->hdr.llid == P25_LLID_ALL ||
			   (r->link.group != 0 && p->hdr.llid == r->link.group && p->hdr.format == P25_PDU_FMT_UNC));

	if ((p->hdr.mfid != P25_MFID_STD && p->hdr.mfid != 0x01) || !ours) {
		r->stat_not_ours++;
		if (p->hdr.fmf)
			p25_pdu_rx_reset(p);	// (its blocks took the place of any packet of ours in hand)
		return;
	}
	r->stat_data++;
	if (p->hdr.format == P25_PDU_FMT_UNC) {
		if (!p25_pdu_rx_fragment(p, &data, &len, &src, &sap)) {
			r->stat_crc_fail++;	// silently discarded (3.3.5 step 3.1)
		} else {
			if (fne)
				src = p->hdr.llid;	// (the unit is the one LLID)
			fragment(r, out, P25_FSNF_ONLY, data, len, src, sap);	// (no fragments unconfirmed, 3.3.2)
		}
		p25_pdu_rx_reset(p);
		return;
	}
	// Confirmed. The source to answer: the one LLID as the fixed station; else the second header's once the first
	// block is in, else the peer's
	src = fne ? p->pkt_llid : r->peer;
	// (the source is in the first data block: readable before the rest is. Without it a SACK goes to the last peer)
	if (r->link.symmetric && (p->got & 1))
		src = (uint32_t)p->image[0] << 16 | (uint32_t)p->image[1] << 8 | p->image[2];
	if (!p->merged) {
		// A selective retry with no packet of its N(S) in hand: acknowledged and discarded when none is (step 2.1),
		// silently discarded when another one is (step 10.2)
		if (!p->pkt)
			respond(r, out, P25_RSP_ACK, p->hdr.ns, src, 0);
		return;
	}
	if (!p25_pdu_rx_complete(p)) {
		uint64_t all = p->pkt_btf >= 64 ? ~0ull : (1ull << p->pkt_btf) - 1;

		respond(r, out, P25_RSP_SACK, p->pkt_ns, src, p->got | ~all);	// (step 7; unused flags set)
		return;
	}
	if (!p25_pdu_rx_crc_ok(p)) {
		r->stat_crc_fail++;
		respond(r, out, P25_RSP_NACK_CRC, p->pkt_ns, src, 0);	// (step 8)
		p25_pdu_rx_reset(p);
		return;
	}
	if (!p25_pdu_rx_fragment(p, &data, &len, &src, &sap)) {
		p25_pdu_rx_reset(p);	// a second header that fails: not something to ACK
		return;
	}
	if (fne)
		src = p->pkt_llid;
	respond(r, out, P25_RSP_ACK, p->pkt_ns, r->link.symmetric || fne ? src : 0, 0);	// (step 6.1)
	// Duplicate detection (step 6.2), one peer at a time: another source starts afresh. A SYN packet resets it
	if ((r->link.symmetric || fne) && src != r->peer) {
		r->peer = src;
		r->vr_valid = r->crclast_valid = false;
	}
	if (p->pkt_syn)
		r->crclast_valid = false;
	{
		uint32_t crc = p25_pdu_rx_crc(p);
		bool dup = r->vr_valid && r->vr == p->pkt_ns && r->crclast_valid && r->crclast == crc;

		r->vr = p->pkt_ns;
		r->vr_valid = true;
		r->crclast = crc;
		r->crclast_valid = true;
		if (dup) {
			r->stat_dups++;
			p25_pdu_rx_reset(p);
			return;
		}
	}
	fragment(r, out, p->pkt_fsnf, data, len, src, sap);
	p25_pdu_rx_reset(p);
}

#endif
