<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 standards audit (e6fb4f3)

An audit of the P25 implementation at commit e6fb4f3 (branch `feat/p25-text`) against the TIA-102 standards. Done by
reading the code next to the standards; nothing was run on a radio. Clause numbers below are the standards'.

Standards used: BAAA-B (FDMA common air interface), BAAC-D (reserved values), BAAD-B (conventional procedures),
BAED-A (packet data link control), BAEB-C (IP data bearer), BAJB-B (Tier 1 location), AABB-B (control channel
formats), AABC-E (control channel messages), AABD-B (trunking procedures), AABF-D (link control words).

Files: `core/p25/*`, `core/fec/{bch63,golay,hamming,rs63,gf64,trellis}.c`, `core/radio/radio_p25.c`,
`docs/spec/p25*.md`.

Not audited: the IMBE vocoder against BABA (only the claims in the spec docs), AABD-B addenda 1 and 2 (location on
PTT, user alias: optional features not written here), encryption and Phase 2 (not written).

Severity:
- **High**: the radio can transmit where or how it must not.
- **Medium**: a "shall" not met, which a system or another radio can notice.
- **Low**: differs from the standard with little effect.
- **Doc**: a comment or spec doc to update.

## Status (2026-12-03, branch `fix/p25-spec-audit`)

The findings below are as written at e6fb4f3. Every one is now fixed, fixed in part, deferred with its reason
(Deferred, below) or closed as a note; each fix has the host test named in the table. The host tests, the bench tools
and the DM-32UV build pass; `tools/ci.sh`'s firmware matrix was not finished: two builds overflow (the DM-1701's
default build RAM by 1,556 bytes, the MD-UV380's maximal build flash by 8,556), not yet checked against the base
branch. Run on a radio since: receive only on a live UHF trunked system, where calls the radio had missed were
heard after the receive-side fixes (T-2, R-1, R-3, R-4). The transmit-side fixes have not run against a live system.

