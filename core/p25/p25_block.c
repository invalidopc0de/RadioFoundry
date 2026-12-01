// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 blocks and their CRCs (p25_block.h, docs/spec/p25-data.md 2). Clause numbers are TIA-102.BAAA-B's.
#include "../config.h"
#if CONFIG_P25	// the whole file
#include "p25_block.h"

#include "../fec/trellis.h"

#define SS_EVERY	35	// information dibits between two status symbols
#define BLOCK_AT	112	// information bit of the first block: frame sync 48 + NID 64
#define BLOCK_BITS	(2 * P25_BLOCK_SYMS)

// ── Geometry ──
// Information dibits to symbols: a status symbol after every 35
static uint16_t dibits_syms(uint16_t d)
{
	return d ? (uint16_t)(d + (d - 1) / SS_EVERY) : 0;
}

uint16_t p25_blocks_syms(uint8_t n)
{
	// Null bits fill the unit up to the next status symbol, which belongs to it (7.2.4)
	uint16_t d = (uint16_t)(BLOCK_AT / 2 + n * P25_BLOCK_SYMS);

	d = (uint16_t)((d + SS_EVERY - 1) / SS_EVERY * SS_EVERY);
	return (uint16_t)(d + d / SS_EVERY);
}

uint16_t p25_block_end_sym(uint8_t k)
{
	return dibits_syms((uint16_t)(BLOCK_AT / 2 + (k + 1) * P25_BLOCK_SYMS));
}

uint16_t p25_block_start_sym(uint8_t k)
{
	uint16_t d = (uint16_t)(BLOCK_AT / 2 + k * P25_BLOCK_SYMS);	// dibits before the block's first

	return (uint16_t)(d + d / SS_EVERY);
}

// ── Trellis: octets to the coder's symbols and back ──
// Rate 1/2 takes dibits, rate 3/4 tribits, each the next bits of the octets, first bit first (6.1)
static void to_syms(const uint8_t *blk, bool rate34, uint8_t in[FEC_TRELLIS_IN])
{
	unsigned w = rate34 ? 3 : 2;

	for (unsigned i = 0; i < FEC_TRELLIS_IN; i++) {
		uint8_t v = 0;

		for (unsigned b = 0; b < w; b++) {
			unsigned bit = i * w + b;

			v = (uint8_t)(v << 1 | ((blk[bit >> 3] >> (7 - (bit & 7))) & 1));
		}
		in[i] = v;
	}
}

static void from_syms(const uint8_t out[FEC_TRELLIS_IN], bool rate34, uint8_t *blk)
{
	unsigned w = rate34 ? 3 : 2, n = rate34 ? P25_BLOCK34_BYTES : P25_BLOCK_BYTES;

	for (unsigned i = 0; i < n; i++)
		blk[i] = 0;
	for (unsigned i = 0; i < FEC_TRELLIS_IN; i++)
		for (unsigned b = 0; b < w; b++) {
			unsigned bit = i * w + b;

			if ((out[i] >> (w - 1 - b)) & 1)
				blk[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));
		}
}

int p25_block_dibits_decode(const uint8_t dibits[P25_BLOCK_SYMS], bool rate34, uint8_t *blk)
{
	uint8_t out[FEC_TRELLIS_IN];
	int errs = fec_trellis_decode(rate34 ? FEC_TRELLIS_3_4 : FEC_TRELLIS_HALF, dibits, out);

	from_syms(out, rate34, blk);
	return errs;
}

void p25_block_dibits_encode(const uint8_t *blk, bool rate34, uint8_t dibits[P25_BLOCK_SYMS])
{
	uint8_t in[FEC_TRELLIS_IN];

	to_syms(blk, rate34, in);
	fec_trellis_encode(rate34 ? FEC_TRELLIS_3_4 : FEC_TRELLIS_HALF, in, dibits);
}

// ── Blocks in a unit ──
int p25_block_decode(const uint8_t *unit, uint8_t k, uint8_t blk[P25_BLOCK_BYTES])
{
	uint8_t in[P25_BLOCK_SYMS];
	uint16_t at = (uint16_t)(BLOCK_AT + k * BLOCK_BITS);

	for (unsigned i = 0; i < P25_BLOCK_SYMS; i++)
		in[i] = (uint8_t)p25_bits_get(unit, (uint16_t)(at + 2 * i), 2);
	return p25_block_dibits_decode(in, false, blk);
}

int p25_block_get(const uint8_t *unit, uint8_t k, uint8_t blk[P25_BLOCK_BYTES])
{
	int errs = p25_block_decode(unit, k, blk);

	if (p25_tsbk_crc(blk) != (uint16_t)(blk[10] << 8 | blk[11]))
		return -1;
	return errs;
}

void p25_block_put(uint8_t *unit, uint8_t k, const uint8_t blk[P25_BLOCK_BYTES])
{
	uint8_t out[P25_BLOCK_SYMS];
	uint16_t at = (uint16_t)(BLOCK_AT + k * BLOCK_BITS);

	p25_block_dibits_encode(blk, false, out);
	for (unsigned i = 0; i < P25_BLOCK_SYMS; i++)
		p25_bits_put(unit, (uint16_t)(at + 2 * i), 2, out[i]);
}

// ── CRCs ──
// Header (5.2): CRC-CCITT x^16 + x^12 + x^5 + 1 over the first 80 bits, register from 0, the remainder inverted
uint16_t p25_tsbk_crc(const uint8_t blk[P25_BLOCK_BYTES])
{
	uint16_t r = 0;

	for (unsigned i = 0; i < 10; i++) {
		r ^= (uint16_t)(blk[i] << 8);
		for (unsigned b = 0; b < 8; b++)
			r = (uint16_t)((r & 0x8000) ? (r << 1) ^ 0x1021 : r << 1);
	}
	return (uint16_t)~r;
}

void p25_tsbk_seal(uint8_t blk[P25_BLOCK_BYTES])
{
	uint16_t c = p25_tsbk_crc(blk);

	blk[10] = (uint8_t)(c >> 8);
	blk[11] = (uint8_t)c;
}

// Packet (5.3.3): GM(x) = 0x04C11DB7, most significant bit first, from zero; the remainder inverted (IM(x))
uint32_t p25_packet_crc(const uint8_t *b, unsigned n)
{
	uint32_t crc = 0;

	for (unsigned i = 0; i < n; i++) {
		crc ^= (uint32_t)b[i] << 24;
		for (unsigned k = 0; k < 8; k++)
			crc = crc & 0x80000000u ? crc << 1 ^ 0x04C11DB7u : crc << 1;
	}
	return ~crc;
}

// Confirmed data block (5.4.2): G9(x) = x^9 + x^6 + x^4 + x^3 + 1 over 135 bits, the serial number's first; the
// remainder inverted (I9(x), all nine bits)
uint16_t p25_crc9(uint8_t serial, const uint8_t data[16])
{
	uint16_t r = 0;

	for (unsigned i = 0; i < 135; i++) {
		unsigned bit = i < 7 ? (serial >> (6 - i)) & 1 : (data[(i - 7) >> 3] >> (7 - ((i - 7) & 7))) & 1;

		bit ^= (r >> 8) & 1;
		r = (uint16_t)((r << 1) & 0x1FF);
		if (bit)
			r ^= 0x059;	// x^6 + x^4 + x^3 + 1
	}
	return (uint16_t)(~r & 0x1FF);
}

#endif
