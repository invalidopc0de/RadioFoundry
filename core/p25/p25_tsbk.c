// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 trunking signaling blocks and their messages (p25_tsbk.h, docs/spec/p25-trunking.md).
#include "../config.h"
#if CONFIG_P25_TRUNK	// the whole file
#include "p25_tsbk.h"

#include <string.h>

#include "../air/air_syms.h"

// ── Message fields: bit a of the arguments (octets 2-9), n bits, first bit first ──
static uint32_t arg(const uint8_t *blk, unsigned a, unsigned n)
{
	uint32_t v = 0;

	for (unsigned i = 0; i < n; i++)
		v = (v << 1) | air_bit_get(blk, (uint16_t)(16 + a + i));
	return v;
}

static void arg_put(uint8_t *blk, unsigned a, unsigned n, uint32_t v)
{
	for (unsigned i = 0; i < n; i++)
		air_bit_put(blk, (uint16_t)(16 + a + i), (uint8_t)((v >> (n - 1 - i)) & 1));
}

// The TDMA form's channel types: channels per carrier, and whether the type is the FDMA full-rate one (type 1) that
// the conventional voice path plays (TIA-102.AABC-E 2.3.40: 0 and 2 are half rate FDMA, 3-5 TDMA, 6-15 reserved).
// Every other type is not playable here
static uint8_t tdma_slots(uint8_t type)
{
	static const uint8_t SLOTS[16] = { 1, 1, 1, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };

	return SLOTS[type & 15];
}

// Sign bit set: the subscriber transmits above its receive frequency. Sign set with magnitude 0 is the reserved "no
// offset" value; sign clear with magnitude 0 is a real offset of 0 (TIA-102.AABC-E 2.3.35, 2.3.36, 2.3.41)
static void offset(p25_iden_air_t *i, uint32_t sign, uint32_t mag)
{
	i->no_off = sign && !mag;
	i->tx_off = (int16_t)(sign ? (int32_t)mag : -(int32_t)mag);
}