| Finding | Status | Test |
|---|---|---|
| T-1 | fixed: "no offset" kept from the parse (`p25_iden_air_t.no_off`), the identifier then gives no inbound frequency; a zero offset is made with the sign clear | `p25TrunkTest` (parse and make of `$000`, `$100`, `$0000`, `$2000`; no send on a "no offset" identifier) |
| T-2 | fixed: channel (R) kept from every explicit form; the explicit group and unit to unit grants decoded (`p25_mbt_msg`); the control channel's and the grant's inbound side from channel (R) unless `$FFFF`; registration tried again once an inbound frequency becomes known (it stayed NO_TX) | `p25TrunkTest` (layouts of `0x03`, `0x29`, the four multi-block messages by hand and both ways; `testExplicitSite`: register, affiliate and talk on a site with no offset) |
| R-7, R-8, E-1 | fixed with T-2 | `p25TrunkTest` |
| T-4 | fixed: the voice request carries `$04` (`P25_SVC_DEFAULT`) | `p25TrunkTest` testAccess |
| T-5 | fixed: `ACK_RSP_FNE` decoded (`P25_TSBK_ACK`); for the request in hand it stops the sends, the answer waited for 5 s | `p25TrunkTest` (layout by hand; testAccess) |
| T-6 | fixed: TRFSS_RSP 500 ms, a random wait up to 188 ms, 5 sends; then the control channel left for a hunt, a registration's backoff kept | `p25TrunkTest` testAccess (spacing of every resend) |
| T-7 | fixed: REG_FAIL registers (affiliation next); REG_DENY moves to another control channel when there is one; REG_REFUSED final | `p25TrunkTest` testRegAnswers |
| T-3 | deferred: the hardware path can't meet it (below) | |
| R-1 | fixed: with any NAC configured, the NAC the control channel was acquired on is held; other NACs' blocks, voice units and link control are ignored | `p25TrunkTest` testFollowRules |
| R-2 | deferred: a live capture first (below) | |
| R-3 | fixed: class `$00` forgets a learned channel; an adjacent site with C or F is not learned. Not done: dropping every learned channel on a new control channel (they are the hunt list) | `p25TrunkTest` testFollowRules |
| R-4 | fixed: another service, another group, or a unit to unit call naming no party or none: left; ID 0 and talk group 0 ignored. Not done: leaving on the error rate | `p25TrunkTest` testFollowRules |
| T-8 | fixed: the working unit ID from the registration answer is the address of later requests and of answers to us | `p25TrunkTest` testWorkingIds |
| T-9 | fixed: the announcement group from the affiliation answer is followed; AFF_FAIL taken as affiliated; AFF_DENY (group 0 too) hunts when there is another control channel | `p25TrunkTest` testWorkingIds |
| T-10 | fixed: another site of the system registered on gets the location registration (working IDs in the same LRA, the unit ID in a new one) | `p25TrunkTest` testWorkingIds, testAccess |
| T-11 | fixed: the registration command and the affiliation query, on the control channel and in a voice channel's link control | `p25TrunkTest` testWorkingIds |
| T-12 | deferred: the radio core leaves at once (below); the request and its acknowledgement are built and decoded | `p25TrunkTest` (layouts) |
| C-1 | fixed: polite access as DMR's, from the status symbols received (`radio_p25_busy`); impolite on talkaround and trunked channels | `radioCoreTestP25` test_p25_polite |
| C-2 | fixed: the monitor key gives Monitor squelch, any NAC and every call (`radio_p25_monitor`) | `radioCoreTestP25` test_p25_monitor |
| C-3 | fixed: the settings never keep a transmit NAC of `$F7E`/`$F7F`, nor a receive NAC of `$F7F` | `radioCoreTestP25` test_p25_polite |
| C-4 | fixed: no radio check to `$FFFFFC` | `p25SdTest` |
| C-5 | fixed: before the algorithm is known, the link control's protected bit marks the call encrypted (`p25_call_enc`) | `p25Test` testCallLayer |
| D-1 | fixed: a unit takes a packet's LLID as a destination only with I/O set; a confirmed packet to everyone is taken unanswered | `p25LlcTest` test_qualify |
| R-6 | fixed in part: after our transmission the voice channel is kept through the call's hang time, so a reply is heard. The continuation stays the control channel method, which AABD-B 4.2.1.2.1 has every RFSS support; following the R bit is a "should" for FDMA, not done | `p25TrunkTest` testAccess, `radioCoreTestP25T` |
| T-13, R-5 | notes, nothing to fix: the WUID validity timer is optional for a home unit; the timers are inside table 17-1's limits | |
| F-1 | fixed: BAAA-A clause and table numbers in `core/p25`, `core/fec` and `docs/spec/p25.md` changed to BAAA-B's | |
| F-2 | fixed: `docs/spec/p25-trunking.md` 9 now lists only the departures and open points, its sources the standards | |
| F-3 | fixed: the Aeroflex citation and the "unverified"/"unconfirmed" notes replaced by the standards' clauses | |

### Deferred

**T-3** (slotted inbound access). On the HR_C7000 the air provider transmits in the chip's 30 ms slots (144 symbols)
from its free-running slot timer, which the provider can't move (`slot_slew` is NULL), and it keys the PA one idle slot
before the first chunk: keyed later, the carrier sat about 3 kHz off the channel until the first symbols
(`hrc6000_air.c`). So a request has 30 ms of carrier ahead of it whatever its alignment, where AABD-B 4.1.2.1 wants
under half power until THEAD (2.0-4.15 ms at 37.5 ms slots), and received times are good to about 2 ms
(`HRC7000_AIR_TIME_US`), as wide as that window. What would still be possible: find the site's `%11` status symbols
and pad the first chunk so the frame sync falls near a boundary, about 2 ms either way, the early carrier remaining.
AABD-B 4.1.1.2 lets a subscriber too slow for the slot operate, overflowing it. Transmit side only; worth doing with
a provider that can start a burst at a given symbol time.

**T-12** (de-registration). `air_stop()` in the radio core closes the engine at once, and every path that takes the
modem calls it: another channel or mode, the bench, power off. A de-registration request needs the transmitter keyed
once more on the control channel's inbound frequency before that, which means holding all of those paths for a burst
(about 40 ms plus keying): a new state in the radio core. The site's WUID validity timer (AABD-B 6.6) clears a unit
that never de-registers.

