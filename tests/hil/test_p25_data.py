# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""P25 packet data on a conventional channel (docs/spec/p25-data.md 7): the IP gateway's datagrams over SCEP.

test_p25_data_view (nothing sent): the channel on view made P25 for now; the data section must show packet data
running (`p25d.built=1`, `p25d.on=1`), and the data options of the P25 settings (op 42 flags: to a fixed station,
unconfirmed) round trip through the p25 view and are put back.

The datagrams come from the debug link's DMR_DATA IP_SEND (debuglink.md), which puts a UDP datagram where one from
the host goes: the air queue, which hands it to P25 packet data on a P25 channel. No host network is needed.

test_p25_data_arp_unanswered (opt-in: --allow-rf --p25-mhz MHz; the radio transmits, nothing answers): the VFO on
--p25-mhz in P25 at the lowest power, a datagram to TEST_NET_IP with no unit ID, so the radio must find the unit
with SCEP ARP: two requests to everyone (P25_ARP_TRIES, P25_ARP_WAIT_MS apart), no reply, the datagram failed, two
transmissions keyed and none refused.

test_p25_data_peer (opt-in: --allow-rf --p25-mhz MHz --p25-data-peer UNIT [--p25-data-peer-ip IP]; the radio
transmits, the peer answers): another radio on --p25-mhz in direct mode, set to take packet data, at unit UNIT. A
confirmed datagram to it by its unit ID must be acknowledged (`p25d.tx_ok` one more). With --p25-data-peer-ip, a second
datagram to that address with no unit ID: the radio must resolve it with ARP (one request, one reply heard) and the
peer acknowledge the datagram. Run against an XTS 2500 in direct packet data mode (unit 1234567, address
12.18.214.135, "Auto Generate Target IP Address" off): both pass, and pings from the host complete. What another
make's settings need: docs/spec/p25-data.md 7.1.

