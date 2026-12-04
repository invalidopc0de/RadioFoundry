<!-- SPDX-License-Identifier: MIT -->
# Radioddity GD-77 hardware

The GD-77 (also sold as the TYT MD-760) pairs an NXP Kinetis K22F microcontroller with the HR_C6000 DMR chip and the
AT1846S transceiver, the same two radio chips as the DM-1701 ([hardware-dm1701.md](hardware-dm1701.md)). This page
records the hardware facts the port uses. RadioFoundry has not run on a GD-77 yet, so every fact here is unverified until a
radio is on the bench. The family and its rebadges are in [radios.md](radios.md#radioddity-gd-77-family).

| Tag | Meaning |
|---|---|
| **U** | Unverified: the port relies on it, nobody has checked it on a radio running RadioFoundry |
| **I** | Inferred from other facts on this page or from a datasheet; the reasoning is stated |
| **R** | Checked on a radio running RadioFoundry (none yet) |
| **S** | From a spec writer's reading of another firmware's source ([CLEANROOM.md](../CLEANROOM.md)), not yet checked on a radio running RadioFoundry |
| **?** | Open: two readings conflict, or the role isn't known (section 11) |

## 1. Block diagram

```
                       12.288 MHz reference (I)
                        |                 |
                     EXTAL0            XTALI
 +----------------------+---+       +-----+------------+  I2S0 (codec audio)   speaker amp (PTB0)
 | MK22FN512 (K22F)         |-SPI0--| HR_C6000         |---------------------- mic
 | Cortex-M4F               |-SPI1--|  configuration,  |
 | 512 KB flash, 128 KB RAM |-I2S0--|  vocoder port    |-- FM / DMR baseband --+
 |                          |       +------------------+                       |
 |                          |-I2C bus A (soft)--+-- AT1846S (0x71) ------------+-- RX pre-amps, PAs
 |                          |                   +-- EEPROM (0x50, 64 KB)
 |                          |-I2C bus B (soft)----- ALPU-MP-1413 at 0x3D (authentication)
 |                          |-SPI (soft)----------- SPI NOR data flash
 |                          |-serial (soft)-------- 128x64 LCD, backlight
 |                          |-GPIO----------------- 4x5 key matrix, 4 direct keys, LEDs, power hold, power switch
 |                          |-ADC0, DAC0----------- battery, mic level, TX drive
 +--------------------------+
```

## 2. MCU and clocks

### 2.1 MCU

| Item | Value | Tag |
|---|---|---|
| Part | MK22FN512 (Cortex-M4F with FPU, 120 MHz max), 512 KB program flash, 128 KB SRAM | U |
| Package | 100-pin class; the exact suffix isn't confirmed | ? |
| SRAM | two 64 KB halves: SRAM_L at 0x1FFF0000, SRAM_U at 0x20000000; no object may cross 0x20000000 | U |
| Reset state | watchdog on, core on the FLL from the slow internal reference (20.97 MHz) | U |

### 2.2 Clock plan

One 12.288 MHz reference feeds the K22F's EXTAL0 and the HR_C6000's XTALI (I). The reasoning:

- The K22F's PLL needs a reference of 2 to 4 MHz after its divider. 12.288 MHz divided by 4 gives 3.072 MHz and by 6
  gives 2.048 MHz, both in range. A 24.576 MHz source would need a divider the target clock doesn't allow.
- The HR_C6000 manual's clock table lists a 12.288 MHz XTALI row (PLL words 0x0B = 0x40, 0x0C = 0x32, dividers
  0xB9 = 5, 0xBA = 4, 0xBB = 2). RadioFoundry uses that row (`hrc6000_clock_12m288`); the DM-1701 keeps its 29.4912 MHz row.
- PTA19 is the data flash's chip select (section 3), and PTA19 is also XTAL0. A crystal would need that pin, so the
  reference is a clock on EXTAL0 alone, with the oscillator off (`crystal = false` in the plan).
- Another firmware's source (S) also takes the reference as 12.288 MHz. It starts OSC0 in its oscillator mode
  (low power, no internal load capacitance), yet drives PTA19 as the data flash chip select. The source doesn't
  settle how the two coexist, so the external clock reading above stands. That source runs the PLL at 12.288 / 3 x 29
  (about 118.8 MHz, HSRUN) and 12.288 / 7 x 27 (about 47.4 MHz, RUN).

| Plan | Mode | PLL | Core | Bus, FlexBus | Flash | Status |
|---|---|---|---|---|---|---|
| Bring-up | RUN | 12.288 / 6 = 2.048 MHz, x 24 | 49.152 MHz | 49.152 MHz | 24.576 MHz | in `board.c` |
| Target | HSRUN | 12.288 / 4 = 3.072 MHz, x 31 | 95.232 MHz | 47.616 MHz | 23.808 MHz | with `GD77_CLOCK_TARGET=1` |
| RUN step of the target | RUN | as the target | 47.616 MHz | 47.616 MHz | 23.808 MHz | around flash commands (15.1) |

The limits the plans are checked against (`platform/k22f/clock_math.h`, host test `k22fPlatformTest`): PLL output 48
to 120 MHz; RUN core at most 80 MHz and bus at most 50 MHz; HSRUN core at most 120 MHz and bus at most 60 MHz; flash
at most 25 MHz; FlexBus at most 50 MHz. The switch goes FBI, then FBE, PBE and PEE, with every wait bounded. When the
reference never comes, the radio stays on the internal FLL and the diagnostics page shows `fll`.

