#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
#
# IPv4 to a radio over its serial host port with pppd (CONFIG_NET_PPP builds; docs/spec/ppp.md): for radios that
# reach a computer only through a USB-serial cable, or as a fallback on the USB serial port.
#
#   sudo tools/rfoundry_ppp.sh /dev/ttyUSB0                 Linux
#   sudo tools/rfoundry_ppp.sh /dev/cu.usbserial-XXXX       macOS (/usr/sbin/pppd)
#   sudo tools/rfoundry_ppp.sh --stop                       hang up (LCP Terminate: the radio goes back to serial)
#
# pppd's first LCP frame gives the radio's host port to PPP by itself. The radio assigns the addresses (the same
# pair as on the USB network adapter: the host 13.<DMR ID>, the radio 12.<DMR ID>); this script adds the routes to the
# other radios (12.0.0.0/8), their peripherals (13.0.0.0/8) and the talkgroups (225.0.0.0/8) through the link, as the
# adapter's DHCP does.
set -e
UNIT=7
IF=ppp$UNIT
PIDFILE=/var/run/$IF.pid

if [ "$1" = "--stop" ]; then
	[ -f $PIDFILE ] && kill "$(head -n 1 $PIDFILE)" && echo "rfoundry_ppp: $IF hung up" && exit 0
	echo "rfoundry_ppp: no $IF running"
	exit 1
fi
PORT=$1
[ -n "$PORT" ] || { sed -n '5,12p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ "$(id -u)" = 0 ] || { echo "rfoundry_ppp: pppd needs root (sudo)"; exit 1; }
PPPD=$(command -v pppd || echo /usr/sbin/pppd)

# local, nocrtscts: the programming cable has no modem lines. noipdefault: the radio gives us our address.
# novj, noccp: the radio refuses them anyway. Echo requests notice a radio that went away.
OPTS="115200 noauth local nocrtscts noipdefault nodefaultroute novj noccp lcp-echo-interval 10 lcp-echo-failure 3"
OPTS="$OPTS unit $UNIT"
PPPD_PID=
case "$(uname)" in
Darwin)
	# Apple's pppd (2.4.2) dies with signal 5 (SIGTRAP) in the child that updetach forks, right after IPCP opens:
	# the child touches the system configuration store after fork. Run it without detaching and stay in front of it
	# until it hangs up.
	# shellcheck disable=SC2086
	"$PPPD" "$PORT" $OPTS nodetach &
	PPPD_PID=$!
	trap 'kill $PPPD_PID 2>/dev/null' INT TERM
	i=0
	until ifconfig $IF 2>/dev/null | grep -q -- '-->'; do
		kill -0 $PPPD_PID 2>/dev/null || { echo "rfoundry_ppp: pppd exited before $IF came up"; exit 1; }
		i=$((i + 1))
		[ $i -lt 300 ] || { kill $PPPD_PID; echo "rfoundry_ppp: $IF not up after 30 s"; exit 1; }
		sleep 0.1
	done
	[ -f $PIDFILE ] || echo $PPPD_PID > $PIDFILE
	;;
*)
	# updetach: back here once the link is up
	# shellcheck disable=SC2086
	"$PPPD" "$PORT" $OPTS updetach
	;;
esac

RADIO=$(ifconfig $IF 2>/dev/null | sed -n 's/.*--> *\([0-9.]*\).*/\1/p; s/.*destination \([0-9.]*\).*/\1/p' | head -n 1)
[ -n "$RADIO" ] || RADIO=$(ip -4 addr show $IF 2>/dev/null | sed -n 's/.*peer \([0-9.]*\).*/\1/p')
[ -n "$RADIO" ] || { echo "rfoundry_ppp: $IF is not up"; exit 1; }
case "$(uname)" in
Darwin)
	route -q add -net 12.0.0.0/8 -interface $IF || true
	route -q add -net 13.0.0.0/8 -interface $IF || true
	route -q add -net 225.0.0.0/8 -interface $IF || true
	;;
*)
	ip route replace 12.0.0.0/8 dev $IF
	ip route replace 13.0.0.0/8 dev $IF
	ip route replace 225.0.0.0/8 dev $IF
	;;
esac
echo "rfoundry_ppp: radio at $RADIO on $IF. Try:"
echo "  ping $RADIO"
echo "  tools/rfoundry_debug.py --port udp:$RADIO view"
echo "  curl http://$RADIO/"
echo "  python3 tools/rfoundry_snmp.py get $RADIO sysName.0"
echo "  sudo $0 --stop"
if [ -n "$PPPD_PID" ]; then
	echo "rfoundry_ppp: pppd stays in this terminal; Ctrl-C hangs up too"
	wait $PPPD_PID || true
	rm -f $PIDFILE
fi
