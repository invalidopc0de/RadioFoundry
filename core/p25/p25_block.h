// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 blocks (docs/spec/p25-data.md 2): the trellis-coded blocks behind the NID of a trunking signaling unit (TSDU)
// and a packet (PDU), where they sit in the unit, and the CRCs their contents carry. Shared by trunking signaling
// (p25_tsbk.h) and packet data (p25_pdu.h). Clause numbers are TIA-102.BAAA-B's. No RTOS or board call.
#ifndef RFOUNDRY_P25_BLOCK_H
#define RFOUNDRY_P25_BLOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "p25.h"

#define P25_BLOCK_BYTES		12	// a rate 1/2 block: 96 bits (a header, a TSBK, an unconfirmed data block)
#define P25_BLOCK34_BYTES	18	// a rate 3/4 block: 144 bits (a confirmed data block: serial, CRC-9, 16 octets)
#define P25_BLOCK_SYMS		98	// either rate on air, status symbols not counted

// A unit of n blocks in symbols, status symbols included: the frame sync, NID and blocks, filled up with null bits to
// the next status symbol (one block 180, two 288, three 360). The symbols it takes to hold block k (from 0)
uint16_t p25_blocks_syms(uint8_t n);
uint16_t p25_block_end_sym(uint8_t k);
// The symbol of a unit where block k starts (its first dibit; a status symbol may come before it)
uint16_t p25_block_start_sym(uint8_t k);

// Block k of a unit: trellis decoded into blk. Returns the code bits corrected (0 clean) when the header CRC holds,
// -1 when it fails (blk is written either way: a TSDU's last block flag is the best guess there is)
int p25_block_get(const uint8_t *unit, uint8_t k, uint8_t blk[P25_BLOCK_BYTES]);
// Block k at rate 1/2 trellis decoded into blk without a CRC check (a packet's data block): the code bits corrected
int p25_block_decode(const uint8_t *unit, uint8_t k, uint8_t blk[P25_BLOCK_BYTES]);
// blk to block k of a unit begun with p25_unit_begin, rate 1/2
void p25_block_put(uint8_t *unit, uint8_t k, const uint8_t blk[P25_BLOCK_BYTES]);

// The same on a block's 98 dibits alone, one per byte in air order (a packet decoded as it streams in, p25_pdu.h).
// rate34: the rate 3/4 code and P25_BLOCK34_BYTES, else rate 1/2 and P25_BLOCK_BYTES
int p25_block_dibits_decode(const uint8_t dibits[P25_BLOCK_SYMS], bool rate34, uint8_t *blk);
void p25_block_dibits_encode(const uint8_t *blk, bool rate34, uint8_t dibits[P25_BLOCK_SYMS]);

// The CRC-CCITT of a header block's first ten octets (5.2); p25_tsbk_seal sets it in octets 10 and 11
uint16_t p25_tsbk_crc(const uint8_t blk[P25_BLOCK_BYTES]);
void p25_tsbk_seal(uint8_t blk[P25_BLOCK_BYTES]);
// The packet CRC-32 of n octets (5.3.3)
uint32_t p25_packet_crc(const uint8_t *b, unsigned n);
// The CRC-9 of a confirmed data block (5.4.2): the serial number's 7 bits, then the 16 octets of data
uint16_t p25_crc9(uint8_t serial, const uint8_t data[16]);

#endif
