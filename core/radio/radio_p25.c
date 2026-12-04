// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 conventional on a channel, the radio core's side (radio_p25.h)
#include "config.h"
#if CONFIG_P25	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "radio/radio_p25.h"
#include "p25/p25_codeplug.h"
#include "codeplug/codeplug_modes.h"
#include "radio/radio_bands.h"
#if CONFIG_IMBE
#include "p25/p25Voice.h"
#endif
#if CONFIG_P25_DATA
#include "p25/p25_data.h"
#include "dmr/dmrAirQueue.h"
#include "dmr/dmrData.h"
#include "dmr/ipGateway.h"
#include "hostlink/hostlink_net.h"
#endif
#if CONFIG_P25_LOCATION
#include "p25/p25_loc.h"
#include "position/position.h"
#endif
#if CONFIG_P25_TEXT
#include "p25/p25_text.h"
#include "dmr/dmr_data_api.h"
#endif
#if CONFIG_P25_SIGNALING
#include "p25/p25_sd.h"
#include "p25/p25_block.h"
#include "dmr/dmr_data_api.h"
#endif
#if CONFIG_P25_TRUNK
#include "hal_time.h"
#include "p25/p25_follow.h"

// A trunked channel's follower (docs/spec/p25-trunking.md 7) and what it runs on. The provider's task hands it units
// and calls, the radio task ticks it and carries out its retunes; the two never run it at once (enter_* below)
typedef struct {
	p25_follow_t f;
	p25_follow_cfg_t cfg;
	p25_follow_cc_t cc[P25_CP_CTL_MAX];
	p25_follow_iden_t iden[P25_FOLLOW_IDENS];
	uint16_t groups[P25_CP_GROUPS_MAX];	// cfg.groups: the channel's RX group list
	// The last retune the follower asked (its tune hook, from either task): want moves past done until the radio
	// task has carried it out
	volatile uint8_t want, done;
	uint8_t what;
	uint32_t hz, id;
	bool owed;			// the receiver is on the new frequency, the follower not told yet
	volatile uint8_t in_prov, in_radio;	// which task is inside the follower
	// The inbound burst the follower asked last (its send hook, from either task), as want / done above
	volatile uint8_t burst_want, burst_done;
	uint32_t burst_hz;
	uint8_t burst[P25_TSBK_BYTES];
	// PTT and the end of our transmission, for the follower at the radio task's next turn inside it
	bool ptt, talk_end;
	uint8_t ptt_seq, ptt_done;
	bool nogo_kept;			// this system's control channels are in nogo_hz
} p25_trunk_t;
_Static_assert(P25_CP_IDEN_MAX == P25_FOLLOW_IDENS, "one identifier plan size");
_Static_assert(RADIO_P25_TRUNK_HUNT == P25_FOLLOW_HUNT && RADIO_P25_TRUNK_CONTROL == P25_FOLLOW_CONTROL &&
	       RADIO_P25_TRUNK_VOICE == P25_FOLLOW_VOICE, "the view's trunking states are the follower's");
#endif

// What runs while P25 is on: the engine and, with the decoder, the voice path's queue and decoder memory. On a
// trunked channel the follower too, and its set-up as the codeplug gives it, read before the voice path starts
// On a conventional channel, packet data (in the follower's place: a channel is one or the other)
typedef struct {
	p25_engine_t eng;
#if CONFIG_P25_TRUNK && CONFIG_P25_DATA
	union {
		p25_trunk_t trunk;
		p25_data_t data;
	};
#elif CONFIG_P25_TRUNK
	p25_trunk_t trunk;
#elif CONFIG_P25_DATA
	p25_data_t data;
#endif
#if CONFIG_P25_TRUNK
	union {
#if CONFIG_IMBE
		p25_voice_mem_t voice;
#endif
		p25_trunk_cfg_t load;
	};
#elif CONFIG_IMBE
	p25_voice_mem_t voice;
#endif
} p25_mem_t;

#ifdef HAL_VOCODER_LEND_BYTES
// The platform's DMR vocoder lends its memory while P25 runs (hal_vocoder_t.lend): no copy here
_Static_assert(sizeof(p25_mem_t) <= HAL_VOCODER_LEND_BYTES, "P25 does not fit the memory the vocoder lends");
#else
static p25_mem_t own_mem;
#endif

#if CONFIG_IMBE
#define SILENCE		imbe_silence
#else
// No decoder in the build: the silence frame (pitch code 216) for what the engine sends
static const uint8_t silence_frame[P25_IMBE_BYTES] = { 0xD8 };
#define SILENCE		silence_frame
#endif

static const radio_p25_settings_t defaults = {
	.rx_nac = P25_NAC_DEFAULT, .tx_nac = P25_NAC_DEFAULT, .rx_tgid = 0, .talkaround = RADIO_P25_TA_AUTO,
	.unit_call = false, .tx_dst = 1, .unit_id = 0,
};
static radio_p25_settings_t set;
static p25_mem_t *mem;			// while running
static radio_p25_stats_t stats;
static bool monitor;			// the monitor key is held: Monitor squelch on a conventional channel (radio_p25_monitor)
// Polite access (radio_p25_busy): units the engine had taken at the last poll, and when that count last moved
static uint32_t busy_units, busy_ms;
static bool busy_seen;
static p25_call_stats_t call_base;	// the call layer's counters when the engine started (they restart with it)
static air_session_stats_t air_base;
static uint32_t rx_calls_base, tx_calls_base, filler_base;
#if CONFIG_P25_TRUNK
static bool trunk;			// the engine runs a trunked channel
static radio_p25_trunk_view_t tview;	// the radio task's copy, for any task
static uint8_t twhy;			// RADIO_TRUNK_WHY_* of the last PTT refused or request failed
static bool ttx;			// the follower's transmit side is on
#endif
#if CONFIG_P25_HEARD
// The calls heard on the P25 channel last run (docs/spec/p25-trunking.md 10), kept across other modes' channels until
// another P25 channel runs. live: on a trunked channel the follower's heard hook writes it from either task, one at a
// time (enter_*), on a conventional one the radio task; copy: the radio task's, taken while it is inside the follower
// (trunked) or as it writes (conventional)
static p25_heard_t heard_live, heard_copy;
static uint16_t heard_chan;		// the channel number they are of (the VFO's 0)
// A conventional call in progress as last noted: a change of talker, group or played state notes it again
static struct {
	bool in;
	uint16_t tg;
	uint32_t src;
	uint8_t flags;
} conv_last;

void radio_p25_heard(p25_heard_t *out)
{
	*out = heard_copy;
}

uint16_t radio_p25_heard_seq(void)
{
	return heard_copy.seq;
}

// A conventional channel (radio task): every group call on the NAC once its talk group and talker are in, and once
// more at its end, so its age counts from there. Played or not: encrypted, or to a talk group the channel doesn't play
static void conv_heard(const p25_engine_view_t *ev, const radio_p25_view_t *n)
{
	if (!ev->rx_active) {
		if (conv_last.in)
			p25_heard_note(&heard_live, conv_last.tg, conv_last.src, conv_last.flags, hal_millis());
		conv_last.in = false;
	} else if (ev->rx.have_lc && ev->rx.lc.lcf == P25_LCF_GROUP) {
		uint8_t flags = (n->flags & RADIO_P25_ENC) ? P25_HEARD_ENC :
			(n->flags & RADIO_P25_PLAYED) ? 0u : P25_HEARD_OTHER;
		uint16_t tg = ev->rx.lc.tgid;
		uint32_t src = ev->rx.lc.src;
		if (conv_last.in && conv_last.tg == tg && conv_last.src == src && conv_last.flags == flags)
			return;
		conv_last.in = true;
		conv_last.tg = tg;
		conv_last.src = src;
		conv_last.flags = flags;
		p25_heard_note(&heard_live, tg, src, flags, hal_millis());
	}
	if (heard_copy.seq != heard_live.seq)
		heard_copy = heard_live;	// no follower on this channel: the table is the radio task's alone
}
#endif

