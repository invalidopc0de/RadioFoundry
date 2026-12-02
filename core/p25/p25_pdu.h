// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 data packets (docs/spec/p25-data.md 2, 3): the packet data unit's header, data and response blocks, a packet
// built from a logical message fragment, its symbols made as the transmitter takes them, and a packet decoded block by
// block as its symbols come in (a packet is longer than the framer's buffer). Clause numbers are TIA-102.BAAA-B's.
// CONFIG_P25_DATA. No RTOS or board call.
#ifndef RFOUNDRY_P25_PDU_H
#define RFOUNDRY_P25_PDU_H

#include <stdbool.h>
#include <stdint.h>

#include "p25_block.h"

// Header formats (octet 0, bits 4-0)
#define P25_PDU_FMT_RSP		0x03	// response (5.5)
#define P25_PDU_FMT_UNC		0x15	// unconfirmed data (5.6)
#define P25_PDU_FMT_CNF		0x16	// confirmed data (5.4)

// Service access points (TIA-102.BAAC-D 2.9)
#define P25_SAP_USER		0x00
#define P25_SAP_PACKET		0x04	// packet data: an IPv4 datagram (SCEP)
#define P25_SAP_ARP		0x05
#define P25_SAP_LOCATION	0x30	// Tier 1 location (TIA-102.BAAC-D table 6, TIA-102.BAJB-B 3.2.1)
#define P25_SAP_EA		0x1F	// extended address: a second header carries the source and the real SAP

#define P25_MFID_STD		0x00
#define P25_LLID_ALL		0xFFFFFFu	// everyone (TIA-102.BAAC-D 2.4)

// A logical message fragment: the standard's 512 octets (5.1), which every unit must take
#define P25_PDU_FRAG_MAX	512
// Data blocks a packet can have here: a 512 octet fragment unconfirmed with its second header (12) and CRC
#define P25_PDU_DATA_BLOCKS	((P25_PDU_FRAG_MAX + 12 + 4 + 11) / 12)
// The octets of a packet's data blocks (user data, pads, the packet CRC) at either rate
#define P25_PDU_IMAGE_MAX	(P25_PDU_DATA_BLOCKS * 12)

// ── Header block (5.4.1, 5.6, 5.7): the fields of a confirmed or unconfirmed data header ──
typedef struct {
	uint8_t format;		// P25_PDU_FMT_CNF or _UNC
	bool outbound;		// I/O: from a fixed station (or, enhanced addressing, the address is a destination)
	uint8_t sap;
	uint8_t mfid;
	uint32_t llid;		// the destination with enhanced addressing
	bool fmf;		// full message (confirmed: not a selective retry); always set unconfirmed
	uint8_t btf;		// blocks to follow
	uint8_t pad;		// pad octet count
	bool syn;		// confirmed: resynchronize sequence numbers
	uint8_t ns;		// confirmed: N(S)
	uint8_t fsnf;		// confirmed: last in chain (bit 3) and fragment sequence number
	uint8_t dho;		// data header offset
} p25_pdu_hdr_t;

#define P25_FSNF_LIC		0x08
#define P25_FSNF_ONLY		P25_FSNF_LIC	// only in chain

// False: the header CRC fails, or a format this does not take
bool p25_pdu_hdr_parse(const uint8_t blk[P25_BLOCK_BYTES], p25_pdu_hdr_t *h);
void p25_pdu_hdr_build(const p25_pdu_hdr_t *h, uint8_t blk[P25_BLOCK_BYTES]);
// The header block's format, any (a response's too); 0xFF when its CRC fails
uint8_t p25_pdu_hdr_format(const uint8_t blk[P25_BLOCK_BYTES]);

