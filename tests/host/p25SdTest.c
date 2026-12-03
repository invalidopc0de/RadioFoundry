// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 conventional radio check and call alert (core/p25/p25_sd.c, docs/spec/p25-signaling.md): two radios' state
// machines passing blocks; the block layouts against TIA-102.AABC-E; the polite retries of TIA-102.BAAD-B 4.2.1.
#include <stdio.h>
#include <string.h>

#include "p25/p25_sd.h"
#include "p25/p25_block.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define A_ID	3175207u
#define B_ID	1234567u

typedef struct { uint8_t kind; uint32_t id; int n; } got_t;
static void on_event(uint8_t kind, uint32_t id, void *ctx)
{
	got_t *g = ctx;
	g->kind = kind;
	g->id = id;
	g->n++;
}

static uint32_t get24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }

// One radio's turn: its timers and, when it wants to and may, its block onto the air (into the other radio)
static bool turn(p25_sd_t *s, p25_sd_t *other, bool free, uint32_t now, uint8_t *last)
{
	if (!p25_sd_tick(s, free, now))
		return false;
	const uint8_t *b = p25_sd_next(s, now);
	if (b == NULL)
		return false;
	memcpy(last, b, P25_SD_BLOCK);
	p25_sd_sent(s, true, now);
	if (other)
		p25_sd_rx(other, last, now);
	return true;
}