// Frequencies of systems heard naming a blocked WACN or system ID since power on (RAM only, cleared by
// radio_p25_init): a trunked channel with any of them as a control channel starts with its transmit side blocked
// (P25_FOLLOW_BLOCKED), a conventional channel on one refuses PTT. With the table full, every P25 channel does
#define NOGO_MAX	8u
static uint32_t nogo_hz[NOGO_MAX];
static uint8_t nogo_n;
static bool nogo_full;

static bool nogo_has(uint32_t hz)
{
	for (uint8_t i = 0; i < nogo_n; i++)
		if (nogo_hz[i] == hz)
			return true;
	return false;
}

static void nogo_add(uint32_t hz)
{
	if (hz == 0 || nogo_has(hz))
		return;
	if (nogo_n == NOGO_MAX) {
		nogo_full = true;
		return;
	}
	nogo_hz[nogo_n++] = hz;
}

static uint32_t conv_hz;		// a conventional channel's frequency

// The call layer heard link control naming a blocked system on this conventional channel: its frequency in the table
static void conv_keep(void)
{
	if (mem->eng.rx.stats.sys_no_tx != 0)
		nogo_add(conv_hz);
}

static bool p25_no_tx(void)
{
	if (mem == NULL || radio_p25_trunked())
		return false;
	conv_keep();
	return nogo_full || nogo_has(conv_hz);
}

#if CONFIG_P25_TRUNK
// The follower blocked this system: its programmed control channels and the one held, for the rest of this power on
static void nogo_keep(p25_trunk_t *t)
{
	for (uint8_t i = 0; i < t->cfg.ncc; i++)
		nogo_add(t->cc[i].hz);
	nogo_add(tview.v.cc_hz);
	t->nogo_kept = true;
}
#endif

#if CONFIG_P25_DATA
// ── Packet data on a conventional channel (docs/spec/p25-data.md 7): the radio task's side ──
static bool data_on;			// mem->data runs
static uint8_t data_kind;		// p25_data_tx_kind_t of the transmission primed, NONE without one
static bool data_went;			// ... and it started
static uint32_t data_own;		// the radio's DMR ID: the host's and the radio's addresses (12.x, 13.x) come from it
#if CONFIG_DMR_IP_GATEWAY
static dmrDataPacket_t *data_slot;	// the datagram being put together for the host
#endif
static p25_data_stats_t data_stats;	// packet data's counters, from power on (RESET_COUNTERS clears them)
static p25_data_caps_t data_caps;	// the last data fragments received, as they came (p25_data_diag)

static void data_cfg(const p25_engine_cfg_t *c, p25_data_cfg_t *d)
{
	memset(d, 0, sizeof(*d));
	d->link.symmetric = !(set.data & (RADIO_P25_DATA_FNE | RADIO_P25_DATA_HOST));
	d->link.fne = (set.data & RADIO_P25_DATA_HOST) != 0;
	d->link.self = c->unit_id;
	d->link.nac = c->tx_nac;
	d->link.ss = c->talkaround ? P25_SS_TALKAROUND : P25_SS_UNKNOWN;
	d->confirmed = !(set.data & RADIO_P25_DATA_UNCONFIRMED);
#if CONFIG_P25_LOCATION
	// The channel's talk group's address (TIA-102.BAAC-D 2.4: $FEF000 + the 16-bit group): reports to it are ours
	if (c->tx_lc.lcf == P25_LCF_GROUP && c->tx_lc.tgid != 0)
		d->link.group = 0xFEF000u + c->tx_lc.tgid;
#endif
}

// A datagram's fragments straight into the queue to the host, as a DMR IP packet to our own ID (or to everyone): the
// gateway then treats it as it does those (docs/spec/usb-network.md 3)
static bool data_frag(bool frag_first, bool frag_last, bool group, uint32_t from, const uint8_t *data, uint16_t len,
		      void *ctx)
{
	(void)ctx;
#if !CONFIG_DMR_IP_GATEWAY
	// No gateway to hand it to: packet data carries text, alerts and location here, a datagram goes
	(void)frag_first;
	(void)frag_last;
	(void)group;
	(void)from;
	(void)data;
	(void)len;
	return false;
#else
	if (frag_first) {
		data_slot = hostlink_net_packet_slot();
		if (data_slot != NULL)
			data_slot->length = 0;
	}
	if (data_slot == NULL)
		return false;
	if (data_slot->length + len > DMR_DATA_MAX_PACKET) {
		data_slot = NULL;
		return false;
	}
	memcpy(data_slot->data + data_slot->length, data, len);
	data_slot->length = (uint16_t)(data_slot->length + len);
	if (frag_last) {
		data_slot->dpf = DMR_DPF_UNCONFIRMED;
		data_slot->sap = DMR_SAP_IP;
		data_slot->group = group;
		data_slot->dst = group ? IPGW_ALL_CALL_ID : data_own;
		data_slot->src = from;
		data_slot->privacy.present = false;
		hostlink_net_packet_commit();
		data_slot = NULL;
	}
	return true;
#endif
}

// Raw user data: to the host's raw port, as DMR short data is
static void data_raw(bool group, uint32_t from, const uint8_t *data, uint16_t len, void *ctx)
{
#if CONFIG_P25_TEXT
	// A text message (docs/spec/p25-data.md 10): the Messages inbox, not the host
	{
		static char text[P25_TEXT_MAX + 1];	// static: off the radio task's stack
		bool all;
		if (p25_text_parse(data, len, &all, text, sizeof text)) {
			all = all || group;
			sms_inbox_put(from, all ? P25_LLID_ALL : data_own, all, DMR_SMS_FORMAT_P25, text, hal_millis());
			return;
		}
	}
#endif
	(void)ctx;
#if !CONFIG_DMR_IP_GATEWAY
	(void)group;	// raw data other than a text message: no host to give it to
	(void)from;
	(void)data;
	(void)len;
#else
	dmrDataPacket_t *p = hostlink_net_packet_slot();

	if (p == NULL || len > DMR_DATA_MAX_PACKET)
		return;
	memcpy(p->data, data, len);
	p->length = len;
	p->dpf = DMR_DPF_UNCONFIRMED;
	p->sap = DMR_SAP_SHORT_DATA;
	p->group = group;
	p->dst = group ? IPGW_ALL_CALL_ID : data_own;
	p->src = from;
	p->privacy.present = false;
	hostlink_net_packet_commit();
#endif
}

// The radio's address and the host's: what we answer ARP for (no IP without the gateway: nothing)
static bool data_ours(uint32_t ip, void *ctx)
{
	(void)ctx;
#if CONFIG_DMR_IP_GATEWAY
	return data_own != 0 && (ip == dmrDataIdAddress(false, data_own) || ip == dmrDataPeripheralAddress(data_own) ||
				 ip == ipGatewayRadioIP() || ip == ipGatewayHostIP());
#else
	(void)ip;
	return false;
#endif
}

#if CONFIG_P25_LOCATION
// ── P25 Tier 1 location (docs/spec/p25-location.md 4, 6): the radio task's side ──
static p25_loc_sched_t loc_sched;	// when a report is due (p25_loc.h)
static radio_p25_loc_view_t loc_view;	// the last report received, and the counters, for the debug link

// A report received (the radio task, inside p25_data_tick): the talker's position on the calls heard
static void data_loc(uint32_t to, uint32_t from, const uint8_t *data, uint16_t len, void *ctx)
{
	p25_loc_t l;

	(void)ctx;
	if (!p25_loc_parse(data, len, &l)) {
		loc_view.rx_nopos++;
		return;
	}
	loc_view.rx_pos++;
	loc_view.from = from;
	loc_view.to = to;
	loc_view.lat = l.lat;
	loc_view.lon = l.lon;
	loc_view.ms = hal_millis();
	memcpy(loc_view.uid, l.uid, sizeof(loc_view.uid));
#if CONFIG_P25_HEARD
	p25_heard_position(&heard_live, from, l.lat, l.lon, loc_view.ms);
	heard_copy = heard_live;	// a conventional channel: no follower, the table is the radio task's alone
#endif
}