bool p25_tsbk_parse(const uint8_t blk[P25_TSBK_BYTES], p25_tsbk_t *m)
{
	memset(m, 0, sizeof *m);
	m->last = (blk[0] & P25_TSBK_LB) != 0;
	m->prot = (blk[0] & P25_TSBK_P) != 0;
	m->opcode = blk[0] & 0x3F;
	m->mfid = blk[1];
	// 0x00 and 0x01 are the standard's (TIA-102.AABB-B 5.1, BAAC-D 2.3)
	if (m->mfid > 1) {
		m->kind = P25_TSBK_MFR;
		return false;
	}
	// A protected block's arguments are encrypted
	if (m->prot)
		return false;
	switch (m->opcode) {
	case P25_OP_GRP_V_GRANT:
		m->kind = P25_TSBK_GRANT;
		m->u.grant.ch_r = P25_CH_NONE;
		m->u.grant.has_svc = true;
		m->u.grant.svc = (uint8_t)arg(blk, 0, 8);
		m->u.grant.ch = (uint16_t)arg(blk, 8, 16);
		m->u.grant.tg = (uint16_t)arg(blk, 24, 16);
		m->u.grant.src = arg(blk, 40, 24);
		return true;
	case P25_OP_GRP_V_UPDT:
		m->kind = P25_TSBK_GRANT;
		m->u.grant.ch_r = P25_CH_NONE;
		m->u.grant.ch = (uint16_t)arg(blk, 0, 16);
		m->u.grant.tg = (uint16_t)arg(blk, 16, 16);
		m->u.grant.ch2 = (uint16_t)arg(blk, 32, 16);
		m->u.grant.tg2 = (uint16_t)arg(blk, 48, 16);
		return true;
	case P25_OP_GRP_V_UPDT_EXP:
		m->kind = P25_TSBK_GRANT;
		m->u.grant.has_svc = true;
		m->u.grant.svc = (uint8_t)arg(blk, 0, 8);
		m->u.grant.ch = (uint16_t)arg(blk, 16, 16);	// channel (T): the site transmits there
		m->u.grant.ch_r = (uint16_t)arg(blk, 32, 16);	// channel (R): it receives there
		m->u.grant.tg = (uint16_t)arg(blk, 48, 16);
		return true;
	case P25_OP_UU_V_GRANT:
	case P25_OP_UU_V_UPDT:
		m->kind = P25_TSBK_GRANT;
		m->u.grant.unit = true;
		m->u.grant.ch_r = P25_CH_NONE;
		m->u.grant.ch = (uint16_t)arg(blk, 0, 16);
		m->u.grant.dst = arg(blk, 16, 24);
		m->u.grant.src = arg(blk, 40, 24);
		return true;
	case P25_OP_IDEN_UP_TDMA:
	case P25_OP_IDEN_UP_VU:
	case P25_OP_IDEN_UP: {
		p25_iden_air_t *i = &m->u.iden;

		m->kind = P25_TSBK_IDEN;
		i->form = m->opcode;
		i->id = (uint8_t)arg(blk, 0, 4);
		i->spacing = (uint16_t)arg(blk, 22, 10);
		i->base = arg(blk, 32, 32);
		i->slots = 1;
		if (m->opcode == P25_OP_IDEN_UP) {
			i->bw_khz8 = (uint16_t)arg(blk, 4, 9);
			offset(i, arg(blk, 13, 1), arg(blk, 14, 8));
		} else {
			uint8_t f = (uint8_t)arg(blk, 4, 4);

			offset(i, arg(blk, 8, 1), arg(blk, 9, 13));
			if (m->opcode == P25_OP_IDEN_UP_VU) {
				i->bw_khz8 = f == 4 ? 50 : f == 5 ? 100 : 0;
			} else {
				i->type = f;
				i->slots = tdma_slots(f);
				i->tdma = f != 1;
			}
		}
		return true;
	}
	case P25_OP_NET_STS_BCST:
		m->kind = P25_TSBK_NET;
		m->u.net.lra = (uint8_t)arg(blk, 0, 8);
		m->u.net.wacn = arg(blk, 8, 20);
		m->u.net.sysid = (uint16_t)arg(blk, 28, 12);
		m->u.net.ch = (uint16_t)arg(blk, 40, 16);
		m->u.net.ch_r = P25_CH_NONE;
		m->u.net.ssc = (uint8_t)arg(blk, 56, 8);
		return true;
	case P25_OP_RFSS_STS_BCST:
	case P25_OP_ADJ_STS_BCST:
		m->kind = m->opcode == P25_OP_RFSS_STS_BCST ? P25_TSBK_RFSS : P25_TSBK_ADJ;
		m->u.site.lra = (uint8_t)arg(blk, 0, 8);
		m->u.site.flags = (uint8_t)arg(blk, 8, 4);
		m->u.site.sysid = (uint16_t)arg(blk, 12, 12);
		m->u.site.rfss = (uint8_t)arg(blk, 24, 8);
		m->u.site.site = (uint8_t)arg(blk, 32, 8);
		m->u.site.ch = (uint16_t)arg(blk, 40, 16);
		m->u.site.ch_r = P25_CH_NONE;
		m->u.site.ssc = (uint8_t)arg(blk, 56, 8);
		return true;
	case P25_OP_SCCB:
		m->kind = P25_TSBK_SCCB;
		m->u.sccb.rfss = (uint8_t)arg(blk, 0, 8);
		m->u.sccb.site = (uint8_t)arg(blk, 8, 8);
		m->u.sccb.ch[0] = (uint16_t)arg(blk, 16, 16);
		m->u.sccb.ssc[0] = (uint8_t)arg(blk, 32, 8);
		m->u.sccb.ch[1] = (uint16_t)arg(blk, 40, 16);
		m->u.sccb.ssc[1] = (uint8_t)arg(blk, 56, 8);
		m->u.sccb.ch_r = P25_CH_NONE;
		return true;
	case P25_OP_SCCB_EXP:
		m->kind = P25_TSBK_SCCB;
		m->u.sccb.rfss = (uint8_t)arg(blk, 0, 8);
		m->u.sccb.site = (uint8_t)arg(blk, 8, 8);
		// Channel (T), a reserved octet, channel (R), the service class (TIA-102.AABC-E 6.2.28)
		m->u.sccb.ch[0] = (uint16_t)arg(blk, 16, 16);
		m->u.sccb.ch_r = (uint16_t)arg(blk, 40, 16);
		m->u.sccb.ssc[0] = (uint8_t)arg(blk, 56, 8);
		return true;
	case P25_OP_SYS_SRV_BCST:
		m->kind = P25_TSBK_SYS_SRV;
		m->u.svc.avail = arg(blk, 8, 24);
		m->u.svc.supp = arg(blk, 32, 24);
		m->u.svc.prio = (uint8_t)arg(blk, 56, 8);
		return true;
	case P25_OP_U_REG_RSP:
		m->kind = P25_TSBK_REG_RSP;
		m->u.reg.rv = (uint8_t)arg(blk, 2, 2);
		m->u.reg.sysid = (uint16_t)arg(blk, 4, 12);
		m->u.reg.id = arg(blk, 16, 24);
		m->u.reg.addr = arg(blk, 40, 24);
		return true;
	case P25_OP_GRP_AFF_RSP:
		m->kind = P25_TSBK_AFF_RSP;
		m->u.aff.global = arg(blk, 0, 1) != 0;
		m->u.aff.gav = (uint8_t)arg(blk, 6, 2);
		m->u.aff.ann = (uint16_t)arg(blk, 8, 16);
		m->u.aff.tg = (uint16_t)arg(blk, 24, 16);
		m->u.aff.dst = arg(blk, 40, 24);
		return true;
	case P25_OP_LOC_REG_RSP:	// TIA-102.AABC-E 6.2.23: reserved, RV; group; RFSS; site; target
		m->kind = P25_TSBK_LOC_RSP;
		m->u.loc.rv = (uint8_t)arg(blk, 6, 2);
		m->u.loc.tg = (uint16_t)arg(blk, 8, 16);
		m->u.loc.rfss = (uint8_t)arg(blk, 24, 8);
		m->u.loc.site = (uint8_t)arg(blk, 32, 8);
		m->u.loc.dst = arg(blk, 40, 24);
		return true;
	case P25_OP_U_REG_CMD:		// 6.2.20: reserved 16, target, source
	case P25_OP_GRP_AFF_Q:		// 6.2.7: the same
		m->kind = m->opcode == P25_OP_U_REG_CMD ? P25_TSBK_REG_CMD : P25_TSBK_AFF_Q;
		m->u.rsp.dst = arg(blk, 16, 24);
		m->u.rsp.info = arg(blk, 40, 24);
		return true;
	case P25_OP_U_DE_REG_ACK:	// 6.2.22: reserved 8, WACN 20, system 12, source ID
		m->kind = P25_TSBK_DE_REG_ACK;
		m->u.reg.sysid = (uint16_t)arg(blk, 28, 12);
		m->u.reg.id = arg(blk, 40, 24);
		m->u.reg.addr = arg(blk, 8, 20);	// (the WACN)
		return true;
	case P25_OP_DENY_RSP:
	case P25_OP_QUE_RSP:
	case P25_OP_ACK_RSP_FNE:
		// AIV, EX (0 in the deny and queued forms), the service answered, then: a reason and 24 bits of information
		// (deny, queued), or a reserved octet and the source address (the acknowledgement with AIV and not EX;
		// TIA-102.AABC-E 6.2.1, 6.2.5, 6.2.14); the target last
		m->kind = m->opcode == P25_OP_DENY_RSP ? P25_TSBK_DENY :
			  m->opcode == P25_OP_QUE_RSP ? P25_TSBK_QUEUED : P25_TSBK_ACK;
		m->u.rsp.aiv = arg(blk, 0, 1) != 0;
		m->u.rsp.ex = arg(blk, 1, 1) != 0;
		m->u.rsp.svc = (uint8_t)arg(blk, 2, 6);
		m->u.rsp.reason = (uint8_t)arg(blk, 8, 8);
		m->u.rsp.info = arg(blk, 16, 24);
		m->u.rsp.dst = arg(blk, 40, 24);
		return true;
	default:
		m->kind = P25_TSBK_OTHER;
		return false;
	}
}