Start-up tries the plans in order (`k22f_clock_init_first`). The default build has the bring-up plan alone. A build
with `GD77_DEFS="-DGD77_CLOCK_TARGET=1"` tries the target first, then the bring-up plan, then stays on the FLL. HSRUN
is requested while the core runs from the 4 MHz internal reference, before the PLL is set up for 95.232 MHz; a fallback
returns to RUN after the clocks are back within the RUN limits. The fallback switches the clock source before the
dividers, so no clock passes above its limit. The millisecond clock (the core's cycle counter) carries on across every
clock change; every plan has a whole number of cycles per millisecond.

## 3. Pin map

### 3.1 Pins

"Level" is the start-up level RadioFoundry sets. Rows tagged **S** have their role from another firmware's source; rows
with a **?** have an open role (section 11).

| Port, pin | Dir | Level | Function | Tag |
|---|---|---|---|---|
| PTE26 | out | high | power hold: high keeps the radio on | U |
| PTA13 | in | | power knob switch, low = on | R |
| PTC8 | out | high | LCD chip select, low = selected | U |
| PTC9 | out | low | LCD reset, low = in reset | U |
| PTC10 | out | high | LCD A0: low = command, high = data | U |
| PTC11 | out | high | LCD clock, data taken on the rising edge | U |
| PTC12 | out | high | LCD data, MSB first | U |
| PTC4 | out | low | LCD backlight, high = on (toggled from the debug link with the light watched, 2026-12-03) | R |
| PTC0..PTC3 | in | | key matrix driven lines: inputs at rest, each made an output and driven low in turn while scanned | S |
| PTB19..PTB23 | in, pull-up | | key matrix read lines, low = key closed | S |
| PTB1 | in | | side key 1, low = pressed | S |
| PTB9 | in | | side key 2, low = pressed (SK1 and SK2 held at power-on enter update mode: U) | S |
| PTA2 | in | | orange top key, low = pressed | S |
| PTA1 | in | | PTT, low = pressed | S |
| PTA19 | in | | data flash chip select: driven low to select; driven high, then released, to deselect | S |
| PTE4, PTE5, PTE6 | out, out, in | high, low | data flash MOSI, SCK, MISO | S |
| PTE24, PTE25 | out, open drain | high, released | I2C bus A clock and data | U |
| PTB2, PTB3 | out, open drain | high, released | I2C bus B clock and data | U |
| PTD0 | out | high | HR_C6000 configuration port chip select | U |
| PTD1, PTD2, PTD3 | ALT2 | | SPI0 SCK, SOUT, SIN to the HR_C6000 | U |
| PTE0 | out | high | HR_C6000 reset, low = reset; held high | S |
| PTE1 | out | high | HR_C6000 power-down, high = powered down, low = running | S |
| PTC7, PTC16, PTC17 | in | | HR_C6000 interrupts: RF receive, RF transmit, system (falling edge) | S |
| PTC18 | in | | HR_C6000 time slot interrupt (falling edge) | S |
| PTB10, PTB11, PTB16, PTB17 | ALT2 | | SPI1 PCS0, SCK, SOUT, SIN: the HR_C6000 vocoder port (set up with DMR) | S |
| PTA12, PTA14, PTA15, PTA16 | ALT6 | | I2S0 TXD0, RX_BCLK, RXD0, RX_FS to the HR_C6000 codec | S |
| PTB0 | out | low | speaker amplifier enable, high = on | S |
| PTC5 | out | low | receive audio mux: high = AT1846S audio to the speaker amplifier, low = HR_C6000 audio to it | S |
| PTC6 | out | low | microphone mux: low = microphone to the AT1846S, high = microphone to the HR_C6000 MIC_P input | S |
| PTC13 | out | low | VHF receive pre-amp, high = on | S |
| PTC15 | out | low | UHF receive pre-amp, high = on | S |
| PTE3 | out | low | VHF transmit PA, high = on | S |
| PTE2 | out | low | UHF transmit PA, high = on | S |
| PTB18 | out | low | green LED, high = on | S |
| PTC14 | out | low | red LED, high = on | S |
| PTA17 | | | not used on this radio; there is no separate TX enable line | S |
| ADC0_DP1 | analog | | battery (channel 1) | S |
| ADC0_DP3 | analog | | microphone level for VOX (channel 3) | S |
| ADC0_DP2 | analog | | not used | S |
| DAC0_OUT | analog | 0 | TX PA drive, 12 bits | S |

### 3.2 Start-up order

1. `board_early_init`: PTE26 high first, so the radio stays on once the knob is released.
2. Every other pin from `boards/gd77/pin_table.h`. Nothing that could key the transmitter or switch the RF path is
   driven active. The HR_C6000 stays powered down and the LCD stays in reset. Host test `gd77BoardTest` checks these
   levels.
3. The software buses idle (section 4), then the clock switch (section 2.2).

## 4. Buses

| Bus | Pins | Devices | Mode | Implementation now |
|---|---|---|---|---|
| I2C bus A | PTE24 SCL, PTE25 SDA | AT1846S at 7-bit 0x71 (8-bit register, 16-bit value high byte first); EEPROM at 0x50 (16-bit address, 64-byte page, 5 ms page write) | 100 kHz | software |
| I2C bus B | PTB2 SCL, PTB3 SDA | ALPU-MP-1413 authentication chip at 0x3D, no radio function (S) | 100 kHz | software, idle |
| Data flash | PTE4 MOSI, PTE5 SCK, PTE6 MISO, PTA19 CS | SPI NOR | mode 0 | software |
| LCD | PTC8..PTC12 | UC1701 / ST7567 class controller | write only, mode 3 | software |
| HR_C6000 configuration | PTD1..PTD3, CS PTD0 | HR_C6000 U_SPI | mode 1, about 770 kHz | SPI0, chip select by GPIO |
| HR_C6000 vocoder | PTB10, PTB11, PTB16, PTB17 | HR_C6000 V_SPI | mode 1 | not set up (DMR) |
| I2S0 | PTA12, PTA14..PTA16 | HR_C6000 codec | slave (section 8) | driver written, not started |

### 4.1 Software or hardware per bus

Each bus reaches the chip code through a generic interface: `drivers/bus/i2c_bus.h` for the two I2C buses and
`drivers/bus/spi_bus.h` for the data flash, the LCD and the HR_C6000 port. The software masters are
`drivers/bus/i2c_gpio` and `drivers/bus/spi_gpio`. Which one a bus uses is an entry in `boards/gd77/bus_cfg.h`, and a
build can change it (`make BOARD=gd77 GD77_DEFS="-DGD77_I2C_A_HW=1"`). `gd77_bus_cfg_check` refuses a peripheral
chosen twice, and a pin that doesn't carry the function at the ALT number given: every hardware choice lists its pins,
and each must be in the K22F alternate table (`platform/k22f/k22f_mux.h`). A refused set leaves those buses refusing
every transfer, shown on the diagnostics page (`bus` line) and in the debug link's board view (`board.bus.*`, 14).

| Knob | Default | Effect |
|---|---|---|
| `GD77_I2C_A_HW` | 0 | I2C bus A on I2C0 (`platform/k22f/i2c.c`), 100 kHz, open drain with the pull-ups |
| `GD77_I2C_B_HW` | 0 | I2C bus B on I2C0 (refused together with bus A) |
| `GD77_C6K_HW_CS` | 0 | the HR_C6000 port's chip select as SPI0 PCS0 on PTD0, 1 µs select setup, hold and idle time |
| `GD77_BACKLIGHT_PWM` | 0 | the backlight dimmed by an FTM channel (section 7) |
| `GD77_CLOCK_TARGET` | 0 | the HSRUN target plan first (section 2.2) |

Bring-up drives each bus the way the wiring was designed to be driven, since those timings are the known ones.

### 4.2 Improvement candidates

Only pins that carry a peripheral's function on the K22F's pin mux qualify. All of this is unverified until a radio is
on the bench.

| Bus | Hardware option | Constraint | Tag |
|---|---|---|---|
| I2C bus A (PTE24, PTE25) | I2C0 on ALT5 (`GD77_I2C_A_HW`) | I2C0 is also the only controller on PTB2 / PTB3 (ALT2), so only one of the two buses can have it. Another firmware runs both buses on I2C0 at 400 kHz, moving the mux between the two pin pairs, with the internal pull-ups and open drain | S |
| I2C bus B (PTB2, PTB3) | I2C0 on ALT2 (`GD77_I2C_B_HW`) | as above; bus B has no radio function, so bus A is the better use of I2C0 | S |
| HR_C6000 configuration (PTD0..PTD3) | SPI0 PCS0 on PTD0 (ALT2), the chip select in hardware (`GD77_C6K_HW_CS`) | each byte but a transaction's last carries CONT, so the select stays low across header and data. Another firmware uses PTD0 as PCS0 on ALT2 | S |
| Backlight (PTC4) | FTM0 channel 3 on ALT4 (`GD77_BACKLIGHT_PWM`) | another firmware dims the backlight this way (section 7) | S |
| Data flash (PTE4..PTE6, PTA19) | none | PTE4..PTE6 carry SPI1 chip selects, not its clock and data; PTA19 is XTAL0 | U |
| LCD (PTC8..PTC12) | none | no SPI function on these pins | U |

## 5. Radio chain

### 5.1 AT1846S

On I2C bus A at 7-bit 0x71. Register 0x04 = 0x0FD0, the 26 MHz reference setting. Bands 136 to 174 MHz and 400 to
470 MHz (U). The shared driver (`drivers/rf/at1846s`) runs with this radio's profile (`boards/gd77/rf_gd77.c`), all
(U):

| Item | Value |
|---|---|
| Init | soft reset, 0x30 = 0x0004, 0x04 = 0x0FD0, 27 register values, then the chip's calibration: 0x30 = 0x40A4 (50 ms), 0x40A6 (100 ms), 0x4006 (10 ms) |
| GPIO | 0x1F = 0x1000: GPIO6 is the squelch output, the others Hi-Z |
| Bandwidth | 9 page 0 and 11 page 1 registers per bandwidth (0x15, 0x32, 0x3A, 0x3F, 0x3C, 0x48, 0x62, 0x65, 0x66; page 1 0x06..0x0F, 0x12) |
| FM / DMR mode tables | none: both modes use the same AT1846S values |
| Reg 0x30, 12.5 kHz | idle 0x4006, receive 0x4026; transmit FM 0x4046, DMR 0x40C6 (S: another firmware's values) |
| Reg 0x30, 25 kHz | idle 0x7006, receive 0x7026; transmit FM 0x7046 (S); DMR is always 12.5 kHz |
| Reg 0x05 | 0x8763; 0x8543 at exactly 136.5, 147.875, 159.25, 409.5, 420.875, 432.25, 443.625, 466.375, 477.75, 489.125 and 500.5 MHz (multiples of 11.375 MHz); 0x8643 at 170.625, 504.63417 and 511.875 MHz |
| Frequency | 0x29 / 0x2A = the frequency in 62.5 Hz units (MHz x 16000), as on the DM-1701 |
| Tuning | 0x30 idle, 0x05, 0x29, 0x2A, then 0x30 for the new state |

CTCSS and DCS use the shared driver's tone registers. The RSSI scale (reg 0x1B high byte) is the DM-1701's: UHF
rssi - 151 dBm, VHF -164 + rssi x 32 / 27 dBm (U; S: another firmware uses the same two formulas). Squelch is the
core's, on RSSI and noise from reg 0x1B.

#### 5.1.1 VHF and UHF in another firmware's source (S)

No AT1846S register gets a value chosen by band or frequency, apart from the frequency itself and the calibration
block that is picked (5.4.1). The init, bandwidth and FM / DMR tables are the same on every band.

| Item | What the source does |
|---|---|
| Frequency | 0x29 = bits 31:16, 0x2A = bits 15:0 of the frequency in 62.5 Hz units (Hz / 62.5). No band factor or offset, and nothing else is written for UHF |
| At every tune | 0x30 idle, 0x05 = 0x8763, 0x29, 0x2A, 0x49 = 0x0C15, 0x30 receive, then the calibration writes below |
| Reg 0x05 | always 0x8763; no table of other values at particular frequencies |
| Split frequency | 0x29 / 0x2A get the transmit frequency before 0x30 goes to transmit, and the receive frequency back before 0x30 returns to receive |
| Reg 0x30 | no band bits: 0x4006 / 0x7006 idle, bit 5 receive, bit 6 FM transmit, 0x40C6 DMR transmit; 0x0000 powers the chip down to save power in receive |
| Calibration writes | after every tune and every mode change, in receive as well as transmit, from the band's block: reg 0x0A bits 14:11 (PA driver current) and 10:6 (mic PGA gain); 0x41 bits 6:0; 0x44 bits 11:8, 7:4 and 3:0 (7:4 and 3:0 fixed at 0x0C in DMR); 0x59 bits 15:6 (deviation for the bandwidth); 0x48, 0x60, 0x3F (noise and RSSI thresholds for the bandwidth); 0x49 (squelch) |

Reg 0x49 from the block: v1 = the squelch byte minus 0 (25 kHz) or 3 (12.5 kHz), v2 = v1 - 3, written as v1 << 7 | v2,
or 24 / 21 when out of range. Which of the band's 8 squelch bytes is used isn't clear from the source (?).

None of these AT1846S writes changes receive sensitivity by band. The band-dependent setting that does reach the
receiver is the reference oscillator tune word in the HR_C6000 (5.4.1).

### 5.2 HR_C6000 control

PTE0 is the reset line (low = reset) and PTE1 the power-down line (high = powered down) (S). Power-up (S):

1. PTE0 and PTE1 both high.
2. Wait 10 ms.
3. PTE1 low: the chip runs. PTE0 stays high.
4. Wait 10 ms, then configuration access.

Driving PTE1 high again powers the chip down, for example to save power in receive (S). After step 4 the board runs the
power-on sequence of [modem-hrc6000.md](modem-hrc6000.md) with the 12.288 MHz clock row (section 2.2).

After the shared power-on sequence the board sets (`boards/gd77/c6k_gd77.c`, all U):

| Register | Value | Meaning |
|---|---|---|
| 0x12 | 0x17 | RF TX interrupt advance (about 2.3 ms before a burst) |
| 0xC0 | 0x0A | RF RX interrupt advance |
| 0x0D..0x0F | 0x10, 0x8E, 0xB8 | voice superframe |
| 0x27..0x29 | 0x40, 0x7D, 0x40 | |
| 0x2A..0x2F | 0x0B, 0x0B, 0x17, 0x05, 0x04, 0x0B | 0x2B Sql_l, 0x2C Sql_h, 0x2E tx_pre_on, 0x2F I2S bit clock 512 kHz |
| 0x32, 0x33 | 0x02, 0xFF | I2S frame sync 8 kHz |
| 0x4B | 0x1B | |
| 0xE0 | 0x8B with the microphone on | codec under MCU control, LINEOUT2, microphone on MIC_P |
| 0xE1..0xE3, 0xE5 | 0x0F, 0x06, 0x52, 0x1A | codec |
| 0xE4 | 0x40 + mic gain | LINEOUT +2 dB, first mic stage 0 dB |
| page 1 0x10, 0x30, 0x40, 0x51 | 32, 16, 7 and 5 bytes | auxiliary tables (0x10 as the shared table but byte 24 = 0x10) |

The microphone input (MIC_P rather than LINEIN1) and the 0xE4 base are per board in the driver (`hrc_t.mic_input`,
`mic_gain_base`).

The voice port (V_SPI) is SPI1: PTB10 chip select (driven as a GPIO), PTB11 clock, PTB16 out, PTB17 in, mode 1,
about 1.2 MHz (U). The pins are S: another firmware sets all four to ALT2, PTB10 as SPI1 PCS0 in hardware. One frame is 0x03 / 0x83, address 0, 27 bytes.

### 5.3 Interrupts

PTC7 (RF receive), PTC16 (RF transmit), PTC17 (system) and PTC18 (time slot), all on the falling edge (S).
One PORTC handler (`boards/gd77/dmr_gd77.c`) at the RTOS syscall priority serves all four and feeds the shared slot
engine (`hrc6000_dmr`). RadioFoundry's code takes the time slot line on both edges and drops an edge within 5 ms of the
last accepted one, so one interrupt per 30 ms slot is kept; the falling edge alone gives the same rate. Configuration port transactions mask interrupts up to that level.

### 5.4 Transmit path

On by default since FM transmit keyed on a radio (R, 2026-12-03: low power at 145.500 MHz, carrier and voice heard on
a second receiver; output power and deviation not measured). Build variable `CONFIG_GD77_TX=n` turns it off: then
`tx()` refuses and the transmit code isn't built. `tx()` refuses unless the calibration point
(`gd77_cal_at`, 6.4) is valid for the frequency: a valid block for the band and the frequency inside its TX range.

| Line | Role | Tag |
|---|---|---|
| PTE2 | UHF transmit PA, high = on | S |
| PTE3 | VHF transmit PA, high = on | S |
| PTC15 | UHF receive pre-amp, high = on | S |
| PTC13 | VHF receive pre-amp, high = on | S |
| DAC0 | PA drive, 12 bits (0 to 4095): calibration byte x 4095 / 255 (close to x 16) | S |

There is no separate TX enable line; PTA17 is not used on this radio (S). Transmit is the AT1846S in its transmit state
(reg 0x30), the band's PA line and the DAC0 drive.

Bands: 136-174 and 400-470 MHz, transmit and receive; with Settings > Advanced > RX past bands, 470-520 MHz receive
only (`board.c`, `CONFIG_RX_EXT`): the AT1846S tunes to 520 MHz and the UHF path serves it. A control channel above
470 MHz is otherwise refused (on a radio a trunked system at 470-483 MHz hunted forever, every tune refused). The
receive reference word comes from the band's block whatever the frequency, as in the source (5.4.1).

Band split (S): the VHF lines serve 127 to 178 MHz. Every other frequency, the 190 to 282 MHz range included, uses the
UHF lines. RadioFoundry's code splits at 188.74368 MHz (U), which gives the same lines for both supported bands. The
other band's lines are held low.

#### 5.4.1 What else depends on the band in another firmware's source (S)

Besides the four RF lines, only the calibration block changes with the band. The UHF block is used only on the UHF band
(380 to 564 MHz); VHF and the 190 to 282 MHz range use the VHF block. No other MCU pin depends on the band. The block
is picked by the receive frequency and written after every tune and every mode change, in receive and transmit, FM and
DMR.

| Written to | From the block (6.4 offset) | Effect | Band-dependent index |
|---|---|---|---|
| HR_C6000 4:0x47 (bits 7:0), 4:0x48 (bits 9:8) | 10-bit word at 0x08, clamped to 1023 | the DC level of the chip's Mod1 output, which tunes the radio's reference oscillator: receive and transmit frequency, FM and DMR | none: one word per band |
| HR_C6000 4:0x04 | byte at 0x0A | Mod2 offset | none |
| HR_C6000 4:0x46 | 8 bytes at 0x55 | Mod1 amplitude: the DMR deviation | UHF (f - 400 MHz) / 10 MHz, VHF (f - 132.5 MHz) / 5 MHz, on the transmit frequency, at most 7 |
| DAC0 | the drive pairs at 0x0B | PA drive (5.4) | UHF (f - 400 MHz) / 5 MHz, 0 to 15; VHF (f - 135 MHz) / 5 MHz, 0 to 7 |
| AT1846S registers | as in 5.1.1 | gains, deviation, PA current, squelch | none (one value per band) |

It writes 4:0x47 / 4:0x48 in receive too, at every tune. RadioFoundry writes them only before transmit (5.5), and only
from a valid block, which must come from the data flash (6.4).

**The exact writes (S).** Each calibration update writes these HR_C6000 page 4 registers, in this order:

| Step | Register | Value |
|---|---|---|
| 1 | 4:0x00 | 0x3F |
| 2 | 4:0x04 | the block's byte at 0x0A, as is |
| 3 | 4:0x46 | the block's byte at 0x55 + index (index as in the table above) |
| 4 | 4:0x48 | bits 9:8 of the word, in bits 1:0; bits 7:2 written as 0 (no read-modify-write) |
| 5 | 4:0x47 | bits 7:0 of the word |

The word is the 16-bit little-endian value at block offset 0x08, set to 1023 if larger. Nothing else is applied: no
scaling, shift, offset or sign handling on the way to the registers. 4:0x48 is always written before 4:0x47. The update
runs at every tune and every mode change (FM, DMR, none). Receive and transmit, FM and DMR get the same values: the
switch between receive and transmit doesn't rewrite them. The block is the band of the receive frequency; the 4:0x46
index uses the transmit frequency.

The source reads the working copy at data flash 0x00F000 (0xE0 bytes, UHF first), not the factory block at 0x08F000.
On first start it copies 0x08F000 there when 0x00F000 doesn't start with the GD-77 marker bytes (A0 0F C0 12 A0 0F C0
12). The copy can then differ from the factory block: a calibration menu changes the word for each band in steps of 1
between -256 and +256 (shown signed: a word above 511 is the word minus 1024; a negative entry is stored plus 1024),
sets the byte at 0x0A to the word's low byte, and saves the copy back to 0x00F000. The same menu also writes 4:0x04 =
the word's low byte while adjusting. A factory-reset step copies 0x08F000 over 0x00F000 again. So on a radio that ran
that firmware, 0x00F000 may hold a word the owner tuned, not 0x3E1. Read data flash 0x00F000-0x00F0DF to compare.

Fixed values (S): the chip's own init in that firmware writes 4:0x04 = 0xE8, 4:0x46 = 0x37, 4:0x48 = 0x03, 4:0x47 =
0xE8 (word 0x3E8), then 4:0x00 = 0x3F, before the first calibration update replaces them. It never writes 0x021 to
these registers. It writes 4:0x25 = 0x0E once at init and never writes 4:0x45. It sets 4:0x01 = 0x70 (two-point
modulation, I and Q swapped, IF receive) at init. No other write, AT1846S or HR_C6000, changes the reference or the
frequency on UHF only.

On the radio (R, 2026-12-03, a carrier from another radio at 446.000 MHz, the AT1846S noise reading, lower is
cleaner): 4:0x01 = 0xF0 with word 0x021 gave 26-30 and with 0x3E1 47-48; 4:0x01 = 0x70 with 0x021 gave 50-51 and with
0x3E1 30-31. Bit 7 inverts the bias at the MOD1 pin (0x3E1 inverted is 0x01E, next to the chip's start value 0x021),
so the calibration's word tunes the reference only with 4:0x01 bit 7 clear. The working copy at 0x00F000 matched the
factory block on this radio. RadioFoundry sets 4:0x01 = 0x70 (`hrc6000_tx_port_swap`, `c6k_gd77.c`) and writes the
calibration's word at every tune, receive included.

With the blocks of this radio (bytes 0x08 to 0x0A: UHF E1 03 E1, VHF E3 03 E3), the source would write:

| Band | 4:0x48 | 4:0x47 | 4:0x04 | Word, signed | 4:0x46 |
|---|---|---|---|---|---|
| UHF, 446 MHz (receive and transmit) | 0x03 | 0xE1 | 0xE1 | 0x3E1, -31 | UHF byte at 0x59 (index 4) |
| VHF, 146.5 MHz (receive and transmit) | 0x03 | 0xE3 | 0xE3 | 0x3E3, -29 | VHF byte at 0x57 (index 2) |

These are the values from the factory block. If the working copy at 0x00F000 was tuned, the source writes that copy's
values instead.

Why this matters for a band (I): the Mod1 level sets the reference frequency, so a reference error is a fixed fraction
of the carrier. The same error in parts per million is about three times as many hertz at 446 MHz as at 146 MHz. A
reference left untuned can stay inside a 12.5 kHz channel on VHF and fall outside it on UHF, which would cost receive
sensitivity and put the transmitter off channel on UHF only. Check with a known UHF carrier: the AT1846S frequency
error, or the SDR bench's view of the GD-77's own transmission, with each candidate set of writes.

### 5.5 RF switching order

| To | Steps |
|---|---|
| Transmit | both RX pre-amps off, tune, reg 0x30 idle, reg 0x30 to transmit, the band's PA line on (the other off), DAC0 to the drive |
| Receive | DAC0 to 0, both PA lines off, the band's RX pre-amp on (the other off), reg 0x30 idle, tune, reg 0x30 to receive |

This order is S, and the code's sequences follow it without PTA17, which the radio doesn't use (held low). Another
firmware writes DAC0 in one step; RadioFoundry ramps it (below). DAC0 stays at 0 while receiving (S). Before the transmit order `tx()` writes the calibration's transmit values
(6.4): the AT1846S gains, PA driver current and deviation, and the HR_C6000 modulation amplitude, bias and offset. In
DMR it writes them when it arms; the per-burst switching writes only the tuning registers, so they hold for every
burst. Before the receive order `rx()` writes the receive values (6.4). Another firmware also writes the reference
oscillator word (4:0x47 / 4:0x48) and the AT1846S calibration registers before receive, at every tune (5.4.1, S).

The ramp has 19 steps, value = drive x 16 x k / 19, 10 µs apart and 40 µs for the five steps nearest full drive
(U). In DMR, `tx()` only arms: the HR_C6000's RF TX interrupt runs the transmit order before each burst and the RF RX
interrupt the receive order after it, both from the interrupt with the AT1846S written over I2C at 100 kHz (about
1.7 ms, inside the 2.3 ms advance).

#### 5.5.1 FM in another firmware's source (S)

In FM the HR_C6000 is kept out of the radio path. Receive audio goes from the AT1846S to the amplifier, and the
microphone goes to the AT1846S, which modulates on its own (section 8). The HR_C6000 gets no FM-specific register
write.

Entering FM (from DMR or at start), in this order:

| Step | Writes |
|---|---|
| 1 | PTC6 low: microphone to the AT1846S |
| 2 | HR_C6000: the PORTC interrupts are turned off. No register write; 4:0x40 is not changed |
| 3 | AT1846S bandwidth table, then 0x30 bits 13:12 for the bandwidth with receive off, then bit 5 (receive) on |
| 4 | AT1846S FM table: 0x33 = 0x44A5, 0x41 = 0x4431, 0x42 = 0x10F0, 0x43 = 0x00A9, 0x58 = 0xBC05, 0x44 = 0x06FF, 0x3A = 0x40CB, 0x40 = 0x0030 |
| 5 | HR_C6000 calibration: 4:0x00 = 0x3F, 4:0x04, 4:0x46, 4:0x48, 4:0x47 (5.4.1) |
| 6 | AT1846S calibration (5.1.1) |

PTC5 isn't changed here; the squelch sets it (section 8).

At each FM retune: 0x30 idle, 0x05 = 0x8763, 0x29 / 0x2A, 0x49 = 0x0C15, 0x30 receive, then steps 5 and 6 again. No
other HR_C6000 write.

HR_C6000 state in FM. Nothing is written to 4:0x10, 4:0x25, 4:0x26, 4:0x34 to 4:0x37, 4:0x40, 4:0x41, 4:0x60,
4:0x0A or 4:0xE0 to 4:0xE5. They keep their init values:

| Register | Value |
|---|---|
| 4:0x10 | 0x6E |
| 4:0x25 | 0x0E (written once at init, never changed, FM receive and FM transmit alike) |
| 4:0x26 | 0x7D |
| 4:0x34, 4:0x35, 4:0x36 | 0xF0, 0x28, 0x00 |
| 4:0x37 | 0x9E (the last init write) |
| 4:0x40 | 0xC3 (DMR transmit and receive on, passive timing) |
| 4:0x41 | 0x40 after init, or the last DMR value |
| 4:0x0A | 0x01 (CLKOUT on) |
| 4:0x01 | 0x70 |
| 4:0xE0 to 4:0xE3, 4:0xE5 | 0x8B, 0x0F, 0x06, 0x52, 0x1A |
| 4:0xE4 | 0xC0 + DMR mic gain (0xCB by default) |
| 4:0x60 | not written |

The DMR timeslot machinery is not stopped by a register in FM. The only things that change are that the MCU stops
taking its interrupts, and that 4:0x00 = 0x3F (reset of the DMR protocol and physical layer) is written at every
calibration update. When DMR is entered again, the source writes 4:0x40 = 0xC3, then 4:0x41 = 0x20, 0x00, 0x20, 0x50.

Keying FM, in order:

| Step | Writes |
|---|---|
| 1 | CTCSS / DCS encoder registers (0x4A, 0x4B, 0x4C, 0x4D) for the channel, and the frequency if it changed (5.1.1) |
| 2 | red LED on, green off |
| 3 | DAC0 drive picked from the calibration and power level (not yet output) |
| 4 | both RX pre-amps off; 0x29 / 0x2A to the transmit frequency if split; 0x30 idle |
| 5 | 0x30 = 0x4046 (12.5 kHz) or 0x7046 (25 kHz) |
| 6 | microphone voice channel: 0x57 bit 0 cleared (no audio feedback); 0x41 bits 6:0 and 0x59 bits 5:0 restored if a tone saved them; 0x3A bits 14:12 = 100 (microphone), other bits kept |
| 7 | 0x0A bits 10:6 = the FM mic gain setting (default 17); 0x41 bits 6:0 = the calibration byte at 0x66, plus (setting - 16) when the setting is above 17 |
| 8 | the band's PA line high, the other low; DAC0 to the drive |

The HR_C6000 is not written when keying or unkeying FM. PTC6 stays low and PTC5 is unchanged. PTB0 isn't switched on
for voice. A 1750 Hz burst or DTMF while keyed uses the AT1846S tone generator (0x3A bits 14:12 = 001 or 011, 0x57
bit 0 set for audio feedback, 0x41 bits 6:0 and 0x59 bits 5:0 = the tone deviation) with PTB0 on and PTC5 high, so
the user hears it.

Unkeying FM: red LED off; DAC0 = 0; both PA lines low; the band's RX pre-amp on; 0x30 idle; 0x29 / 0x2A back to the
receive frequency if split; 0x30 receive. After a tone, the microphone voice channel is selected again and PTB0
released.

FM transmit values from the calibration (written at every tune and mode change, 5.1.1):

| Register | Bits | Value |
|---|---|---|
| 0x0A | 14:11 | byte 0x64 and 0x0F (PA driver current) |
| 0x0A | 10:6 | byte 0x65 and 0x1F; replaced by the FM mic gain setting at keying |
| 0x41 | 6:0 | byte 0x66 and 0x7F (plus the extra gain above, at keying) |
| 0x44 | 11:8 | byte 0x67 and 0x0F |
| 0x59 | 15:6 | 16-bit little-endian word at 0x68 (25 kHz) or 0x6A (12.5 kHz), and 0x3FF; bits 5:0 keep their value (0x12 after init) |

Power saving: an optional receive power-save cycle can power the HR_C6000 down (PTE1 high) during its off phase, in
FM as in DMR. On waking it writes 4:0x06 = 0x21.

### 5.6 Vocoder

The codec is the radio's own AMBE+2 library, run on the MCU from flash: [codec-gd77.md](codec-gd77.md). The HR_C6000
only frames the voice. Without the codec merged in, the vocoder reports none (`present()` false), so DMR carries data and
signaling but no voice, and FM is unaffected. Beeps and tones use the PCM stream (section 8).

## 6. Memory map

### 6.1 Program flash and SRAM

| Range | Use | Tag |
|---|---|---|
| 0x00000000..0x00003FFF | the radio's bootloader; never written | U |
| 0x00004000..0x00055CFF | the RadioFoundry application, vector table first (`boards/gd77/memory.ld`) | U |
| 0x00055D00..0x0007B77F | the radio's AMBE+2 codec, merged in on the user's machine: code, table window, descriptor at 0x7B700 ([codec-gd77.md](codec-gd77.md)) | U |
| 0x0007B780..0x0007F7FF | not used (the rest of sector 0x7B000 is left erased) | U |
| 0x0007F800..0x0007FFFF | the last 2 KB sector: radio data that must survive; never linked into or written | U |
| 0x1FFF0000..0x1FFFFFFF | SRAM_L: .data, .bss, newlib's small heap | U |
| 0x20000000..0x2000FEEF | SRAM_U: `RFOUNDRY_CPU_RAM` state, the RTOS heap with every task stack, the main stack | U |
| 0x2000FEF0..0x2000FFFF | left unused: margin for anything the bootloader keeps there | U |

The initial stack pointer is 0x2000FEF0.

### 6.2 Data flash (SPI NOR)

| Item | Value | Tag |
|---|---|---|
| Part | stock: 25Q80 class, 8 Mbit (1 MB), JEDEC device bytes 0x40 0x14 | S |
| Other parts | 0x40 0x17 (64 Mbit), 0x40 0x18 and 0x70 0x18 (128 Mbit) are known in modified radios; 0x40 0x15 (16 Mbit) is accepted too. The manufacturer byte isn't checked | S |
| Pins | CS PTA19, SCK PTE5, MOSI PTE4, MISO PTE6; clock idles low, MISO read before each rising edge (mode 0); MOSI is released to input between transactions | S |
| Commands | 0x9F JEDEC ID, 0x05 status, 0x06 write enable, 0x0B fast read (one dummy byte), 0x02 page program (256 bytes), 0x20 4 KB erase, 0xD8 64 KB erase, 0xC7 chip erase | U |
| RadioFoundry's driver | `drivers/flash/spi_nor` with plain reads (0x03), through `gd77_nor_bus` (section 4); the chip select is driven high before it is released, or two reads in a row disagree | R |

The first megabyte holds the factory header (magic "TYT" at 0x000000), the radio's own data and the factory
calibration at 0x08F000 (6.4). The stock part is 1 MB (S), so RadioFoundry's areas sit inside it
(`boards/gd77/storage_gd77.h`), and every part size uses the same addresses. `flash_gd77.c` refuses every erase and
program below 0x051000 and in the calibration's sector 0x08F000-0x08FFFF, whatever asks, and counts the refusals
(diagnostics line 8, `nor-`). Writing RadioFoundry's areas replaces the radio's own codeplug copy and its first DMR ID
database part in the data flash: going back to the original firmware then needs its codeplug written again with the
manufacturer's software. The factory header and the calibration stay.

| Range | Area | Parts |
|---|---|---|
| 0x000000-0x050FFF | the radio's own data: never written | all |
| 0x051000-0x060FFF | open-firmware EEPROM image (64 KB; its key-value area at +0xE000) | 1 MB and up |
| 0x061000-0x068FFF | settings ring, 8 sectors | 1 MB and up |
| 0x069000-0x06AFFF | sector journal, 2 sectors | 1 MB and up |
| 0x06B000-0x070FFF | unused | |
| 0x071000-0x0FFFFF | open-firmware flash image, image offsets 0x00000-0x8EFFF (`openfw_end` 0x100000): the codeplug to 0x8EE60 and the first DMR ID database part (0x30000-0x6FFFF) | 1 MB and up |
| 0x08F000-0x08FFFF | the factory calibration, inside the flash image at offset 0x1E000, which nothing writes | all |
| 0x200000-0x2FFFFF | native codeplug | 4 MB and up |
| 0x300000-0x33FFFF | codeplug staging | 4 MB and up |

Before 2026-12-03 the areas started at 0x100000 and a stock radio got none: no saved settings and no codeplug.

The flash image is 128 KB after the EEPROM image, as on the STM32 radios, so RadioFoundry's own tools (fast CPS, TFTP) see the
same image offsets. The core gets this map only when the probed part holds it: a part under 2 MB, or one whose JEDEC
ID gives no size, gets no map, and the radio then runs its settings from RAM. The settings ring, the journal, the
foreign region guard, the first-boot ownership mark, record versions and CRCs are the core's
([settings-store.md](settings-store.md)); the board adds nothing to them.

### 6.3 EEPROM

| Item | Value | Tag |
|---|---|---|
| Part | 24C512 class: 64 KB, 16-bit memory address, 64-byte write page, 5 ms write cycle, erased value 0xFF | U |
| Address | 7-bit 0x50 (0xA0 / 0xA1) on I2C bus A, shared with the AT1846S | U |
| RadioFoundry's driver | `drivers/flash/i2c_eeprom`, acknowledge polling, reads in 64-byte transactions so the AT1846S never waits long | |

RadioFoundry only reads the EEPROM: for diagnostics and a future import, the radio's own logical codeplug space. The
factory calibration is not in the EEPROM (6.4, S) (`gd77_logical_read`):

| Logical address | Stored in | Tag |
|---|---|---|
| 0x00000-0x0B1AF | EEPROM, same address | U |
| 0x0B1B0-0x1FFFF | data flash at logical + 0x70000 (0x07B1B0-0x08FFFF) | U |

EEPROM 0x0B1B0-0x0B1B3 holds the target address of an interrupted rewrite of a data flash sector of that codeplug (0 or
0xFFFFFFFF when none), to be rebuilt from the copy at data flash 0x00D000 (U). RadioFoundry leaves both alone.

Settings stay on the data flash, not in the EEPROM's free top (0xB1B4-0xFFFF). The core's settings ring already
spreads wear over 128 slots. At the bus's 100 kHz, reading even a 2-sector ring (8 KB) from the EEPROM takes about
0.75 s, and start-up reads the ring twice (the region guard, then the settings load).

### 6.4 Factory calibration

Two blocks in the data flash, one per band, 0x70 bytes each (0xE0 in all, UHF first): an 8-byte header, 103 bytes of
fields in table order and one spare byte. RadioFoundry reads both at start-up (`board_init`, before the radio is set
up), twice each and compared, and never writes them (`boards/gd77/cal_blocks_gd77.h`, on the generic loader
`drivers/cal/cal_block`).

| Block | Data flash | Used for | Tag |
|---|---|---|---|
| UHF | 0x08F000 | 180 MHz and up | S |
| VHF | 0x08F070 | below 180 MHz | S |

Another firmware's source reads the blocks from the data flash at 0x08F000 and never from the EEPROM (S). The page
used to give EEPROM 0x7C00 and 0x7C70; nothing supports that, and `cal_blocks_gd77.h` must be moved to the data flash.
The address is inside the first megabyte, which RadioFoundry only reads (6.2). A GD-77's UHF block starts with the
bytes A0 0F C0 12 A0 0F C0 12 (S): 4000 and 4800 twice, 400.0 to 480.0 MHz in 100 kHz units, which fits the header
reading below.

Header: two ranges of two 16-bit little-endian values in 100 kHz units, low then high. The range at +0 is the RX range
and the one at +4 the TX range (I: the TX values are spread over +4's range and the squelch nodes over +0's). The
block check below tests only the TX range.

A block is used only when it reads the same twice, isn't all 0xFF or all 0x00, and passes these checks:

| Check | Limit |
|---|---|
| field 0x50 bytes 0, 1, 2 | below 0x20, 0x40, 0x80 (R: a radio's blocks hold 0x0F, 0x0E, 0x31) |
| TX range, each value | 0x550-0x1450 (1360-5200), not 0xA29-0xF9F (2601-3999) |
| TX range | low below high |

Fields (offsets from the block start), all U. "Per node" fields hold one value per frequency node (below);
"25 / 12.5" fields hold the 25 kHz value first, then the 12.5 kHz one (I):

| Id | Offset | Size | Holds | Goes to | Out of range |
|---|---|---|---|---|---|
| 0x40 | 0x08 | 3 | u16 LE two-point bias (at most 0x400), then an 8-bit DC offset | HR_C6000 4:0x47 = bias bits 7:0, 4:0x48 = the bits above; 4:0x04 = offset | bias above 0x400: no TX point |
| 0x41 | 0x0B | 48 | TX drive per node, two bytes each: power flag 0 (low), then 1 (high) (S) | DAC0 = byte x 4095 / 255 (S; byte x 16 is close) | - |
| 0x42 | 0x3B | 4 | four values over the RX range | not used (?) | - |
| 0x43 | 0x3F | 20 | 8 squelch base bytes per node on the RX range; then three (high, low) pairs for 25 kHz and three for 12.5 kHz | the pairs: AT1846S regs 0x48, 0x60, 0x3F = high << 7 \| low; the base: not applied (squelch is the core's) | a pair with high or low 0x7F or above, or high below low: 0x213F, 0x1930, 0x29D0 |
| 0x44 | 0x53 | 2 | two squelch table bytes | not used (?) | - |
| 0x01 | 0x55 | 8 | modulation amplitude per node | HR_C6000 4:0x46, FM and DMR | - |
| 0x30 | 0x5D | 1 | codec DAC level | not applied: RadioFoundry sets 4:0x37 itself | - |
| 0x31 | 0x5E | 1 | unknown | not used (?) | - |
| 0x32 | 0x5F | 1 | voice gain for tone and DTMF transmit | not applied | - |
| 0x33 | 0x60 | 2 | CTCSS deviation, 25 / 12.5 | AT1846S reg 0x59 bits 5:0 with CTCSS or no tone | 0x40 and up: 0x0B |
| 0x34 | 0x62 | 2 | DCS deviation, 25 / 12.5 | AT1846S reg 0x59 bits 5:0 with DCS | 0x40 and up: 0x0B (I) |
| 0x50 | 0x64 | 8 | PA driver current, microphone PGA gain, TX voice gain, gain after the TX ADC; then u16 LE FM deviation, 25 / 12.5 | AT1846S reg 0x0A bits 14:11, 0x0A bits 10:6, 0x41 bits 6:0, 0x44 bits 11:8; reg 0x59 bits 15:6 | 16 and up: 5; 0x20 and up: 0x10; 0x80 and up: 0x1E; 16 and up: 2; 0x400 and up: 0x3A |
| 0x51 | 0x6C | 3 | RX DAC analog gain, RX digital volume, a third byte | AT1846S reg 0x44 bits 7:4, 3:0; the third byte not used (?) | 16 and up: 0xD, 0xC |

The register writes keep the other bits of each register. Reg 0x0A has no default in this radio's profile, so its
other bits are read from the chip first. DMR transmits with the 12.5 kHz values. 4:0x45, the HR_C6000's other
modulation register, has no calibration: RadioFoundry reads it once after the chip's power-on sequence and writes that value
back with every 4:0x46.

Frequency nodes. The frequency is taken in 100 kHz units, rounded down. The node layout depends on the TX range (ids
0x41, 0x01) or the RX range (id 0x43); a range not in this table has no layout and gives no TX point:

| Range (MHz) | Id 0x41 nodes | Ids 0x01 and 0x43 nodes |
|---|---|---|
| low end to 520 | 24: from the low end every 5 MHz, the last at 520 | 8, every 15 MHz from the low end |
| low end to 480 | 16: from the low end every 5 MHz, the last at 480 | 8, every 10 MHz |
| low end to 470 | 14: from the low end every 5 MHz, the last at 470 | 7, every 10 MHz |
| 320 to 400 | 16: every 5 MHz, the last at 400 | 8, every 10 MHz |
| 300 to 400 | 20: every 5 MHz, the last at 400 | 7, every 15 MHz |
| 136 to 174 | 8: 136.0, 140, 145 .. 165, 174 | 8: 136.0, 140, 145 .. 170 |

The 320 and 300 MHz low ends fail the block check, so only an RX range can use those rows. For 136 to 174 the nodes
count from 135.0 MHz, and the first stands at 136.0.

| Rule | Value |
|---|---|
| Between two nodes | linear, rounded toward the lower node's value |
| Id 0x41 at or above its last node | the last node is the range's high end, so the value is the last byte |
| Id 0x01 above its last node, up to the high end | the line through the last two node values spread over [last node, high end], plus their difference; saturated to 0..255 |
| Id 0x43 | the byte of the node at or below the frequency, no interpolation |
| Outside the range | ids 0x41 and 0x01: no TX point (the block's own rule for id 0x41 there is the byte 0xA0, which RadioFoundry doesn't use); id 0x43: no squelch base |

The calibration point. `gd77_cal_at(hz, out)` (`boards/gd77/cal_gd77.c`) picks the block by frequency and converts
it (`gd77_cal_convert`, pure, host tested in `tests/host/gd77CalTest.c`). Its validity:

| Flag | True when | Then |
|---|---|---|
| `valid` (the return value) | the block for the band is valid, its TX range has a node layout, the frequency is inside it and the bias is at most 0x400 | `tx()` may transmit with the TX values |
| `rx_valid` | the block for the band is valid | the receive values come from the block |
| `sq_valid` | also the frequency is inside the RX range and that range has a node layout | `sq_open` is the block's |

Without `valid` every TX value is the safe one (drive 0) and `tx()` refuses. Without `rx_valid` the receive values are
the fallbacks of the field table, which `rx()` writes all the same, so a band without a valid block doesn't keep the
other band's values. Board power level 0 is low and level 1 high (I). The raw bytes stay readable with
`gd77_cal_field(hz, id, buf, max)`. Diagnostics line 8 shows each block's state (`cal` UHF then VHF: `o` ok, `f`
read failed, `b` blank, `r` rejected).

## 7. Display

128x64 monochrome, UC1701 / ST7567 class controller on the shared driver (`drivers/display/st7567`). Init: 0x2F
(regulator, follower and booster on), 0x81 0x11 (electronic volume), 0xE3, 0xA2 (bias 1/9), 0xA1 (segment
reverse), 0xC0 (common normal), 0xA4, 0xA7, 0xAF; column offset 4 (U). The panel doesn't need 0xA7 (inverse):
normal video is the default (S, 7.1); the driver's default (normal) is used. The backlight on PTC4 is on or off. A build with `GD77_BACKLIGHT_PWM`
dims it instead: FTM0 channel 3 on the pin's ALT4, edge-aligned at 1 kHz from the bus clock, the brightness setting as
the duty cycle (U, 4.2). The pin starts as a GPIO driven low; it moves to the FTM only once the timer runs at 0 %.

### 7.1 What another firmware's source shows (S)

Controller and bus: UC1701 class, 128x64. CS PTC8 low = selected, held low for a whole transaction; reset PTC9 low =
reset; A0 PTC10 low = command, high = data; clock PTC11 idles high, data set while it is low and taken on the rising
edge; data PTC12, MSB first. All five are GPIO.

Reset: all five lines high, reset low for 1 ms, reset high, wait 5 ms, then the init commands.

| Order | Command | Meaning |
|---|---|---|
| 1 | 0xE2 | system reset |
| 2 | 0x2F | power control: booster, regulator and follower on |
| 3 | 0x81, contrast | electronic volume |
| 4 | 0xA2 | bias 1/9 |
| 5 | 0xA1 | segment direction reversed |
| 6 | 0xC0 | common direction normal |
| 7 | 0xA4, or 0xA7 for inverse video | all pixels on off; inverse (white on black) |
| 8 | 0xAF | display on |

- Contrast default 0x12 (18). Adjustable range 0x05 to 0x1E (5 to 30), sent as is.
- No regulator resistor ratio command (0x20 to 0x27) is sent: the controller's value after 0xE2 applies.
- No start line command is sent, and 0xA6 never is: normal video is the value after 0xE2.
- Each page is written as 0xB0 + page, column 0x10 then 0x04 (column offset 4), then 128 data bytes.
- Sleep: 0xAE, then 0xA5. Wake: 0xA4 (or 0xA7), then 0xAF.

RadioFoundry's init (above) differs: it sends no 0xE2, sends 0xE3 (no operation) and sets a regulator ratio. With the
panel blank at ratio 4 and volume 0x11 (below), the 0xE2 reset and the controller's default ratio at volume 0x12 are
the setting another firmware drives this panel with.

Backlight: PTC4 lights the panel when high; no other pin, chip output or rail is involved. Nothing must be
re-asserted at start-up or periodically; the pin has no second function. The neighboring PTC0..PTC3 (key lines),
PTC5 and PTC6 (audio muxes) and PTC8..PTC12 (LCD) are driven one pin at a time, never by a whole-port write. Dimming:

| Item | Value |
|---|---|
| Pin mux | PTC4 ALT4, FTM0 channel 3 |
| Polarity | high-true: a larger duty is brighter |
| Mode | center-aligned PWM, prescaler 1, from the bus clock |
| Frequency | 25 kHz, set once from the bus clock at start; it scales with the bus clock when the core clock changes (about 10 kHz at the slower receive clock) |
| Duty | the brightness in percent, 0 to 100; starts at 0 % |
| Change | output off (no edge or level selected), new duty, FTM software trigger to load it, output back on high-true |

FTM0 serves only the backlight.

Bring-up: a build with `GD77_DEFS="-DGD77_LCD_SWEEP=1"` turns every pixel on (0xA5) at start and steps through
regulator ratios 2 and 3, each at electronic volume 0x18, 0x24, 0x30 and 0x3C, 3 s a step, the backlight off for 0.3 s
before each; the debug log names the steps. On a radio (2026-12-03): with regulator ratio 4 and volume 0x11 the
firmware ran, its frame buffer held the right screen and the backlight lit, but the panel stayed blank. A first sweep
of all 8 ratios at volume 0x30 and 0x10 darkened the panel at one step only, ratio 3 at 0x30, nothing at 0x10. The
second sweep: ratio 2 faint at 0x3C only, ratio 3 dark at 0x30 and 0x3C; the screen at ratio 2, 0x30 was very faint.
The driver uses ratio 3, volume 0x30.

## 8. Audio path

FM is the AT1846S's alone (R and S, 5.5.1): receive audio goes from the AT1846S straight to the amplifier (PTC5 high
while FM plays), the microphone straight into the AT1846S for FM transmit (PTC6 low), and the HR_C6000 stays as DMR left
it, out of both paths; its own FM modes put its modulator on the reference (MOD1), which warbled the receiver and made
FM transmit quiet and noisy once 4:0x01 bit 7 was right. The AT1846S takes its FM register set at the mode change
(`rf_gd77.c` `fm_steps`); DMR and the air modes take the driver's 4FSK set (audio filters off, 0x58 = 0x9CDD; the AGC
target without overload, 0x32 = 0x4490; the receive level 0x44 = 0x07EF). On a radio (R, 2026-12-04, a P25 control
channel at 470.0375 MHz) the init values left in DMR (filters on, 0x32 = 0x4495) decoded none of the control channel's
blocks; the driver's set decoded 681 of 687 and named the system. The HR_C6000's codec still plays the PCM (beeps, digital voice), and PTB0
switches the speaker amplifier (S: high = on). For PCM (beeps, DMR voice) the board sets
0xE2 bit 1 (DAC to the line out) and 0xE0 bit 3 (LINEOUT2), and in DMR keeps 0x22 bits 1 and 2 set (U). The
microphone is on MIC_P (U, section 5.2).

Two muxes route the analog audio (S):

| Line | Low | High |
|---|---|---|
| PTC5, receive audio | HR_C6000 audio to the speaker amplifier (DMR, idle) | AT1846S audio to the speaker amplifier (FM receive) |
| PTC6, microphone | microphone to the AT1846S microphone input (FM transmit) | microphone to the HR_C6000 MIC_P input (DMR) |

Both start low. Another firmware sends FM receive audio straight from the AT1846S to the amplifier (PTC5 high) and FM
transmit audio from the microphone to the AT1846S (PTC6 low). RadioFoundry does the same for FM receive: PTC5 is high
while FM alone plays, and low for PCM (beeps, digital voice) and at idle, so the HR_C6000's line out reaches the
amplifier. PTC6 goes high while a digital mode (DMR, P25) transmits, so the microphone reaches the HR_C6000's MIC_P, and is low otherwise (FM transmit, receive): with it low, P25 transmitted silence (R, 2026-12-04).

FM audio in another firmware's source (S):

| Situation | PTC5 | PTB0 | PTC6 |
|---|---|---|---|
| FM receive, squelch closed | as left (low after a beep) | off | low |
| FM receive, squelch open (and the tone or code matches, if set) | high: AT1846S to the amplifier | on | low |
| A beep or voice prompt in FM | low: HR_C6000 to the amplifier, for the beep only | on | low |
| After a beep, signal present | back to high | on | low |
| FM voice transmit | unchanged | not switched on | low: microphone to the AT1846S |
| FM transmit with a 1750 Hz or DTMF tone | high | on (the user hears the tone) | low |

- FM receive audio never goes through the HR_C6000. The HR_C6000 path to the amplifier is used only for beeps and
  prompts.
- When the squelch closes, or the tone or code is lost for long enough, PTB0 goes off.
- AT1846S receive audio registers in FM: the FM table writes 0x44 = 0x06FF. The calibration then sets 0x44 bits 7:4
  from byte 0x6C and bits 3:0 from byte 0x6D (both masked to 4 bits), and bits 11:8 from byte 0x67.
- In DMR, bits 7:4 and 3:0 are 0x0C instead.
- The FM table also sets 0x40 = 0x0030 (bit 0 clear) and 0x58 = 0xBC05 (the FM filters). DMR uses 0x40 = 0x0031 and
  0x58 = 0xBCFD.

Digital audio runs over I2S0 with the HR_C6000 as master (U): a 512 kHz bit clock, an 8 kHz frame sync one bit early,
two 32-bit words a frame, MSB first, the 16-bit sample in the low half of each word. The K22F's receiver takes the
clocks and the transmitter runs synchronous to it. DMA channel 0 (DMAMUX source 12) drains the receiver and channel 1
(source 13) fills the transmitter (`platform/k22f/i2s.c`). I2S0 is on PTA12, PTA14, PTA15 and PTA16, all ALT6 (S): PTA16
frame sync, PTA14 bit clock, PTA12 and PTA15 data. The alternative pin set on PTC1, PTC5..PTC7 is not used; PTC5 and
PTC6 are the audio muxes and PTC7 an HR_C6000 interrupt.

Each ring is 320 halfwords (160 frames, 20 ms) with an interrupt at half and full. Receive keeps slot 0; transmit
writes the mono sample into both slots (`boards/gd77/pcm_gd77.c`). Two halves make one 160-sample block, handed to
the core through `hal_audio` from an audio task, as on the DM-1701. A block the task hasn't taken when the next one
completes is dropped and counted; a transmit half with no block is sent as silence. The stream start waits up to
25 ms for the first half and fails if none comes.

## 9. User interface hardware

### 9.1 Keys

The matrix reads as 4 driven lines (PTC0..PTC3) by 5 read lines (PTB19..PTB23).

| Driven | PTB19 | PTB20 | PTB21 | PTB22 | PTB23 |
|---|---|---|---|---|---|
| PTC0 | 1 | 2 | 3 | green (nav A) | right (nav E) |
| PTC1 | 4 | 5 | 6 | up (nav B) | left (nav F) |
| PTC2 | 7 | 8 | 9 | down (nav C) | |
| PTC3 | * | 0 | # | red (nav D) | |

Every position is S. The read lines have internal pull-ups; the driven lines are inputs without a pull at rest, and
each is made an output and driven low in turn. The board's key map (`boards/gd77/keymap_gd77.h`) follows this table:
A select, B up, C down, D back, E right, F left. The scan drives one line low at a time, waits 5 µs and reads the rows; a change
counts after two equal scans 10 ms apart. The diagnostics page shows the raw bits (`keys`): bit = column x 5 + row,
direct keys at bits 20 to 23.

| Direct key | Pin | Provisional role | Tag |
|---|---|---|---|
| Side key 1 | PTB1 | monitor | S |
| Side key 2 | PTB9 | talk target; held: scan | S |
| Orange top key | PTA2 | power level; held: emergency where it is built, else speak status | S |
| PTT | PTA1 | PTT | S |

All four read low when pressed (S). The pins and levels are S; the roles are RadioFoundry's choice. Another firmware
sets no pull on these pins and changes only their mux, so their pulls are the PCR's reset values (I: on the K22F,
PTA1 and PTA2 start as debug pins with pull-ups) or external.

