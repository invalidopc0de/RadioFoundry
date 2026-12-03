<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 radio check and call alert

Radio check and call alert from radio to radio on a P25 conventional channel, direct or through a repeater: the
contact actions DMR has ([dmr-data.md](dmr-data.md)), sent as P25 conventional supplementary data. The UI is the
same for both modes: the service layer picks the air by the channel.

Sources, by clause below: TIA-102.BAAD-B (conventional procedures) 4.2, 8.2, 8.3 and table 9; TIA-102.AABC-E
(trunking control channel messages) 2.3.15, 6.1.1, 6.1.4, 6.2.1, 6.2.4, 6.2.6.

| Part | State |
|---|---|
| Conventional, direct or repeated (`CONFIG_P25_SIGNALING`) | written, host tested; built, not yet run on a radio or against another make |
| Trunked channels | not offered (the controller's procedures, TIA-102.AABD) |
| Radio inhibit, uninhibit, status, message update | not written |

## 1. Switch and layers

`CONFIG_P25_SIGNALING`, on with `P25_DATA`, `P25_TRUNK` and `DMR_SIGNALING`: the block is sent the way packet data
is, with the trunking block code, and the results are the data service's events.

| Layer | File | Does |
|---|---|---|
| Procedures | `core/p25/p25_sd.c` | the blocks built and read; our request sent politely and retried; an answer to us owed once. Pure |
| Receiver | `core/p25/p25_rx.c` | a conventional channel takes TSDUs too (`p25_rx_t.tsdu`); packets still go to packet data |
| Radio core | `core/radio/radio_p25.c` | blocks from the provider's task through a queue of 4; requests from the UI task; the block as a burst beside packet data's (`p25_engine_tx_burst`) |
| Events | `core/dmr/dmrDataService.c` | `dmr_data_post_elsewhere`: the results as DMR's (`DMR_DATA_EV_RADIO_CHECK_*`, `DMR_DATA_EV_CALL_ALERT*`) |
| UI | `core/ui/ui_svc_data.c` | `ui_svc_radio_check`, `ui_svc_call_alert` go to P25 on a conventional P25 channel (`ui_svc_sig_on_p25`) |

## 2. The blocks

One trunking signaling block in a TSDU on the channel's transmit NAC, last block, not protected, MFID $00. Inbound
and outbound forms share opcodes; the radio reads either.

| Message | Opcode | Octets 2-9 |
|---|---|---|
| Call alert: CALL_ALRT_REQ (AABC-E 6.1.4.1) | $1F | 2-3 reserved, 4-6 target, 7-9 source |
| Its acknowledgement: ACK_RSP_FNE (6.2.1.1) | $20 | 2: AIV 1, EX 0, service type $1F; 3 reserved; 4-6 source (the radio alerted); 7-9 target (the caller) |
| Radio check: EXT_FNCT_CMD (6.2.6.1) | $24 | 2: class $00; 3: operand $00; 4-6 the checker; 7-9 the radio checked |
| Its acknowledgement | $24 | operand $80; 4-6 the radio checked; 7-9 the checker |

An acknowledgement counts when its two addresses are ours and the unit asked, in either order: ACK_RSP_U (6.1.1)
puts the target first. A block from another MFID, or protected, is ignored.

## 3. Sending ours

No radio check to the general FNE address (`$FFFFFC`, BAAD-B 5.1, 8.3); a call alert may go there. BAAD-B 4.2.1,
with table 9's defaults:

| Step | Rule |
|---|---|
| Channel free (no call, no packet coming in) | send; wait TAck (200 ms) for the answer |
| Busy at the attempt | wait TNextAttempt (200 ms) and the holdoff; one retry spent |
| No answer | wait the holdoff (THoldoff: 50 ms x (1 + M mod 4), M random); one retry spent |
| Retries | 5 (NPRetry) after the first attempt; then failed |
| The transmitter refuses (inhibited, out of band, RX only) | failed at once |
| The channel left | failed |

One request at a time. Its block goes after a packet data response (its sender waits) and before new packet data.

## 4. Answering

| Received, to our unit ID | Does | Setting (Settings > Connections) |
|---|---|---|
| Call alert | the "Call alert from" banner; ACK_RSP_FNE once | Answer call alerts: off, the banner without the acknowledgement |
| Radio check | the acknowledgement once | Answer radio checks: off, nothing |

An answer goes when the channel is free, within 1 s, once (BAAD-B 4.2.3: the sender retries). A call alert from the
same caller within 5 s is its retry: acknowledged, not announced again.

## 5. Tests

| Test | Covers |
|---|---|
| `p25SdTest` | two radios: check and alert both ways, the block layouts, ACK_RSP_U's order, a retried alert announced once, no answer (6 attempts, then failed), a busy channel, a refused transmitter, an answer dropped on a busy channel, others' blocks, the settings off, the channel left |
| `uiFlowTest` | a contact's Radio check and Call alert on a P25 channel; refused on a trunked one |

Not host tested: the radio core's glue (`sd_unit`, `sd_tick`, the burst). Not yet tried against another make's radio.