void p25_tsbk_make(const p25_tsbk_t *m, uint8_t blk[P25_TSBK_BYTES])
{
	uint8_t op = m->opcode;

	memset(blk, 0, P25_TSBK_BYTES);
	switch (m->kind) {
	case P25_TSBK_GRANT: {
		const p25_grant_t *g = &m->u.grant;

		if (op == P25_OP_GRP_V_GRANT) {
			arg_put(blk, 0, 8, g->svc);
			arg_put(blk, 8, 16, g->ch);
			arg_put(blk, 24, 16, g->tg);
			arg_put(blk, 40, 24, g->src);
		} else if (op == P25_OP_GRP_V_UPDT) {
			arg_put(blk, 0, 16, g->ch);
			arg_put(blk, 16, 16, g->tg);
			arg_put(blk, 32, 16, g->ch2);
			arg_put(blk, 48, 16, g->tg2);
		} else if (op == P25_OP_GRP_V_UPDT_EXP) {
			arg_put(blk, 0, 8, g->svc);
			arg_put(blk, 16, 16, g->ch);
			arg_put(blk, 32, 16, g->ch_r);
			arg_put(blk, 48, 16, g->tg);
		} else {
			arg_put(blk, 0, 16, g->ch);
			arg_put(blk, 16, 24, g->dst);
			arg_put(blk, 40, 24, g->src);
		}
		break;
	}
	case P25_TSBK_IDEN: {
		const p25_iden_air_t *i = &m->u.iden;
		uint32_t mag = i->no_off ? 0u : (uint32_t)(i->tx_off < 0 ? -i->tx_off : i->tx_off);
		uint32_t sign = i->no_off || i->tx_off > 0;

		op = i->form;
		arg_put(blk, 0, 4, i->id);
		if (op == P25_OP_IDEN_UP) {
			arg_put(blk, 4, 9, i->bw_khz8);
			arg_put(blk, 13, 1, sign);
			arg_put(blk, 14, 8, mag);
		} else {
			arg_put(blk, 4, 4, op == P25_OP_IDEN_UP_VU ? (i->bw_khz8 == 50 ? 4u : 5u) : i->type);
			arg_put(blk, 8, 1, sign);
			arg_put(blk, 9, 13, mag);
		}
		arg_put(blk, 22, 10, i->spacing);
		arg_put(blk, 32, 32, i->base);
		break;
	}
	case P25_TSBK_NET:
		op = P25_OP_NET_STS_BCST;
		arg_put(blk, 0, 8, m->u.net.lra);
		arg_put(blk, 8, 20, m->u.net.wacn);
		arg_put(blk, 28, 12, m->u.net.sysid);
		arg_put(blk, 40, 16, m->u.net.ch);
		arg_put(blk, 56, 8, m->u.net.ssc);
		break;
	case P25_TSBK_RFSS:
	case P25_TSBK_ADJ:
		op = m->kind == P25_TSBK_RFSS ? P25_OP_RFSS_STS_BCST : P25_OP_ADJ_STS_BCST;
		arg_put(blk, 0, 8, m->u.site.lra);
		arg_put(blk, 8, 4, m->u.site.flags);
		arg_put(blk, 12, 12, m->u.site.sysid);
		arg_put(blk, 24, 8, m->u.site.rfss);
		arg_put(blk, 32, 8, m->u.site.site);
		arg_put(blk, 40, 16, m->u.site.ch);
		arg_put(blk, 56, 8, m->u.site.ssc);
		break;
	case P25_TSBK_SCCB:
		op = op == P25_OP_SCCB_EXP ? P25_OP_SCCB_EXP : P25_OP_SCCB;
		arg_put(blk, 0, 8, m->u.sccb.rfss);
		arg_put(blk, 8, 8, m->u.sccb.site);
		arg_put(blk, 16, 16, m->u.sccb.ch[0]);
		if (op == P25_OP_SCCB_EXP) {
			arg_put(blk, 40, 16, m->u.sccb.ch_r);
			arg_put(blk, 56, 8, m->u.sccb.ssc[0]);
			break;
		}
		arg_put(blk, 32, 8, m->u.sccb.ssc[0]);
		arg_put(blk, 40, 16, m->u.sccb.ch[1]);
		arg_put(blk, 56, 8, m->u.sccb.ssc[1]);
		break;
	case P25_TSBK_SYS_SRV:
		op = P25_OP_SYS_SRV_BCST;
		arg_put(blk, 8, 24, m->u.svc.avail);
		arg_put(blk, 32, 24, m->u.svc.supp);
		arg_put(blk, 56, 8, m->u.svc.prio);
		break;
	case P25_TSBK_REG_RSP:
		op = P25_OP_U_REG_RSP;
		arg_put(blk, 2, 2, m->u.reg.rv);
		arg_put(blk, 4, 12, m->u.reg.sysid);
		arg_put(blk, 16, 24, m->u.reg.id);
		arg_put(blk, 40, 24, m->u.reg.addr);
		break;
	case P25_TSBK_AFF_RSP:
		op = P25_OP_GRP_AFF_RSP;
		arg_put(blk, 0, 1, m->u.aff.global);
		arg_put(blk, 6, 2, m->u.aff.gav);
		arg_put(blk, 8, 16, m->u.aff.ann);
		arg_put(blk, 24, 16, m->u.aff.tg);
		arg_put(blk, 40, 24, m->u.aff.dst);
		break;
	case P25_TSBK_LOC_RSP:
		op = P25_OP_LOC_REG_RSP;
		arg_put(blk, 6, 2, m->u.loc.rv);
		arg_put(blk, 8, 16, m->u.loc.tg);
		arg_put(blk, 24, 8, m->u.loc.rfss);
		arg_put(blk, 32, 8, m->u.loc.site);
		arg_put(blk, 40, 24, m->u.loc.dst);
		break;
	case P25_TSBK_REG_CMD:
	case P25_TSBK_AFF_Q:
		op = m->kind == P25_TSBK_REG_CMD ? P25_OP_U_REG_CMD : P25_OP_GRP_AFF_Q;
		arg_put(blk, 16, 24, m->u.rsp.dst);
		arg_put(blk, 40, 24, m->u.rsp.info);
		break;
	case P25_TSBK_DE_REG_ACK:
		op = P25_OP_U_DE_REG_ACK;
		arg_put(blk, 8, 20, m->u.reg.addr);
		arg_put(blk, 28, 12, m->u.reg.sysid);
		arg_put(blk, 40, 24, m->u.reg.id);
		break;
	case P25_TSBK_DENY:
	case P25_TSBK_QUEUED:
	case P25_TSBK_ACK:
		op = m->kind == P25_TSBK_DENY ? P25_OP_DENY_RSP :
		     m->kind == P25_TSBK_QUEUED ? P25_OP_QUE_RSP : P25_OP_ACK_RSP_FNE;
		arg_put(blk, 0, 1, m->u.rsp.aiv);
		arg_put(blk, 1, 1, m->u.rsp.ex);
		arg_put(blk, 2, 6, m->u.rsp.svc);
		arg_put(blk, 8, 8, m->u.rsp.reason);
		arg_put(blk, 16, 24, m->u.rsp.info);
		arg_put(blk, 40, 24, m->u.rsp.dst);
		break;
	default:
		break;
	}
	blk[0] = (uint8_t)((m->last ? P25_TSBK_LB : 0) | (m->prot ? P25_TSBK_P : 0) | (op & 0x3F));
	blk[1] = m->mfid;
	p25_tsbk_seal(blk);
}

