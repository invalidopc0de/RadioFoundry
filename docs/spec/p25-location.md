<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 location

P25 Tier 1 location: a radio's position as NMEA 0183 text in one unconfirmed packet data packet on the Location
Service SAP, from radio to radio, direct or through a repeater. The radio sends its own position after a
transmission, on an interval or when asked, and shows the positions other radios report on the calls heard.

Sources, by clause below: TIA-102.BAJB-B (Tier 1 Location Services) 2.1.3, 3.2; TIA-102.BAAC-D 2.4 (source and
destination ID values) and its SAP table (the Location Service SAP, 48). NMEA 0183 sentence layouts as commonly
documented (GGA, GLL, RMC, VTG). The packet data under it is [p25-data.md](p25-data.md).

| Part | State |
|---|---|
| Tier 1, conventional direct and repeated data (`CONFIG_P25_LOCATION`) | written, host tested; built, not yet run on a radio or against another make |
| Tier 1 on conventional FNE data and trunked systems | not offered: BAJB-B 2.1.3 limits Tier 1 to direct and repeated data |
| Tier 2 (TIA-102.BAJC-B: LRRP as EXI compressed XML over UDP/IP, requests and triggers from a host) | not written |

## 1. Switch and layers

`CONFIG_P25_LOCATION` (with `CONFIG_P25_DATA`, on with it) turns on the position service (`CONFIG_POSITION`) too.

| Layer | File | Does |
|---|---|---|
| Message | `core/p25/p25_loc.c` | builds the radio's report, reads a received one; decides when a report is due (`p25_loc_sched_*`). Pure |
| NMEA | `core/position/nmea.c` | GGA, RMC, GLL and VTG parsed; GGA and any sentence built with its checksum |
| Packet data | `core/p25/p25_data.c`, `p25_llc.c` | the report as one unconfirmed packet beside the data link (as an ARP message goes); received ones handed up; a talk group's address taken as ours |
| Radio core | `core/radio/radio_p25.c` | the triggers, the position (the position service), where it goes (the settings), received positions onto the calls heard |
| Settings | `core/position/position.c` | `position_cfg_t.p25_*`, stored in `settings_t.p25_loc_*` |
| UI | `core/ui/ui_menus.c` | Settings > Location rows, the distance on Calls heard rows, **#** on Calls heard sends |

## 2. The packet

One unconfirmed data packet (BAJB-B 3.2.1): the header's SAP is the Location Service, 48 (`P25_SAP_LOCATION`), its
data header offset 0. With enhanced addressing (direct and repeated data, [p25-data.md](p25-data.md) 2) the SAP goes
in the second header and the first header's is 31. The message, every sentence and its CR LF, is 128 octets at most.
Nothing answers it: no response, no retry.

## 3. The message

### 3.1 What the radio sends

A GGA sentence, then the P25 unit identifier sentence:

```
$GPGGA,123519.000,4807.0380,N,01131.0000,E,1,,,545.0,M,,,,*2A
$PP25,1234567,*37
```

| Field | Value |
|---|---|
| Talker | `GP` |
| UTC | the position's time (`hhmmss.000`), empty when the position has none (a fixed position) |
| Latitude, longitude | degrees and minutes to 4 decimals (`ddmm.mmmm`, `dddmm.mmmm`), the hemisphere letters. As the position service reports it for others: the ambiguity setting applied ([position.md](position.md) 5) |
| Quality | 1. No report goes out without a position |
| Satellites, HDOP | empty |
| Altitude | meters to one decimal, `M`; empty without one |
| Geoid separation, its unit, DGPS age, station | empty |
| `$PP25` | the radio's unit ID (its LLID) in decimal, no user data. Left out when the ID has more than 8 digits (BAJB-B table 3) |

This is BAJB-B table 2's minimum GGA with the altitude, plus the optional unit identifier (3.2.2.2).

### 3.2 What the radio takes

Every line from a `$` to CR, LF or the end of the data, each with its checksum (required):

| Sentence | Gives |
|---|---|
| GGA | position (quality 1 to 8), time, altitude |
| GLL | position (status A), time |
| RMC | position (status A), time, speed, course |
| VTG | speed, course (true) |
| `$PP25,<uid>,<data>` | the unit identifier, up to 8 printable characters (longer is cut); the user data is not kept |

Any talker. A line with a bad checksum, another sentence or a malformed field is counted and skipped; the lines after
it are still read. RMA (Loran-C) is not read. A report counts when one sentence gave a position. The sender is the
packet's source LLID; the `$PP25` identifier is shown on the debug link only.

## 4. Sending

### 4.1 Where

| Setting (Send to) | Destination LLID |
|---|---|
| All units (the default) | `$FFFFFF`, everyone |
| Talkgroup | the channel's talk group's address: `$FEF000` + the 16-bit group (BAAC-D 2.4, `$FEF001` to `$FFEFFF`). A channel that calls a unit sends nothing |
| One unit | the unit ID set, 1 to 9,999,999; nothing sent while it is 0 |

The radio takes reports to its own unit ID, to everyone and, unconfirmed, to its channel's talk group address
(`p25_llc_link_t.group`). Only on direct or repeated data: with the channel's data set to an FNE, nothing is sent.

### 4.2 When

`p25_loc_sched_due`, every radio task tick while packet data runs on a conventional P25 channel:

| Trigger | Setting |
|---|---|
| Our transmission ended (PTT released on the channel) | P25 after TX |
| The interval is over, counted from the channel's start or the last report | P25 every (Off, 1, 2, 5, 10, 15, 30 min, 1 h) |
| Asked for: **#** on Calls heard | always |