### 9.2 Power, battery, LEDs

PTE26 holds power. The power knob switch on PTA13 reads low while on; three high polls in a row start the shutdown
(U; S: another firmware reads high as off). The battery reading takes ADC0_DP1 (channel 1) (S). Another firmware
scales it as 416 counts per volt of battery, single-ended at the ADC's default resolution (S); at 12 bits and a 3.3 V
reference that is a divider close to 3:1 (I). The board sets no low-battery thresholds yet. ADC0_DP3 (channel 3) is the
microphone level used for VOX, and channel 26 the internal temperature sensor (S); DP2 is not used.

LEDs (S): green on PTB18, red on PTC14, both high = on, both off at start, as the code drives them. The power-off sequence is in 15.3.

## 10. Update path and image packaging

Holding both side keys at power-on starts the radio's update mode (U). `make BOARD=gd77` produces the raw application
image (`rfoundry_gd77.bin`, linked for flash 0x4000) with its `.elf` and `.map`, and, with a stock firmware file in
`codecs/`, `rfoundry_gd77_codec.bin`: the same image with the codec merged in (`tools/k22f_codec.py`), a flat image from
flash 0x4000 up to 0x7B780, the codec descriptor's end. The radio's loader takes an update file over USB HID: rfoundry
and the web flasher write the image into a copy of an update file the user supplies and send it
([update-gd77.md](update-gd77.md)). Run on a radio (2026-12-03, rfoundry with a stock V4.3.6 file): a stock radio took
RadioFoundry this way, and the stock file went back the same way.

