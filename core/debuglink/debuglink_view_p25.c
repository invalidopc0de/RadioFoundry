// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The p25 section: P25 conventional on the channel (docs/spec/p25.md 7, core/radio/radio_p25.h): the call heard, the
// settings in force, the engine's and the voice path's counters. "p25.built=0" without CONFIG_P25
#include "config.h"
#include <string.h>
#include "debuglink/debuglink.h"
#if CONFIG_P25
#include "board.h"
#include "radio/radio_p25.h"
#if CONFIG_IMBE
#include "p25/p25Voice.h"
#include "dsp/miclimit.h"
#endif
#endif

void debuglink_view_p25(const radio_view_t *v, dl_text_t *t)
{
#if CONFIG_P25
	const radio_p25_view_t *p = &v->p25;
	radio_p25_settings_t s;
	radio_p25_stats_t c;

	// The call heard now, or the last one (on=0: the engine is not running on this channel)
	dl_text(t, "p25.built=1\np25.on=%u\np25.rx=%u\np25.played=%u\np25.enc=%u\np25.unit=%u\np25.late=%u\n",
		(p->flags & RADIO_P25_ON) != 0, (p->flags & RADIO_P25_RX) != 0, (p->flags & RADIO_P25_PLAYED) != 0,
		(p->flags & RADIO_P25_ENC) != 0, (p->flags & RADIO_P25_UNIT) != 0, (p->flags & RADIO_P25_LATE) != 0);
	dl_text(t, "p25.nac=%u\np25.src=%u\np25.dst=%u\np25.tx=%u\n", p->nac, (unsigned)p->src, (unsigned)p->dst,
		p->tx);
	if ((p->flags & RADIO_P25_ON) != 0 && board.air != NULL && board.air->rx_load != NULL) {
		uint32_t work, span;

		// What receive costs the MCU since the engine opened the provider: work / span is the share of the CPU.
		// Early in the section: a reply cut short loses counters, not this
		if (board.air->rx_load(&work, &span)) {
			dl_text(t, "p25.rx_work_us=%u\np25.rx_span_us=%u\n", (unsigned)work, (unsigned)span);
		}
	}
	radio_p25_settings(&s);
	dl_text(t, "p25.rx_nac=%u\np25.tx_nac=%u\np25.rx_tgid=%u\np25.talkaround=%u\np25.unit_call=%u\n", s.rx_nac,
		s.tx_nac, s.rx_tgid, s.talkaround, s.unit_call);
	dl_text(t, "p25.tx_dst=%u\np25.unit_id=%u\np25.data_fne=%u\np25.data_unconfirmed=%u\np25.data_host=%u\n",
		(unsigned)s.tx_dst, (unsigned)s.unit_id, (s.data & RADIO_P25_DATA_FNE) != 0,
		(s.data & RADIO_P25_DATA_UNCONFIRMED) != 0, (s.data & RADIO_P25_DATA_HOST) != 0);
	if (radio_p25_in_force(&s)) {
		// What the engine runs on: a stored P25 channel's own, else the settings above (talkaround 1 on, 2 off)
		dl_text(t, "p25.run.rx_nac=%u\np25.run.tx_nac=%u\np25.run.rx_tgid=%u\np25.run.talkaround=%u\n", s.rx_nac,
			s.tx_nac, s.rx_tgid, s.talkaround);
		dl_text(t, "p25.run.unit_call=%u\np25.run.tx_dst=%u\np25.run.unit_id=%u\n", s.unit_call,
			(unsigned)s.tx_dst, (unsigned)s.unit_id);
	}
	radio_p25_stats(&c);
	dl_text(t, "p25.begins=%u\np25.begin_fails=%u\np25.mem_lent=%u\np25.rx_calls=%u\np25.tx_calls=%u\n",
		(unsigned)c.begins, (unsigned)c.begin_fails, (unsigned)c.mem_lent, (unsigned)c.rx_calls,
		(unsigned)c.tx_calls);
	dl_text(t, "p25.tx_filler=%u\np25.units=%u\np25.voice=%u\np25.voice_bad=%u\np25.voice_bits=%u\n",
		(unsigned)c.tx_filler, (unsigned)c.units, (unsigned)c.voice, (unsigned)c.voice_bad,
		(unsigned)c.voice_bits);
	dl_text(t, "p25.lc_fail=%u\np25.es_fail=%u\np25.rx_chunks=%u\np25.tx_underruns=%u\np25.tx_syms=%u\n",
		(unsigned)c.lc_fail, (unsigned)c.es_fail, (unsigned)c.rx_chunks, (unsigned)c.tx_underruns,
		(unsigned)c.tx_syms);
#if CONFIG_IMBE
	p25_voice_stats_t vs;

	p25VoiceGetStats(&vs);
	dl_text(t, "p25v.built=1\np25v.in=%u\np25v.frames=%u\np25v.bad=%u\np25v.concealed=%u\np25v.calls=%u\n",
		(unsigned)vs.rx_in, (unsigned)vs.rx_frames, (unsigned)vs.rx_bad, (unsigned)vs.rx_concealed,
		(unsigned)vs.rx_calls);
	dl_text(t, "p25v.underruns=%u\np25v.underrun_at=%u\np25v.overflows=%u\np25v.bit_errors=%u\n",
		(unsigned)vs.rx_underruns, (unsigned)vs.rx_underrun_at, (unsigned)vs.rx_overflows,
		(unsigned)vs.rx_bit_errors);
	dl_text(t, "p25v.queue_max=%u\np25v.peak=%u\np25v.tx_frames=%u\n", (unsigned)vs.rx_queue_max,
		(unsigned)vs.rx_peak, (unsigned)vs.tx_frames);
	dl_text(t, "p25v.tx_encoded=%u\np25v.tx_dropped=%u\np25v.tx_silent=%u\np25v.tx_mic_peak=%u\np25v.tx_mic_muted=%u\n",
		(unsigned)vs.tx_encoded, (unsigned)vs.tx_dropped, (unsigned)vs.tx_silent, (unsigned)vs.tx_mic_peak,
		(unsigned)vs.tx_mic_muted);
	dl_text(t, "p25v.tx_mic_low_db=%d\n", miclimit_q8_db((uint16_t)vs.tx_mic_low_q8));
#else
	dl_text(t, "p25v.built=0\n");
#endif
#else
	(void)v;
	dl_text(t, "p25.built=0\n");
#endif
}

