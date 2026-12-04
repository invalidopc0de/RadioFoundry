// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// GD-77 display: a UC1701 / ST7567-class 128x64 monochrome LCD on a write-only serial bus on port C (chip select PTC8,
// reset PTC9, A0 PTC10, clock PTC11, data PTC12; docs/spec/hardware-gd77.md 7), reached through gd77_lcd_bus. The
// controller driver is the shared one (drivers/display/st7567). The backlight on PTC4 is on or off; a build with
// GD77_BACKLIGHT_PWM (bus_cfg.h) dims it with an FTM channel on the same pin instead (unverified pin mux).
#include "gd77.h"
#include "bus_cfg.h"
#include "config.h"
#include "pins.h"
#include "platform.h"
#include "hal_time.h"
#include "display/st7567/st7567.h"
#include "debuglink/dlog.h"

static bool ready;
static bool pwm;	// the backlight runs on the FTM channel

static void bus_begin(void)
{
	gd77_lcd_bus.select(true);
}

static void bus_end(void)
{
	gd77_lcd_bus.select(false);
}

static void bus_cmd(uint8_t c)
{
	k22f_pin_write(PIN_LCD_A0, false);
	(void)gd77_lcd_bus.xfer(&c, NULL, 1);
}

static void bus_data(const uint8_t *d, uint32_t n)
{
	k22f_pin_write(PIN_LCD_A0, true);
	(void)gd77_lcd_bus.xfer(d, NULL, n);
}

static void bus_reset(bool level)
{
	k22f_pin_write(PIN_LCD_RESET, level);
}

static const st7567_bus_t bus = {
	.begin = bus_begin,
	.end = bus_end,
	.cmd = bus_cmd,
	.data = bus_data,
	.reset = bus_reset,
	.delay_ms = hal_delay_ms,
};

// Column offset 4 (132-column RAM, 128 visible) with the segment order reversed and the common order normal; bias 1/9.
// Regulator ratio 3 and electronic volume 0x30: dark at every pixel on in both drive sweeps on a radio, where ratio 2
// was faint even at 0x3C and ratio 4, volume 0x11 left the panel blank (hardware-gd77.md 7). Of ratio 3's two dark
// volumes the lower, for a clear background. The orientation is still unverified
static const st7567_t panel = {
	.bus = &bus,
	.col_offset = 4,
	.seg_reverse = true,
	.com_reverse = false,
	.regulator = 3,
	.contrast = 0x30,
	.bias = 0,
};

static void backlight_init(void)
{
	const k22f_mux_t *m = k22f_mux_find(PIN_BACKLIGHT, GD77_BACKLIGHT_FN);
	if (!GD77_BACKLIGHT_PWM || gd77_backlight_cfg_check(true) != 0 || m == 0) {
		return;
	}
	// The pin moves to the channel once the FTM runs. The backlight is active low: the channel's 0 % holds the pin low,
	// full on, until the first set_backlight
	if (k22f_pwm_start(GD77_BACKLIGHT_FTM, GD77_BACKLIGHT_CH, GD77_BACKLIGHT_HZ)) {
		k22f_pin_config(PIN_BACKLIGHT, K22F_MUX(m->alt));
		pwm = true;
	}
}

bool gd77_backlight_pwm(void)
{
	return pwm;
}

#if GD77_LCD_SWEEP
// Bring-up (hardware-gd77.md 7): every pixel on (0xA5, whatever the display RAM holds) at regulator ratios 2 and 3, the
// two either side of the first sweep's hit, each at four contrasts, 3 s a step. The backlight goes off for 0.3 s before
// each step, so the steps can be counted on the radio, and the debug log names each
static void sweep(void)
{
	static const uint8_t contrast[] = { 0x18, 0x24, 0x30, 0x3C };
	uint8_t n = 0;

	for (uint8_t r = 2; r <= 3; r++) {
		for (uint8_t c = 0; c < sizeof contrast; c++) {
			k22f_pin_write(PIN_BACKLIGHT, true);	// off (active low)
			hal_delay_ms(300);
			k22f_pin_write(PIN_BACKLIGHT, false);
			bus_begin();
			bus_cmd((uint8_t)(0x20u | r));	// regulator ratio
			bus_cmd(0x81u);			// electronic volume ...
			bus_cmd(contrast[c]);
			bus_cmd(0x2Fu);			// booster, regulator, follower on
			bus_cmd(0xA5u);			// every pixel on
			bus_end();
			dlog("lcd sweep step %u: regulator %u contrast 0x%02x", ++n, r, contrast[c]);
			hal_delay_ms(3000);
		}
	}
	bus_begin();
	bus_cmd(0xA4u);				// back to the display RAM
	bus_cmd((uint8_t)(0x20u | panel.regulator));
	bus_cmd(0x81u);
	bus_cmd(panel.contrast);
	bus_end();
}
#endif

static void init(void)
{
	backlight_init();
	st7567_init(&panel);
#if GD77_LCD_SWEEP
	sweep();
#endif
	ready = true;
}

static void flush(const void *fb, uint16_t y0, uint16_t y1)
{
	if (!ready || fb == NULL) {
		return;
	}
	st7567_write_rows(&panel, (const uint8_t *)fb, y0, y1);
}

static void set_backlight(uint8_t percent)
{
	if (pwm) {
		// Active low: the duty cycle is the time off
		k22f_pwm_set(GD77_BACKLIGHT_FTM, GD77_BACKLIGHT_CH, (uint8_t)(100u - (percent > 100u ? 100u : percent)));
	} else {
		k22f_pin_write(PIN_BACKLIGHT, percent == 0);	// active low
	}
}

const hal_display_t gd77_display = {
	.inset_top = CONFIG_DISPLAY_INSET_TOP, .inset_bottom = CONFIG_DISPLAY_INSET_BOTTOM,
	.inset_left = CONFIG_DISPLAY_INSET_LEFT, .inset_right = CONFIG_DISPLAY_INSET_RIGHT,
	.width = ST7567_WIDTH,
	.height = ST7567_HEIGHT,
	.bpp = 1,
	.init = init,
	.flush = flush,
	.set_backlight = set_backlight,
};