A radio already running an RadioFoundry build with `CONFIG_STUB_ENTRY=y` can be updated without update mode, through the K22F
flash stub (section 16): `stub/stubtool.py PORT --rfoundry-enter --write-app rfoundry_gd77_codec.bin` (or the
plain `rfoundry_gd77.bin`, which keeps the codec in place). It writes only the 2 KB sectors that changed, never below 0x4000
or the last sector, and backs up or restores the whole flash and the SPI NOR above its first megabyte. Run on a radio
(2026-12-03): a program flash backup (1 s), an install of 158 changed sectors (8 s, CRC verified) and a reset into the
new build. `rfoundry flash IMAGE --board gd77` takes this route on its own when RadioFoundry is on USB.

## 11. Open items

Each needs a radio on the bench.

| Item | Readings | How to settle it |
|---|---|---|
| PTA13 | power knob switch, low = on (R); another firmware agrees (S) | settled |
| I2S0 pins | S: PTA12, PTA14..PTA16 on ALT6; the PTC set is not used (8) | probe the bit clock to confirm |
| Reference clock | 12.288 MHz external clock on EXTAL0 (section 2.2); another firmware also uses 12.288 MHz but starts OSC0 in oscillator mode (2.2) | measure EXTAL0; the `clk` diagnostics line shows `pll` once the PLL locks |
| LED pins | S: green PTB18, red PTC14, high = on; PTC5 / PTC6 are audio muxes (8, 9.2) | drive each and look |
| PTT, side keys, top key | S: PTA1, PTB1, PTB9, PTA2, low = pressed (9.1) | the `keys` diagnostics line |
| Navigation keys | S: green, up, down, red, right, left at nav A..F (9.1); the key map needs changing | the `keys` diagnostics line |
| PTE0 / PTE1 | S: PTE0 reset, PTE1 power-down (5.2) | the HR_C6000 answering (`c6000 ok`) |
| K22F package | 100-pin class, suffix unknown | read the part marking |
| Battery divider | S: channel 1, 416 counts per volt (9.2) | measure the pack against the raw reading (`bat raw`) |
| Data flash chip select | S: PTA19, driven low to select, driven high and released to deselect | the `nor` diagnostics line shows a JEDEC ID |
| Transmit path | S: no TX enable line (PTA17 unused); PA lines PTE2 / PTE3, RX pre-amps PTC15 / PTC13, DAC0 as in 5.4 and 5.5 | with the radio on a dummy load, after the receive path works |
| Microphone input | MIC_P (0xE0 bit 1) or LINEIN1; S: PTC6 high routes the microphone to MIC_P (8) | speak into the microphone with the `pcm` line running; compare levels |
| Voice port | SPI1 on PTB10, PTB11, PTB16, PTB17 (S: pins and ALT2) | the `vp` count on the diagnostics page stays 0 during DMR receive |
| Time slot edges | S: PTC18 interrupts on the falling edge only (5.3) | the `ts` counts: one per 30 ms |
| Bus pin mux (4.2) | S: I2C0 on PTE24 / PTE25 ALT5 and PTB2 / PTB3 ALT2, SPI0 PCS0 on PTD0, FTM0 channel 3 on PTC4 ALT4 | try one |
| Backlight PWM (4.2, 7) | S: FTM0 channel 3 on PTC4 ALT4, high-true (7.1) | `GD77_BACKLIGHT_PWM=1` |
| Speaker amplifier, audio muxes | S: PTB0 high = on; PTC5 and PTC6 as in 8 | a beep and FM receive with each setting |
| Display init | S: 0xE2 first, no regulator ratio, contrast 0x05-0x1E (7.1) | try that init on the blank panel |
| HSRUN target (2.2) | 95.232 MHz in HSRUN | `GD77_CLOCK_TARGET=1`: `board.clk.hsrun=1` and the core clock in the board view (14) |
| USB clock (13) | IRC48M with clock recovery | enumeration, then `board.usb.trim_error=0` |
| Crash record (15.4) | kept across a reset in SRAM_U | a test crash (`rfoundry_debug.py crash test`) and the record shown after the restart |
| Data flash size | S: stock 8 Mbit (1 MB, ID 0x40 0x14); RadioFoundry needs 2 MB for its areas (6.2), so a stock radio gets no map | the `nor` diagnostics line's JEDEC ID; decide where a 1 MB radio keeps its settings |
| EEPROM | 24C512 class at 0x50 | the `eep` diagnostics line |
| Calibration blocks | S: data flash 0x08F000 (UHF) and 0x08F070 (VHF), not EEPROM 0x7C00 / 0x7C70 (6.4) | move the loader, then the `cal` diagnostics line shows `oo` |
| Calibration fields | the field table in 6.4: power flag 0 = low, sub-index 0 = 25 kHz, +4 = TX range, +0 = RX range; ids 0x31, 0x42, 0x44 and byte 2 of 0x51 unused | with a factory block loaded, compare the AT1846S and HR_C6000 registers and DAC0 with the table at each power level and bandwidth, then measure power and deviation on a dummy load |
| Calibration values | real value ranges; whether the RX range always equals the TX range | read the blocks of several factory radios (data flash 0x08F000-0x08F0DF) |