// noinline: its copy of the view would otherwise sit in the section dispatcher's frame, under every section's path
__attribute__((noinline)) void debuglink_view_p25_trunk(dl_text_t *t)
{
#if CONFIG_P25_TRUNK
	radio_p25_trunk_view_t tv;
	const p25_follow_view_t *f = &tv.v;

	// The follower as the radio task last saw it (p25-trunking.md 4): on=0 when no trunked channel runs, the rest
	// then the last one's. wacn, sysid, rfss, site all ones until heard; cc 255 none
	radio_p25_trunk_view(&tv);
	dl_text(t, "p25t.built=1\np25t.on=%u\np25t.state=%u\np25t.cc=%u\np25t.cc_hz=%u\np25t.voice_hz=%u\n", tv.on,
		f->state, f->cc, (unsigned)f->cc_hz, (unsigned)f->voice_hz);
	dl_text(t, "p25t.nac=%u\np25t.wacn=%u\np25t.sysid=%u\np25t.rfss=%u\np25t.site=%u\n", f->nac,
		(unsigned)f->wacn, f->sysid, f->rfss, f->site);
	dl_text(t, "p25t.tg=%u\np25t.src=%u\np25t.dst=%u\np25t.unit_call=%u\np25t.enc=%u\n", f->tg,
		(unsigned)f->src, (unsigned)f->dst, f->unit_call, f->enc);
	dl_text(t, "p25t.idens=%u\np25t.learned=%u\np25t.refused=%u\np25t.refused_tg=%u\np25t.fallback=%u\n",
		f->idens, f->learned, f->refused, f->refused_tg, f->fallback);
	dl_text(t, "p25t.blocks=%u\np25t.crc_fail=%u\np25t.crc_taken=%u\np25t.unverified=%u\np25t.mfr=%u\np25t.mbt=%u\n"
		"p25t.mbt_op=%u\np25t.pdu_other=%u\n", (unsigned)f->blocks, (unsigned)f->crc_fail, f->crc_taken, f->unverified,
		f->mfr, f->mbt, f->mbt_op, f->pdu_other);
	dl_text(t, "p25t.grants=%u\np25t.follows=%u\np25t.enc_skip=%u\np25t.tdma=%u\np25t.no_iden=%u\n", f->grants,
		f->follows, f->enc_skip, f->tdma, f->no_iden);
	dl_text(t, "p25t.wrong_sys=%u\np25t.hunts=%u\np25t.cc_lost=%u\np25t.voice_lost=%u\np25t.wrong_call=%u\n",
		f->wrong_sys, f->hunts, f->cc_lost, f->voice_lost, f->wrong_call);
	dl_text(t, "p25t.hang_rx=%u\n", f->hang_rx);
	dl_text(t, "p25t.retunes=%u\np25t.untuned=%u\np25t.skips=%u\n", (unsigned)tv.retunes, (unsigned)tv.untuned,
		(unsigned)tv.skips);
	// The transmit side (p25-trunking.md 5)
	dl_text(t, "p25t.tx=%u\np25t.reg=%u\np25t.req=%u\np25t.aff_tg=%u\np25t.talk_hz=%u\np25t.deny_svc=%u\np25t.deny_reason=%u\n",
		(unsigned)tv.tx, f->reg, f->req, f->aff_tg, (unsigned)f->talk_hz, f->deny_svc, f->deny_reason);
	dl_text(t, "p25t.reg_tx=%u\np25t.reg_ok=%u\np25t.aff_tx=%u\np25t.aff_ok=%u\np25t.req_tx=%u\np25t.req_grant=%u\n",
		f->reg_tx, f->reg_ok, f->aff_tx, f->aff_ok, f->req_tx, f->req_grant);
	dl_text(t, "p25t.denials=%u\np25t.queued=%u\np25t.timeouts=%u\np25t.send_fail=%u\np25t.inb_busy=%u\n",
		f->denials, f->queued, f->timeouts, f->send_fail, f->inb_busy);
	dl_text(t, "p25t.bursts=%u\np25t.burst_refused=%u\n", (unsigned)tv.bursts, (unsigned)tv.burst_refused);
#else
	dl_text(t, "p25t.built=0\n");
#endif
}