// ── Inbound signaling (TIA-102.AABC-E 4.1.1, 6.1; docs/spec/p25-trunking.md 2.1) ──
void p25_isp_make(const p25_isp_t *m, uint8_t blk[P25_TSBK_BYTES])
{
	memset(blk, 0, P25_TSBK_BYTES);
	blk[0] = (uint8_t)(P25_TSBK_LB | (m->opcode & 0x3F));
	blk[1] = m->mfid;
	switch (m->opcode) {
	case P25_ISP_GRP_V_REQ:
		arg_put(blk, 0, 8, m->svc);
		arg_put(blk, 24, 16, m->tg);
		arg_put(blk, 40, 24, m->src);
		break;
	case P25_ISP_GRP_AFF_REQ:
		arg_put(blk, 12, 12, m->sysid);
		arg_put(blk, 24, 16, m->tg);
		arg_put(blk, 40, 24, m->src);
		break;
	case P25_ISP_U_REG_REQ:
	case P25_ISP_U_DE_REG_REQ:	// (TIA-102.AABC-E 6.1.16, 6.1.17: octet 2 E and capabilities 0, or reserved)
		arg_put(blk, 8, 20, m->wacn);
		arg_put(blk, 28, 12, m->sysid);
		arg_put(blk, 40, 24, m->src);
		break;
	case P25_ISP_LOC_REG_REQ:	// 6.1.18.1: E and capabilities, reserved, LRA, group, source
		arg_put(blk, 16, 8, m->lra);
		arg_put(blk, 24, 16, m->tg);
		arg_put(blk, 40, 24, m->src);
		break;
	case P25_ISP_GRP_AFF_Q_RSP:	// 6.1.8: E and reserved, announcement group, group, source
		arg_put(blk, 8, 16, m->ann);
		arg_put(blk, 24, 16, m->tg);
		arg_put(blk, 40, 24, m->src);
		break;
	default:
		break;
	}
	p25_tsbk_seal(blk);
}

