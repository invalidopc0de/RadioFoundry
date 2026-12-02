// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 data packets (p25_pdu.h, docs/spec/p25-data.md). Clause numbers are TIA-102.BAAA-B's.
#include "../config.h"
#if CONFIG_P25_DATA	// the whole file
#include "p25_pdu.h"

#include <string.h>

#include "../air/air_syms.h"

#define SS_EVERY	35	// information dibits between two status symbols
#define HEAD_SYMS	57	// frame sync and NID, the status symbol inside the NID included
#define HEAD_DIBITS	56

#define AN		0x40	// header octet 0: confirmation desired
#define IO		0x20	// header octet 0: outbound

static bool is_status(uint16_t s) { return s % (SS_EVERY + 1) == SS_EVERY; }
// The information dibit a (non status) symbol carries
static uint16_t info_dibit(uint16_t s) { return (uint16_t)(s - s / (SS_EVERY + 1)); }

static void put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

static uint32_t get24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }

static void put32(uint8_t *p, uint32_t v)
{
	put24(p, v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p) { return get24(p) << 8 | p[3]; }

static uint8_t block_octets(bool confirmed) { return confirmed ? 16 : 12; }

// ── Header and response blocks ──
uint8_t p25_pdu_hdr_format(const uint8_t blk[P25_BLOCK_BYTES])
{
	if (p25_tsbk_crc(blk) != (uint16_t)(blk[10] << 8 | blk[11]))
		return 0xFF;
	return blk[0] & 0x1F;
}

bool p25_pdu_hdr_parse(const uint8_t blk[P25_BLOCK_BYTES], p25_pdu_hdr_t *h)
{
	uint8_t f = p25_pdu_hdr_format(blk);

	if (f != P25_PDU_FMT_CNF && f != P25_PDU_FMT_UNC)
		return false;
	memset(h, 0, sizeof *h);
	h->format = f;
	h->outbound = (blk[0] & IO) != 0;
	h->sap = blk[1] & 0x3F;
	h->mfid = blk[2];
	h->llid = get24(blk + 3);
	h->fmf = (blk[6] & 0x80) != 0;
	h->btf = blk[6] & 0x7F;
	h->pad = blk[7] & 0x1F;
	if (f == P25_PDU_FMT_CNF) {
		h->syn = (blk[8] & 0x80) != 0;
		h->ns = (blk[8] >> 4) & 7;
		h->fsnf = blk[8] & 0x0F;
	} else {
		h->fmf = true;	// (always set on an unconfirmed packet)
		h->fsnf = P25_FSNF_ONLY;
	}
	h->dho = blk[9] & 0x3F;
	return true;
}

void p25_pdu_hdr_build(const p25_pdu_hdr_t *h, uint8_t blk[P25_BLOCK_BYTES])
{
	bool cnf = h->format == P25_PDU_FMT_CNF;

	memset(blk, 0, P25_BLOCK_BYTES);
	blk[0] = (uint8_t)((cnf ? AN : 0) | (h->outbound ? IO : 0) | (h->format & 0x1F));
	blk[1] = (uint8_t)(0xC0 | (h->sap & 0x3F));
	blk[2] = h->mfid;
	put24(blk + 3, h->llid);
	blk[6] = (uint8_t)((h->fmf || !cnf ? 0x80 : 0) | (h->btf & 0x7F));
	blk[7] = h->pad & 0x1F;
	if (cnf)
		blk[8] = (uint8_t)((h->syn ? 0x80 : 0) | (h->ns & 7) << 4 | (h->fsnf & 0x0F));
	blk[9] = h->dho & 0x3F;
	p25_tsbk_seal(blk);
}

bool p25_pdu_rsp_parse(const uint8_t blk[P25_BLOCK_BYTES], p25_pdu_rsp_t *r)
{
	if (p25_pdu_hdr_format(blk) != P25_PDU_FMT_RSP)
		return false;
	memset(r, 0, sizeof *r);
	r->outbound = (blk[0] & IO) != 0;
	r->kind = (uint8_t)(blk[1] >> 3);
	r->status = blk[1] & 7;
	r->mfid = blk[2];
	r->llid = get24(blk + 3);
	r->x = (blk[6] & 0x80) != 0;
	r->btf = blk[6] & 0x7F;
	if (!r->x)
		r->src = get24(blk + 7);
	return true;
}

void p25_pdu_rsp_build(const p25_pdu_rsp_t *r, uint8_t blk[P25_BLOCK_BYTES])
{
	memset(blk, 0, P25_BLOCK_BYTES);
	blk[0] = (uint8_t)((r->outbound ? IO : 0) | P25_PDU_FMT_RSP);
	blk[1] = (uint8_t)(r->kind << 3 | (r->status & 7));
	blk[2] = r->mfid;
	put24(blk + 3, r->llid);
	blk[6] = (uint8_t)((r->x ? 0x80 : 0) | (r->btf & 0x7F));
	if (!r->x)
		put24(blk + 7, r->src);
	p25_tsbk_seal(blk);
}

// Flag k in octet k / 8, bit k % 8 (figure 22); flags past the packet's blocks are sent set
void p25_pdu_sack_build(uint64_t got, uint8_t blk[P25_BLOCK_BYTES])
{
	for (unsigned i = 0; i < 8; i++)
		blk[i] = (uint8_t)(got >> (8 * i));
	put32(blk + 8, p25_packet_crc(blk, 8));
}

bool p25_pdu_sack_parse(const uint8_t blk[P25_BLOCK_BYTES], uint64_t *got)
{
	if (p25_packet_crc(blk, 8) != get32(blk + 8))
		return false;
	*got = 0;
	for (unsigned i = 0; i < 8; i++)
		*got |= (uint64_t)blk[i] << (8 * i);
	return true;
}

// ── Sending ──
// The packet CRC (5.3.3) one octet at a time: p25_packet_crc's register, inverted at the end
static uint32_t crc_step(uint32_t crc, uint8_t b)
{
	crc ^= (uint32_t)b << 24;
	for (unsigned k = 0; k < 8; k++)
		crc = crc & 0x80000000u ? crc << 1 ^ 0x04C11DB7u : crc << 1;
	return crc;
}

// Octet i of the data blocks (16 or 12 a block, back to back): second header, fragment, pads, packet CRC
static uint8_t data_octet(const p25_pdu_tx_t *t, uint16_t i)
{
	uint16_t end = (uint16_t)(t->btf_full * block_octets(t->hdr.format == P25_PDU_FMT_CNF));

	if (i < t->ea)
		return t->ea_hdr[i];
	if (i < t->ea + t->len)
		return p25_pdu_src_at(&t->src, (uint16_t)(t->frag_at + i - t->ea));
	if (i < end - 4)
		return 0;
	return (uint8_t)(t->crc >> (8 * (end - 1 - i)));
}

bool p25_pdu_tx_build(p25_pdu_tx_t *t, const p25_pdu_tx_hdr_t *h, const p25_pdu_src_t *src, uint16_t frag_at,
		      uint16_t len)
{
	uint8_t per = block_octets(h->confirmed), ea = h->ea ? (h->confirmed ? 4 : 12) : 0;
	// The fragment with its second header (L), the blocks it takes with the CRC and the fewest pads (BAED-A 3.2.5
	// step 2.6 and 3.3.4 step 2.5 put up to PMAX pads; the fewest is the same packet with less air)
	uint16_t l = (uint16_t)(len + ea), btf = (uint16_t)((l + 4 + per - 1) / per), end = (uint16_t)(btf * per);
	p25_pdu_hdr_t *hd = &t->hdr;
	uint32_t crc = 0;

	if (len > P25_PDU_FRAG_MAX || btf > 127 || frag_at + len > src->n[0] + src->n[1])
		return false;
	memset(hd, 0, sizeof *hd);
	hd->format = h->confirmed ? P25_PDU_FMT_CNF : P25_PDU_FMT_UNC;
	// Enhanced addressing: the header's address is the destination, which I/O set says (5.7)
	hd->outbound = h->ea ? true : h->outbound;
	hd->sap = h->ea ? P25_SAP_EA : h->sap;
	hd->mfid = h->mfid;
	hd->llid = h->dst;
	hd->fmf = true;
	hd->btf = (uint8_t)btf;
	hd->pad = (uint8_t)(end - l - 4);
	hd->syn = h->syn;
	hd->ns = h->ns;
	hd->fsnf = h->confirmed ? h->fsnf : 0;
	t->btf_full = (uint8_t)btf;
	t->src = *src;
	t->frag_at = frag_at;
	t->len = len;
	t->ea = ea;
	memset(t->ea_hdr, 0, sizeof t->ea_hdr);
	if (h->ea && h->confirmed) {
		// In the first data block: the source and the SAP (figure 26)
		put24(t->ea_hdr, h->src);
		t->ea_hdr[3] = (uint8_t)(0xC0 | (h->sap & 0x3F));
	} else if (h->ea) {
		// The second header: a header block of its own, I/O clear for a source address (figure 25)
		t->ea_hdr[0] = P25_PDU_FMT_UNC;
		t->ea_hdr[1] = (uint8_t)(0xC0 | (h->sap & 0x3F));
		t->ea_hdr[2] = h->mfid;
		put24(t->ea_hdr + 3, h->src);
		p25_tsbk_seal(t->ea_hdr);
	}
	t->crc = 0;
	for (uint16_t i = 0; i < end - 4; i++)
		crc = crc_step(crc, data_octet(t, i));
	t->crc = ~crc;
	return true;
}

bool p25_pdu_tx_build_buf(p25_pdu_tx_t *t, const p25_pdu_tx_hdr_t *h, const uint8_t *data, uint16_t len)
{
	p25_pdu_src_t s = { { data, NULL }, { len, 0 } };

	return p25_pdu_tx_build(t, h, &s, 0, len);
}

uint16_t p25_pdu_tx_syms(const p25_pdu_tx_t *t)
{
	return t->nsyms;
}

void p25_pdu_tx_start(p25_pdu_tx_t *t, uint16_t nac, uint8_t ss, uint64_t sel)
{
	uint64_t all = t->btf_full >= 64 ? ~0ull : (1ull << t->btf_full) - 1;

	t->sel = sel ? sel & all : all;
	t->nsel = 0;
	for (uint8_t k = 0; k < t->btf_full; k++)
		t->nsel = (uint8_t)(t->nsel + (t->sel >> k & 1));
	t->nac = nac;
	t->ss = ss;
	t->nsyms = p25_blocks_syms((uint8_t)(1 + t->nsel));
	t->sym = 0;
	t->cur = -1;
	p25_unit_begin(t->head, HEAD_SYMS, nac, P25_DUID_PDU, ss);
}

// The data block the unit's block j (from 1) carries: the j-th one selected
static uint8_t selected(const p25_pdu_tx_t *t, uint8_t j)
{
	for (uint8_t k = 0; k < t->btf_full; k++)
		if ((t->sel >> k & 1) && --j == 0)
			return k;
	return 0;
}

// The dibits of block j of the unit (0 the header)
static void make_block(p25_pdu_tx_t *t, uint8_t j)
{
	bool cnf = t->hdr.format == P25_PDU_FMT_CNF;
	uint8_t blk[P25_BLOCK34_BYTES], dib[P25_BLOCK_SYMS];

	if (j == 0) {
		p25_pdu_hdr_t h = t->hdr;

		// A selective retry: the blocks it carries; the full packet's pad count stays
		if (t->nsel != t->btf_full) {
			h.fmf = false;
			h.btf = t->nsel;
		}
		p25_pdu_hdr_build(&h, blk);
		p25_block_dibits_encode(blk, false, dib);
	} else if (cnf) {
		uint8_t k = selected(t, j);
		uint16_t crc;

		for (unsigned i = 0; i < 16; i++)
			blk[2 + i] = data_octet(t, (uint16_t)(16 * k + i));
		crc = p25_crc9(k, blk + 2);
		blk[0] = (uint8_t)(k << 1 | crc >> 8);
		blk[1] = (uint8_t)crc;
		p25_block_dibits_encode(blk, true, dib);
	} else {
		uint8_t k = selected(t, j);

		for (unsigned i = 0; i < 12; i++)
			blk[i] = data_octet(t, (uint16_t)(12 * k + i));
		p25_block_dibits_encode(blk, false, dib);
	}
	for (uint8_t i = 0; i < P25_BLOCK_SYMS; i++)
		air_sym_put(t->dib, i, dib[i]);
	t->cur = (int8_t)j;
}

uint16_t p25_pdu_tx_next(p25_pdu_tx_t *t, uint8_t *out, uint16_t n)
{
	uint16_t made = 0;

	while (made < n && t->sym < t->nsyms) {
		uint16_t s = t->sym++;
		uint8_t v;

		if (s < HEAD_SYMS) {
			v = air_sym_get(t->head, s);
		} else if (is_status(s)) {
			v = t->ss;
		} else {
			uint16_t d = (uint16_t)(info_dibit(s) - HEAD_DIBITS);
			uint8_t j = (uint8_t)(d / P25_BLOCK_SYMS);

			if (j > t->nsel) {
				v = 0;	// trailing nulls to the next status symbol (7.2.4)
			} else {
				if (t->cur != j)
					make_block(t, j);
				v = air_sym_get(t->dib, (uint16_t)(d % P25_BLOCK_SYMS));
			}
		}
		air_sym_put(out, made++, v);
	}
	return made;
}

uint16_t p25_pdu_rsp_unit(uint8_t *unit, uint16_t nac, uint8_t ss, const p25_pdu_rsp_t *r, uint64_t got)
{
	uint8_t blk[P25_BLOCK_BYTES], n = r->kind == P25_RSP_SACK ? 1 : 0;
	uint16_t nsyms = p25_blocks_syms((uint8_t)(1 + n));
	p25_pdu_rsp_t rr = *r;

	rr.btf = n;
	p25_unit_begin(unit, nsyms, nac, P25_DUID_PDU, ss);
	p25_pdu_rsp_build(&rr, blk);
	p25_block_put(unit, 0, blk);
	if (n) {
		p25_pdu_sack_build(got, blk);
		p25_block_put(unit, 1, blk);
	}
	return nsyms;
}

// ── Receiving ──
void p25_pdu_rx_reset(p25_pdu_rx_t *r)
{
	r->pkt = false;
	r->got = 0;
	p25_pdu_rx_begin(r);
}

void p25_pdu_rx_begin(p25_pdu_rx_t *r)
{
	r->kind = P25_PDU_RX_NONE;
	r->merged = false;
	r->nblocks = 0;
	r->at = 0;
	r->nsyms = 0;
	r->nd = 0;
	r->blk = 0;
	r->bits = 0;
	r->rsp_got = 0;
}

// The block in hand, one dibit a byte
static const uint8_t *unpack(const p25_pdu_rx_t *r, uint8_t dib[P25_BLOCK_SYMS])
{
	for (uint8_t i = 0; i < P25_BLOCK_SYMS; i++)
		dib[i] = air_sym_get(r->dib, i);
	return dib;
}

static void bad(p25_pdu_rx_t *r)
{
	r->kind = P25_PDU_RX_BAD;
}

static void got_header(p25_pdu_rx_t *r)
{
	uint8_t blk[P25_BLOCK_BYTES];
	uint8_t dib[P25_BLOCK_SYMS];
	int errs = p25_block_dibits_decode(unpack(r, dib), false, blk);
	uint8_t f = p25_pdu_hdr_format(blk);

	r->heads++;
	r->last_hdr_ok = f != 0xFF;
	if (f == 0xFF)
		r->heads_bad++;
	memcpy(r->last_hdr, blk, sizeof r->last_hdr);

	r->bits = (uint16_t)(r->bits + errs);
	memset(&r->hdr, 0, sizeof r->hdr);
	if (f == P25_PDU_FMT_RSP) {
		p25_pdu_rsp_parse(blk, &r->rsp);
		r->nblocks = r->rsp.btf;
		r->rsp_got = ~0ull;	// (no flags: the meaning says it all)
	} else if (p25_pdu_hdr_parse(blk, &r->hdr)) {
		bool cnf = r->hdr.format == P25_PDU_FMT_CNF;
		uint8_t per = block_octets(cnf);

		r->nblocks = r->hdr.btf;
		if ((unsigned)r->hdr.btf * per > sizeof r->image || r->hdr.btf == 0 ||
		    (r->hdr.fmf && r->hdr.pad + 4 > r->hdr.btf * per)) {
			bad(r);
			return;
		}
		if (r->hdr.fmf) {
			// A new packet, or a full retry of the one in hand: what was stored goes (BAED-A 3.2.6 step 8.1)
			r->pkt = true;
			r->pkt_confirmed = cnf;
			r->pkt_ns = r->hdr.ns;
			r->pkt_btf = r->hdr.btf;
			r->pkt_pad = r->hdr.pad;
			r->pkt_sap = r->hdr.sap;
			r->pkt_fsnf = r->hdr.fsnf;
			r->pkt_syn = r->hdr.syn;
			r->pkt_llid = r->hdr.llid;
			r->got = 0;
			r->merged = true;
		} else {
			// A selective retry adds to the packet in hand of the same N(S), and to no other (step 10)
			r->merged = r->pkt && r->pkt_confirmed && cnf && r->pkt_ns == r->hdr.ns && r->hdr.btf <= r->pkt_btf;
		}
	} else {
		bad(r);
		return;
	}
	r->nsyms = p25_blocks_syms((uint8_t)(1 + r->nblocks));
}

static void got_block(p25_pdu_rx_t *r, uint8_t k)
{
	if (r->hdr.format == P25_PDU_FMT_CNF) {
		uint8_t blk[P25_BLOCK34_BYTES], dib[P25_BLOCK_SYMS];
		int errs = p25_block_dibits_decode(unpack(r, dib), true, blk);
		uint8_t serial = blk[0] >> 1;
		uint16_t crc = (uint16_t)((blk[0] & 1) << 8 | blk[1]);

		r->bits = (uint16_t)(r->bits + errs);
		if (r->merged && serial < r->pkt_btf && p25_crc9(serial, blk + 2) == crc) {
			memcpy(r->image + 16 * serial, blk + 2, 16);
			r->got |= 1ull << serial;
		}
	} else {
		uint8_t blk[P25_BLOCK_BYTES], dib[P25_BLOCK_SYMS];
		int errs = p25_block_dibits_decode(unpack(r, dib), false, blk);

		r->bits = (uint16_t)(r->bits + errs);
		if (r->merged && k < r->pkt_btf) {
			memcpy(r->image + 12 * k, blk, 12);
			r->got |= 1ull << k;	// (the packet CRC decides)
		}
	}
}

static void got_rsp_block(p25_pdu_rx_t *r, uint8_t k)
{
	uint8_t blk[P25_BLOCK_BYTES], dib[P25_BLOCK_SYMS];
	uint64_t got;

	r->bits = (uint16_t)(r->bits + p25_block_dibits_decode(unpack(r, dib), false, blk));
	// One block of flags covers 64 data blocks, more than a packet here has: later blocks are not read. A block whose
	// CRC fails leaves every flag set, so the sender retries the blocks it sent last (BAED-A 3.2.5 step 6.1.1)
	if (k == 0)
		r->rsp_got = p25_pdu_sack_parse(blk, &got) ? got : 0;
}

uint16_t p25_pdu_rx_syms(p25_pdu_rx_t *r, const uint8_t *syms, uint16_t offset, uint16_t n)
{
	for (uint16_t i = 0; i < n && r->kind != P25_PDU_RX_BAD; i++) {
		uint16_t s = (uint16_t)(offset + i);

		if (s < r->at)
			continue;
		r->at = (uint16_t)(s + 1);
		if (s < HEAD_SYMS || is_status(s))
			continue;
		if (r->nsyms && r->blk > r->nblocks)
			continue;	// trailing nulls
		air_sym_put(r->dib, r->nd++, air_sym_get(syms, i));
		if (r->nd < P25_BLOCK_SYMS)
			continue;
		r->nd = 0;
		if (r->blk == 0)
			got_header(r);
		else if (r->hdr.format == 0)	// a response's
			got_rsp_block(r, (uint8_t)(r->blk - 1));
		else
			got_block(r, (uint8_t)(r->blk - 1));
		r->blk++;
		if (r->kind != P25_PDU_RX_BAD && r->blk == r->nblocks + 1)
			r->kind = r->hdr.format ? P25_PDU_RX_DATA : P25_PDU_RX_RSP;
	}
	return r->kind == P25_PDU_RX_BAD ? 0 : r->nsyms;
}

bool p25_pdu_rx_complete(const p25_pdu_rx_t *r)
{
	uint64_t all = r->pkt_btf >= 64 ? ~0ull : (1ull << r->pkt_btf) - 1;

	return r->pkt && r->pkt_btf && (r->got & all) == all;
}

uint32_t p25_pdu_rx_crc(const p25_pdu_rx_t *r)
{
	unsigned end = (unsigned)r->pkt_btf * block_octets(r->pkt_confirmed);

	return end >= 4 ? get32(r->image + end - 4) : 0;
}

bool p25_pdu_rx_crc_ok(const p25_pdu_rx_t *r)
{
	unsigned end = (unsigned)r->pkt_btf * block_octets(r->pkt_confirmed);

	return p25_pdu_rx_complete(r) && p25_packet_crc(r->image, end - 4) == p25_pdu_rx_crc(r);
}

bool p25_pdu_rx_fragment(const p25_pdu_rx_t *r, const uint8_t **data, uint16_t *len, uint32_t *src, uint8_t *sap)
{
	unsigned per = block_octets(r->pkt_confirmed), l = r->pkt_btf * per - 4 - r->pkt_pad, at = 0;

	if (!p25_pdu_rx_crc_ok(r))
		return false;
	*src = 0;
	*sap = r->pkt_sap;
	if (r->pkt_sap == P25_SAP_EA) {
		if (r->pkt_confirmed) {
			if (l < 4)
				return false;
			*src = get24(r->image);
			*sap = r->image[3] & 0x3F;
			at = 4;
		} else {
			if (l < 12 || p25_tsbk_crc(r->image) != (uint16_t)(r->image[10] << 8 | r->image[11]))
				return false;
			*src = get24(r->image + 3);
			*sap = r->image[1] & 0x3F;
			at = 12;
		}
	}
	*data = r->image + at;
	*len = (uint16_t)(l - at);
	return true;
}

#endif