// Where reports go: everyone, the channel's talk group (its address), one unit; 0 none
static uint32_t loc_dst(const position_cfg_t *c)
{
	if (c->p25_to == POSITION_P25_TO_UNIT)
		return c->p25_unit;
	if (c->p25_to == POSITION_P25_TO_TG)
		return mem->data.cfg.link.group;	// 0 on a channel that calls a unit
	return P25_LLID_ALL;
}

// A report when one is due (p25_loc_sched_due): our position as the position service reports it (the ambiguity
// applied), to where the settings say. One waits in p25_data at a time: a report that finds it taken goes next tick
static void loc_tick(uint32_t now)
{
	position_cfg_t c;
	position_fix_t f = { 0 };
	uint32_t err_m = 0;

	position_get_cfg(&c);
	bool have = position_report(&f, &err_m, now) != POSITION_SRC_NONE;
	uint8_t due = p25_loc_sched_due(&loc_sched, c.p25_after_tx, c.p25_interval_min, have, f.lat, f.lon, now);
	if (due == P25_LOC_NO_POS)
		loc_view.no_pos++;
	else if (due == P25_LOC_STALE)
		loc_view.stale++;
	if (due != P25_LOC_SEND)
		return;
	uint32_t dst = loc_dst(&c);
	uint8_t m[P25_LOC_MAX];
	size_t n = dst == 0 ? 0 : p25_loc_build(m, f.lat, f.lon, f.alt_m == POSITION_ALT_NONE ? INT32_MIN : f.alt_m,
						f.utc_hms, mem->data.cfg.link.self);
	int r = n == 0 ? -1 : p25_data_send_loc(&mem->data, dst, m, (uint16_t)n);
	if (r == 0)
		return;		// the last one still waits
	if (r < 0) {
		p25_loc_sched_drop(&loc_sched, now);	// nowhere to send it (calls a unit, no unit set)
		return;
	}
	p25_loc_sched_sent(&loc_sched, f.lat, f.lon, now);
	loc_view.queued++;
}

void radio_p25_loc_request(void)
{
	p25_loc_sched_ask(&loc_sched);
}

void radio_p25_loc_view(radio_p25_loc_view_t *out)
{
	*out = loc_view;
}
#define DATA_LOC	data_loc
#else
#define DATA_LOC	NULL
#endif

static const p25_data_hooks_t data_hooks = { data_frag, data_raw, data_ours, NULL, DATA_LOC };

// From the provider's task: a packet's last block is in
static void data_done(void *ctx)
{
	p25_data_rx_ready((p25_data_t *)ctx);
}

static void data_begin(const p25_engine_cfg_t *cfg, uint32_t own_id)
{
	p25_data_cfg_t dc;

	data_cfg(cfg, &dc);
	data_own = own_id & 0xFFFFFFu;
	data_kind = P25_DATA_TX_NONE;
	data_went = false;
#if CONFIG_DMR_IP_GATEWAY
	data_slot = NULL;
#endif
	p25_data_begin(&mem->data, &dc, &data_hooks, hal_millis(), &data_stats);
	mem->data.caps = &data_caps;
#if CONFIG_P25_LOCATION
	p25_loc_sched_begin(&loc_sched, hal_millis());
#endif
	p25_engine_data(&mem->eng, &mem->data.rx.pdu, data_done, &mem->data, &mem->data.rx_ready);
	data_on = true;
}

#if CONFIG_DMR_AIR_QUEUE
// The air queue's bearer while packet data runs (docs/spec/p25-data.md 6): how the IP gateway reaches the P25 air.
// Text messages and call alerts go to packet data directly and need no queue
static bool bearer_active(void)
{
	return data_on;
}

static int bearer_send(const airqItem_t *it, uint32_t own)
{
	uint32_t src;

	if (!data_on)
		return 0;
	if (it->kind == AIRQ_RAW)
		return p25_data_send_raw(&mem->data, it->group, it->dst & 0xFFFFFFu, it->data, it->length);
	// The source the gateway names (the radio's or the host's, else as it is), the destination unit by its ID, or
	// through ARP when the gateway gave none (an address off the gateway's ranges)
	src = it->srcIp == IPGW_AIR_SRC_OURS ? dmrDataIdAddress(false, own) :
	      it->srcIp == IPGW_AIR_SRC_PERIPHERAL ? dmrDataPeripheralAddress(own) : it->srcIp;
	return p25_data_send_ip(&mem->data, it->group, it->group ? 0 : it->dst & 0xFFFFFFu, src, it->dstIp, it->ttl,
				it->protocol, it->data, it->length);
}

static bool bearer_busy(void)
{
	return data_on && p25_data_busy(&mem->data);
}

static bool bearer_ok(void)
{
	return data_on && p25_data_ok(&mem->data);
}

static const airqBearer_t bearer = { bearer_active, bearer_send, bearer_busy, bearer_ok };
#endif

#if CONFIG_P25_TEXT
// A text message to send (docs/spec/p25-data.md 10): the UI task writes it and moves want; the radio task hands it to
// packet data (text_tick) and moves done. One at a time
static struct {
	volatile uint8_t want, done;
	uint32_t dst;
	bool group;
	char text[P25_TEXT_MAX + 1];
} text_box;
static bool text_job;		// packet data's job is our text (the radio task's)

bool radio_p25_text_send(uint32_t dst, bool group, const char *text)
{
	if (!data_on || text_box.want != text_box.done || text == NULL || text[0] == '\0')
		return false;
	text_box.dst = group ? P25_LLID_ALL : dst & 0xFFFFFFu;
	text_box.group = group;
	strncpy(text_box.text, text, sizeof(text_box.text) - 1u);
	text_box.text[sizeof(text_box.text) - 1u] = '\0';
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	text_box.want++;
	return true;
}

// The message's result, then the box is free for the next. Until then the UI task leaves it alone
static void text_end(bool ok)
{
	text_job = false;
	sms_sent_elsewhere(text_box.dst, text_box.group, DMR_SMS_FORMAT_P25, text_box.text, ok, hal_millis());
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	text_box.done = text_box.want;
}

// The radio task, every data tick: the message waiting goes to packet data; once that job is over, its result
static void text_tick(void)
{
	if (text_box.want == text_box.done)
		return;
	if (text_job) {
		if (!p25_data_busy(&mem->data))
			text_end(p25_data_ok(&mem->data));
		return;
	}
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	static uint8_t b[P25_TEXT_MAX + 2];	// packet data reads it in place until the job ends
	size_t n = p25_text_build(b, text_box.group, text_box.text);
	int r = n == 0 ? -1 : p25_data_send_raw(&mem->data, text_box.group, text_box.dst, b, (uint16_t)n);
	if (r < 0)
		text_end(false);
	else if (r > 0)
		text_job = true;	// r 0: packet data has another job, next tick
}

// Packet data stops (another channel): a message waiting or going fails
static void text_stop(void)
{
	if (text_box.want != text_box.done)
		text_end(false);
}
#endif

#if CONFIG_P25_SIGNALING
// Radio check and call alert on a conventional channel (docs/spec/p25-signaling.md). Blocks come in on the provider's
// task (sd_unit) through a queue; the state machine, its requests and its transmissions are the radio task's
#define SD_Q		4
#define DATA_TX_SD	0x7Fu		// data_kind: a supplementary data block, not a p25_data_tx_kind_t
static p25_sd_t sd;
static bool sd_on;
static uint8_t sd_q[SD_Q][P25_SD_BLOCK];
static volatile uint8_t sd_qw, sd_qr;
static struct {
	volatile uint8_t want, done;
	uint8_t what;
	uint32_t dst;
} sd_box;

static void sd_unit(const p25_rx_unit_t *u, void *ctx)
{
	uint8_t blk[P25_SD_BLOCK];

	(void)ctx;
	if (u->duid != P25_DUID_TSDU)
		return;
	uint8_t n = u->nsyms <= p25_blocks_syms(1) ? 1 : u->nsyms <= p25_blocks_syms(2) ? 2 : 3;
	for (uint8_t k = 0; k < n; k++) {
		if (p25_block_get(u->air, k, blk) < 0)
			continue;
		if ((uint8_t)(sd_qw - sd_qr) >= SD_Q) {
			stats.sd_overflow++;
			return;
		}
		memcpy(sd_q[sd_qw % SD_Q], blk, P25_SD_BLOCK);
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		sd_qw++;
	}
}