bool p25_isp_parse(const uint8_t blk[P25_TSBK_BYTES], p25_isp_t *m)
{
	memset(m, 0, sizeof *m);
	m->opcode = blk[0] & 0x3F;
	m->mfid = blk[1];
	if (m->mfid != 0 || (blk[0] & P25_TSBK_P))
		return false;
	switch (m->opcode) {
	case P25_ISP_GRP_V_REQ:
		m->svc = (uint8_t)arg(blk, 0, 8);
		m->tg = (uint16_t)arg(blk, 24, 16);
		m->src = arg(blk, 40, 24);
		break;
	case P25_ISP_GRP_AFF_REQ:
		m->sysid = (uint16_t)arg(blk, 12, 12);
		m->tg = (uint16_t)arg(blk, 24, 16);
		m->src = arg(blk, 40, 24);
		break;
	case P25_ISP_U_REG_REQ:
	case P25_ISP_U_DE_REG_REQ:
		m->wacn = arg(blk, 8, 20);
		m->sysid = (uint16_t)arg(blk, 28, 12);
		m->src = arg(blk, 40, 24);
		break;
	case P25_ISP_LOC_REG_REQ:
		m->lra = (uint8_t)arg(blk, 16, 8);
		m->tg = (uint16_t)arg(blk, 24, 16);
		m->src = arg(blk, 40, 24);
		break;
	case P25_ISP_GRP_AFF_Q_RSP:
		m->ann = (uint16_t)arg(blk, 8, 16);
		m->tg = (uint16_t)arg(blk, 24, 16);
		m->src = arg(blk, 40, 24);
		break;
	default:
		return false;
	}
	m->known = true;
	return true;
}

