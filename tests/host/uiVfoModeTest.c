// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The VFO's modes for the quick settings' mode tile (ui_vfo_mode_ok, core/ui/ui_svc.h): FM and DMR by their VFO
// switches, P25 and NXDN where the board runs them. Built with and without the DMR VFO: a build with FM and P25 and
// no DMR VFO offered no mode tile and stopped at "VFO: one mode in this build"
#include <stdio.h>
#include "ui/ui_svc.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// The tile's mode count and the cycle's next mode, as the UI computes them (ui_screens.c, ui_app.c)
static unsigned count(uint32_t feat)
{
	unsigned n = 0;
	for (uint8_t m = RADIO_MODE_FM; m <= RADIO_MODE_NXDN; m++)
		n += ui_vfo_mode_ok(m, feat);
	return n;
}

static uint8_t next(uint8_t from, uint32_t feat)
{
	uint8_t to = from;
	for (uint8_t i = 0; i < 4; i++) {
		to = to >= RADIO_MODE_NXDN ? RADIO_MODE_FM : (uint8_t)(to + 1u);
		if (ui_vfo_mode_ok(to, feat))
			break;
	}
	return to;
}

int main(void)
{
	CHECK(ui_vfo_mode_ok(RADIO_MODE_FM, 0) == (CONFIG_VFO_FM != 0));
	CHECK(ui_vfo_mode_ok(RADIO_MODE_DMR, 0) == (CONFIG_VFO_DMR != 0));
	CHECK(!ui_vfo_mode_ok(RADIO_MODE_P25, 0) && ui_vfo_mode_ok(RADIO_MODE_P25, UI_FEAT_P25));
	CHECK(!ui_vfo_mode_ok(RADIO_MODE_NXDN, UI_FEAT_P25) && ui_vfo_mode_ok(RADIO_MODE_NXDN, UI_FEAT_NXDN));
	if (CONFIG_VFO_DMR) {
		CHECK(count(0) == 2 && next(RADIO_MODE_FM, 0) == RADIO_MODE_DMR && next(RADIO_MODE_DMR, 0) == RADIO_MODE_FM);
		CHECK(next(RADIO_MODE_DMR, UI_FEAT_P25) == RADIO_MODE_P25 && next(RADIO_MODE_P25, UI_FEAT_P25) == RADIO_MODE_FM);
	} else {
		// FM and P25 only: the tile is there and FM <-> P25, never DMR; FM alone has no tile
		CHECK(count(UI_FEAT_P25) == 2 && count(0) == 1);
		CHECK(next(RADIO_MODE_FM, UI_FEAT_P25) == RADIO_MODE_P25 && next(RADIO_MODE_P25, UI_FEAT_P25) == RADIO_MODE_FM);
		CHECK(next(RADIO_MODE_P25, UI_FEAT_P25 | UI_FEAT_NXDN) == RADIO_MODE_NXDN);
	}
	printf("uiVfoModeTest (VFO_DMR %d): %s\n", CONFIG_VFO_DMR, fails ? "FAILED" : "all passed");
	return fails != 0;
}