**R-2** (a network status naming another control channel). AABD-B 12.1 has the subscriber hunt to the channel a
`NET_STS_BCST` names when it isn't the frequency it is on. On a secondary control channel the broadcast names the
primary, so done as written the radio would leave every secondary. A capture of a site with secondary control
channels settles what the broadcast names there.

## Checked and correct

| Area | Checked against |
|---|---|
| Frame sync, status symbol placement, data unit lengths, LDU field positions | BAAA-B 7.2-7.4, the annex symbol map |
| NID: BCH(63,16) and the parity bit (row by row against the generator matrix), DUID P column | BAAA-B 7.5, table 19; BAAC-D table 9 |
| Hamming (10,6) and (15,11), Golay (24,12) and (18,6), low speed data (16,8) tables | BAAA-B tables 2-4 |
| Reed-Solomon generators (36,20), (24,12), (24,16) and GF(64) | BAAA-B 4.9 |
| Voice: interleave (all 72 symbols, by script), PN scrambler | BAAA-B 4.3, table 1 |
| Trellis: rate 1/2 and 3/4 state tables, constellation to dibits, interleaver | BAAA-B tables 12-14, 20 |
| Packets: header CRC-CCITT, packet CRC-32, CRC-9 bit order, header and response layouts, SACK flag order, pads, enhanced addressing second headers | BAAA-B 5 |
| Link control procedures: TXMAX 4, TRETRY 2 s, SYN, FSN wrap 7 to 1, duplicate detection, receiver steps 2.1, 8, 10, SACK fallback | BAED-A 3.2, 3.3 |
| Link control words: group and unit voice, call termination, RFSS and network status (and explicit) | AABF-D 7.3 |
| Abbreviated control channel messages used: grants, updates, identifier updates, status broadcasts, responses, the three inbound requests, the multi-block header and explicit status bodies | AABC-E 4, 6; AABB-B 5.1, 6.1 |
| Radio check and call alert: layouts, TAck 200 ms, TNextAttempt 200 ms, THoldoff 50 ms x (1 + M mod 4), 5 polite retries | BAAD-B 4.2, 8.2, 8.3, 10; AABC-E 2.3.15 |
| Tier 1 location: unconfirmed, enhanced addressing, SAP $30, data header offset 0, 128 octets at most, GGA and $PP25 | BAJB-B 3.2 |
| SCEP: IP datagram on SAP 4, ARP hardware type 33 and fields | BAEB-C 4 |
| Header word and encryption sync of clear voice: MI 0, ALGID $80, KID 0; one simple terminator at the end | BAAA-B 4.2; BAAD-B 2.4 |

## T. Trunking: transmit side and procedures

### T-1 High: "no transmit offset" taken as "same frequency"

`core/p25/p25_tsbk.c` `offset()`, `core/p25/p25_follow.c` `iden_learn()`, `chan_tx_hz()`.

AABC-E 2.3.35, 2.3.36, 2.3.41: the transmit offset field has a reserved value meaning the identifier has no offset and
frequencies come explicitly in each message: `$100` in `IDEN_UP` (sign set, magnitude 0), `$2000` in `IDEN_UP_VU`
and `IDEN_UP_TDMA`. `$000` / `$0000` is a real offset of 0 (same frequency). The parser makes both into 0 and sets
`IDEN_OFF`, so `chan_tx_hz()` returns the receive frequency: inbound requests and voice would go out on the site's
outbound frequency.

Fix: carry "no offset" from the parse (sign set, magnitude 0); `iden_learn()` leaves `IDEN_OFF` clear for it, so the
transmit frequency is unknown (`P25_REG_NO_TX`, `P25_REQ_NO_CHAN`) unless T-2 gives it. Test: an identifier with
`$100` / `$2000` and a grant on it: no transmission; with `$000`: transmit = receive.

### T-2 Medium: explicit channel signaling not supported

`p25_tsbk.c` (`GRP_V_UPDT_EXP`, `SCCB_EXP`), `p25_mbt_net_parse()`, `p25_mbt_status()`, `p25_follow.c`.