uint16_t p25_isp_unit(uint8_t *unit, uint16_t nac, const uint8_t blk[P25_TSBK_BYTES])
{
	uint16_t n = p25_blocks_syms(1);

	p25_unit_begin(unit, n, nac, P25_DUID_TSDU, P25_SS_UNKNOWN);
	p25_block_put(unit, 0, blk);
	return n;
}

// ── Multi-block trunking: the header block ──
bool p25_mbt_parse(const uint8_t hdr[P25_TSBK_BYTES], p25_mbt_t *h)
{
	h->format = hdr[0] & 0x1F;
	h->sap = hdr[1] & 0x3F;
	h->mfid = hdr[2];
	h->blocks = hdr[6] & 0x7F;
	h->opcode = hdr[7] & 0x3F;
	return (h->format == P25_PDU_FMT_AMBTC || h->format == P25_PDU_FMT_UMBTC) && (h->sap == 61 || h->sap == 63);
}

void p25_mbt_make(const p25_mbt_t *h, uint8_t hdr[P25_TSBK_BYTES])
{
	memset(hdr, 0, P25_TSBK_BYTES);
	hdr[0] = (uint8_t)(0x20 | (h->format & 0x1F));	// outbound, unconfirmed
	hdr[1] = (uint8_t)(0xC0 | (h->sap & 0x3F));	// the fixed %11 ahead of the SAP (TIA-102.AABB-B 6.1)
	hdr[2] = h->mfid;
	hdr[6] = (uint8_t)(0x80 | (h->blocks & 0x7F));
	hdr[7] = h->opcode & 0x3F;
	p25_tsbk_seal(hdr);
}

// ── Channels to frequencies ──
uint32_t p25_chan_hz(uint16_t ch, uint32_t base_hz, uint16_t spacing5, uint8_t slots)
{
	uint32_t n = ch & 0xFFFu, step;

	if (slots > 1)
		n /= slots;		// the carrier: its slots share one frequency
	step = n * spacing5 * 5u;	// at most 4095 x 65535 x 5: under 2^31
	if (!base_hz || step > UINT32_MAX - base_hz)
		return 0;
	return base_hz + step;
}