## 12. Bring-up status

| Area | State |
|---|---|
| SoC: start-up, vector table, clocks, SysTick, GPIO / PORT, DSPI, PIT, ADC, DAC, watchdog off | written, builds |
| SoC: I2S0 with DMA | written, started by the board's audio stream |
| SoC: flash self-programming (15.1) | written, host tested (window, command object), unverified |
| SoC: I2C controller, DSPI chip select, FTM PWM (4.1) | written, off by default, unverified |
| SoC: HSRUN target, RUN step, crash capture (2.2, 15) | written, target off by default, unverified |
| Display, keys, power hold, power switch, backlight, LEDs | written, unverified |
| FM receive (AT1846S, HR_C6000 FM path) | written, unverified |
| Audio: PCM stream, speaker amplifier, beeps (8) | written, host tested (framing), unverified |
| AT1846S profile, RF switching order, DAC0 ramp (5.1, 5.5) | written, host tested, unverified |
| Transmit (FM and DMR) | FM keyed on a radio at low power (power and deviation unmeasured); DMR untested; P25 conventional keyed on a radio (2026-12-04: voice heard on another radio, low power): the air session keys the RF through the DMR arming and switch (`tx()` in DMR mode, `gd77_rf_dmr_switch`); P25 trunked transmit off (`CONFIG_P25_TRUNK_TX=n`) |
| DMR receive (interrupts, slot engine, voice port) | written, unverified |
| DMR voice codec (5.6) | the radio's own codec run in place, merged on the user's machine ([codec-gd77.md](codec-gd77.md)); host checked, unverified |
| Storage: settings and codeplug on the data flash (6.2), EEPROM read only (6.3) | written, host tested, unverified |
| Factory calibration: both blocks loaded and checked, converted and applied (6.4) | written, host tested, unverified |
| USB serial: host link, debug link, board view (13, 14) | written, unverified; the network adapter off |
| Update image packaging and flashing (rfoundry, web flasher) | rfoundry run on a radio, update mode and the stub; the web flasher unverified |
| Flash stub entry and the K22F stub (10, 16) | written, host tested, unverified; `CONFIG_STUB_ENTRY` on by default |