// The state machine's events as the data service's: the banners DMR's radio check and call alert have
static void sd_event(uint8_t kind, uint32_t id, void *ctx)
{
	static const uint8_t map[] = {
		[P25_SD_EV_ALERTED] = DMR_DATA_EV_CALL_ALERT,
		[P25_SD_EV_CHECK_OK] = DMR_DATA_EV_RADIO_CHECK_OK,
		[P25_SD_EV_CHECK_FAILED] = DMR_DATA_EV_RADIO_CHECK_FAILED,
		[P25_SD_EV_ALERT_OK] = DMR_DATA_EV_CALL_ALERT_ACKED,
		[P25_SD_EV_ALERT_FAILED] = DMR_DATA_EV_CALL_ALERT_FAILED,
	};
	(void)ctx;
	if (kind < sizeof map && map[kind] != 0)
		dmr_data_post_elsewhere(map[kind], id, hal_millis());
}

bool radio_p25_sd_request(bool alert, uint32_t dst)
{
	if (!sd_on || sd_box.want != sd_box.done || dst == 0)
		return false;
	sd_box.what = alert ? P25_SD_ALERT : P25_SD_CHECK;
	sd_box.dst = dst & 0xFFFFFFu;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	sd_box.want++;
	return true;
}

// The radio task: blocks received, a request asked for, the timers. True: a block waits for the channel
static bool sd_tick(uint32_t now_ms, bool channel_free)
{
	if (sd_qr != sd_qw) {
		// The answers follow the radio's settings, as DMR's do (Settings > Connections)
		static dmrDataSettings_t ds;	// static: off the radio task's stack
		dmr_data_get_settings(&ds);
		sd.answer_check = ds.radioCheckReply;
		sd.answer_alert = ds.callAlertAck;
	}
	while (sd_qr != sd_qw) {
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		p25_sd_rx(&sd, sd_q[sd_qr % SD_Q], now_ms);
		sd_qr++;
	}
	if (sd_box.want != sd_box.done) {
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		if (!p25_sd_request(&sd, sd_box.what, sd_box.dst, now_ms))
			sd_event(sd_box.what == P25_SD_ALERT ? P25_SD_EV_ALERT_FAILED : P25_SD_EV_CHECK_FAILED,
				 sd_box.dst, NULL);
		sd_box.done = sd_box.want;
	}
	return p25_sd_tick(&sd, channel_free, now_ms);
}
#endif

bool radio_p25_data_tick(uint32_t now_ms, bool channel_free)
{
	if (!data_on)
		return false;
	p25_data_tick(&mem->data, now_ms);
#if CONFIG_P25_TEXT
	text_tick();
#endif
	if (data_kind != P25_DATA_TX_NONE || p25_engine_tx_state(&mem->eng) != AIR_TX_IDLE)
		return false;
#if CONFIG_P25_LOCATION
	loc_tick(now_ms);
#endif
	// (a packet coming in holds the channel too)
	if (mem->eng.rx.rx.in_pdu)
		channel_free = false;
#if CONFIG_P25_SIGNALING
	if (sd_on && sd_tick(now_ms, channel_free))
		return true;
#endif
	return p25_data_next(&mem->data, channel_free) != P25_DATA_TX_NONE;
}

bool radio_p25_data_start(void)
{
	p25_data_tx_kind_t k;
	bool ok = false;

	if (!data_on || p25_engine_tx_state(&mem->eng) != AIR_TX_IDLE)
		return false;
	k = p25_data_next(&mem->data, true);
#if CONFIG_P25_SIGNALING
	// A block of ours (an answer owed first) after a packet's response, whose sender waits for it, before new data
	const uint8_t *blk = (sd_on && k != P25_DATA_TX_RSP) ? p25_sd_next(&sd, hal_millis()) : NULL;
	if (blk != NULL) {
		if (!p25_engine_tx_burst(&mem->eng, blk)) {
			p25_sd_sent(&sd, false, hal_millis());
			return false;
		}
		data_kind = DATA_TX_SD;
		data_went = false;
		stats.sd_bursts++;
		return true;
	}
#endif
	if (k == P25_DATA_TX_RSP)
		ok = p25_engine_tx_rsp(&mem->eng, &mem->data.rsp, mem->data.rsp_flags);
	else if (k == P25_DATA_TX_SIDE || k == P25_DATA_TX_LOC)
		ok = p25_engine_tx_pdu(&mem->eng, &mem->data.side);
	else if (k == P25_DATA_TX_DATA)
		ok = p25_engine_tx_pdu(&mem->eng, &mem->data.tx.pkt);
	if (!ok) {
		if (k != P25_DATA_TX_NONE)
			p25_data_sent(&mem->data, k, false);
		return false;
	}
	data_kind = (uint8_t)k;
	data_went = false;
	stats.data_bursts++;
	return true;
}

void radio_p25_data_drop(void)
{
#if CONFIG_P25_SIGNALING
	// The transmitter can't key: what of ours waited fails now, as it would on every retry
	if (sd_on && p25_sd_next(&sd, hal_millis()) != NULL)
		p25_sd_sent(&sd, false, hal_millis());
#endif
	if (data_on) {
		p25_data_refused(&mem->data);
		stats.data_refused++;
	}
}

// The transmission primed for data is over (AIR_TX_DONE and the transmitter off), or never went
static void data_tx_over(void)
{
#if CONFIG_P25_SIGNALING
	if (data_kind == DATA_TX_SD) {
		if (sd_on)
			p25_sd_sent(&sd, data_went, hal_millis());
	} else
#endif
	if (data_on && data_kind != P25_DATA_TX_NONE)
		p25_data_sent(&mem->data, (p25_data_tx_kind_t)data_kind, data_went);
	data_kind = P25_DATA_TX_NONE;
	data_went = false;
}

#if CONFIG_DMR_IP_GATEWAY
static bool data_resolves(void)
{
	return data_on;
}
#endif

bool radio_p25_data_cap(uint8_t i, p25_data_cap_t *out, uint32_t *count)
{
	// i 0 the newest
	if (i >= P25_DATA_CAP_N || i >= data_caps.count)
		return false;
	*out = data_caps.pkt[(data_caps.next + P25_DATA_CAP_N - 1u - i) % P25_DATA_CAP_N];
	*count = data_caps.count;
	return true;
}

bool radio_p25_data_view(p25_data_stats_t *out)
{
	*out = data_stats;
	return data_on;
}
#endif

void radio_p25_init(const hal_audio_t *audio)
{
	set = defaults;
	mem = NULL;
	nogo_n = 0;
	nogo_full = false;
#if CONFIG_P25_DATA
	data_on = false;
#if CONFIG_DMR_AIR_QUEUE
	airqSetBearer(&bearer);
#endif
#if CONFIG_DMR_IP_GATEWAY
	ipGatewaySetAirResolves(data_resolves);
#endif
#endif
#if CONFIG_P25_HEARD
	p25_heard_clear(&heard_live);
	heard_copy = heard_live;
	heard_chan = 0;
	conv_last.in = false;
#endif
#if CONFIG_IMBE
	p25VoiceInit(audio);
#else
	(void)audio;
#endif
}

void radio_p25_settings(radio_p25_settings_t *out)
{
	*out = set;
}

void radio_p25_set_settings(const radio_p25_settings_t *s)
{
	set = *s;
	set.rx_nac &= 0xFFFu;
	set.tx_nac &= 0xFFFu;
	// $F7E and $F7F are receivers' values: never sent (TIA-102.BAAD-B 2.5), $F7F never a radio's (as the codeplug)
	if (set.rx_nac == P25_NAC_REPEAT_ANY)
		set.rx_nac = P25_NAC_DEFAULT;
	if (set.tx_nac == P25_NAC_ANY || set.tx_nac == P25_NAC_REPEAT_ANY)
		set.tx_nac = set.rx_nac == P25_NAC_ANY ? P25_NAC_DEFAULT : set.rx_nac;
	set.unit_id &= 0xFFFFFFu;
	set.tx_dst &= set.unit_call ? 0xFFFFFFu : 0xFFFFu;
	if (set.talkaround > RADIO_P25_TA_OFF)
		set.talkaround = RADIO_P25_TA_AUTO;
}