AABC-E 2.3.9, 4.2.1.2, 6.2.11.2, 6.2.15.2, 6.2.28: VHF/UHF systems give Channel (T) and Channel (R) in explicit
forms. Channel (R) is dropped everywhere, and the explicit group grant (`GRP_V_CH_GRANT_EXP`, an alternate multi-block
packet) is not parsed. A Channel (R) of `$FFFF` means "use the implicit method". With identifiers that carry no
offset (T-1), Channel (R) is the only source of the inbound frequency. AABC-E 6.2.9: for explicit signaling the
transmit base is the identifier's base, with no offset added.

Fix: keep Channel (R) in the explicit control channel and grant forms, use it for the inbound frequency unless it is
`$FFFF`; parse `GRP_V_CH_GRANT_EXP` as a grant. Test: an explicit site (identifiers with no offset, extended network
status, explicit grant) registers and talks on the right inbound frequencies.

### T-3 Medium: inbound requests not slotted

`p25_follow.c` `acc_tick()`.

AABB-B 3.3, 5.4; AABD-B 4.1.1.2, 4.1.2, 4.1.2.1: the inbound control channel is slotted ALOHA. Slot boundaries are
outbound status symbols set to `%11` (every N-th symbol, N = 5 for 37.5 ms slots, 6 for 45 ms); the others are `%10`.
A subscriber shall learn TSLOT by monitoring and start its request THEAD after a boundary (2.0-4.15 ms at 37.5 ms,
2.0-11.65 ms at 45 ms). Today a request goes after any block heard while the last status symbol isn't busy.

Fix: track the outbound status symbols to find N and the last `%11`; release the burst so the frame sync starts
THEAD after the next boundary. Needs the provider to start a burst at a given symbol time. Test: the follower's
release time against a symbol stream with idle markers every 5 and every 6 microslots.

### T-4 Medium: group voice request with service options $00

`p25_follow.c` `acc_send()` (`m.svc` never set).

AABC-E 2.3.24: priority `%000` is reserved; the default service options are `$04` (priority 4). A site's system
service broadcast gives the lowest request priority it processes (AABC-E 6.2.19). (Link control in our own voice may
keep `$00`: BAAD-B 6.1.1.1 allows nulls there.)

Fix: send `$04`, with E set for an emergency call when that exists. Test: the request block's octet 2.

### T-5 Medium: ACK_RSP_FNE not understood

`p25_tsbk.c` (opcode `$20` not parsed), `p25_follow.c` `acc_block()`.

AABD-B 3.7, 6.4.1.2 d, 6.7.2.2 f, 7.1.2.2 d: an `ACK_RSP_FNE` to our unit whose service type is the request's shall
stop the retries; the subscriber then waits (with a timer) for the real answer. Today the radio resends and declares a
timeout after three sends while the site is still working on it.

Fix: parse `ACK_RSP_FNE` (AABC-E 6.2.1); for the request in hand, stop resending and wait up to a longer timer for
the answer. Test: request, ACK, answer after 2 s: no resend, answer taken.

### T-6 Medium: retries and what happens after the last one

`p25_follow.c` `acc_tick()`, `acc_no_answer()`, `P25_ACC_*`.

AABD-B 4.1.3, 5.6.2 a, table 17-1: after TRFSS_RSP (500 ms default) without an answer, wait a random time from 0 to
Nrandom x TSLOT (Nrandom 5: up to 187.5 ms) and resend; at most Nmax sends (default 5, range 1-5). After the last one
the subscriber shall leave the control channel and hunt. Today: 1 s wait, then 100-400 ms; 3 sends (inside the
range); then registration retries on the same channel after 10-60 s and a voice request just ends.

Fix: the AABD-B timer and random wait; after Nmax unanswered sends, hunt (short hunt: AABD-B 5.4.4). Test: no answers:
5 sends at the specified spacing, then a hunt.

### T-7 Medium: registration answers handled differently from AABD-B

`p25_follow.c` `acc_block()` case `P25_TSBK_REG_RSP`.

AABD-B 6.4.1.2:

| Answer | AABD-B | Code |
|---|---|---|
| REG_ACCEPT | store the WUID, update site details, then affiliate | affiliates; WUID not kept (T-8) |
| REG_FAIL | a local registration: store the WUID, carry on (affiliate) | retries registration after a backoff |
| REG_DENY | add the site to a deny list and hunt another site | stays, `P25_REG_DENIED` |
| REG_REFUSED | "Invalid ID": stop until the user acts | `P25_REG_DENIED` (matches) |

Fix: as the table; a denied site is skipped by the hunt. Test: each answer.

### T-8 Low: the WUID from the registration answer is not used

`p25_follow.c` (`u.reg.addr` parsed, not kept).

AABD-B 6.4.1.2 a: the subscriber shall store the WUID (the answer's source address) for later requests; answers come
addressed to the WUID. On a home system it is normally the unit ID, so this rarely shows.

Fix: keep the WUID; use it as the source of requests and to match answers until the next registration.

### T-9 Medium: announcement group ignored; affiliation answers

`p25_follow.c` `acc_block()` case `P25_TSBK_AFF_RSP`, `group_wanted()`.

AABD-B 6.7, 6.7.2.2: once affiliated the subscriber shall obey grants to its working group or its announcement group
(the answer's announcement group; a null one may be replaced by a programmed one). The announcement group is not kept,
so announcement calls are missed. AFF_FAIL shall still update the groups and go idle (code retries); AFF_DENY adds to a
deny list and may hunt; AFF_REFUSED is "Invalid ID".

Fix: keep the announcement group and follow its grants; the answer handling as above. Test: a grant to the
announcement group is followed.

### T-10 Low: a new site in the same system gets a full registration

`p25_follow.c` `acc_site()`.

AABD-B 6.4, 6.5: full registration is for switch-on, a new system, or when commanded. Moving to another site of the
same system is a location registration (`LOC_REG_REQ`, AABC-E 6.1.18: abbreviated form with the WUID inside the same
LRA, the SUID in a new LRA), answered by `LOC_REG_RSP`. Today any site change starts `U_REG_REQ` again.

Fix: compare system and LRA; send `LOC_REG_REQ` for a site change inside the system.

### T-11 Low: registration command and affiliation query not answered

AABD-B 6.4.2, 6.7.3.1: `U_REG_CMD` (OSP `$2D`) or `LC_U_REG_CMD` (LCO 17) to our unit shall start a full registration
(from a voice channel, back on the control channel). `GRP_AFF_Q` (OSP `$2A`) or `LC_GRP_AFF_Q` (LCO 16) shall get a
`GRP_AFF_Q_RSP` (ISP `$29`). Neither is decoded.

Fix: decode both; registration restarts, the query is answered with the current groups.

### T-12 Low: no de-registration

AABD-B 6.9: a subscriber shall send `U_DE_REG_REQ` (ISP `$2B`) when switched off or when the user selects another
network; answers `U_DE_REG_ACK` or `ACK_RSP_FNE`. Not written.

Fix: on leaving a trunked channel (channel change, power-off when the power path allows a last burst), one
de-registration request, best effort.

### T-13 Low: WUID validity timer

AABD-B 6.6: optional for home subscribers. Twuid_validity is octet 2 of `SYS_SRV_BCST` (4 h + 30 min per step; `$FF`
infinite). Note only; needed if roaming is ever supported.

## R. Trunking: receive side (the follower)

### R-1 Low: the acquired NAC is not enforced

`p25_follow.c` `on_block()`.

AABB-B 4.2; AABD-B 3.3, 3.8, 5.6.1 d: once active on a control channel the subscriber uses and expects that NAC on
every channel of the site; blocks with another NAC end its activity on the channel. With the configured NAC "any"
(`$F7E`) the follower takes blocks of any NAC while holding a channel.

Fix: hold `view.nac` after acceptance; another NAC counts as `wrong_sys` and hunts, as in the hunt phase.

### R-2 Low: a network status naming another control channel

AABD-B 12.1: a `NET_STS_BCST` whose channel isn't the current frequency shall start a hunt on the named channel (on a
voice channel, `LC_NET_STS_BCST`, after the call). Not done. Check against a live system before acting on it: on a
secondary control channel the broadcast names the primary.

### R-3 Low: learned control channels never pruned

`p25_follow.c` `cc_learn()`, cases `P25_TSBK_ADJ`, `P25_TSBK_SCCB`.

AABD-B 5.1 b iv, v; AABC-E 6.2.2, 6.2.16: a secondary or adjacent entry whose service class is `$00` deletes the
record; all secondary records go when a new control channel is confirmed. An adjacent entry with C = 1 is a
conventional channel and F = 1 is a failed site: neither is a control channel to hunt. Today every non-zero channel is
learned and kept.

### R-4 Low: rules for leaving a voice channel

`p25_follow.c` `p25_follow_call()`.

AABD-B 3.5.1, table 3-1, 4.2.2, 4.2.3: leave when the link control assigns the channel to another service (a unit to
unit call on a group grant or the reverse), or a unit call's IDs name neither party; ID 0 is ignored, never a reason
to leave; also leave on a bad error rate or invalid NACs in a row. Only a group's talk group mismatch is checked.

### R-5 Low: timers longer than the defaults

Table 17-1, maxima unspecified, so these comply; noted for tuning: Tctrl default 300 ms (code
`P25_FOLLOW_CC_LOST_MS` 1000), TVOICE_SYNC default 180 ms (`P25_FOLLOW_VOICE_LOST_MS` 1000).

### R-6 Low: call continuation method

AABD-B 4.2.1.2.1-3: the RFSS status broadcast's R bit gives the site's preferred continuation: 0 direct (on the voice
channel, after an idle status symbol), 1 control channel. FDMA subscribers "should" follow it. The code always uses the
control channel method, and after our own transmission leaves the voice channel at once; replies inside
`P25_FOLLOW_REJOIN_MS` (1.5 s) are not followed.

### R-7 Low: SCCB_EXP service class read from the wrong octet

`p25_tsbk.c` case `P25_OP_SCCB_EXP`: AABC-E 6.2.28 has Channel (R) in octets 7-8 and the service class in octet 9
(argument bit 56); the code reads bit 48. Not used yet (R-3 will).

### R-8 Low: explicit RFSS status drops the R bit

`p25_tsbk.c` `p25_mbt_status()`: `flags` keeps only A (bit 4 of header octet 4); the abbreviated parse keeps R and A.
Needed by R-6.

## C. Conventional

### C-1 Medium: no polite access by status symbols

`core/radio/radio_p25.c`, `core/p25/p25_engine.c`.

BAAD-B 2.6, 4.1, 4.2: a subscriber shall be able to use outbound status symbols to judge the inbound channel. Voice
shall be sent polite unless configuration bypasses it (always impolite on a direct channel); supplementary data and
packet data polite. No status symbol is read on a conventional channel. Packet data and radio check use "no call or
packet coming in", an allowed other means; voice PTT checks nothing.

Fix: keep the last outbound status symbol per channel (`p25_rx`); a channel setting polite / impolite for voice
(impolite when talkaround); data and supplementary data wait for idle. Test: busy status symbols hold a request, idle
releases it.

### C-2 Medium: no Monitor squelch

BAAD-B 6.1.1.3: a subscriber shall support Monitor (any NAC, any talk group), Normal and Selective squelch. Normal,
Selective and a receive NAC of `$F7E` exist; there is no monitor control for P25.

Fix: the monitor key (as FM's) opens P25 to any NAC and talk group while held.

### C-3 Low: transmit NAC `$F7E` / `$F7F` from the settings

`radio_p25.c` `radio_p25_set_settings()`: BAAD-B 2.5 forbids sending either. The codeplug and the channel editor
replace them; the debug link settings path does not.

### C-4 Low: radio check to the general FNE address

`p25_sd.c` `p25_sd_request()`: BAAD-B 8.3: no radio check to the general FNE address (`$FFFFFC` by default). The
request refuses only `$FFFFFD` and up.

### C-5 Low: late entry into an encrypted call

`p25_call.c`: BAAD-B table 3 unmutes only when decryption is possible. Joined on LDU1, a call is taken as clear until
LDU2 gives the algorithm (up to 180 ms played). The link control's service options P bit (AABC-E 2.3.24) marks
protected calls; some radios leave it 0, so it can mute but not prove clear.

## D. Packet data

### D-1 Low: address qualification

`p25_llc.c` `p25_llc_rx_unit()`: BAED-A 3.1.3: a subscriber qualifies on the destination address. A one-address packet
with I/O = 0 carries its source, yet is taken when that equals our LLID. A confirmed packet to everyone (`$FFFFFF`) is
acknowledged by every receiver, so the responses collide; answer only packets to our own LLID.

## E. Bench and tests only

### E-1 Low: `p25_mbt_make` header octet 1

AABB-B 6.1: octet 1 is `11` and the SAP. `p25_mbt_make()` leaves the `11` clear (`p25_mbt_net_make` sets it).

## F. Documentation

### F-1 Doc: BAAA-A clause numbers

`core/p25/p25.h`, `core/p25/p25_unit.c`, `docs/spec/p25.md` cite BAAA-A; BAAA-B moved the frame, status symbols and
NID to 7, voice to 4, data to 5-6 (`p25_block.c` and `p25_pdu.c` already use BAAA-B).

### F-2 Doc: "Not confirmed" in `docs/spec/p25-trunking.md` 9

Settled by the standards:

| Item | Source |
|---|---|
| Block CRC: CRC-CCITT from 0, inverted | AABB-B 5.1 (as BAAA-B 5.2) |
| Null bits to the next status symbol | AABB-B 5 |
| MFID `$01` standard | AABB-B 5.1, BAAC-D 2.3 |
| TDMA channel types: 0-2 one slot, 3 two, 4 four, 5 two, 6-15 reserved | AABC-E 2.3.40 |
| Offset unit: 250 kHz (`IDEN_UP`), channel spacings (`_VU`, `_TDMA`); sign 1 = above | AABC-E 2.3.35, 2.3.36, 2.3.41 (see T-1) |
| Inbound request layouts (`$00`, `$28`, `$2C`) | AABC-E 4.1.1, 6.1.9, 6.1.16 |
| Answer layouts (registration, affiliation, deny, queued) | AABC-E 6.2.21, 6.2.8, 6.2.5, 6.2.14 |
| A grant to our request is the abbreviated `$00` with our unit as source (or the explicit form) | AABD-B 4.2, 7.1.4 |
| When to send inbound: slotted ALOHA on `%11` boundaries | AABD-B 4.1.2 (see T-3) |
| Response timer 500 ms, up to 5 sends, random wait to 5 slots | AABD-B 4.1.3, table 17-1 (see T-6) |
| Inbound status symbols `%10` | AABB-B table 4.3-2 |
| WUID and announcement group are kept | AABD-B 6.4.1.2, 6.7 (see T-8, T-9) |
| `SCCB_EXP` layout | AABC-E 6.2.28 |
| `SYS_SRV_BCST` layout (octet 2: Twuid_validity) | AABC-E 6.2.19 |
| The bits ahead of the system ID: RFSS reserved, R, A; adjacent C, F, V, A | AABC-E 6.2.15, 6.2.2 |
| Multi-block header layout | AABB-B 6.1 |

### F-3 Doc: comments

`p25_mbt_status()` cites an Aeroflex note: cite AABC-E 6.2.11.2, 6.2.15.2. The "unverified" / "unconfirmed" notes in
`p25_tsbk.c` (MFID, TDMA table, offset unit, inbound layouts) and `p25_follow.c` `iden_learn()` can go.

## Suggested order

| Step | Findings | Why |
|---|---|---|
| 1 | T-1, T-2 | the radio can transmit on the wrong frequency |
| 2 | T-4, T-5, T-6, T-7 | small changes to the request and answer handling, host-testable against the fake site |
| 3 | T-3 | needs a timed burst start from the provider |
| 4 | T-8 to T-12, R-1 to R-4 | procedure completeness |
| 5 | C-1, C-2 | conventional "shall"s, with a UI setting |
| 6 | the Low rest, F-1 to F-3 | |