## 13. USB

The K22F's full-speed USB controller in device mode on its dedicated USB0_DP / USB0_DM pins (U), driven by TinyUSB's
buffer descriptor table driver (`portable/chipidea/ci_fs`) behind the repository's USB device layer
(`drivers/usb`), as on the STM32 radios.

| Item | Value | Tag |
|---|---|---|
| Clock | IRC48M, the internal 48 MHz oscillator, as the USB clock (SIM_SOPT2 PLLFLLSEL = 3, USBSRC = 1, CLKDIV2 = 0); the controller's clock recovery trims it to the host's start-of-frame packets, and starts again from the factory trim with the coarse search at every bus reset (CLK_RECOVER_CTRL = 0xE0). Without that, a radio started without the cable, or with it pulled, never enumerated when it was plugged in: the trim had run off with no frames to follow (R, 2026-12-04: both now reconnect). No PLL plan gives 48 MHz | R |
| Regulator | the controller's regulator on (SIM_SOPT1 USBREGEN, after SOPT1CFG URWE) | U |
| Interrupt | USB0 (IRQ 53) at priority 6 | U |
| Identity | 1FC9:0094 serial, 1FC9:0096 network, the same as the other RadioFoundry radios with USB; product "GD-77"; serial number: the low 96 bits of the chip's unique ID as 24 hex digits | |
| Personality | CDC-ACM: the host link (`core/hostlink`), with the open-firmware CPS, and the debug link on it. The network adapter (CDC-NCM) is off in this build | |
| Endpoints | interrupt IN 0x82 (8 bytes), bulk OUT 0x01 / IN 0x81 (64 bytes), control 64 bytes | |

