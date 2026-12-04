<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 packet data

IPv4 over P25 packet data on a conventional channel, so the IP gateway ([usb-network.md](usb-network.md), over USB
or PPP) reaches the air on a P25 channel as it does on a DMR one. Switch: `CONFIG_P25_DATA` (on by default with `P25`
and `DMR_IP_GATEWAY`; it needs only `P25` and `DMR`, [build-config.md](../build-config.md)). Built without the gateway,
packet data carries text messages (10), call alerts and location reports, and a received datagram is dropped (no host to
hand it to); ARP answers nothing. Which radios have it: [feature-matrix.md](../feature-matrix.md).

Sources, by clause below: TIA-102.BAAA-B 5, 6, 7.2.4 (packets, trellis, the data unit), TIA-102.BAED-A (link control),
TIA-102.BAEB-C 2-4 (the IP data bearer, SCEP and its ARP), TIA-102.BAAC-D 2.3, 2.4, 2.9 (MFID, LLID, SAP values).

| Part | State |
|---|---|
| Packets: header, data and response blocks, CRCs, rate 1/2 and 3/4 (2, 3) | written, host tested |
| Link control: confirmed and unconfirmed, symmetric and asymmetric addressing (4) | written, host tested |
| SCEP, its ARP, raw data (5) | written, host tested |
| The engine, the air queue and the gateway (6) | written, host tested through two engines |
| The radio core (7) | written, run on a radio on air ([feature-matrix.md](../feature-matrix.md)) |
| Interop (7.1) | checked against a Motorola XTS 2500 in direct mode: our confirmed packets acknowledged, its packets and ARP taken, pings from the host answered (about 730 ms) |
| SNDCP, CMS registration and scan preamble, encryption, trunked packet data | not written (9) |

| File | What |
|---|---|
| `core/p25/p25_block.c` | block geometry, trellis blocks, header CRC-16, packet CRC-32, CRC-9 (shared with trunking) |
| `core/p25/p25_pdu.c` | packets: built and decoded block by block |
| `core/p25/p25_llc.c` | link control: the sender and the receiver |
| `core/p25/p25_data.c` | SCEP, ARP, raw data; what goes on air next |
| `core/p25/p25_rx.c`, `p25_engine.c` | data units in and out of the engine |
| `core/radio/radio_p25.c`, `radio_sm.c` | the radio core: memory, bursts, the air queue's bearer, delivery to the host |
| `core/dmr/dmrAirQueue.c` | the bearer: the air queue's packets to P25 while it runs |

## 1. Configurations

Packet data on a conventional channel is one of three configurations (BAEB-C table 3):

