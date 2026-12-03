// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 conventional supplementary data, unit to unit (p25_sd.h, docs/spec/p25-signaling.md).
#include "../config.h"
#if CONFIG_P25_SIGNALING	// the whole file
#include "p25_sd.h"
#include "p25_block.h"

#include <string.h>

#define OUT_ANSWER	1
#define OUT_REQUEST	2
#define ALERT_REPEAT_MS	5000u	// a call alert from the same caller within this is its retry, not a new one

static bool after(uint32_t now, uint32_t t)
{
	return (int32_t)(now - t) >= 0;
}

void p25_sd_put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

static uint32_t get24(const uint8_t *p)
{
	return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

// A single-block message: last block, not protected, the standard MFID, octets 2-9 args
void p25_sd_build(uint8_t blk[P25_SD_BLOCK], uint8_t opcode, const uint8_t args[8])
{
	blk[0] = (uint8_t)(0x80u | (opcode & 0x3Fu));
	blk[1] = 0x00;
	memcpy(blk + 2, args, 8);
	p25_tsbk_seal(blk);
}

// THoldoff: 50 ms x (1 + M mod 4), M random
static uint32_t holdoff(p25_sd_t *s)
{
	s->rng = s->rng * 1103515245u + 12345u;
	return P25_SD_HOLDOFF_MS * (1u + ((s->rng >> 16) % 4u));
}

static void emit(p25_sd_t *s, uint8_t kind, uint32_t id)
{
	if (s->event)
		s->event(kind, id, s->ctx);
}

void p25_sd_begin(p25_sd_t *s, uint32_t self, void (*event)(uint8_t kind, uint32_t id, void *ctx), void *ctx,
		  uint32_t now)
{
	memset(s, 0, sizeof(*s));
	s->self = self & 0xFFFFFFu;
	s->answer_check = s->answer_alert = true;
	s->event = event;
	s->ctx = ctx;
	s->rng = now ^ self ^ 0x9E3779B9u;
}

static void finish(p25_sd_t *s, bool ok)
{
	uint8_t req = s->req;
	s->req = P25_SD_NONE;
	s->waiting = false;
	if (req == P25_SD_CHECK)
		emit(s, ok ? P25_SD_EV_CHECK_OK : P25_SD_EV_CHECK_FAILED, s->dst);
	else if (req == P25_SD_ALERT)
		emit(s, ok ? P25_SD_EV_ALERT_OK : P25_SD_EV_ALERT_FAILED, s->dst);
}

void p25_sd_end(p25_sd_t *s)
{
	s->owe = false;
	s->out_kind = 0;
	if (s->req != P25_SD_NONE)
		finish(s, false);
}

bool p25_sd_request(p25_sd_t *s, uint8_t what, uint32_t dst, uint32_t now)
{
	// No radio check to the general FNE address (TIA-102.BAAD-B 5.1, 8.3); a call alert may go there
	if (s->req != P25_SD_NONE || (what != P25_SD_CHECK && what != P25_SD_ALERT) || dst == 0 || dst >= 0xFFFFFDu ||
	    (what == P25_SD_CHECK && dst == P25_SD_FNE_GENERAL) || s->self == 0)
		return false;
	s->req = what;
	s->dst = dst;
	s->left = P25_SD_RETRIES;
	s->waiting = false;
	s->due = now;
	return true;
}

static void owe(p25_sd_t *s, uint8_t opcode, const uint8_t args[8], uint32_t now)
{
	p25_sd_build(s->owe_blk, opcode, args);
	s->owe = true;
	s->owe_until = now + P25_SD_OWE_MS;
}

// The two addresses of an answer are us and the unit we asked, in either order: the acknowledgement forms disagree
// (ACK_RSP_FNE: source then target; ACK_RSP_U: target then source)
static bool pair(const p25_sd_t *s, uint32_t a, uint32_t b)
{
	return (a == s->self && b == s->dst) || (a == s->dst && b == s->self);
}

void p25_sd_rx(p25_sd_t *s, const uint8_t blk[P25_SD_BLOCK], uint32_t now)
{
	uint8_t a[8] = { 0 };

	// A standard, unprotected block (a manufacturer's own or an encrypted one is not ours to read)
	if (blk[1] != 0x00 || (blk[0] & 0x40u))
		return;
	uint32_t x = get24(blk + 4), y = get24(blk + 7);
	switch (blk[0] & 0x3Fu) {
	case P25_SD_OP_CALL_ALRT:
		// To us from y (x the target): acknowledged as ACK_RSP_FNE (BAAD-B 8.2.1.4), AIV set, EX clear: service type
		// the call alert, our ID as the source, the caller as the target (AABC-E 6.2.1.1)
		if (x != s->self || y == 0 || y == s->self)
			return;
		s->stats.rx++;
		a[0] = 0x80u | P25_SD_OP_CALL_ALRT;
		p25_sd_put24(a + 2, s->self);
		p25_sd_put24(a + 5, y);
		if (s->answer_alert)
			owe(s, P25_SD_OP_ACK_RSP, a, now);
		if (!(y == s->alerted_by && now - s->alerted_ms < ALERT_REPEAT_MS))
			emit(s, P25_SD_EV_ALERTED, y);
		s->alerted_by = y;
		s->alerted_ms = now;
		break;
	case P25_SD_OP_ACK_RSP:
		if (s->req == P25_SD_ALERT && (blk[2] & 0x3Fu) == P25_SD_OP_CALL_ALRT && pair(s, x, y)) {
			s->stats.acks_in++;
			finish(s, true);
		}
		break;
	case P25_SD_OP_EXT_FNCT:
		if (blk[2] != 0x00)
			return;		// class 0, control command to a unit, only
		if (blk[3] == P25_SD_EXT_CHECK && y == s->self && x != 0 && x != s->self && s->answer_check) {
			// Checked by x: the Radio Check ACK, once (BAAD-B 8.3.1.2), its argument the unit checked (us)
			s->stats.rx++;
			a[0] = 0x00;
			a[1] = P25_SD_EXT_CHECK_ACK;
			p25_sd_put24(a + 2, s->self);
			p25_sd_put24(a + 5, x);
			owe(s, P25_SD_OP_EXT_FNCT, a, now);
			emit(s, P25_SD_EV_CHECKED, x);
		} else if (blk[3] == P25_SD_EXT_CHECK_ACK && s->req == P25_SD_CHECK && pair(s, x, y)) {
			s->stats.acks_in++;
			finish(s, true);
		}
		break;
	default:
		break;
	}
}

bool p25_sd_tick(p25_sd_t *s, bool channel_free, uint32_t now)
{
	if (s->owe && after(now, s->owe_until)) {
		s->owe = false;		// the channel stayed busy: the sender retries (BAAD-B 4.2.3)
		s->stats.owed_dropped++;
	}
	if (s->req != P25_SD_NONE && s->out_kind != OUT_REQUEST && after(now, s->due)) {
		if (s->waiting) {
			// No answer in TAck: another attempt after the holdoff, or the end (BAAD-B 4.2.1)
			s->waiting = false;
			if (s->left == 0) {
				finish(s, false);
			} else {
				s->left--;
				s->stats.retries++;
				s->due = now + holdoff(s);
			}
		} else if (!channel_free) {
			// Busy at the attempt: TNextAttempt, then the holdoff; one retry spent
			s->stats.busy++;
			if (s->left == 0) {
				finish(s, false);
			} else {
				s->left--;
				s->due = now + P25_SD_NEXT_MS + holdoff(s);
			}
		}
	}
	if (!channel_free || s->out_kind != 0)
		return false;
	return s->owe || (s->req != P25_SD_NONE && !s->waiting && after(now, s->due));
}

const uint8_t *p25_sd_next(p25_sd_t *s, uint32_t now)
{
	uint8_t a[8] = { 0 };

	if (s->out_kind != 0)
		return s->out;
	if (s->owe) {
		memcpy(s->out, s->owe_blk, P25_SD_BLOCK);
		s->owe = false;
		s->out_kind = OUT_ANSWER;
		return s->out;
	}
	if (s->req == P25_SD_NONE || s->waiting || !after(now, s->due))
		return NULL;
	if (s->req == P25_SD_ALERT) {
		// CALL_ALRT_REQ, abbreviated: target 4-6, source 7-9 (AABC-E 6.1.4.1)
		p25_sd_put24(a + 2, s->dst);
		p25_sd_put24(a + 5, s->self);
		p25_sd_build(s->out, P25_SD_OP_CALL_ALRT, a);
	} else {
		// EXT_FNCT_CMD, radio check: class 0 operand 0, its argument the checker, the unit checked (AABC-E 6.2.6.1,
		// table 2.3.15-1)
		a[0] = 0x00;
		a[1] = P25_SD_EXT_CHECK;
		p25_sd_put24(a + 2, s->self);
		p25_sd_put24(a + 5, s->dst);
		p25_sd_build(s->out, P25_SD_OP_EXT_FNCT, a);
	}
	s->out_kind = OUT_REQUEST;
	return s->out;
}

void p25_sd_sent(p25_sd_t *s, bool went, uint32_t now)
{
	uint8_t k = s->out_kind;
	s->out_kind = 0;
	if (k == OUT_ANSWER) {
		s->stats.answered += went;
		return;
	}
	if (k != OUT_REQUEST || s->req == P25_SD_NONE)
		return;
	if (!went) {
		finish(s, false);	// the transmitter refused: no retry will key it either
		return;
	}
	s->stats.sent++;
	s->waiting = true;
	s->due = now + P25_SD_ACK_MS;
}
#endif
