// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The UI's view of trunked channels (docs/spec/dmr-trunking-codeplug.md 4): which system a channel uses, the system's name
// and whether it is set up. The radio core starts and leaves systems as channels are selected
#include <string.h>
#include "config.h"
#include "ui/ui_svc.h"
#include "radio/radio.h"
#include "radio/radio_trunk.h"
#include "codeplug/codeplug_modes.h"
#include "ui/fmt.h"
#if CONFIG_P25_LOCATION
#include "hal_time.h"
#include "position/position.h"
#endif

#if CONFIG_P25_HEARD
typedef struct {
	uint8_t i, n;
	bool ok;
	ui_p25_heard_t *out;
} heard_ctx_t;

// Under the view lock: one row and its names copied out
static void heard_get(const radio_p25_heard_view_t *x, void *ctx)
{
	heard_ctx_t *c = ctx;
	c->n = x->n;
	if (c->out == NULL || c->i >= x->n || c->i >= RADIO_P25_HEARD_MAX) {
		return;
	}
	const radio_p25_heard_row_t *r = &x->row[c->i];
	c->out->src = r->src;
	c->out->ms = r->ms;
	c->out->tg = r->tg;
	c->out->flags = r->flags;
	c->out->src_name[0] = c->out->tg_name[0] = '\0';
	if (r->src_name < RADIO_P25_HEARD_NAMES) {
		str_copy(c->out->src_name, sizeof c->out->src_name, x->names[r->src_name].name);
	}
	if (r->tg_name < RADIO_P25_HEARD_NAMES) {
		str_copy(c->out->tg_name, sizeof c->out->tg_name, x->names[r->tg_name].name);
	}
#if CONFIG_P25_LOCATION
	c->out->pos = r->pos;
	c->out->lat = r->lat;
	c->out->lon = r->lon;
	c->out->range = r->range;
	c->out->dist_m = r->dist_m;
	c->out->bearing = r->bearing;
#endif
	c->ok = true;
}

uint8_t ui_svc_p25_heard_count(void)
{
	heard_ctx_t c = { 0 };
	radio_with_p25_heard(heard_get, &c);
	return c.n;
}

bool ui_svc_p25_heard_row(uint8_t i, ui_p25_heard_t *out)
{
	heard_ctx_t c = { .i = i, .out = out };
	radio_with_p25_heard(heard_get, &c);
	return c.ok;
}
#endif

#if CONFIG_P25_LOCATION
uint8_t ui_svc_p25_loc_send(void)
{
	static channel_t ch;	// static: off the UI task's stack
	position_fix_t f;
	radio_get_channel_profile(&ch);
	if (ch.mode != RADIO_MODE_P25 || ch.kind == CODEPLUG_KIND_P25_TRUNK)
		return UI_P25L_NOT_CONVENTIONAL;
	if (position_fix(&f, hal_millis()) == POSITION_SRC_NONE)
		return UI_P25L_NO_POSITION;
	radio_req_p25_loc();
	return UI_P25L_SENT;
}
#endif

#if CONFIG_DMR_TRUNK
int ui_svc_t3_channel(uint16_t num, const channel_t *ch, bool *usable)
{
	(void)num;
	if (ch->kind != CODEPLUG_KIND_DMR_TRUNK) {
		return -1;
	}
	if (usable != NULL) {
		*usable = radio_t3_usable(ch->system);
	}
	return ch->system;
}

bool ui_svc_t3_name(uint8_t n, char *name)
{
	return radio_t3_name(n, name);
}

void ui_svc_t3_reject(void)
{
	radio_req_t3(RADIO_T3_REJECT);
}

void ui_svc_t3_cancel(void)
{
	radio_req_t3(RADIO_T3_CANCEL);
}

void ui_svc_t3_poll(uint32_t id)
{
	radio_req_t3_poll(id);
}

void ui_svc_t3_dial(const char *digits)
{
#if CONFIG_DMR_TRUNK_GW
	radio_req_t3_dial(digits);
#else
	(void)digits;
#endif
}

#if CONFIG_DMR_TRUNK_GW
typedef struct {
	uint32_t gw;
	char *out;
	size_t len;
	bool on;
} cli_ctx_t;

static void cli_get(const radio_t3_view_t *x, void *ctx)
{
	cli_ctx_t *c = ctx;
	c->on = x->on;
	if (!x->call_cli || x->cli_gw != c->gw || x->cli_n == 0 || x->state != T3_FOLLOW) {
		return;
	}
	char d[T3_DIAL_MAX + 1];
	t3_bcd_text(x->cli_bcd, x->cli_n, d);
	str_copy(c->out, c->len, d);
}
#endif

bool ui_svc_t3_cli(uint32_t gw, char *out, size_t len)
{
#if CONFIG_DMR_TRUNK_GW
	if (!t3_dial_gw(gw) || len == 0) {
		return false;
	}
	out[0] = '\0';
	cli_ctx_t c = { .gw = gw, .out = out, .len = len };
	radio_with_t3_view(cli_get, &c);
	return c.on;
#else
	(void)gw;
	(void)out;
	(void)len;
	return false;
#endif
}
#endif