The counters (the p25_data section) count from power on; the interop details (the p25_data_diag section: the last
headers, response and ARP message heard) are printed when a peer test fails."""
import time

import pytest

from rfoundry_hil import as_int, skip
from hil_config import rig

TEST_NET_IP = "192.0.2.77"      # TEST-NET-1 (RFC 5737): no radio has it
SRC_PORT, DST_PORT = 50001, 7   # to the echo port: a peer that runs it answers, one that doesn't drops it
PAYLOAD = bytes(range(0x40, 0x40 + 48))
ARP_TRIES, ARP_WAIT_S = 2, 2.0  # P25_ARP_TRIES, P25_ARP_WAIT_MS (core/p25/p25_data.h)
COUNTERS = ("p25d.bursts", "p25d.refused", "p25d.tx_datagrams", "p25d.tx_ok", "p25d.tx_failed", "p25d.arp_req_tx",
            "p25d.arp_rep_rx", "p25d.rsp_tx")


def data_ready(radio):
    feats = radio.features()
    if "P25" not in feats:
        skip("not_built", "built without CONFIG_P25")
    if "P25_DATA" not in feats:
        skip("not_built", "built without CONFIG_P25_DATA")
    radio.go_home()
    if radio.core().get("hotspot") == "1":
        skip("state", "the radio is in hotspot mode")


def counts(radio):
    v = radio.view(["p25", "p25_data"])
    if v.get("p25d.built") != "1":
        skip("not_built", "no p25_data view section")
    return {k: as_int(v.get(k)) or 0 for k in COUNTERS}, v


def delta(a, b):
    return {k.split(".", 1)[1]: b[k] - a[k] for k in COUNTERS}


def p25_vfo(radio, pytestconfig):
    """The VFO on --p25-mhz in P25, unit to unit packet data, confirmed, at the lowest power (inside vfo_session)"""
    hz = round(rig(pytestconfig, "p25-mhz") * 1e6)
    L = radio.link
    L.vfo_set(hz)
    radio.wait_for(lambda v: v.get("rx_hz") == str(hz), what="VFO tuned")
    if radio.core().get("mode") != "p25":
        L.dmr_fields(mode="p25")
    radio.wait_for(lambda x: x.get("mode") == "p25" and x.get("p25.on") == "1" and x.get("p25d.on") == "1", 3.0,
                   sections=("core", "p25", "p25_data"), what="P25 packet data running on the VFO")
    L.p25_settings_update(data_fne=False, data_unconfirmed=False)
    radio.lowest_power()


def wait_done(radio, before, seconds):
    """Until the datagram sent ended (ok or failed), at most seconds. The counters then"""
    end = time.time() + seconds
    while time.time() < end:
        now, _ = counts(radio)
        if now["p25d.tx_ok"] + now["p25d.tx_failed"] > before["p25d.tx_ok"] + before["p25d.tx_failed"]:
            return now
        time.sleep(0.2)
    return counts(radio)[0]


@pytest.mark.feature("p25_data")
def test_p25_data_view(radio):
    data_ready(radio)
    snap = radio.snapshot()
    mode0 = radio.core().get("mode")
    _, v = counts(radio)
    old = {"data_fne": v.get("p25.data_fne") == "1", "data_unconfirmed": v.get("p25.data_unconfirmed") == "1"}
    try:
        if mode0 != "p25":
            radio.link.dmr_fields(mode="p25")
        v = radio.wait_for(lambda x: x.get("mode") == "p25" and x.get("p25.on") == "1", 3.0,
                           sections=("core", "p25"), what="P25 running on the channel")
        if v.get("ch.kind") == "3":
            skip("state", "a trunked channel: packet data runs on conventional ones only")
        assert v.get("p25d.on") == "1", "packet data is not running on a conventional P25 channel"
        radio.link.p25_settings_update(data_fne=True, data_unconfirmed=True)
        v = radio.wait_for(lambda x: x.get("p25.data_fne") == "1", 2.0, sections=("p25",), what="data options taken")
        assert v.get("p25.data_unconfirmed") == "1"
    finally:
        radio.link.p25_settings_update(**old)
        if snap["vfo"] == "1":
            radio.link.dmr_fields(mode=mode0)
        radio.restore(snap)
    radio.wait_for(lambda x: x.get("p25.data_fne") == ("1" if old["data_fne"] else "0"), 2.0, sections=("p25",),
                   what="data options put back")


@pytest.mark.feature("p25_data")
@pytest.mark.radio_tx
def test_p25_data_arp_unanswered(radio, pytestconfig):
    data_ready(radio)
    with radio.vfo_session():
        p25_vfo(radio, pytestconfig)
        a, _ = counts(radio)
        radio.link.ip_send(0, SRC_PORT, DST_PORT, PAYLOAD, dst_ip=TEST_NET_IP)
        b = wait_done(radio, a, ARP_TRIES * ARP_WAIT_S + 6)
    d = delta(a, b)
    print("radio deltas:", d)
    assert d["tx_datagrams"] == 1 and d["tx_failed"] == 1 and d["tx_ok"] == 0, d
    assert d["arp_req_tx"] == ARP_TRIES and d["arp_rep_rx"] == 0, d
    assert d["bursts"] == ARP_TRIES and d["refused"] == 0, d


@pytest.mark.feature("p25_data")
@pytest.mark.radio_tx
def test_p25_data_peer(radio, pytestconfig):
    peer = rig(pytestconfig, "p25-data-peer")
    if not 0 < peer < 0x989680:
        pytest.fail(f"--p25-data-peer {peer}: a unit ID is 1..9999999")
    data_ready(radio)
    peer_ip = pytestconfig.getoption("--p25-data-peer-ip")
    with radio.vfo_session():
        p25_vfo(radio, pytestconfig)
        # By its unit ID: confirmed, the peer's ACK ends it
        a, _ = counts(radio)
        radio.link.ip_send(peer, SRC_PORT, DST_PORT, PAYLOAD)
        b = wait_done(radio, a, 4 * 2.0 + 6)
        d = delta(a, b)
        print("by unit ID:", d)
        if d["tx_ok"] != 1:
            print("diag:", radio.view(["p25_data_diag"]))
        assert d["tx_ok"] == 1, f"the peer {peer} did not acknowledge the datagram: {d}"
        if peer_ip:
            a = b
            radio.link.ip_send(0, SRC_PORT, DST_PORT, PAYLOAD, dst_ip=peer_ip)
            b = wait_done(radio, a, ARP_TRIES * ARP_WAIT_S + 4 * 2.0 + 6)
            d = delta(a, b)
            print("by address:", d)
            assert d["arp_req_tx"] >= 1 and d["arp_rep_rx"] >= 1, f"no ARP reply from {peer_ip}: {d}"
            assert d["tx_ok"] == 1, f"the datagram to {peer_ip} was not acknowledged: {d}"