// What PTT calls: talk group or unit dst
static void talk_lc(p25_lc_t *lc, bool unit, uint32_t dst)
{
	lc->lcf = unit ? P25_LCF_UNIT : P25_LCF_GROUP;
	if (unit)
		lc->dst = dst & 0xFFFFFFu;
	else
		lc->tgid = (uint16_t)dst;
}

static void params(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg);

void radio_p25_params(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg)
{
	params(ch, number, own_id, cfg);
	if (monitor) {
		// Monitor squelch (TIA-102.BAAD-B 6.1.1.3): any NAC, any talk group or unit; encrypted calls still not played
		cfg->rx_nac = P25_NAC_ANY;
		cfg->rx_tgid = 0;
	}
}

void radio_p25_monitor(bool on)
{
	monitor = on;
}

static void params(const channel_t *ch, uint16_t number, uint32_t own_id, p25_engine_cfg_t *cfg)
{
	p25_conv_cfg_t cc;

	memset(cfg, 0, sizeof(*cfg));
	cfg->silence = SILENCE;
	if (number != 0 && p25_conv_load(number, ch, &cc)) {
		// A stored P25 channel (docs/spec/p25-codeplug.md 2). Selective: its talk group, everyone and unit calls to
		// us; a channel that calls a unit or everyone keeps only the last two
		cfg->rx_nac = cc.conv.rx_nac;
		cfg->tx_nac = cc.conv.tx_nac;
		if (cc.conv.squelch == P25_SQUELCH_SELECTIVE)
			cfg->rx_tgid = cc.target_unit ? (uint16_t)P25_TGID_EVERYONE : (uint16_t)cc.target;
		cfg->unit_id = (set.unit_id != 0 ? set.unit_id : cc.unit_id) & 0xFFFFFFu;
		talk_lc(&cfg->tx_lc, cc.target_unit, cc.target);
		cfg->talkaround = cc.talkaround;
		return;
	}
	cfg->rx_nac = set.rx_nac;
	cfg->tx_nac = set.tx_nac;
	cfg->rx_tgid = set.rx_tgid;
	cfg->unit_id = (set.unit_id != 0 ? set.unit_id : p25_radio_unit_id(own_id)) & 0xFFFFFFu;
	talk_lc(&cfg->tx_lc, set.unit_call, set.tx_dst);
	cfg->talkaround = set.talkaround == RADIO_P25_TA_ON ||
			  (set.talkaround == RADIO_P25_TA_AUTO && (ch->tx_hz == ch->rx_hz || ch->tx_hz == 0));
}

// The engine's configuration as settings: what the screen, the view and the debug link show
static void cfg_settings(const p25_engine_cfg_t *c, radio_p25_settings_t *out)
{
	out->rx_nac = c->rx_nac;
	out->tx_nac = c->tx_nac;
	out->rx_tgid = c->rx_tgid;
	out->talkaround = c->talkaround ? RADIO_P25_TA_ON : RADIO_P25_TA_OFF;
	out->unit_call = c->tx_lc.lcf == P25_LCF_UNIT;
	out->tx_dst = out->unit_call ? c->tx_lc.dst : c->tx_lc.tgid;
	out->unit_id = c->unit_id;
}

bool radio_p25_in_force(radio_p25_settings_t *out)
{
	p25_mem_t *m = mem;

	if (m == NULL)
		return false;
	cfg_settings(&m->eng.cfg, out);
	return true;
}

bool radio_p25_fits(void)
{
	return board.air != NULL && (p25_engine_fit(board.air) & AIR_FIT_RX) != 0;
}