int main(void)
{
	p25_sd_t a, b;
	got_t ga = { 0 }, gb = { 0 };
	uint8_t blk[P25_SD_BLOCK];
	uint32_t t = 1000;

	// Radio check A -> B: EXT_FNCT_CMD class 0 operand 0, argument A, target B; B answers once with operand $80
	// No radio check to the general FNE address (TIA-102.BAAD-B 8.3); a call alert may go there
	{
		p25_sd_t c;
		got_t gc = { 0 };

		p25_sd_begin(&c, A_ID, on_event, &gc, t);
		CHECK(!p25_sd_request(&c, P25_SD_CHECK, P25_SD_FNE_GENERAL, t), "no radio check to the general FNE address");
		CHECK(p25_sd_request(&c, P25_SD_ALERT, P25_SD_FNE_GENERAL, t), "a call alert may go there");
	}
	p25_sd_begin(&a, A_ID, on_event, &ga, t);
	p25_sd_begin(&b, B_ID, on_event, &gb, t);
	CHECK(p25_sd_request(&a, P25_SD_CHECK, B_ID, t), "check asked");
	CHECK(!p25_sd_request(&a, P25_SD_ALERT, B_ID, t), "one at a time");
	CHECK(turn(&a, &b, true, t, blk), "check sent");
	CHECK(blk[0] == 0xA4 && blk[1] == 0 && blk[2] == 0 && blk[3] == 0 && get24(blk + 4) == A_ID &&
	      get24(blk + 7) == B_ID && p25_tsbk_crc(blk) == (uint16_t)(blk[10] << 8 | blk[11]), "check layout");
	CHECK(gb.kind == P25_SD_EV_CHECKED && gb.id == A_ID, "B checked");
	t += 50;
	CHECK(turn(&b, &a, true, t, blk), "B answers");
	CHECK(blk[0] == 0xA4 && blk[2] == 0 && blk[3] == 0x80 && get24(blk + 4) == B_ID && get24(blk + 7) == A_ID,
	      "check ACK layout");
	CHECK(ga.kind == P25_SD_EV_CHECK_OK && ga.id == B_ID && ga.n == 1, "check OK");
	CHECK(!turn(&b, &a, true, t + 10, blk), "B answers once");

	// Call alert A -> B: CALL_ALRT_REQ target B, source A; B announces it and acknowledges with ACK_RSP_FNE
	t += 1000;
	memset(&ga, 0, sizeof ga);
	memset(&gb, 0, sizeof gb);
	CHECK(p25_sd_request(&a, P25_SD_ALERT, B_ID, t), "alert asked");
	CHECK(turn(&a, &b, true, t, blk), "alert sent");
	CHECK(blk[0] == 0x9F && blk[2] == 0 && blk[3] == 0 && get24(blk + 4) == B_ID && get24(blk + 7) == A_ID,
	      "alert layout");
	CHECK(gb.kind == P25_SD_EV_ALERTED && gb.id == A_ID, "B alerted");
	t += 50;
	CHECK(turn(&b, &a, true, t, blk), "B acknowledges");
	CHECK(blk[0] == 0xA0 && blk[2] == 0x9F && blk[3] == 0 && get24(blk + 4) == B_ID && get24(blk + 7) == A_ID,
	      "ACK_RSP_FNE layout (AIV, service type, source, target)");
	CHECK(ga.kind == P25_SD_EV_ALERT_OK && ga.id == B_ID, "alert OK");

	// The acknowledgement in ACK_RSP_U's order (target, then source) counts too
	t += 1000;
	memset(&ga, 0, sizeof ga);
	p25_sd_request(&a, P25_SD_ALERT, B_ID, t);
	turn(&a, NULL, true, t, blk);
	uint8_t args[8] = { P25_SD_OP_CALL_ALRT, 0 };
	p25_sd_put24(args + 2, A_ID);
	p25_sd_put24(args + 5, B_ID);
	p25_sd_build(blk, P25_SD_OP_ACK_RSP, args);
	p25_sd_rx(&a, blk, t + 30);
	CHECK(ga.kind == P25_SD_EV_ALERT_OK, "ACK_RSP_U order");

	// A retried alert (our ACK lost) is acknowledged again but announced once (a new alert: past ALERT_REPEAT_MS)
	t += 6000;
	memset(&gb, 0, sizeof gb);
	p25_sd_request(&a, P25_SD_ALERT, B_ID, t);
	turn(&a, &b, true, t, blk);
	p25_sd_rx(&b, blk, t + 300);
	CHECK(gb.n == 1, "announced once: %d", gb.n);
	CHECK(turn(&b, NULL, true, t + 310, blk) && blk[0] == 0xA0, "acknowledged again");
	p25_sd_end(&a);

	// No answer: the first attempt and P25_SD_RETRIES more, each TAck plus a holdoff apart, then failed
	t += 1000;
	memset(&ga, 0, sizeof ga);
	p25_sd_request(&a, P25_SD_CHECK, 99, t);
	int sent = 0;
	for (uint32_t now = t; now < t + 5000; now += 10)
		sent += turn(&a, NULL, true, now, blk);
	CHECK(sent == 1 + P25_SD_RETRIES, "attempts: %d", sent);
	CHECK(ga.kind == P25_SD_EV_CHECK_FAILED && ga.id == 99, "failed");
	CHECK(a.stats.retries == P25_SD_RETRIES, "retries counted");

	// A busy channel spends the retries without sending: polite access
	t += 10000;
	memset(&ga, 0, sizeof ga);
	p25_sd_request(&a, P25_SD_CHECK, 99, t);
	sent = 0;
	for (uint32_t now = t; now < t + 5000; now += 10)
		sent += turn(&a, NULL, false, now, blk);
	CHECK(sent == 0 && ga.kind == P25_SD_EV_CHECK_FAILED, "busy: never sent, failed");

	// The transmitter refused: failed at once
	t += 10000;
	memset(&ga, 0, sizeof ga);
	p25_sd_request(&a, P25_SD_ALERT, B_ID, t);
	CHECK(p25_sd_tick(&a, true, t) && p25_sd_next(&a, t) != NULL, "ready");
	p25_sd_sent(&a, false, t);
	CHECK(ga.kind == P25_SD_EV_ALERT_FAILED, "refused");

	// An answer owed through a busy channel is dropped after a while; others' traffic and bad requests ignored
	t += 1000;
	memset(&gb, 0, sizeof gb);
	args[0] = 0; args[1] = P25_SD_EXT_CHECK;
	p25_sd_put24(args + 2, A_ID);
	p25_sd_put24(args + 5, B_ID);
	p25_sd_build(blk, P25_SD_OP_EXT_FNCT, args);
	p25_sd_rx(&b, blk, t);
	CHECK(!p25_sd_tick(&b, false, t + 500) && !p25_sd_tick(&b, true, t + P25_SD_OWE_MS + 1), "owed answer dropped");
	p25_sd_put24(args + 5, 777);	// to someone else
	p25_sd_build(blk, P25_SD_OP_EXT_FNCT, args);
	p25_sd_rx(&b, blk, t + 2000);
	blk[1] = 0x90;			// a manufacturer's
	p25_sd_rx(&b, blk, t + 2000);
	CHECK(!p25_sd_tick(&b, true, t + 2000), "not ours");
	CHECK(!p25_sd_request(&a, P25_SD_CHECK, 0, t) && !p25_sd_request(&a, P25_SD_CHECK, 0xFFFFFF, t), "not a unit");
	// The settings off: a check to us not answered; an alert announced but not acknowledged
	t += 10000;
	memset(&gb, 0, sizeof gb);
	b.answer_check = b.answer_alert = false;
	args[0] = 0; args[1] = P25_SD_EXT_CHECK;
	p25_sd_put24(args + 2, A_ID);
	p25_sd_put24(args + 5, B_ID);
	p25_sd_build(blk, P25_SD_OP_EXT_FNCT, args);
	p25_sd_rx(&b, blk, t);
	CHECK(!p25_sd_tick(&b, true, t) && gb.n == 0, "check not answered");
	args[0] = 0; args[1] = 0;
	p25_sd_put24(args + 2, B_ID);
	p25_sd_put24(args + 5, A_ID);
	p25_sd_build(blk, P25_SD_OP_CALL_ALRT, args);
	p25_sd_rx(&b, blk, t);
	CHECK(!p25_sd_tick(&b, true, t) && gb.kind == P25_SD_EV_ALERTED, "alert rings, not acknowledged");
	b.answer_check = b.answer_alert = true;
	// The channel left: our request fails
	memset(&ga, 0, sizeof ga);
	p25_sd_request(&a, P25_SD_CHECK, B_ID, t);
	p25_sd_end(&a);
	CHECK(ga.kind == P25_SD_EV_CHECK_FAILED, "ended");

	printf("p25SdTest: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