The selector the USB clock uses (PLLFLLSEL) also feeds the I2S master clock, which this radio doesn't use: the
HR_C6000 drives the I2S clocks (section 8). The clock switch at start-up leaves the selector alone once USB has it.
The radio's own update mode (section 10) is a different USB device, from the bootloader.

## 14. Debug link board view

The debug link's `board` view section ([debuglink.md](debuglink.md) 3.7, section 23) carries the readings a first
session on a radio needs, read without side effects. `boards/gd77/hil/test_gd77.py` checks them.

| Key | Value |
|---|---|
| `board.clk.core_hz`, `board.clk.bus_hz` | the clocks now |
| `board.clk.source` | `pll`, or `fll` after a fallback |
| `board.clk.hsrun`, `board.clk.stepped_down` | HSRUN mode; in the RUN step of 15.1 |
| `board.reset.cause`, `board.reset.srs` | the last reset's source by name (`por`, `pin`, `sw`, `wdog`, `lockup`, ...), RCM_SRS0 \| RCM_SRS1 << 8 |
| `board.chip.sdid`, `board.chip.flash_kb` | SIM_SDID; the program flash size from SIM_FCFG1 |
| `board.pins.a` .. `board.pins.e` | each port's input data register (GPIO_PDIR): the level of every digital pin |
| `board.keys.raw` | the raw key bits of 9.1 |
| `board.adc.dp1` .. `board.adc.dp3` | the last ADC0 readings of DP1 (battery candidate), DP2, DP3; 65535 = none yet |
| `board.chip.at1846s` | `ok:<reg 0x00>` or `none:` |
| `board.chip.hrc6000`, `board.chip.eeprom` | `ok` or `none` |
| `board.chip.nor_jedec` | the data flash's JEDEC ID, 0 = no answer |
| `board.bus.i2c_a`, `i2c_b`, `nor`, `lcd`, `c6000` | `soft` or `hw`, then the bus state (`ok`, `refused`, `not_implemented`, ...) |
| `board.i2c0.errors` | failed I2C0 transactions |
| `board.usb.trim_error` | the clock recovery ran out of trim range |
| `board.backlight.pwm` | the backlight runs on the FTM channel |