bool radio_p25_take(channel_t *ch)
{
	bool kind = ch->kind == CODEPLUG_KIND_P25;
#if CONFIG_P25_TRUNK
	kind = kind || ch->kind == CODEPLUG_KIND_P25_TRUNK;
#endif
	if (!kind || !radio_p25_fits() || radio_listen_band(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_P25;
	ch->bw = RADIO_BW_12K5;
	return true;
}

static p25_mem_t *mem_get(void)
{
#ifdef HAL_VOCODER_LEND_BYTES
	size_t len = 0;
	void *m = board.vocoder != NULL && board.vocoder->lend != NULL ? board.vocoder->lend(&len) : NULL;
	if (m == NULL || len < sizeof(p25_mem_t) || ((uintptr_t)m & 7u) != 0) {
		return NULL;
	}
	stats.mem_lent++;
	return m;
#else
	return &own_mem;
#endif
}

#if CONFIG_P25_TRUNK
// One task at a time inside the follower, without a lock: each says it is in, then looks for the other. The task that
// finds the other in leaves again: the provider's drops that unit (the follower takes the next), the radio task's tick
// waits for its next. On one core, whichever runs second sees the other's flag
static bool enter(volatile uint8_t *mine, const volatile uint8_t *other)
{
	*mine = 1;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	if (*other) {
		*mine = 0;
		return false;
	}
	return true;
}

static void leave(volatile uint8_t *mine)
{
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	*mine = 0;
}

// Engine hooks (provider's task): every unit and every call's fields to the follower
static void trunk_unit(const p25_rx_unit_t *u, void *ctx)
{
	p25_mem_t *m = mem;

	(void)ctx;
	if (m == NULL || !enter(&m->trunk.in_prov, &m->trunk.in_radio)) {
		stats.trunk_skips++;
		return;
	}
	p25_follow_unit(&m->trunk.f, u, hal_millis());
	leave(&m->trunk.in_prov);
}

static void trunk_call(const p25_call_t *c, void *ctx)
{
	p25_mem_t *m = mem;

	(void)ctx;
	if (m == NULL || !enter(&m->trunk.in_prov, &m->trunk.in_radio)) {
		stats.trunk_skips++;
		return;
	}
	p25_follow_call(&m->trunk.f, c, hal_millis());
	leave(&m->trunk.in_prov);
}

// The follower's tune hook (inside it, from either task): the request for the radio task, the frequency first
static void trunk_tune(uint32_t hz, uint8_t what, uint32_t id, void *ctx)
{
	p25_trunk_t *t = ctx;

	t->hz = hz;
	t->what = what;
	t->id = id;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	t->want++;
}

// The follower's send hook (inside it, from either task): the burst for the radio task, the block first. A burst not
// yet sent is replaced (the follower sends one block at a time)
static bool trunk_send(uint32_t hz, const uint8_t blk[P25_TSBK_BYTES], void *ctx)
{
	p25_trunk_t *t = ctx;

	memcpy(t->burst, blk, P25_TSBK_BYTES);
	t->burst_hz = hz;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	t->burst_want++;
	return true;
}

#if CONFIG_P25_HEARD
// The follower's heard hook (inside it, from either task)
static void trunk_heard(uint16_t tg, uint32_t src, uint8_t flags, void *ctx)
{
	(void)ctx;
	p25_heard_note(&heard_live, tg, src, flags, hal_millis());
}
#define TRUNK_HEARD	trunk_heard
#else
#define TRUNK_HEARD	NULL
#endif

// No fallback yet (p25-trunking.md 7)
static const p25_follow_hooks_t follow_hooks = { trunk_tune, NULL, CONFIG_P25_TRUNK_TX ? trunk_send : NULL,
						  TRUNK_HEARD };

// The follower's configuration from the codeplug's (p25-trunking.md 6), and the engine's: the system's NAC, our unit
// ID, trunking signaling on, what PTT calls. tx: the channel allows transmitting (its tag); the system's listen only
// and a missing unit ID or talk group keep the transmit side off. bad_crc: the channel's Accept invalid CRC
static void trunk_params(p25_trunk_t *t, const p25_trunk_cfg_t *l, bool tx, bool bad_crc, p25_engine_cfg_t *cfg)
{
	p25_follow_cfg_t *c = &t->cfg;

	memset(c, 0, sizeof(*c));
	c->wacn = l->sys.wacn;		// the codeplug's "any" values are the follower's
	c->sysid = l->sys.sysid;
	c->nac = l->sys.cc_nac;
	if (l->sys.options & P25_TSYS_SKIP_ENC)
		c->flags |= P25_FOLLOW_SKIP_ENC;
	if (l->sys.options & P25_TSYS_PLAN_ONLY)
		c->flags |= P25_FOLLOW_PLAN_ONLY;
	if (l->follow_all)
		c->flags |= P25_FOLLOW_ALL_GROUPS;
	if (bad_crc)
		c->flags |= P25_FOLLOW_BAD_CRC;
	c->unit_id = (set.unit_id != 0 ? set.unit_id : l->unit_id) & 0xFFFFFFu;
	c->talk_group = l->talk_group;
	memcpy(t->groups, l->groups, sizeof(t->groups));
	c->ngroups = l->ngroups;
	c->groups = t->groups;
	if (CONFIG_P25_TRUNK_TX && tx && !l->listen_only && c->unit_id != 0 && c->talk_group != 0)
		c->flags |= P25_FOLLOW_TX;	// without CONFIG_P25_TRUNK_TX every trunked channel is listen only
	if (l->sys.options & P25_TSYS_NO_REG)
		c->flags |= P25_FOLLOW_NO_REG;
	c->ncc = l->ctl_count;
	for (uint8_t i = 0; i < l->ctl_count; i++)
		t->cc[i] = (p25_follow_cc_t){ .hz = l->ctl[i].rx_hz, .tx_hz = l->ctl[i].tx_hz, .chan = l->ctl[i].chan,
					      .site = l->ctl_site[i] };
	c->cc = t->cc;
	c->iden_set = l->iden_set;
	for (uint8_t i = 0; i < P25_FOLLOW_IDENS; i++)
		t->iden[i] = (p25_follow_iden_t){ .base_hz = l->iden[i].base_hz, .spacing_hz = l->iden[i].spacing_hz,
						  .tx_off_hz = l->iden[i].tx_offset_hz, .slots = l->iden[i].slots,
						  .tdma = l->iden[i].type == P25_IDEN_TDMA };
	c->iden = t->iden;
	c->hold_ms = (uint32_t)l->sys.hold_s * 1000u;	// 0: no hold
	t->nogo_kept = false;
	if (nogo_full)
		c->flags |= P25_FOLLOW_BLOCKED;
	for (uint8_t i = 0; i < c->ncc; i++)
		if (nogo_has(t->cc[i].hz))
			c->flags |= P25_FOLLOW_BLOCKED;

	memset(cfg, 0, sizeof(*cfg));
	cfg->silence = SILENCE;
	cfg->rx_nac = cfg->tx_nac = l->sys.cc_nac;
	cfg->unit_id = c->unit_id;
	talk_lc(&cfg->tx_lc, false, l->talk_group);
	cfg->trunk = true;
}

// Radio task: a retune the follower asked is carried out (the receiver, the engine's squelch for a group call, the
// engine told), then the follower is told and ticked. From begin and every tick
static void trunk_service(p25_mem_t *m)
{
	static const subtone_t no_tone = { TONE_NONE, 0 };
	p25_trunk_t *t = &m->trunk;
	uint32_t now = hal_millis();

	if (t->done != t->want) {
		uint8_t want = t->want;

		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		uint32_t hz = t->hz;
		p25_engine_cfg_t c = m->eng.cfg;

		c.rx_tgid = t->what == P25_FOLLOW_TUNE_GROUP || t->what == P25_FOLLOW_TUNE_TALK ? (uint16_t)t->id : 0u;
		t->done = want;
		// A frequency the radio can't receive stays untuned: the follower hears nothing there and moves on
		if (hz != 0 && board_in_band(hz, false) && !radio_listen_band(hz)) {
			board.radio->rx(hz, RADIO_BW_12K5, &no_tone);
		} else {
			stats.trunk_untuned++;
		}
		stats.trunk_retunes++;
		p25_engine_set(&m->eng, &c);
		p25_engine_retuned(&m->eng);
		t->owed = true;
	}
	if (!enter(&t->in_radio, &t->in_prov))
		return;
	if (t->owed) {
		t->owed = false;
		p25_follow_retuned(&t->f, now);
	}
	if (t->talk_end) {
		t->talk_end = false;
		p25_follow_talk_end(&t->f, now);
	}
	if (t->ptt_done != t->ptt_seq) {
		t->ptt_done = t->ptt_seq;
		p25_follow_ptt(&t->f, t->ptt, now);
	}
	p25_follow_tick(&t->f, now);
#if CONFIG_P25_HEARD
	if (heard_copy.seq != heard_live.seq)
		heard_copy = heard_live;	// the provider's task is out of the follower, and so out of the table
#endif
	leave(&t->in_radio);
	// The copy other tasks read (radio_p25_trunk_view); the provider's task may be writing the follower's view, which
	// p25_follow_view waits out
	tview.seq++;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	p25_follow_view(&t->f, &tview.v);
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	tview.seq++;
	if (tview.v.reg == P25_REG_BLOCKED && !t->nogo_kept)
		nogo_keep(t);
}

void radio_p25_trunk_view(radio_p25_trunk_view_t *out)
{
	uint8_t seq;

	do {
		seq = tview.seq;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		out->v = tview.v;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
	} while ((seq & 1u) || seq != tview.seq);
	out->seq = seq;
	out->on = trunk;
	out->retunes = stats.trunk_retunes;
	out->untuned = stats.trunk_untuned;
	out->skips = stats.trunk_skips;
	out->tx = trunk && ttx;
	out->bursts = stats.trunk_bursts;
	out->burst_refused = stats.trunk_burst_refused;
}

// Constant false without CONFIG_P25_TRUNK_TX: radio_sm.c refuses PTT on a trunked channel before any of the paths
// below, and the linker drops them
bool radio_p25_trunk_tx(void)
{
	return CONFIG_P25_TRUNK_TX && radio_p25_trunked() && ttx;
}

uint8_t radio_p25_trunk_ptt(bool down)
{
	// By P25_TALK_*
	static const uint8_t WHY[] = { RADIO_TRUNK_WHY_NONE, RADIO_TRUNK_WHY_OFF, RADIO_TRUNK_WHY_NO_CC, RADIO_TRUNK_WHY_NOT_REG,
				       RADIO_TRUNK_WHY_BLOCKED };
	p25_trunk_t *t;
	uint8_t why = RADIO_TRUNK_WHY_OFF;

	if (!CONFIG_P25_TRUNK_TX || !radio_p25_trunked())
		return why;
	t = &mem->trunk;
	if (down) {
		why = WHY[p25_follow_can_talk(&tview.v, t->cfg.flags)];
		twhy = why;
		if (why != RADIO_TRUNK_WHY_NONE)
			return why;
	}
	// The follower takes it at the radio task's next turn inside it (trunk_service)
	t->ptt = down;
	t->ptt_seq++;
	return RADIO_TRUNK_WHY_NONE;
}

uint8_t radio_p25_trunk_talk(uint32_t *hz)
{
	p25_trunk_t *t;

	if (!CONFIG_P25_TRUNK_TX || !radio_p25_trunked())
		return RADIO_P25T_FAIL;
	t = &mem->trunk;
	if (t->ptt_done != t->ptt_seq)
		return RADIO_P25T_WAIT;		// PTT not yet with the follower
	switch (tview.v.req) {
	case P25_REQ_WAIT:
	case P25_REQ_QUEUED:
		return RADIO_P25T_WAIT;
	case P25_REQ_TALK:
		if (t->done != t->want || t->owed)
			return RADIO_P25T_WAIT;	// the receiver not yet on the voice channel
		*hz = tview.v.talk_hz;
		return RADIO_P25T_GO;
	case P25_REQ_DENIED:
		twhy = RADIO_TRUNK_WHY_DENIED;
		break;
	case P25_REQ_NO_CHAN:
		twhy = RADIO_TRUNK_WHY_NO_CHAN;
		break;
	case P25_REQ_TIMEOUT:
		twhy = RADIO_TRUNK_WHY_NO_ANSWER;
		break;
	default:
		// Not taken (the follower lost the control channel or the registration meanwhile, or blocked the system)
		twhy = tview.v.reg == P25_REG_BLOCKED ? RADIO_TRUNK_WHY_BLOCKED :
		       tview.v.state == P25_FOLLOW_HUNT ? RADIO_TRUNK_WHY_NO_CC : RADIO_TRUNK_WHY_NOT_REG;
		break;
	}
	return RADIO_P25T_FAIL;
}

void radio_p25_trunk_talk_end(void)
{
	if (radio_p25_trunked())
		mem->trunk.talk_end = true;
}

uint32_t radio_p25_trunk_burst_hz(void)
{
	p25_trunk_t *t;

	if (!CONFIG_P25_TRUNK_TX || !radio_p25_trunked())
		return 0;
	t = &mem->trunk;
	return t->burst_done != t->burst_want ? t->burst_hz : 0;
}

// The NAC we send: the system's, or the one the control channel was heard on where the system's is any
static void trunk_tx_nac(p25_mem_t *m)
{
	if (m->eng.cfg.tx_nac == P25_NAC_ANY && tview.v.nac != 0 && tview.v.nac != P25_NAC_ANY) {
		p25_engine_cfg_t c = m->eng.cfg;

		c.tx_nac = tview.v.nac;
		p25_engine_set(&m->eng, &c);
	}
}

bool radio_p25_trunk_burst_start(void)
{
	p25_trunk_t *t;
	uint8_t want;

	if (!CONFIG_P25_TRUNK_TX || !radio_p25_trunked())
		return false;
	t = &mem->trunk;
	want = t->burst_want;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	trunk_tx_nac(mem);
	bool ok = p25_engine_tx_burst(&mem->eng, t->burst);
	t->burst_done = want;
	if (ok)
		stats.trunk_bursts++;
	else
		stats.trunk_burst_refused++;
	return ok;
}

void radio_p25_trunk_burst_drop(void)
{
	if (radio_p25_trunked()) {
		mem->trunk.burst_done = mem->trunk.burst_want;
		stats.trunk_burst_refused++;
	}
}
#endif

bool radio_p25_begin(const channel_t *ch, uint16_t number, uint32_t own_id)
{
	p25_engine_cfg_t cfg;
	static const p25_engine_hooks_t no_voice;
	const p25_engine_hooks_t *hooks = &no_voice;

	radio_p25_end();
	stats.begins++;
	busy_units = 0;
	busy_seen = false;
	mem = mem_get();
	if (mem == NULL || board.air == NULL || p25_engine_fit(board.air) == 0) {
		mem = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_P25_HEARD
	if (number != heard_chan) {
		// Another P25 channel: its own calls (no follower or engine runs yet: the table is the radio task's)
		p25_heard_clear(&heard_live);
		heard_copy = heard_live;
		heard_chan = number;
	}
	conv_last.in = false;
#endif
#if CONFIG_P25_TRUNK
	p25_engine_hooks_t th;

	trunk = ch->kind == CODEPLUG_KIND_P25_TRUNK;
	if (trunk) {
		// The codeplug's set-up goes where the voice path's memory will be: read and turned into the follower's
		// before that starts
		if (!p25_trunk_load(number, ch, &mem->load)) {
			trunk = false;
			mem = NULL;
			stats.begin_fails++;
			return false;
		}
		trunk_params(&mem->trunk, &mem->load, !ch->rx_only, ch->accept_bad_crc, &cfg);
		ttx = (mem->trunk.cfg.flags & P25_FOLLOW_TX) != 0;
	} else
#endif
		radio_p25_params(ch, number, own_id, &cfg);
#if CONFIG_IMBE
	p25VoiceBegin(&mem->voice);
	hooks = p25VoiceHooks();
#endif
	conv_hz = ch->rx_hz;
#if CONFIG_P25_TRUNK
	if (trunk) {
		p25_trunk_t *t = &mem->trunk;

		th = *hooks;
		th.rx_unit = trunk_unit;
		th.rx_call = trunk_call;
		hooks = &th;
		t->want = t->done = 0;
		t->burst_want = t->burst_done = 0;
		t->ptt = t->talk_end = false;
		t->ptt_seq = t->ptt_done = 0;
		twhy = RADIO_TRUNK_WHY_NONE;
		t->owed = false;
		t->in_prov = t->in_radio = 0;
		memset(&tview, 0, sizeof(tview));
		// Before the engine: its first unit may come at once. Its first tune is carried out below
		p25_follow_begin(&t->f, &t->cfg, &follow_hooks, t, hal_millis());
	}
#endif
#if CONFIG_P25_SIGNALING
	// A conventional channel takes TSDUs too: radio check and call alert (docs/spec/p25-signaling.md)
	p25_engine_hooks_t sh;
	sd_on = false;
	if (!trunk) {
		sh = *hooks;
		sh.rx_unit = sd_unit;
		hooks = &sh;
		cfg.tsdu = true;
		sd_qw = sd_qr = 0;
		sd_box.done = sd_box.want;
		p25_sd_begin(&sd, cfg.unit_id, sd_event, NULL, hal_millis());
	}
#endif
	if (!p25_engine_begin(&mem->eng, board.air, &cfg, hooks, NULL)) {
#if CONFIG_P25_TRUNK
		if (trunk)
			p25_follow_end(&mem->trunk.f);
		trunk = false;
#endif
#if CONFIG_IMBE
		p25VoiceEnd();
#endif
		mem = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_P25_TRUNK
	if (trunk)
		trunk_service(mem);
#endif
#if CONFIG_P25_DATA
	if (!radio_p25_trunked())
		data_begin(&cfg, own_id);
#endif
#if CONFIG_P25_SIGNALING
	sd_on = !trunk;
#endif
	memset(&call_base, 0, sizeof(call_base));
	memset(&air_base, 0, sizeof(air_base));
	rx_calls_base = tx_calls_base = filler_base = 0;
	return true;
}

// The engine's counters into ours; they restart with each engine, so ours add what moved since the last look
static void count(const p25_engine_view_t *ev)
{
	const p25_call_stats_t *c = &mem->eng.rx.stats;
	const air_session_stats_t *a = &mem->eng.session.stats;

	stats.rx_calls += ev->rx_calls - rx_calls_base;
	stats.tx_calls += ev->tx_calls - tx_calls_base;
	stats.tx_filler += ev->tx_filler - filler_base;
	rx_calls_base = ev->rx_calls;
	tx_calls_base = ev->tx_calls;
	filler_base = ev->tx_filler;

	stats.units += c->units - call_base.units;
	stats.voice += c->voice - call_base.voice;
	stats.voice_bad += c->voice_bad - call_base.voice_bad;
	stats.voice_bits += c->voice_bits - call_base.voice_bits;
	stats.lc_fail += c->lc_fail - call_base.lc_fail;
	stats.es_fail += c->es_fail - call_base.es_fail;
	stats.rx_chunks += a->rx_chunks - air_base.rx_chunks;
	stats.tx_underruns += a->tx_underruns - air_base.tx_underruns;
	stats.tx_syms += a->tx_syms - air_base.tx_syms;
	call_base = *c;
	air_base = *a;
}

void radio_p25_end(void)
{
	p25_engine_view_t ev;

	if (mem == NULL) {
		return;
	}
	p25_engine_end(&mem->eng);	// the provider calls nothing after its close
#if CONFIG_P25_SIGNALING
	if (sd_on) {
		sd_on = false;
		p25_sd_end(&sd);	// a check or alert going fails: its banner says so
		if (sd_box.want != sd_box.done) {
			sd_box.done = sd_box.want;
			sd_event(sd_box.what == P25_SD_ALERT ? P25_SD_EV_ALERT_FAILED : P25_SD_EV_CHECK_FAILED,
				 sd_box.dst, NULL);
		}
	}
#endif
#if CONFIG_P25_TEXT
	text_stop();
#endif
#if CONFIG_P25_DATA
	data_on = false;		// (the air queue's packet in hand ends as failed: bearer_busy is false now)
	data_kind = P25_DATA_TX_NONE;
#if CONFIG_DMR_IP_GATEWAY
	data_slot = NULL;
#endif
#endif
	p25_engine_view(&mem->eng, &ev);
	count(&ev);
	if (!radio_p25_trunked())
		conv_keep();
#if CONFIG_P25_TRUNK
	if (trunk) {
		p25_follow_end(&mem->trunk.f);
		trunk = false;
		tview.seq++;
		tview.v.state = P25_FOLLOW_OFF;
		tview.seq++;
	}
#endif
#if CONFIG_IMBE
	p25VoiceEnd();
#endif
	mem = NULL;			// the memory goes back (a lending vocoder rebuilds its state at its next call)
}

bool radio_p25_running(void)
{
	return mem != NULL;
}

bool radio_p25_busy(void)
{
	p25_engine_view_t ev;

	if (mem == NULL || mem->eng.cfg.talkaround || radio_p25_trunked() || !busy_seen ||
	    (uint32_t)(hal_millis() - busy_ms) >= P25_BUSY_HOLD_MS)
		return false;
	p25_engine_view(&mem->eng, &ev);
	return ev.rx_ss != P25_SS_IDLE;
}

void radio_p25_retuned(void)
{
	if (mem != NULL) {
		p25_engine_retuned(&mem->eng);
	}
}

void radio_p25_apply(const channel_t *ch, uint16_t number, uint32_t own_id)
{
	p25_engine_cfg_t cfg;

	if (mem == NULL || p25_engine_tx_state(&mem->eng) != AIR_TX_IDLE || radio_p25_trunked()) {
		return;		// (a trunked channel's parameters are its system's, and the follower sets the squelch)
	}
	radio_p25_params(ch, number, own_id, &cfg);
	p25_engine_set(&mem->eng, &cfg);
#if CONFIG_P25_DATA
	if (data_on) {
		p25_data_cfg_t dc;

		data_cfg(&cfg, &dc);
		p25_data_set(&mem->data, &dc);
	}
#endif
}

// What the screen shows of the parameters: the NAC heard and what PTT calls. Those in force while the engine runs (a
// stored channel's own), else the settings
static void settings_view(radio_p25_view_t *n)
{
	radio_p25_settings_t s = set;

	if (mem != NULL)
		cfg_settings(&mem->eng.cfg, &s);
	n->rx_nac = s.rx_nac;
	n->talk = s.tx_dst;
	if (s.unit_call)
		n->flags |= RADIO_P25_TALK_UNIT;
}

bool radio_p25_poll(radio_p25_view_t *v)
{
	p25_engine_view_t ev;
	radio_p25_view_t n;

	if (mem == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.tx = AIR_TX_IDLE;
		n.trunk = RADIO_P25_TRUNK_OFF;
		settings_view(&n);
		bool changed = memcmp(&n, v, sizeof(n)) != 0;
		*v = n;
		return changed;
	}
#if CONFIG_P25_TRUNK
	if (trunk)
		trunk_service(mem);
#endif
#if CONFIG_IMBE
	p25VoicePoll();
#endif
	p25_engine_view(&mem->eng, &ev);
	count(&ev);
	if (ev.rx_units != busy_units) {
		busy_units = ev.rx_units;
		busy_ms = hal_millis();
		busy_seen = true;
	}
	memset(&n, 0, sizeof(n));
	n.flags = RADIO_P25_ON;
	if (ev.rx_active) {
		n.flags |= RADIO_P25_RX;
		if (ev.rx_played)
			n.flags |= RADIO_P25_PLAYED;
	}
	if (p25_call_enc(&ev.rx))
		n.flags |= RADIO_P25_ENC;
	if (ev.rx.late)
		n.flags |= RADIO_P25_LATE;
	bool unit = ev.rx.have_lc && ev.rx.lc.lcf == P25_LCF_UNIT;
	if (unit)
		n.flags |= RADIO_P25_UNIT;
	n.tx = ev.tx;
	n.nac = ev.rx.nac;
	n.src = ev.rx.have_lc ? ev.rx.lc.src : 0;
	n.dst = unit ? ev.rx.lc.dst : ev.rx.lc.tgid;
#if CONFIG_P25_TRUNK
	if (trunk) {
		n.trunk = tview.v.state;
		if (ttx)
			n.flags |= RADIO_P25_TRUNK_TX;
		n.treg = tview.v.reg;
		n.treq = tview.v.req;
		n.twhy = twhy;
		// On the voice channel before the call's fields are in: the grant's
		if (n.trunk == RADIO_P25_TRUNK_VOICE && !ev.rx_active) {
			n.dst = tview.v.unit_call ? tview.v.dst : tview.v.tg;
			if (tview.v.unit_call)
				n.flags |= RADIO_P25_UNIT;
		}
	}
#endif
#if CONFIG_P25_HEARD
	if (!radio_p25_trunked())
		conv_heard(&ev, &n);
#endif
	settings_view(&n);
	bool changed = memcmp(&n, v, sizeof(n)) != 0;
	*v = n;
	return changed;
}

// The voice path encodes the mic from the header on, so the first voice frames are ready when the engine asks
static void voice_tx(bool on)
{
#if CONFIG_IMBE
	p25VoiceTx(on);
#else
	(void)on;
#endif
}

bool radio_p25_trunked(void)
{
#if CONFIG_P25_TRUNK
	return mem != NULL && trunk;
#else
	return false;
#endif
}

bool radio_p25_tx_prepare(void)
{
	if (mem == NULL) {
		return false;
	}
#if CONFIG_P25_TRUNK
	// On a trunked channel only on the voice channel granted to us
	if (trunk) {
		if (tview.v.req != P25_REQ_TALK || tview.v.reg == P25_REG_BLOCKED) {
			return false;
		}
		trunk_tx_nac(mem);
	}
#endif
	if (!p25_engine_tx_prepare(&mem->eng)) {
		return false;
	}
	voice_tx(true);
	return true;
}

bool radio_p25_tx_go(void)
{
	bool ok = mem != NULL && p25_engine_tx_go(&mem->eng);

#if CONFIG_P25_DATA
	if (ok && data_kind != P25_DATA_TX_NONE)
		data_went = true;
#endif
	return ok;
}

void radio_p25_tx_stop(void)
{
#if CONFIG_P25_LOCATION
	if (data_on)
		p25_loc_sched_tx_end(&loc_sched);	// a report follows (loc_tick, once the transmitter is idle)
#endif
	if (mem != NULL) {
		voice_tx(false);	// the engine fills the LDU on air with silence
		p25_engine_tx_stop(&mem->eng);
	}
}

void radio_p25_tx_abort(void)
{
	if (mem != NULL) {
		voice_tx(false);
		p25_engine_tx_abort(&mem->eng);
	}
}

uint8_t radio_p25_tx_state(void)
{
	return mem != NULL ? (uint8_t)p25_engine_tx_state(&mem->eng) : (uint8_t)AIR_TX_IDLE;
}

void radio_p25_tx_clear(void)
{
	if (mem != NULL) {
		voice_tx(false);
		p25_engine_tx_clear(&mem->eng);
	}
#if CONFIG_P25_DATA
	data_tx_over();
#endif
}

const radio_air_ops_t radio_p25_air = {
	radio_p25_running, p25_no_tx, radio_p25_tx_prepare, radio_p25_tx_go, radio_p25_tx_stop, radio_p25_tx_abort,
	radio_p25_tx_state, radio_p25_tx_clear,
};

#ifndef HAL_VOCODER_LEND_BYTES
void *radio_p25_idle_mem(size_t *len)
{
	*len = sizeof(own_mem);
	return mem == NULL ? &own_mem : NULL;
}
#endif

void radio_p25_stats(radio_p25_stats_t *out)
{
	*out = stats;
}

void radio_p25_reset_stats(void)
{
	memset(&stats, 0, sizeof(stats));
#if CONFIG_P25_DATA
	// (the radio task writes them; a reset that crosses a tick may keep a count or two: diagnostics only)
	memset(&data_stats, 0, sizeof(data_stats));
#endif
}

#endif	// CONFIG_P25
