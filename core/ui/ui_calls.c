// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The calls heard, for Home's activity (docs/spec/ui.md 2.1): every reception in every mode and on every channel,
// newest first, as one line each ("Joe TG 91", "Joe @ Main Ops", "ID 1234 @ TG 1", "FM signal") with its channel and
// when it ended. Fed from the radio view every UI tick (ui_calls_tick); nothing of the radio core changes.
#include <string.h>
#include "ui_nav.h"
#include "fmt.h"
#include "i18n.h"
#include "config.h"

static ui_call_t calls[UI_CALLS_MAX];
static uint8_t calls_n;
static ui_call_t cur;		// the reception going on now
static bool in_call;

uint8_t ui_calls_count(void) { return calls_n; }
const ui_call_t *ui_calls_get(uint8_t i) { return i < calls_n ? &calls[i] : NULL; }

void ui_calls_clear(void)
{
	calls_n = 0;
	in_call = false;
}

// Who and where, as the mode tells it. A field not in yet (the caller before the call's link control): the mode's
// own word ("DMR call"); rewritten every tick while the call goes on, so the line has the most the call gave
static void call_text(const radio_view_t *v, sbuf_t *b)
{
	switch (v->ch.mode) {
#if CONFIG_DMR
	case RADIO_MODE_DMR: {
		const radio_dmr_call_t *c = &v->dmr.call;
		if (c->src == 0) {
			sb_str(b, TR(DUAL_VALUE_DMR_CALL, "DMR call"));
			return;
		}
		if (c->src_name[0] != '\0')
			sb_str(b, c->src_name);
		else
			sb_u32(b, c->src, 1);
		if (c->group) {
			sb_str(b, " TG ");
			sb_u32(b, c->dst, 1);
		} else {
			sb_str(b, c->to_us ? TR(DUAL_VALUE_TO_YOU, " to you") : TR(CALLS_VALUE_PRIVATE, " private"));
		}
		return;
	}
#endif
#if CONFIG_P25
	case RADIO_MODE_P25: {
		const radio_p25_view_t *p = &v->p25;
		if (p->src == 0 && p->dst == 0) {
			sb_str(b, TR(DUAL_VALUE_P25_CALL, "P25 call"));
			return;
		}
#if CONFIG_P25_HEARD
		// The names the calls heard found, where its newest row is this call
		ui_p25_heard_t r;
		bool unit = (p->flags & RADIO_P25_UNIT) != 0;
		if (!unit && ui_svc_p25_heard_row(0, &r) && r.src == p->src && r.tg == p->dst) {
			if (r.src_name[0])
				sb_str(b, r.src_name);
			else if (r.src != 0)
				sb_u32(b, r.src, 1);
			else
				sb_chr(b, '?');
			sb_str(b, " @ ");
			if (r.tg_name[0]) {
				sb_str(b, r.tg_name);
			} else {
				sb_str(b, "TG ");
				sb_u32(b, r.tg, 1);
			}
			return;
		}
#endif
		if (p->src != 0) {
			sb_str(b, "ID ");
			sb_u32(b, p->src, 1);
			sb_str(b, " @ ");
		}
		sb_str(b, (p->flags & RADIO_P25_UNIT) ? "ID " : "TG ");
		sb_u32(b, p->dst, 1);
		return;
	}
#endif
#if CONFIG_NXDN
	case RADIO_MODE_NXDN: {
		const radio_nxdn_view_t *n = &v->nxdn;
		if (n->src == 0 && n->dst == 0) {
			sb_str(b, TR(DUAL_VALUE_NXDN_CALL, "NXDN call"));
			return;
		}
		if (n->src != 0) {
			sb_str(b, "ID ");
			sb_u32(b, n->src, 1);
			sb_str(b, " @ ");
		}
		sb_str(b, (n->flags & RADIO_NXDN_UNIT) ? "ID " : "TG ");
		sb_u32(b, n->dst, 1);
		return;
	}
#endif
	default:
		sb_str(b, v->am ? TR(DUAL_VALUE_AM_SIGNAL, "AM signal") : TR(DUAL_VALUE_FM_SIGNAL, "FM signal"));
		return;
	}
}

// A call that ended goes to the top; the same caller again on the same channel (another over of the same talk) moves
// the line it has, as Recent does
static void push(const ui_call_t *c)
{
	uint8_t i;
	for (i = 0; i < calls_n; i++)
		if (calls[i].chan == c->chan && calls[i].vfo == c->vfo && strcmp(calls[i].text, c->text) == 0)
			break;
	if (i == calls_n && calls_n < UI_CALLS_MAX)
		calls_n++;
	if (i >= calls_n)
		i = (uint8_t)(calls_n - 1);	// full: the oldest goes
	memmove(&calls[1], &calls[0], (size_t)i * sizeof calls[0]);
	calls[0] = *c;
}

void ui_calls_tick(const radio_view_t *v, uint32_t now)
{
	// A reception: the squelch open (or a digital call coming in), not held open by hand (monitor)
	bool rx = v->state == RS_RX && !v->monitor;
	if (rx) {
		sbuf_t b;
		sb_init(&b, cur.text, sizeof cur.text);
		call_text(v, &b);
		cur.vfo = v->vfo;
		cur.chan = v->vfo ? 0 : v->channel_number;
		str_copy(cur.name, sizeof cur.name, v->vfo ? "VFO" : v->ch.name);
		cur.ms = now;
		in_call = true;
		return;
	}
	if (in_call) {
		in_call = false;
		cur.ms = now;
		push(&cur);
	}
}
