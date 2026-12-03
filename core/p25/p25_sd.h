// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 conventional supplementary data, unit to unit (docs/spec/p25-signaling.md): radio check and call alert as
// conventional trunking signaling blocks (TIA-102.BAAD-B 4.2, 8.2, 8.3; the block formats TIA-102.AABC-E 6.1.4,
// 6.2.1, 6.2.6, the extended function values 2.3.15). Our own request is sent politely and retried until answered;
// a check or alert to us is answered once. Build switch CONFIG_P25_SIGNALING.
//
// Pure: no RTOS call, no air. The caller hands it the blocks received (CRC checked), asks what to send when it could
// key up, and says how that went; results come through the event hook, from the caller's calls.
#ifndef RFOUNDRY_P25_SD_H
#define RFOUNDRY_P25_SD_H

#include <stdbool.h>
#include <stdint.h>

#define P25_SD_BLOCK		12	// a TSBK: 10 message octets and the CRC

// Opcodes (octet 0, bits 5-0) of the blocks this takes. Inbound and outbound forms share the numbers
#define P25_SD_OP_CALL_ALRT	0x1F	// CALL_ALRT_REQ (inbound) / CALL_ALRT (outbound): target 4-6, source 7-9
#define P25_SD_OP_ACK_RSP	0x20	// ACK_RSP_FNE / ACK_RSP_U: service type in octet 2, two addresses in 4-6, 7-9
#define P25_SD_OP_EXT_FNCT	0x24	// EXT_FNCT_CMD: class 2, operand 3, arguments 4-6, target 7-9
#define P25_SD_EXT_CHECK	0x00	// class 0 (control command, unit) operands: radio check
#define P25_SD_EXT_CHECK_ACK	0x80	// ... its acknowledgement

// TIA-102.BAAD-B table 9's defaults
#define P25_SD_RETRIES		5	// NPRetry: polite retries after the first attempt
#define P25_SD_ACK_MS		200u	// TAck: the wait for the answer
#define P25_SD_NEXT_MS		200u	// TNextAttempt: the wait when the channel was busy
#define P25_SD_HOLDOFF_MS	50u	// THoldoff: 50 ms x (1 + M mod 4) before a retry
#define P25_SD_OWE_MS		1000u	// an answer we owe and can't send by then is dropped (BAAD-B 4.2.3: no retries)

// What we ask
enum { P25_SD_NONE, P25_SD_CHECK, P25_SD_ALERT };

// Events (the hook's kind)
enum {
	P25_SD_EV_ALERTED = 1,	// a call alert to us: id is the caller (once per alert, its retries not again)
	P25_SD_EV_CHECKED,	// a radio check to us, answered: id is who checked
	P25_SD_EV_CHECK_OK,	// our radio check answered: id the unit
	P25_SD_EV_CHECK_FAILED,	// ... no answer after the retries, or it couldn't be sent
	P25_SD_EV_ALERT_OK,	// our call alert acknowledged
	P25_SD_EV_ALERT_FAILED,
};

typedef struct {
	uint32_t sent, rx, answered, acks_in, retries, busy, owed_dropped;
} p25_sd_stats_t;

typedef struct {
	uint32_t self;		// our unit ID
	// The radio's settings (Answer radio checks, Answer call alerts), set by the caller: off, a check to us is not
	// answered, an alert to us is announced but not acknowledged. On from p25_sd_begin
	bool answer_check, answer_alert;
	void (*event)(uint8_t kind, uint32_t id, void *ctx);
	void *ctx;
	// Our request
	uint8_t req;		// P25_SD_CHECK / ALERT, NONE idle
	uint32_t dst;
	uint8_t left;		// attempts still to make after the one due
	bool waiting;		// sent: the answer is awaited until due
	uint32_t due;		// the next attempt (or, waiting, the end of the wait)
	// An answer we owe
	bool owe;
	uint32_t owe_until;
	uint8_t owe_blk[P25_SD_BLOCK];
	// The block handed out by p25_sd_next (an answer or our request), until p25_sd_sent
	uint8_t out[P25_SD_BLOCK];
	uint8_t out_kind;	// 0 none, 1 an answer, 2 our request
	// The last call alert to us: its retries are answered but not announced again
	uint32_t alerted_by, alerted_ms;
	uint32_t rng;
	p25_sd_stats_t stats;
} p25_sd_t;

void p25_sd_begin(p25_sd_t *s, uint32_t self, void (*event)(uint8_t kind, uint32_t id, void *ctx), void *ctx,
		  uint32_t now);
// Our request ends as failed (the channel left); an answer owed is dropped
void p25_sd_end(p25_sd_t *s);
#define P25_SD_FNE_GENERAL	0xFFFFFCu	// the general FNE address, by default (TIA-102.BAAD-B 5.1)
// Ask: a radio check or call alert to unit dst. False while one is going, dst is not a unit (0, $FFFFFD up), or a
// radio check would go to the general FNE address (TIA-102.BAAD-B 8.3)
bool p25_sd_request(p25_sd_t *s, uint8_t what, uint32_t dst, uint32_t now);
// A block received with a good CRC
void p25_sd_rx(p25_sd_t *s, const uint8_t blk[P25_SD_BLOCK], uint32_t now);
// The timers; true when a block waits to be sent and the channel is free (the caller then keys up and takes it with
// p25_sd_next). channel_free: nothing on the channel (polite access)
bool p25_sd_tick(p25_sd_t *s, bool channel_free, uint32_t now);
// The block to send now (an answer first), sealed; NULL: none
const uint8_t *p25_sd_next(p25_sd_t *s, uint32_t now);
// The block from p25_sd_next went on air (went) or not (refused, the transmitter couldn't key)
void p25_sd_sent(p25_sd_t *s, bool went, uint32_t now);

// The blocks (sealed), for the tests and the bench
void p25_sd_build(uint8_t blk[P25_SD_BLOCK], uint8_t opcode, const uint8_t args[8]);
void p25_sd_put24(uint8_t *p, uint32_t v);

#endif