#if CONFIG_P25_HEARD
// Under the view lock: copied out as text, which takes no other lock
static void heard_rows(const radio_p25_heard_view_t *x, void *ctx)
{
	dl_text_t *t = ctx;
	char k[24];

	dl_text(t, "p25h.n=%u\n", x->n);
	for (uint8_t i = 0; i < x->n && i < RADIO_P25_HEARD_MAX; i++) {
		const radio_p25_heard_row_t *r = &x->row[i];

		dl_text(t, "p25h.%u.tg=%u\np25h.%u.src=%u\np25h.%u.flags=%u\n", i, r->tg, i, (unsigned)r->src, i, r->flags);
		if (r->tg_name < RADIO_P25_HEARD_NAMES && x->names[r->tg_name].name[0] != '\0') {
			dl_fmt(k, sizeof(k), "p25h.%u.tg_name", i);
			dl_text_kv_str(t, k, x->names[r->tg_name].name);
		}
		if (r->src_name < RADIO_P25_HEARD_NAMES && x->names[r->src_name].name[0] != '\0') {
			dl_fmt(k, sizeof(k), "p25h.%u.src_name", i);
			dl_text_kv_str(t, k, x->names[r->src_name].name);
		}
		dl_text(t, "p25h.%u.ms=%u\n", i, (unsigned)r->ms);
	}
}
#endif