// ── Response (5.5) ──
#define P25_RSP_ACK		0x01	// class 0, type 1: all blocks received
#define P25_RSP_NACK_CRC	0x09	// class 1, type 1: the packet CRC failed
#define P25_RSP_SACK		0x10	// class 2, type 0: selective retry, flags follow
#define P25_RSP_KIND(cls, type)	((uint8_t)((cls) << 3 | (type)))
typedef struct {
	bool outbound;
	uint8_t kind;		// P25_RSP_KIND(class, type)
	uint8_t status;		// N(R), or the FSN for an out of sequence FSN
	uint8_t mfid;
	uint32_t llid;		// the destination with enhanced addressing
	bool x;			// set: not enhanced addressing (src is not carried)
	uint8_t btf;		// blocks of selective retry flags that follow
	uint32_t src;		// enhanced addressing: the responder
} p25_pdu_rsp_t;
bool p25_pdu_rsp_parse(const uint8_t blk[P25_BLOCK_BYTES], p25_pdu_rsp_t *r);
void p25_pdu_rsp_build(const p25_pdu_rsp_t *r, uint8_t blk[P25_BLOCK_BYTES]);
// A selective retry flag block (figure 22): flag k set = block k came in. Sets the packet CRC
void p25_pdu_sack_build(uint64_t got, uint8_t blk[P25_BLOCK_BYTES]);
// False: its packet CRC fails
bool p25_pdu_sack_parse(const uint8_t blk[P25_BLOCK_BYTES], uint64_t *got);

// ── A packet to send: header, data blocks, the packet CRC ──
typedef struct {
	bool confirmed;
	bool ea;		// enhanced addressing (symmetric: SU to SU): a second header carries src and the SAP
	bool outbound;		// I/O with asymmetric addressing; enhanced addressing sets it
	uint8_t sap;
	uint8_t mfid;
	uint32_t dst;		// asymmetric: the one LLID
	uint32_t src;		// enhanced addressing only
	bool syn;
	uint8_t ns;
	uint8_t fsnf;
} p25_pdu_tx_hdr_t;

// A fragment's octets in place, in up to two pieces one after the other (SCEP: the IPv4 header it makes, then the
// datagram's payload where the air queue keeps it). They must stay put until the packet is done with
typedef struct {
	const uint8_t *p[2];
	uint16_t n[2];
} p25_pdu_src_t;

// Octet i of a source (i below n[0] + n[1])
static inline uint8_t p25_pdu_src_at(const p25_pdu_src_t *s, uint16_t i)
{
	return i < s->n[0] ? s->p[0][i] : s->p[1][i - s->n[0]];
}

typedef struct {
	p25_pdu_hdr_t hdr;	// of the full packet
	uint8_t btf_full;	// its data blocks
	// The data blocks' octets, made as each block goes: the second header (ea octets), the fragment (len octets
	// from octet frag_at of src), pads, the packet CRC
	p25_pdu_src_t src;
	uint16_t frag_at, len;
	uint8_t ea;
	uint8_t ea_hdr[12];
	uint32_t crc;
	// The transmission being made
	uint64_t sel;		// data blocks it carries (bit k: block k); all for a full packet
	uint8_t nsel;
	uint8_t ss;		// status symbols: P25_SS_UNKNOWN, or P25_SS_TALKAROUND
	uint16_t nac;
	uint16_t nsyms, sym;	// the unit's length and the next symbol to make
	uint8_t head[15];	// the frame sync and NID: its first 57 symbols, packed
	int8_t cur;		// the block whose dibits are in dib (-1 none)
	uint8_t dib[(P25_BLOCK_SYMS + 3) / 4];	// packed
} p25_pdu_tx_t;

// The packet for a fragment: len octets from octet frag_at of src (at most P25_PDU_FRAG_MAX). False: too long
bool p25_pdu_tx_build(p25_pdu_tx_t *t, const p25_pdu_tx_hdr_t *h, const p25_pdu_src_t *src, uint16_t frag_at,
		      uint16_t len);
// The same for a fragment in one piece
bool p25_pdu_tx_build_buf(p25_pdu_tx_t *t, const p25_pdu_tx_hdr_t *h, const uint8_t *data, uint16_t len);
// Start a transmission of it: the full packet (sel 0) or a selective retry of the blocks in sel (confirmed only)
void p25_pdu_tx_start(p25_pdu_tx_t *t, uint16_t nac, uint8_t ss, uint64_t sel);
// The unit's length in symbols, status symbols included (its trailing nulls too)
uint16_t p25_pdu_tx_syms(const p25_pdu_tx_t *t);
// Up to n more of the unit's symbols, packed into out from symbol 0 of out. Returns how many (0: all made)
uint16_t p25_pdu_tx_next(p25_pdu_tx_t *t, uint8_t *out, uint16_t n);