// ── Multi-block trunking: the explicit messages (TIA-102.AABC-E) ──
static uint32_t crc_at(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void put_crc(uint8_t *p, uint32_t crc)
{
	p[0] = (uint8_t)(crc >> 24);
	p[1] = (uint8_t)(crc >> 16);
	p[2] = (uint8_t)(crc >> 8);
	p[3] = (uint8_t)crc;
}

static uint32_t get24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }

static void put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

// The packet CRC over n data blocks back to back, their last four octets excluded (TIA-102.BAAA-B 5.3.3)
static uint32_t data_crc(const uint8_t *data, uint8_t n)
{
	return p25_packet_crc(data, (unsigned)(n * P25_TSBK_BYTES - 4));
}

bool p25_mbt_msg_blocks(const uint8_t hdr[P25_TSBK_BYTES], const uint8_t *data, uint8_t n, p25_tsbk_t *m)
{
	p25_mbt_t h;
	const uint8_t *d = data, *d2 = data + P25_TSBK_BYTES;

	if (!p25_mbt_parse(hdr, &h) || h.format != P25_PDU_FMT_AMBTC || h.mfid > 1 || !(hdr[0] & 0x20) || h.blocks != n ||
	    n == 0 || n > 2 || crc_at(data + n * P25_TSBK_BYTES - 4) != data_crc(data, n))
		return false;
	memset(m, 0, sizeof *m);
	m->opcode = h.opcode;
	m->mfid = h.mfid;
	m->last = true;
	switch (h.opcode) {
	case P25_OP_NET_STS_BCST:	// 6.2.11.2: LRA, system ID in the header; WACN, channel (T), (R), class
		if (n != 1)
			return false;
		m->kind = P25_TSBK_NET;
		m->u.net.lra = hdr[3];
		m->u.net.sysid = (uint16_t)((hdr[4] & 0x0F) << 8 | hdr[5]);
		m->u.net.wacn = (uint32_t)d[0] << 12 | (uint32_t)d[1] << 4 | d[2] >> 4;
		m->u.net.ch = (uint16_t)(d[3] << 8 | d[4]);
		m->u.net.ch_r = (uint16_t)(d[5] << 8 | d[6]);
		m->u.net.ssc = d[7];
		return true;
	case P25_OP_RFSS_STS_BCST:	// 6.2.15.2: LRA, R, A, system ID in the header; RFSS, site, channel (T), (R), class
		if (n != 1)
			return false;
		m->kind = P25_TSBK_RFSS;
		m->u.site.lra = hdr[3];
		m->u.site.flags = (uint8_t)(hdr[4] >> 4);	// reserved, reserved, R, A: as the abbreviated form's
		m->u.site.sysid = (uint16_t)((hdr[4] & 0x0F) << 8 | hdr[5]);
		m->u.site.rfss = d[0];
		m->u.site.site = d[1];
		m->u.site.ch = (uint16_t)(d[2] << 8 | d[3]);
		m->u.site.ch_r = (uint16_t)(d[4] << 8 | d[5]);
		m->u.site.ssc = d[6];
		return true;
	case P25_OP_GRP_V_GRANT:	// 4.2.1.2: source, service options in the header; channel (T), (R), group
		if (n != 1)
			return false;
		m->kind = P25_TSBK_GRANT;
		m->u.grant.has_svc = true;
		m->u.grant.svc = hdr[8];
		m->u.grant.src = get24(hdr + 3);
		m->u.grant.ch = (uint16_t)(d[2] << 8 | d[3]);
		m->u.grant.ch_r = (uint16_t)(d[4] << 8 | d[5]);
		m->u.grant.tg = (uint16_t)(d[6] << 8 | d[7]);
		return true;
	case P25_OP_UU_V_GRANT:		// 4.2.5.2: source in the header; target, channel (T) in the first block; (R) in the second
		if (n != 2)
			return false;
		m->kind = P25_TSBK_GRANT;
		m->u.grant.unit = true;
		m->u.grant.has_svc = true;
		m->u.grant.svc = hdr[8];
		m->u.grant.src = get24(hdr + 3);
		m->u.grant.dst = get24(d + 7);
		m->u.grant.ch = (uint16_t)(d[10] << 8 | d[11]);
		m->u.grant.ch_r = (uint16_t)(d2[0] << 8 | d2[1]);
		return true;
	default:
		return false;
	}
}