__attribute__((noinline)) void debuglink_view_p25_heard(dl_text_t *t)
{
#if CONFIG_P25_HEARD
	// The calls heard on the trunked channel last run (p25-trunking.md 10), newest first: talk group, talker (0 not
	// known), P25_HEARD_* flags, the names the radio found, when (hal_millis)
	dl_text(t, "p25h.built=1\n");
	radio_with_p25_heard(heard_rows, t);
#else
	dl_text(t, "p25h.built=0\n");
#endif
}

__attribute__((noinline)) void debuglink_view_p25_loc(dl_text_t *t)
{
#if CONFIG_P25_LOCATION
	// P25 Tier 1 location (p25-location.md 7): the reports sent and received, the last one received. The settings are
	// the position section's (set.p25_*)
	radio_p25_loc_view_t v;
	p25_data_stats_t ds;
	char k[24];

	radio_p25_loc_view(&v);
	radio_p25_data_view(&ds);
	dl_text(t, "p25l.built=1\np25l.queued=%u\np25l.tx=%u\np25l.stale=%u\np25l.no_pos=%u\n", (unsigned)v.queued,
		(unsigned)ds.tx_loc, (unsigned)v.stale, (unsigned)v.no_pos);
	dl_text(t, "p25l.rx=%u\np25l.rx_pos=%u\np25l.rx_nopos=%u\n", (unsigned)ds.rx_loc, (unsigned)v.rx_pos,
		(unsigned)v.rx_nopos);
	if (v.ms != 0) {
		dl_text(t, "p25l.from=%u\np25l.to=%u\np25l.ms=%u\n", (unsigned)v.from, (unsigned)v.to, (unsigned)v.ms);
		dl_text_deg(t, "p25l.lat", v.lat);
		dl_text_deg(t, "p25l.lon", v.lon);
		dl_fmt(k, sizeof(k), "p25l.uid");
		dl_text_kv_str(t, k, v.uid);
	}
#else
	dl_text(t, "p25l.built=0\n");
#endif
}

void debuglink_p25_reset(void)
{
#if CONFIG_P25
	radio_p25_reset_stats();
#if CONFIG_IMBE
	p25VoiceResetStats();
#endif
#endif
}