| Configuration | Addressing (BAED-A 2.1) | Here |
|---|---|---|
| Direct (unit to unit) and repeated (through a repeater that repeats packets) | symmetric: source and destination in every packet (enhanced addressing, SAP 31 and a second header) | the default |
| Conventional FNE data, we the unit (to a fixed station's data host) | asymmetric: one LLID, ours | the setting "to a fixed station" (7) |
| Conventional FNE data, we the fixed station (units set to FNE data talk to the host through us) | asymmetric: one LLID, the unit's; ours outbound, theirs inbound | the setting "as the fixed station" (7) |

SCEP is the convergence protocol in all of them: each IPv4 datagram is one logical message, SAP 4 (Packet Data), data header
offset 0 (BAEB-C 4.1). SNDCP, which an FNE may ask for instead, is not written. Our LLID is the P25 unit ID the channel
runs on (`p25.run.unit_id`).

## 2. Packets (BAAA-B 5)

A packet data unit (DUID 0xC) is a header block and up to 127 data blocks, each 12 octets at rate 1/2 or 18 at rate
3/4, trellis coded to 98 dibits, then nulls to the next status symbol (7.2.4). `p25_blocks_syms(n)`: a unit of n
blocks in symbols.

| Block | Rate | Content |
|---|---|---|
| header (5.2) | 1/2 | 10 octets and a CRC-CCITT (from 0, inverted) |
| unconfirmed data (5.3.1, 5.6) | 1/2 | 12 octets |
| confirmed data (5.4.2) | 3/4 | 7-bit serial number, CRC-9 over it and the 16 octets, 16 octets |
| response (5.5) | 1/2 | class, type, status (N(R)); a SACK has one block of flags after it with a packet CRC |

Header formats: confirmed 0x16 (A/N set), unconfirmed 0x15, response 0x03. Octet 1 is `11` and the SAP. The last data
block ends in the packet CRC-32 (0x04C11DB7, from 0, inverted) over every data octet before it. Pads (zero) fill the
blocks; we send the fewest that fill them (BAED-A allows up to 15 confirmed, 11 unconfirmed).

Enhanced addressing (5.7): the header's SAP is 31 and its LLID the destination, with I/O set. The source and the real
SAP go in a second header: unconfirmed, the whole first data block, a header of its own with its own CRC; confirmed,
the first 4 octets of the first data block (source LLID, `11` and the SAP). Both count in the fragment's length.

A fragment is at most 512 octets (5.1): every unit must take that much.

### 2.1 Sending

`p25_pdu_tx_build` takes the fragment in place, in up to two pieces (SCEP: the IPv4 header it made, then the payload
where the air queue keeps it), and works out the pad count and the packet CRC. The symbols are made as the engine
takes them: each block is encoded when its first dibit is due, so a packet needs no image of its own (about 140 B of
state). A selective retry is the same packet with FMF clear and only the blocks asked for, by serial number.

### 2.2 Receiving

The framer hands a data unit to the head hook from its frame sync on; the header block gives the length
(`AIR_HEAD_AGAIN` until it is in). A unit longer than the frame buffer comes in pieces; each block is decoded as its 98
dibits arrive. Confirmed blocks whose CRC-9 holds go into the packet's image by serial number: a selective retry adds
to the packet of its N(S) and to no other (BAED-A 3.2.6 step 10), a full header starts over. The image is the 44
blocks a 512 octet fragment takes unconfirmed with its second header: 528 octets.

While a received packet waits for the radio task, the next one is refused (its sync is not taken): the sender retries.

## 3. Unit timing

| | Symbols | Time |
|---|---|---|
| a response (ACK, NACK) | 180 | 37.5 ms |
| a SACK | 288 | 60 ms |
| an ARP message (unconfirmed, enhanced addressing: 4 data blocks) | 576 | 120 ms |
| a 100 octet datagram, confirmed (7 data blocks) | 864 | 180 ms |
| a 512 octet fragment, confirmed (33 data blocks) | 3,492 | 728 ms |
| a 512 octet fragment, unconfirmed (44 data blocks) | 4,608 | 960 ms |

The transmitter's key-up and the receiver's turn-around add to each.

## 4. Link control (BAED-A 3)

| | Confirmed (3.2) | Unconfirmed (3.3) |
|---|---|---|
| Sequence numbers | V(S) and V(R) mod 8; SYN on the first packet after start and after a channel change, until answered | none |
| Fragments | a message longer than 512 octets goes as a chain (FSNF: last in chain, FSN 0, 1..7, 1..) | none: one packet |
| Responses | ACK, NACK (packet CRC), SACK (flags); others end the message as refused | none |
| Retries | full on NACK, the missing blocks on SACK, the last transmission again after TRETRY (2 s), at most TXMAX (4) transmissions | none |
| Duplicates | N(S) = V(R) and the same packet CRC: acknowledged, not delivered | none |

A packet is taken when its NAC passes the channel's, its MFID is 0 or 1 and its destination is our LLID or everyone
(0xFFFFFF) (3.1); as the fixed station, when it is inbound with one LLID, from any unit. A unit reads the header's
LLID as a destination only with I/O set (outbound, or enhanced addressing): an inbound packet's one LLID is its
sender's (BAAA-B 5.4.1). A confirmed packet to everyone is taken without an answer, as every unit's would collide. Duplicate detection keeps one peer at a time: a packet from another source starts it afresh. A SYN
packet turns it off for that packet (3.2.2), so a SYN packet whose ACK was lost is delivered twice, as the standard
says.

Our responses, symmetric: the header's LLID the packet's source, X clear, our LLID after it, I/O set (as on an enhanced
addressing data packet; an XTS 2500 answers the same way). Asymmetric, we the unit: inbound, our LLID, X set; we the
fixed station: outbound, the unit's LLID, X set. A response the sender takes must carry N(R) = V(S) and our LLID (the
unit's, as the fixed station), and (symmetric, X clear) the destination as its source.

## 5. SCEP, ARP, raw data (BAEB-C 3, 4)

| SAP | What | Delivery |
|---|---|---|
| 4 Packet Data | an IPv4 datagram, unchanged | confirmed to a unit (the setting, 7; always when longer than 512 octets), unconfirmed to everyone |
| 5 ARP | SCEP ARP: the Ethernet ARP payload, hardware type 33, protocol type 4 (the Packet Data SAP, BAEB-C tables 4, 5; not Ethernet's 0x0800, which an XTS 2500 ignores), 3-octet LLIDs (22 octets) | unconfirmed; a request to everyone, a reply to the requester |
| 0 User data | text messages (10, `CONFIG_P25_TEXT`), else the gateway's raw port | unconfirmed |
| 48 Location Service | a Tier 1 location report, NMEA text (`CONFIG_P25_LOCATION`, [p25-location.md](p25-location.md)); also to the channel's talk group address | unconfirmed, sent beside the data link's packet as an ARP message is |

Sending a datagram: the IPv4 header (20 octets, no options, DF clear, an identification counter, TTL the gateway's or
64) is made here; the payload is read in place from the air queue until the message ends. The destination unit:

| The gateway gives | Unit |
|---|---|
| a group (a talk group, the all call) | everyone, unconfirmed, TTL 1 |
| a unit ID (12.x.y.z, 13.x.y.z: [usb-network.md](usb-network.md) 3) | that ID |
| no ID (an address off the gateway's ranges) | the ARP cache; unknown: an ARP request to everyone, sent again after 2 s, the datagram failed after 2 unanswered |

The ARP cache has 8 entries (the oldest goes). It learns from every ARP request and reply heard, and from the source
address of every datagram received from a unit (a datagram's answer then needs no ARP). It lives while the channel is
P25.

Receiving: a datagram to our LLID goes to the host (and the radio's own services) as an IP packet to our DMR ID, one
to everyone as an IP packet to the all call; the gateway does the rest as for DMR (usb-network.md 3). A chain of
fragments is put together in the queue to the host as it comes in (`hostlink_net_packet_slot`). An ARP request for
the radio's address or the host's (12.<DMR ID>, 13.<DMR ID>, or the fixed link's) is answered with our LLID. Raw user
data goes to the host's raw port.

## 6. The engine, the air queue and the gateway

The engine takes data units on a conventional channel when packet data runs (`p25_engine_data`); a trunked channel's
data units stay trunking signaling. It sends a data packet from the generator (`p25_engine_tx_pdu`) or a response
unit (`p25_engine_tx_rsp`) as a transmission of its own, prepared, keyed and cleared as a call is.

The air queue ([dmr-data.md](dmr-data.md) 12) has one bearer besides the DMR data service: while P25 packet data runs,
its oldest packet goes to P25 (`airqSetBearer`), one at a time, read in place until it ends. A packet P25 can never
carry (a datagram longer than 600 octets, one to everyone or raw data longer than 512) ends as too long.

The gateway sends unicast off its ranges to the air with no ID while the air resolves addresses
(`ipGatewaySetAirResolves`), with or without a DMR gateway ID. Its air MTU (596) stays: a datagram over 512 octets goes
as two confirmed fragments.

## 7. The radio core

Packet data runs on a conventional P25 channel while the engine does, in the memory the engine borrows (in the
trunking follower's place). The radio task ticks it every pass (`radio_p25_data_tick`): a received packet, the link
control's timers, ARP. What it wants sent goes out as a burst on the channel's transmit frequency, keyed after the
same checks as PTT (transmit inhibit, band, receive only, battery, a blocked system); a refusal ends the datagram as
failed. The view says TX while it is on air, as for the DMR stack's own data (`tx_auto`: the strip, the red LED, the TX
timer; it doesn't wake the screen).

| What | When |
|---|---|
| a response | at once, after the packet it answers |
| an ARP message, a data packet | when no call is heard and no packet is coming in |
| PTT | first: no data burst starts while it is held; pressed during one, the call goes when it ends |

Settings (the P25 settings, RAM only; the debug link's op 42 flags, [debuglink.md](debuglink.md) 3.8):

| Setting | Default | |
|---|---|---|
| to a fixed station (`data=fne`) | off | asymmetric addressing, we a unit of a conventional FNE |
| as the fixed station (`data=host`) | off | asymmetric addressing, we the FNE: units set to FNE data reach the host through us. Excludes the one above; both off: unit to unit (`data=unit`), direct or through a repeater |
| unconfirmed (`confirmed=0`) | off | datagrams to a unit go unconfirmed (a chain still goes confirmed) |

The `p25` view section shows them (`p25.data_fne`, `p25.data_host`, `p25.data_unconfirmed`). The `p25_data` section
has the counters (`p25d.*`, from power on), the `p25_data_diag` section what the last packets heard looked like
(`p25dd.*`: the last header, the last data packet's header and SAP, the last response's fields, the last ARP message
as it came, and the last three data fragments received with their first 64 octets), for working out another make's
format.

### 7.1 Another make's radio

What the other radio needs, from the standard: conventional packet data on (and on the channel, where it has a
per-channel switch), direct (or repeated) data configuration, SCEP (not SNDCP), the same NAC, an IP address of its
own. The simplest address is its unit ID in the 12.x.y.z form ([usb-network.md](usb-network.md) 3): the host's
datagrams to it then go to that unit and carry its own address, with no ARP. It finds our host (13.<DMR ID>) with ARP,
which we answer for the radio's and the host's addresses.

| Radio | Result |
|---|---|
| Motorola XTS 2500, direct packet data, unit 1234567 at 12.18.214.135 | works both ways: every confirmed packet acknowledged, its ARP request for the host answered, its replies taken and acknowledged, pings from the host about 730 ms. Needs "Auto Generate Target IP Address" off: on, it sends to a unit it works out from the destination address by its own rule (for 13.48.115.39, unit 0xD30732: the address shifted right by 4) instead of asking with ARP |
| BK BKR 5000, direct and FNE data | IP: hears our packets, never sent packet data (no response, no ARP, no registration, nothing from its own host); its channel's "OTAR/Data Enabled" was likely off, not retried. Later, with data on: its text messages (10) and Tier 1 location reports ([p25-location.md](p25-location.md)) both ways, unconfirmed with enhanced addressing |

## 8. Tests

| Test | What |
|---|---|
| `tests/host/p25PduTest.c` | the CRCs against their polynomials worked by hand and the catalog's check values, the blocks field by field, packets of every shape and size from the generator into the receiver in random chunks with bit errors, selective retries, a retry of another N(S), random symbols |
| `tests/host/p25LlcTest.c` | two stations on a channel that wrecks blocks and loses units: fragments, lost ACKs and duplicates, SYN, SACK, NACK, TXMAX, asymmetric addressing |
| `tests/host/p25DataTest.c` | two radios: datagrams by unit ID and by address (ARP), bindings learned, a 596 octet datagram, to everyone, raw data, ARP unanswered |
| `tests/host/p25EngineTest.c` | the same through two engines, sessions and framers: ARP, a two-fragment datagram and its answer, then a voice call |
| `tests/host/airQueueTest.c`, `ipGatewayTest.c`, `hostlinkNetTest.c` | the bearer, the gateway's routing to an air that resolves addresses, the slot to the host |
| `tests/host/p25LlcTest.c` (fixed station) | the fixed station against a unit, both ways |
| `tests/hil/test_p25_data.py` | on a radio: the view and the settings; ARP unanswered off air (`--allow-rf --p25-mhz`); a peer radio's ACK, by unit ID and by address (`--p25-data-peer`, `--p25-data-peer-ip`); run against an XTS 2500 (7.1) |

## 9. Not written

- SNDCP (BAEB-C 5, 6), CMS registration and scan mode (TIA-102.BAEJ-A): what a conventional FNE may require.
- Encrypted packet data (auxiliary headers, SAP 1).
- Packet data on trunked channels.
- Fragments over 512 octets: we send 512 and take up to 528 (the image).
- Another make's own unit-from-address rules (7.1): a peer that uses one is set to ask with ARP instead.
- Static ARP bindings: a peer without SCEP ARP is reached by its unit ID (12.x.y.z).

## 10. Text messages

Switch: `CONFIG_P25_TEXT` (with `P25_DATA` and `DMR_SMS`, on with them). Typed text radio to radio on a conventional
channel, as radios of another make send it: no TIA-102 document defines free text (the standard's Short Message,
BAEA-C 2.2.1, is a pre-programmed number). The format is what a BK BKR 5000 sent, taken off the air with the
`p25_data_diag` capture (7), and its service manual's description of the feature.

| Part | Value |
|---|---|
| Packet | one unconfirmed data packet, user data SAP 0, enhanced addressing (direct or repeated data); messages of 50 and 60 characters each came whole in one |
| Destination | the unit (its LLID), or everyone (`$FFFFFF`) |
| Data | a type octet, the text in 8-bit characters, a NUL: `01 48 45 4c 4c 4f 20 31 32 33 00` is "HELLO 123" to one unit, `02 ...` the same to everyone |

Receiving (`radio_p25.c`, `data_raw`): user data that reads as text (`p25_text_parse`: type 1 or 2, then printable
ASCII or Latin-1 up to a NUL or the end) goes to the Messages inbox (`sms_inbox_put`, format `DMR_SMS_FORMAT_P25`)
and is announced as any message (the banner, the unread count). Other user data goes to the host's raw port as before.

Sending: Messages on a P25 conventional channel (`ui_svc_msg_on_p25`): a message to a contact or ID goes to that unit
(type 1), one to a talk group to everyone (type 2: the format has no talk group); a reply to a P25 message goes back
as one. Where from: the shared composer ([ui.md](ui.md)): Messages > New message, To: a typed ID (any unit, 1 to
16,777,215), a contact, or All call (`$FFFFFF`); a talker's page on Calls heard (its Message row); a contact's
actions. Once on air it is kept in the
inbox as sent. The UI task hands it to the radio task (`radio_p25_text_send`, one at a time); packet data sends it as its job
when free (`p25_data_send_raw`), checking the transmitter as it keys. The result is the data service's
(`sms_sent_elsewhere`): "Sent" once on air, never "Delivered", or failed (refused, or the channel left before it went).
Text is cut to 143 characters. DMR's data checks (`packet_deny`) don't apply on a P25 channel; a trunked one refuses as
DMR's do.

| Not done | Why |
|---|---|
| The delivery acknowledgement a radio sends for text to it (its manual says the sender shows received or failed) | its form not captured yet: needs a message from us to it, and what it answers |
| Pre-programmed messages (sent as their number) | not wanted |
| Text on trunked channels | packet data is conventional only (9) |

Tests: `p25TextTest` (the two messages as received, built and read back; Latin-1, cut, other user data refused) and
`uiFlowTest` (a message from the contacts on a P25 channel; refused on a trunked one).
