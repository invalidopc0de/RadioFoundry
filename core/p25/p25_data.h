// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 packet data on a conventional channel (docs/spec/p25-data.md 5): IPv4 over SCEP (TIA-102.BAEB-C 3, 4), its ARP,
// and raw user data, on the link control of p25_llc.h. It decides what goes on air next (a response, an ARP message, a
// data packet) and what a received packet means; its caller keys the transmitter, moves the symbols through the
// engine and hands datagrams to the host. CONFIG_P25_DATA; no RTOS or board call.
//
// One task: the radio task's. Packets come in through the provider's task into rx.pdu (the engine does that); once a
// packet's last block is in, p25_data_rx_ready says so and the next p25_data_tick takes it.
#ifndef RFOUNDRY_P25_DATA_H
#define RFOUNDRY_P25_DATA_H

#include <stdbool.h>
#include <stdint.h>

#include "p25_llc.h"
#if CONFIG_P25_LOCATION
#include "p25_loc.h"
#endif

#define P25_ARP_ENTRIES		8
#define P25_ARP_WAIT_MS		2000	// for a reply, per request
#define P25_ARP_TRIES		2
#define P25_ARP_BYTES		22	// the SCEP ARP message (figure 4)
#define P25_ARP_HW_CAI		33	// its hardware address type (4.2)
#define P25_DATA_TTL		64	// of the radio's own datagrams (the gateway's 0)

typedef struct {
	// A received datagram, or one fragment of a chain of them in order (frag_first: drop what was partly put
	// together; frag_last: it is complete). group: to everyone. False: not taken (the chain goes)
	bool (*frag)(bool frag_first, bool frag_last, bool group, uint32_t from, const uint8_t *data, uint16_t len,
		     void *ctx);
	// Raw user data received (SAP 0, unconfirmed or confirmed)
	void (*raw)(bool group, uint32_t from, const uint8_t *data, uint16_t len, void *ctx);
	// An IPv4 address we answer ARP for (the radio's and the host's)
	bool (*is_ours)(uint32_t ip, void *ctx);
	void *ctx;
	// A location report received (the Location Service SAP, one unconfirmed packet: docs/spec/p25-location.md): to
	// the LLID it was sent to (ours, everyone, or the group listened to). May be NULL
	void (*loc)(uint32_t to, uint32_t from, const uint8_t *data, uint16_t len, void *ctx);
} p25_data_hooks_t;

typedef struct {
	p25_llc_link_t link;
	bool confirmed;		// datagrams to one unit go confirmed (always when longer than one packet)
} p25_data_cfg_t;

// What goes on air next (p25_data_next)
typedef enum {
	P25_DATA_TX_NONE,
	P25_DATA_TX_RSP,	// a response: p25_data_t.rsp, rsp_flags (right away: its sender waits for it)
	P25_DATA_TX_SIDE,	// an ARP message: p25_data_t.side (unconfirmed)
	P25_DATA_TX_DATA,	// the link control's data packet: p25_data_t.tx.pkt
	P25_DATA_TX_LOC,	// a location report: p25_data_t.side (unconfirmed)
} p25_data_tx_kind_t;

typedef struct {
	uint32_t ip, llid;
	uint32_t at_ms;		// learned (the oldest goes first)
} p25_arp_entry_t;

typedef struct {
	uint32_t tx_datagrams, tx_ok, tx_failed, tx_raw, rx_datagrams, rx_raw, rx_bad_ip;
	uint32_t arp_req_tx, arp_rep_tx, arp_req_rx, arp_rep_rx, arp_miss;
	uint32_t rsp_tx;
	// What came in, for interop: data units decoded (data, responses), refused (a header that fails), to another unit
	uint32_t units, units_bad, not_ours, rsp_rx;
	uint32_t rsp_ok, rsp_ignored;	// of them, taken by our sender for its packet, and not (p25_llc_tx_t)
	// Data packets taken but not delivered: the packet CRC failed (unconfirmed), a duplicate, a lost fragment, a SAP
	// this doesn't serve (the last one in other_sap), a datagram the host link didn't take
	uint32_t rx_crc_fail, rx_dups, rx_chain_lost, rx_other_sap, rx_host_refused;
	uint8_t last_other_sap;
	uint8_t last_data_hdr[12];	// the header block of the last data packet (not a response) taken
	uint8_t last_data_sap;		// ... its SAP after any second header
	uint32_t arp_bad;		// ARP messages (SAP 5) that weren't SCEP ARP as figure 4 has it
	uint8_t arp_raw_len;		// the last ARP message received, as it came (its first 28 octets)
	uint8_t arp_raw[28];
	uint32_t heads, heads_bad;	// packet header blocks decoded, and those whose CRC failed (p25_pdu_rx_t)
	uint32_t tx_loc, rx_loc;	// location reports sent, and received (CONFIG_P25_LOCATION)
	bool last_hdr_ok;
	uint8_t last_hdr[12];
	// The last response heard (p25_pdu_rsp_t's fields)
	uint8_t last_rsp_kind, last_rsp_status, last_rsp_x, last_rsp_io;
	uint32_t last_rsp_llid, last_rsp_src;
} p25_data_stats_t;

// The last data fragments received (any SAP, to us or not yet dropped as another's), as they came: for working out
// another make's format (the debug link's p25_data_diag, docs/spec/p25-data.md 7)
#define P25_DATA_CAP_N		3
#define P25_DATA_CAP_BYTES	64
typedef struct {
	uint32_t from, to;	// the source and destination LLIDs
	uint8_t sap;
	bool first, last;	// where the fragment sits in its logical message
	uint16_t len;		// its length (the first P25_DATA_CAP_BYTES kept)
	uint8_t b[P25_DATA_CAP_BYTES];
} p25_data_cap_t;
typedef struct {
	uint8_t next;		// the newest is next - 1
	uint32_t count;
	p25_data_cap_t pkt[P25_DATA_CAP_N];
} p25_data_caps_t;