- The automatic triggers send only a position that moved since the last report, or the same one at most 4 more times
  (BAJB-B 2.1.3.1.3, freshness). A report asked for goes regardless.
- No position: the trigger is spent, nothing waits for one. The interval counts from then.
- A channel's start sends nothing: neither taking a channel nor a scan stop on one transmits.
- One report waits in packet data at a time. It goes beside the data link's own packet when the channel is free, after
  any response or ARP message; one that finds another waiting is tried again next tick. A transmission the radio
  refuses (inhibited, out of band) drops it.

## 5. Settings

| Setting | `position_cfg_t` | `settings_t` (page 1, offset 412) | Debug link field ([debuglink.md](debuglink.md) 3.16) |
|---|---|---|---|
| P25 after TX | `p25_after_tx` | `p25_loc_flags` bit 0 | 27 `p25_after_tx` |
| P25 every | `p25_interval_min` (0 off, at most 60) | `p25_loc_interval_min` | 28 `p25_interval_min` |
| P25 send to | `p25_to` (`POSITION_P25_TO_*`: 0 all, 1 talk group, 2 unit) | `p25_loc_flags` bits 1-2 | 29 `p25_to` |
| P25 unit | `p25_unit` (1 to 9,999,999, 0 none) | `p25_loc_unit` | 30 `p25_unit` |

A record from before them reads 0: every trigger off, to everyone. They are the position service's and are read
whatever its own stored marker says. Settings > Location shows them after Send in DMR calls; P25 unit is usable with
Send to set to One unit.

## 6. Receiving

A report with a position goes onto the calls heard ([p25-trunking.md](p25-trunking.md) 10, `CONFIG_P25_HEARD`):

- On the sender's newest row, which moves to the top.
- A sender with no row (no call of its heard) gets a row of its own, talk group 0, shown as the talker alone. Its next
  call takes that row over.
- A new row for a talker that reported starts with the last position it reported.
- The radio task gives each row with a position the distance and bearing from our own position, as DMR's GPS Info
  shows them (`dmr_gps_range`), when the view is made.

On a Calls heard row: "Joe @ Main Ops 2.3 km NE 12s ago", where narrow "2.3 km NE" alone (the label is cut before it
is). A row whose call wasn't played keeps its reason instead.

**OK** on a row opens the talker's page (`p25-station`, `CONFIG_P25_HEARD`), titled with its name or unit ID. It
follows the talker, not the row: each draw finds the talker's newest row again (by talk group for a talker not known
yet), and says "No longer in list" once it is gone. Its rows, each where it applies:

| Row | Shows |
|---|---|
| Talkgroup | the talk group's name and number |
| Encrypted, Missed or Other TG | why the call wasn't played |
| Distance | how far and which way, from our position |
| Lat, Lon | the reported position, in Settings > Location > Position format: degrees to 6 decimals, or degrees, minutes and seconds (Grid: degrees, the grid has its own row) |
| Grid | the Maidenhead locator to 6 characters |
| No position | the talker never reported one |
| Heard | how long ago |

Position format can be changed only on a radio with a GPS, as before; elsewhere it stays degrees.

## 7. Debug link

The `p25_loc` section ([debuglink.md](debuglink.md) 3.7): `p25l.built` (0 without `CONFIG_P25_LOCATION`, and nothing
else) `queued tx stale no_pos` (reports handed to packet data, sent on air, skipped as stale, skipped for no
position), `rx rx_pos rx_nopos` (reports received, with a position, without one), and the last with a position
`from to ms lat lon uid`. The settings are the position view's `set.p25_after_tx p25_interval_min p25_to p25_unit`.

## 8. Tests

| Test | Covers |
|---|---|
| `aprsTest` (`test_nmea`) | GLL and VTG; GGA built and read back, south and west, rounding, a sweep of positions |
| `p25LocTest` | the report built and read back; others' reports: minimum GGA, GLL with VTG, RMC, user data, lines without CR LF, bad checksums, other sentences; the scheduler: each trigger, freshness, no position, the interval and a wrapping clock |
| `p25DataTest` (`test_location`) | the packet between two radios: to everyone, a unit, a talk group listened to or not; too long, no destination, FNE data; refused |
| `p25HeardTest` (`testPosition`) | positions on rows, a row of its own, taken over by a call, a new row starting with it |
| `uiFlowTest` | the Settings > Location rows; distance on a row, a row with no call; **#** sending, without a position, on a trunked channel; a talker's page: its rows, the position in degrees and in degrees, minutes and seconds, the grid, no position, a call not played, BACK |

| `test_p25_location_settings` (HIL, radio only) | the settings round trip through the debug link, out of range refused; the `p25_loc` section answers |

Not host tested: the radio core's glue (`loc_tick`, `data_loc`): a radio core test needs packet data, which needs the
IP gateway and the host link stack. No HIL test sends or receives a report off air yet (it needs a debug link command
to send one and the bench to decode SAP 48): checked by hand on the radio.

## 9. Not confirmed

| Fact | What the code does |
|---|---|
| A talk group's 24-bit address for a data packet: BAAC-D 2.4 gives `$FEF000` + the group for conventional voice talk groups in Message and Status Update | used as a location report's destination and taken as ours |
| `$PP25`'s UID as the unit ID in decimal | sent so; any 8 printable characters taken |
| Another make's quality field, talker and extra sentences | any talker taken; quality 1 to 8 counts as a fix |
| Whether other makes send Tier 1 at all | none tested yet |