bool p25_mbt_msg(const p25_rx_unit_t *u, p25_tsbk_t *m)
{
	uint8_t hdr[P25_TSBK_BYTES], data[2 * P25_TSBK_BYTES];
	p25_mbt_t h;

	if (u->duid != P25_DUID_PDU || u->nsyms < p25_blocks_syms(2) || p25_block_get(u->air, 0, hdr) < 0 ||
	    !p25_mbt_parse(hdr, &h) || h.blocks == 0 || h.blocks > 2 || u->nsyms < p25_blocks_syms((uint8_t)(1 + h.blocks)))
		return false;
	for (uint8_t k = 0; k < h.blocks; k++)
		if (p25_block_decode(u->air, (uint8_t)(1 + k), data + k * P25_TSBK_BYTES) < 0)
			return false;
	return p25_mbt_msg_blocks(hdr, data, h.blocks, m);
}

uint8_t p25_mbt_msg_make(const p25_tsbk_t *m, uint8_t hdr[P25_TSBK_BYTES], uint8_t data[2 * P25_TSBK_BYTES])
{
	p25_mbt_t h = { .format = P25_PDU_FMT_AMBTC, .sap = 61, .mfid = m->mfid, .blocks = 1, .opcode = m->opcode };
	uint8_t *d = data, *d2 = data + P25_TSBK_BYTES;

	memset(data, 0, 2 * P25_TSBK_BYTES);
	if (m->kind == P25_TSBK_GRANT && m->u.grant.unit)
		h.blocks = 2;
	p25_mbt_make(&h, hdr);
	switch (m->kind) {
	case P25_TSBK_NET:
		hdr[3] = m->u.net.lra;
		hdr[4] = (uint8_t)((m->u.net.sysid >> 8) & 0x0F);
		hdr[5] = (uint8_t)m->u.net.sysid;
		d[0] = (uint8_t)(m->u.net.wacn >> 12);
		d[1] = (uint8_t)(m->u.net.wacn >> 4);
		d[2] = (uint8_t)((m->u.net.wacn & 0x0F) << 4);
		d[3] = (uint8_t)(m->u.net.ch >> 8);
		d[4] = (uint8_t)m->u.net.ch;
		d[5] = (uint8_t)(m->u.net.ch_r >> 8);
		d[6] = (uint8_t)m->u.net.ch_r;
		d[7] = m->u.net.ssc;
		break;
	case P25_TSBK_RFSS:
		hdr[3] = m->u.site.lra;
		hdr[4] = (uint8_t)((m->u.site.flags & 0x0F) << 4 | ((m->u.site.sysid >> 8) & 0x0F));
		hdr[5] = (uint8_t)m->u.site.sysid;
		d[0] = m->u.site.rfss;
		d[1] = m->u.site.site;
		d[2] = (uint8_t)(m->u.site.ch >> 8);
		d[3] = (uint8_t)m->u.site.ch;
		d[4] = (uint8_t)(m->u.site.ch_r >> 8);
		d[5] = (uint8_t)m->u.site.ch_r;
		d[6] = m->u.site.ssc;
		break;
	case P25_TSBK_GRANT:
		put24(hdr + 3, m->u.grant.src);
		hdr[8] = m->u.grant.svc;
		if (m->u.grant.unit) {
			put24(d + 7, m->u.grant.dst);
			d[10] = (uint8_t)(m->u.grant.ch >> 8);
			d[11] = (uint8_t)m->u.grant.ch;
			d2[0] = (uint8_t)(m->u.grant.ch_r >> 8);
			d2[1] = (uint8_t)m->u.grant.ch_r;
		} else {
			d[2] = (uint8_t)(m->u.grant.ch >> 8);
			d[3] = (uint8_t)m->u.grant.ch;
			d[4] = (uint8_t)(m->u.grant.ch_r >> 8);
			d[5] = (uint8_t)m->u.grant.ch_r;
			d[6] = (uint8_t)(m->u.grant.tg >> 8);
			d[7] = (uint8_t)m->u.grant.tg;
		}
		break;
	default:
		break;
	}
	p25_tsbk_seal(hdr);
	put_crc(data + h.blocks * P25_TSBK_BYTES - 4, data_crc(data, h.blocks));
	return h.blocks;
}

#endif