Chip registers (`rfoundry_debug.py reg CHIP REG [VALUE]`, [debuglink.md](debuglink.md) 3.24, `board.chip_reg`): chip 0
is the AT1846S, page 0, registers 0x00-0x7E; chip 1 is the HR_C6000, pages 1 and 4. A write goes straight to the chip
and the driver's next set-up overwrites it.

## 15. System

### 15.1 Flash self-programming

`platform/k22f/ftfa.c`: erase a 2 KB sector (FTFA command 0x09) and program longwords (0x06). The window is
0x4000..0x7F7FF: the bootloader below 0x4000 (with the flash configuration field at 0x400) and the last sector
(6.1) are refused (`ftfa_math.h`, host test `k22fSystemTest`). The command loop runs from RAM (`.ramfunc`, copied with
`.data`) with interrupts off, since the flash can't be read while a command runs. Waits are bounded by the cycle
counter: 300 ms for an erase, 5 ms for a longword. The flash cache and prefetch buffer are invalidated after each
command. The flash controller doesn't run commands in HSRUN, so around each one an HSRUN plan steps down to RUN: the
core drops to the bus clock (47.616 MHz) and the bus, flash and peripheral clocks stay as they are. Nothing in this
build calls the API yet; it is for an update path and the radio's data sector, both open.

### 15.2 Watchdog and standby

The watchdog is switched off at start-up and stays off, as on the other RadioFoundry radios: the debug link, flash commands
and bring-up waits block for long stretches, and a watchdog would need a policy for the whole tree first. Standby is
the same RUN step as 15.1 (the core at the bus clock, no peripheral change); no core hook calls it yet. Wait and stop
modes aren't used: the cycle counter the millisecond clock runs on doesn't count while the core sleeps.

### 15.3 Power off

The core saves and drops the power hold (PTE26). With the knob switch off (PTA13 high) the supply should go; if the
radio still runs 500 ms later, it resets, so it comes back in its start-up state instead of staying dark. When this
start was already a software reset, it doesn't reset again: it stays down and dark until the knob turns it on. With the
knob on (auto power off), the core carries on and says so. (U)

### 15.4 Reset cause and crash log

The reset cause is read at start-up from RCM_SRS0 and RCM_SRS1 and named in the board view (14) and on the
diagnostics page (`rst`). The crash log ([crash-log.md](crash-log.md)) is on: the Cortex-M4 fault capture
(`platform/k22f/crash_k22f.c`) keeps the record in `.crash_noinit` in SRAM_U, which start-up doesn't clear. The K22F has
no backup RAM; the bootloader runs between the reset and the next start and may use that RAM (U). The record's CRC
decides: a record it overwrote is ignored, never shown wrong.

## 16. Flash stub

The K22F flash stub ([stub-k22f.md](stub-k22f.md)) installs builds and backs up the flash through a running RadioFoundry. This
section holds the GD-77's profile: `boards/gd77/board.toml` `[flash.stub]`, read by `stub/k22stub.py` `BOARDS`.
`tests/host/k22stub_wire_check.py` checks it against `memory.ld`, `board.mk`, `pins.h` and `storage_gd77.h`.
Run on a radio (2026-12-03): backup, install and reset (section 10).

| Profile key | Value | Source |
|---|---|---|
| `id` | 1 | |
| `owned` | 0x4000..0x55D00: what a plain build replaces | 6.1 |
| `codec`, `codec_image_end` | 0x55D00..0x7B800; a merged image ends at 0x7B780 (the descriptor's end) | [codec-gd77.md](codec-gd77.md) |
| `app_end` | 0x7F800: the last sector (radio data) is never written | 6.1 |
| `spi` | NOR on PTE5 (SCK), PTE4 (MOSI), PTE6 (MISO), chip select PTA19, released to its pull-up when idle (the pin is also XTAL0) | 3.1, 6.2 |
| `spi_floor` | 0x100000: the first megabyte is the radio's own data, kept read only | 6.2 |

The board record (hex): `01 01 01 01 00004000 0007F800 00100000 85 84 86 13 00000000`.

The stub never writes below 0x4000 (the radio's loader) or the last sector 0x7F800. Sector 171 (0x55800) holds both
the application's end and the codec's start: the tool reads it back, saves it to the backup directory and keeps the
codec bytes. `--board gd77` selects the profile with `--attach`; with `--rfoundry-enter` the VERSION reply names it.

Open: whether the radio's loader checks anything at 0x4000 besides the stack pointer and reset vector.