typedef struct {
	p25_data_cfg_t cfg;
	p25_data_hooks_t hooks;
	p25_llc_tx_t tx;
	p25_llc_rx_t rx;
	volatile bool rx_ready;	// a packet's last block is in rx.pdu (the provider's task sets it)
	uint32_t now;
	// A response to send (p25_llc_rx_unit asked for it)
	bool rsp_want;
	p25_pdu_rsp_t rsp;
	uint64_t rsp_flags;
	// The bearer's job: one datagram (or raw data) at a time, read in place from the air queue
	uint8_t job;		// JOB_* in p25_data.c
	bool job_ok;
	uint32_t job_ip;	// the destination being resolved
	uint8_t arp_tries;
	uint32_t arp_at;
	uint8_t iphdr[20];
	p25_pdu_src_t msg;
	uint16_t ip_id;
	// An ARP message going out beside the link control's packet (a reply while a confirmed packet waits)
	bool side_want;
	uint8_t side_buf[P25_ARP_BYTES];
	p25_pdu_tx_t side;
#if CONFIG_P25_LOCATION
	// A location report waiting to go beside the link control's packet, after any ARP message (it uses side too)
	bool loc_want;
	uint32_t loc_dst;
	uint8_t loc_len;
	uint8_t loc_buf[P25_LOC_MAX];
#endif
	uint8_t sent_kind;	// p25_data_tx_kind_t of the transmission on air
	p25_arp_entry_t arp[P25_ARP_ENTRIES];
	// The counters, the caller's: they outlive the channel (p25_data_begin doesn't clear them)
	p25_data_stats_t *stats;
	p25_data_caps_t *caps;	// the caller's, set after p25_data_begin; NULL: nothing kept
	// The link control's and the packet receiver's counters as last added to them (they restart with the channel)
	uint32_t seen_units, seen_bad, seen_not_ours, seen_crc, seen_dups, seen_chain, seen_rsp_ok, seen_rsp_ign,
		 seen_heads, seen_heads_bad;
} p25_data_t;

// stats: where the counters go, kept by the caller across channels and starts
void p25_data_begin(p25_data_t *d, const p25_data_cfg_t *cfg, const p25_data_hooks_t *hooks, uint32_t now_ms,
		    p25_data_stats_t *stats);
// The channel's parameters changed (NAC, unit ID, talkaround): the link starts afresh, the ARP cache stays
void p25_data_set(p25_data_t *d, const p25_data_cfg_t *cfg);

// The bearer (the air queue's packets, docs/spec/p25-data.md 6). A datagram from layer 4 on: group (to everyone),
// dst_llid (0: by dst_ip, through ARP), the IPv4 addresses (src_ip already the radio's or the host's), ttl (0: ours),
// protocol, l4 read in place until busy is false. Raw data: user data on SAP 0, unconfirmed. 1 taken, 0 refused
// for now (one in hand), -1 never (too long)
int p25_data_send_ip(p25_data_t *d, bool group, uint32_t dst_llid, uint32_t src_ip, uint32_t dst_ip, uint8_t ttl,
		     uint8_t protocol, const uint8_t *l4, uint16_t len);
int p25_data_send_raw(p25_data_t *d, bool group, uint32_t dst_llid, const uint8_t *data, uint16_t len);
#if CONFIG_P25_LOCATION
// A location report (docs/spec/p25-location.md 4): one unconfirmed packet on the Location Service SAP to dst (a unit,
// a group address, P25_LLID_ALL), copied. Direct or repeated only (enhanced addressing). 1 taken, 0 refused for now
// (one waits), -1 never (too long, or not this configuration)
int p25_data_send_loc(p25_data_t *d, uint32_t dst, const uint8_t *data, uint16_t len);
#endif
bool p25_data_busy(const p25_data_t *d);
bool p25_data_ok(const p25_data_t *d);

// The provider's task: a packet's last block is in rx.pdu. No other packet goes there until the next tick took it
void p25_data_rx_ready(p25_data_t *d);
// The radio task, every tick: a packet received, the link control's timers, an address being resolved
void p25_data_tick(p25_data_t *d, uint32_t now_ms);
// What to send now. channel_free: nothing is being received (a response goes regardless: it answers what just
// ended). The caller sends it and, once its transmission is over, calls p25_data_sent
p25_data_tx_kind_t p25_data_next(p25_data_t *d, bool channel_free);
// The transmission of what p25_data_next gave went out (on_air), or never started
void p25_data_sent(p25_data_t *d, p25_data_tx_kind_t kind, bool on_air);

// The radio may not transmit now (inhibited, out of band, the battery): what waited to go is dropped and the job, if
// any, fails
void p25_data_refused(p25_data_t *d);

// The ARP cache: the unit an address is at (0 none); learned, or set from outside (a static binding)
uint32_t p25_data_arp_lookup(const p25_data_t *d, uint32_t ip);
void p25_data_arp_learn(p25_data_t *d, uint32_t ip, uint32_t llid);

// ARP messages (4.2): built and read
void p25_arp_build(uint8_t msg[P25_ARP_BYTES], bool reply, uint32_t sha, uint32_t spa, uint32_t tha, uint32_t tpa);
bool p25_arp_parse(const uint8_t *msg, uint16_t len, bool *reply, uint32_t *sha, uint32_t *spa, uint32_t *tha,
		   uint32_t *tpa);

#endif
