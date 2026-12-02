// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data link control (docs/spec/p25-data.md 4): a logical message sent as data packets, confirmed (stop and
// wait: sequence numbers, fragments, responses, full and selective retries) or unconfirmed, and data packets received
// into logical messages with the responses they ask for. Clause numbers are TIA-102.BAED-A's.
//
// The sender and the receiver are separate: the sender runs in the radio task, which keys the transmitter, the
// receiver in the provider's task, where units come in. What one tells the other (a response heard, a response to
// send) crosses as small values the caller moves. Times are milliseconds from the caller. CONFIG_P25_DATA; no RTOS or
// board call.
#ifndef RFOUNDRY_P25_LLC_H
#define RFOUNDRY_P25_LLC_H

#include <stdbool.h>
#include <stdint.h>

#include "p25_pdu.h"

// A logical message here: an IPv4 datagram the gateway sends (its MTU, 596) with room to spare. Longer than a
// fragment (P25_PDU_FRAG_MAX), it goes as a chain of confirmed packets
#define P25_LLC_MSG_MAX		600

// Suggested limits (table 2)
#define P25_LLC_TXMAX		4	// transmissions of a data packet
#define P25_LLC_TRETRY_MS	2000	// the wait for its response

// How the link is addressed (2.1)
typedef struct {
	bool symmetric;		// direct or repeated: source and destination in every packet (enhanced addressing)
	// Asymmetric, as the fixed station (conventional FNE data): we send outbound with the unit's LLID, and take inbound
	// packets from any unit (theirs is the one LLID). Else, asymmetric, we are the unit and the LLID is ours
	bool fne;
	uint32_t self;		// our LLID (unit ID)
	uint32_t group;		// a group address whose unconfirmed packets are ours too (a talk group's, BAAC-D 2.4), 0 none
	uint16_t nac;
	uint8_t ss;		// status symbols we send: P25_SS_UNKNOWN, or P25_SS_TALKAROUND
} p25_llc_link_t;

// ── Sender ──
typedef enum {
	P25_LLC_TX_IDLE,	// nothing to send: p25_llc_tx_send takes a message
	P25_LLC_TX_READY,	// t->pkt is ready to go (p25_pdu_tx_start done): transmit it, then p25_llc_tx_sent
	P25_LLC_TX_WAIT,	// sent, waiting for the response (confirmed)
} p25_llc_tx_state_t;

typedef enum {
	P25_LLC_SENT,		// unconfirmed: on air; confirmed: every fragment acknowledged
	P25_LLC_FAILED,		// confirmed: no acknowledgement after TXMAX transmissions of a packet
	P25_LLC_REFUSED,	// a NACK other than a packet CRC failure (undeliverable, memory full, ...)
} p25_llc_result_t;

typedef struct {
	p25_llc_link_t link;
	uint8_t state;		// p25_llc_tx_state_t
	bool confirmed;
	uint32_t dst;
	uint8_t sap;
	uint16_t len, msg_done;	// the message and how much of it went in fragments before this one
	uint16_t frag;		// the fragment in pkt
	uint8_t fsn;		// of the fragment in pkt
	uint8_t vs;		// V(S): N(S) of the last data packet
	bool syn;		// the next packet resynchronizes (start-up, a channel change: 3.2.2)
	uint8_t txnum;
	uint32_t t_sent;
	bool done;		// a result is waiting (p25_llc_tx_result)
	uint8_t result;		// p25_llc_result_t
	uint32_t stat_tx, stat_retry_full, stat_retry_sel, stat_timeouts;
	uint32_t stat_rsp_ok, stat_rsp_ignored;	// responses taken for the packet in hand, and not (3.2.5 step 3.2)
	p25_pdu_src_t msg;	// the message, in place (the caller keeps it until the result)
	p25_pdu_tx_t pkt;
} p25_llc_tx_t;

void p25_llc_tx_init(p25_llc_tx_t *t, const p25_llc_link_t *link);
// The link changed (a channel change): the next confirmed packet resynchronizes
void p25_llc_tx_link(p25_llc_tx_t *t, const p25_llc_link_t *link);
// A logical message to dst (P25_LLID_ALL: everyone, unconfirmed only) on a SAP, read in place from msg until its
// result. False: one is still going, too long, or unconfirmed and longer than one packet carries
bool p25_llc_tx_send(p25_llc_tx_t *t, uint32_t dst, uint8_t sap, bool confirmed, const p25_pdu_src_t *msg);
// The same for a message in one piece
bool p25_llc_tx_send_buf(p25_llc_tx_t *t, uint32_t dst, uint8_t sap, bool confirmed, const uint8_t *msg, uint16_t len);
// The packet in t->pkt is on air (its last symbol went out)
void p25_llc_tx_sent(p25_llc_tx_t *t, uint32_t now_ms);
// A response the receiver heard (3.2.5 step 3.2); flags: a SACK's. Ignored unless it answers the packet in hand
void p25_llc_tx_response(p25_llc_tx_t *t, const p25_pdu_rsp_t *r, uint64_t flags);
// Timers: a packet whose response did not come in TRETRY is sent again, or the message fails
void p25_llc_tx_tick(p25_llc_tx_t *t, uint32_t now_ms);
// The message ended: true once, with how
bool p25_llc_tx_result(p25_llc_tx_t *t, p25_llc_result_t *result);
// Stop whatever is going (a channel change); no result
void p25_llc_tx_abort(p25_llc_tx_t *t);

// ── Receiver ──
// What a received unit asks of the caller
typedef struct {
	bool respond;		// send rsp (with the SACK's flags in flags) right away
	p25_pdu_rsp_t rsp;
	uint64_t flags;
	// A fragment of a logical message, in sequence: frag_len octets at frag (valid until the next unit begins).
	// frag_first: it starts a message (drop any partly put together); frag_last: it ends one. An only-in-chain one is
	// both
	bool fragment;
	bool frag_first, frag_last;
	const uint8_t *frag;
	uint16_t frag_len;
	uint32_t from, to;	// its source (0 when not carried: asymmetric) and destination LLID
	uint8_t sap;
	bool heard_rsp;		// a response to some sender came in: rsp_in, rsp_flags (for p25_llc_tx_response)
	p25_pdu_rsp_t rsp_in;
	uint64_t rsp_flags;
} p25_llc_rx_out_t;

typedef struct {
	p25_llc_link_t link;
	p25_pdu_rx_t pdu;
	// Duplicate detection (3.2.1): one pair for the one peer at a time
	bool vr_valid;
	uint8_t vr;
	bool crclast_valid;
	uint32_t crclast;
	uint32_t peer;		// the source of the packet the V(R) is for (symmetric); 0 none
	// The chain of fragments in hand (3.2.3): the caller puts the message together
	bool chain;
	uint8_t fsn_next;
	uint32_t chain_from;
	uint32_t stat_units, stat_data, stat_dups, stat_crc_fail, stat_not_ours, stat_msgs, stat_bad, stat_chain_lost;
} p25_llc_rx_t;

void p25_llc_rx_init(p25_llc_rx_t *r, const p25_llc_link_t *link);
void p25_llc_rx_link(p25_llc_rx_t *r, const p25_llc_link_t *link);
// A data unit begins: its symbols go to r->pdu (p25_pdu_rx_syms). When its last block is in, p25_llc_rx_unit says what
// to do
void p25_llc_rx_begin(p25_llc_rx_t *r);
void p25_llc_rx_unit(p25_llc_rx_t *r, p25_llc_rx_out_t *out);

#endif