// A one-block unit for a response (its blocks of flags too, for a SACK): the symbols into unit, their count returned
// (unit takes p25_blocks_syms(1 + flag blocks) symbols)
uint16_t p25_pdu_rsp_unit(uint8_t *unit, uint16_t nac, uint8_t ss, const p25_pdu_rsp_t *r, uint64_t got);

// ── A packet as it comes in ──
// What the receiver made of a unit, once its last block is in
typedef enum {
	P25_PDU_RX_NONE,	// not complete yet
	P25_PDU_RX_DATA,	// a data packet: hdr; its blocks are in the image if `merged`
	P25_PDU_RX_RSP,		// a response: rsp, and a SACK's flags in rsp_got
	P25_PDU_RX_BAD,		// a header that fails, or a packet longer than this takes: ignore the unit
} p25_pdu_rx_kind_t;

typedef struct p25_pdu_rx_s {
	// The unit in hand
	uint8_t kind;		// p25_pdu_rx_kind_t
	p25_pdu_hdr_t hdr;
	p25_pdu_rsp_t rsp;
	uint64_t rsp_got;	// a SACK's flags (bit k: data block k came in)
	bool merged;		// its data blocks went to the packet below (a confirmed retry of another N(S) does not)
	uint8_t nblocks;	// blocks of the unit after the header
	uint16_t at;		// symbol of the unit next expected
	uint16_t nsyms;		// the unit's length once its header is in, else 0
	uint8_t nd;		// dibits of the block in hand
	uint8_t blk;		// blocks decoded (the header is 0)
	uint16_t bits;		// trellis bits corrected
	uint8_t dib[(P25_BLOCK_SYMS + 3) / 4];	// packed
	// The packet being assembled: a confirmed packet's blocks gather over its retries (BAED-A 3.2.6)
	bool pkt;		// a full header (FMF) of it was received
	bool pkt_confirmed;
	uint8_t pkt_ns, pkt_btf, pkt_pad, pkt_sap, pkt_fsnf;
	bool pkt_syn;
	uint32_t pkt_llid;	// the header's address
	uint64_t got;		// data blocks received: confirmed by their serial number (CRC-9), unconfirmed all or none
	uint8_t image[P25_PDU_IMAGE_MAX];
	// Diagnostics, kept across units and resets: every header block decoded (whoever it was for), those whose CRC
	// failed, and the last one's octets as decoded
	uint32_t heads, heads_bad;
	bool last_hdr_ok;
	uint8_t last_hdr[P25_BLOCK_BYTES];
} p25_pdu_rx_t;

// Before the packet's first unit, and once it is done with (delivered, or given up): nothing is kept
void p25_pdu_rx_reset(p25_pdu_rx_t *r);
// A new unit begins (its frame sync and NID were read): the packet being assembled is kept
void p25_pdu_rx_begin(p25_pdu_rx_t *r);
// n symbols of the unit from its symbol `offset` (symbols before r->at are skipped), packed from symbol 0 of syms.
// Returns the unit's length once its header is in, else 0 (kind P25_PDU_RX_BAD: stop feeding)
uint16_t p25_pdu_rx_syms(p25_pdu_rx_t *r, const uint8_t *syms, uint16_t offset, uint16_t n);
// Every data block of the packet is in
bool p25_pdu_rx_complete(const p25_pdu_rx_t *r);
// The packet CRC holds over the complete image
bool p25_pdu_rx_crc_ok(const p25_pdu_rx_t *r);
// Its packet CRC as received (for duplicate detection)
uint32_t p25_pdu_rx_crc(const p25_pdu_rx_t *r);
// A complete packet's fragment, the second header removed: its octets and length, the source (enhanced addressing;
// else 0) and the SAP. False: incomplete, the packet CRC fails, or a second header that fails
bool p25_pdu_rx_fragment(const p25_pdu_rx_t *r, const uint8_t **data, uint16_t *len, uint32_t *src, uint8_t *sap);

#endif