// The p25_data section: P25 packet data's counters, from power on (docs/spec/p25-data.md 7). Its own section: the p25
// section fills a reply
void debuglink_view_p25_data(dl_text_t *t)
{
#if CONFIG_P25_DATA
	radio_p25_stats_t c;
	p25_data_stats_t ds;
	bool on = radio_p25_data_view(&ds);

	radio_p25_stats(&c);
	dl_text(t, "p25d.built=1\np25d.on=%u\np25d.bursts=%u\np25d.refused=%u\n", on, (unsigned)c.data_bursts,
		(unsigned)c.data_refused);
	dl_text(t, "p25d.tx_datagrams=%u\np25d.tx_ok=%u\np25d.tx_failed=%u\np25d.tx_raw=%u\n",
		(unsigned)ds.tx_datagrams, (unsigned)ds.tx_ok, (unsigned)ds.tx_failed, (unsigned)ds.tx_raw);
	dl_text(t, "p25d.rx_datagrams=%u\np25d.rx_raw=%u\np25d.rx_bad_ip=%u\np25d.rx_crc_fail=%u\np25d.rx_dups=%u\n",
		(unsigned)ds.rx_datagrams, (unsigned)ds.rx_raw, (unsigned)ds.rx_bad_ip, (unsigned)ds.rx_crc_fail,
		(unsigned)ds.rx_dups);
	dl_text(t, "p25d.rx_chain_lost=%u\np25d.rx_other_sap=%u\np25d.rx_host_refused=%u\n", (unsigned)ds.rx_chain_lost,
		(unsigned)ds.rx_other_sap, (unsigned)ds.rx_host_refused);
	dl_text(t, "p25d.arp_req_tx=%u\np25d.arp_rep_tx=%u\np25d.arp_req_rx=%u\np25d.arp_rep_rx=%u\np25d.arp_miss=%u\n",
		(unsigned)ds.arp_req_tx, (unsigned)ds.arp_rep_tx, (unsigned)ds.arp_req_rx, (unsigned)ds.arp_rep_rx,
		(unsigned)ds.arp_miss);
	dl_text(t, "p25d.arp_bad=%u\np25d.rsp_tx=%u\np25d.rsp_rx=%u\np25d.rsp_ok=%u\np25d.rsp_ignored=%u\n",
		(unsigned)ds.arp_bad, (unsigned)ds.rsp_tx, (unsigned)ds.rsp_rx, (unsigned)ds.rsp_ok,
		(unsigned)ds.rsp_ignored);
	dl_text(t, "p25d.units=%u\np25d.units_bad=%u\np25d.not_ours=%u\np25d.heads=%u\np25d.heads_bad=%u\n",
		(unsigned)ds.units, (unsigned)ds.units_bad, (unsigned)ds.not_ours, (unsigned)ds.heads,
		(unsigned)ds.heads_bad);
#else
	dl_text(t, "p25d.built=0\n");
#endif
}

#if CONFIG_P25_DATA
// Octets in hex
static void hex(dl_text_t *t, const uint8_t *b, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		dl_text(t, "%02x", b[i]);
	dl_text(t, "\n");
}
#endif

// The p25_data_diag section: what the last packets heard looked like, for interop (docs/spec/p25-data.md 7)
void debuglink_view_p25_data_diag(dl_text_t *t)
{
#if CONFIG_P25_DATA
	p25_data_stats_t ds;

	radio_p25_data_view(&ds);
	dl_text(t, "p25dd.built=1\np25dd.hdr_last_crc=%s\np25dd.hdr_last=", ds.last_hdr_ok ? "ok" : "bad");
	hex(t, ds.last_hdr, sizeof ds.last_hdr);
	dl_text(t, "p25dd.data_sap=%u\np25dd.data_hdr=", ds.last_data_sap);
	hex(t, ds.last_data_hdr, sizeof ds.last_data_hdr);
	dl_text(t, "p25dd.rsp_last=class %u type %u status %u io %u x %u llid %u src %u\n", ds.last_rsp_kind >> 3,
		ds.last_rsp_kind & 7u, ds.last_rsp_status, ds.last_rsp_io, ds.last_rsp_x, (unsigned)ds.last_rsp_llid,
		(unsigned)ds.last_rsp_src);
	dl_text(t, "p25dd.other_sap=%u\np25dd.arp_raw=", ds.last_other_sap);
	hex(t, ds.arp_raw, ds.arp_raw_len);
	// The last data fragments received, newest first: "from F to T sap S first/last len L" and their first octets
	p25_data_cap_t c;
	uint32_t n = 0;
	for (uint8_t i = 0; radio_p25_data_cap(i, &c, &n); i++) {
		dl_text(t, "p25dd.pkt%u=from %u to %u sap %u %s%s len %u ", i, (unsigned)c.from, (unsigned)c.to, c.sap,
			c.first ? "F" : "-", c.last ? "L" : "-", c.len);
		hex(t, c.b, c.len < P25_DATA_CAP_BYTES ? c.len : P25_DATA_CAP_BYTES);
	}
	dl_text(t, "p25dd.pkts=%u\n", (unsigned)n);
#else
	dl_text(t, "p25dd.built=0\n");
#endif
}
