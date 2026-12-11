#!/bin/bash
# Talk to the SvxLink that echolink/start.sh --svxlink started.
#
#   echolink/svx.sh connect NODE   connect to an EchoLink node (9999 = echo test server)
#   echolink/svx.sh disconnect     end the current connection
#   echolink/svx.sh status         what SvxLink has logged lately
#   echolink/svx.sh diag           a report for fault-finding: who holds which sound
#                                  device, and how often audio went each way
#   echolink/svx.sh net            network check for a connection that stays at CONNECTING:
#                                  the router's port forwards, and 45 s of counting
#                                  EchoLink packets out and back (asks for sudo)
#   echolink/svx.sh proxy auto|off use a free public EchoLink proxy from the next start on
#                                  (for a network where "net" shows nothing coming back),
#                                  or stop using one. Without a word: show the setting.
#   echolink/svx.sh cmd DIGITS     send any DTMF command, e.g. "1#" (say who is connected)
. "$(dirname "$0")/common.sh"

case ${1:-} in
connect)
	svx_connect "${2:-}" || exit 1
	;;
disconnect)
	# "#" ends the connection; with nothing connected it would switch the module off,
	# which is harmless (connect switches it on again)
	svx_cmd '#' || exit 1
	sleep 1
	grep -E 'QSO state changed|ctivating module' "$SVX_LOG" | tail -2
	;;
status)
	if svx_running; then
		echo "SvxLink is running (pid $(cat "$STATE/svxlink.pid"))."
	else
		echo "SvxLink is not running."
	fi
	grep -v 'WARNING: Could not find audio clip' "$SVX_LOG" 2>/dev/null | tail -25
	;;
diag)
	count() { grep -c "$1" "$SVX_LOG" 2>/dev/null || true; }
	echo "== processes"
	for n in sbitx svxlink; do
		pid=$(cat "$STATE/$n.pid" 2>/dev/null)
		if kill -0 "$pid" 2>/dev/null; then echo "   $n: running, pid $pid"; else echo "   $n: NOT RUNNING"; fi
	done
	echo "== sound devices (state, owner, format as each end has it open)"
	for s in "card1/pcm0p  sbitx plays the mic here    " "card1/pcm1c  SvxLink records the mic here" \
	         "card2/pcm0p  SvxLink plays EchoLink here " "card2/pcm1c  sbitx records EchoLink here "; do
		d=/proc/asound/${s%% *}/sub0
		st=$(head -1 "$d/status" 2>/dev/null); own=$(sed -n 's/^owner_pid *: *//p' "$d/status" 2>/dev/null)
		hw=$([ -r "$d/hw_params" ] && tr '\n' ' ' <"$d/hw_params" | sed 's/access: [A-Z_]* //; s/subformat: STD //; s/tick_time: [0-9]* //')
		echo "   ${s#*  }: ${st:-no such device}${own:+, pid $own ($(cat /proc/$own/comm 2>/dev/null))}"
		[ -n "$hw" ] && [ "$hw" != "closed " ] && echo "        $hw"
	done
	echo "== SvxLink's PTYs (sql = PTT from sbitx, dtmf = commands)"
	ls -l "$SVX_DIR" 2>&1 | grep -E ' (sql|dtmf)( |$)' | sed 's/^/   /'
	for f in "$SQL_PTY" "$DTMF_PTY"; do [ -e "$f" ] || echo "   MISSING or dangling: $f"; done
	echo "== what SvxLink saw"
	echo "   PTT presses (squelch opened):            $(count 'squelch is OPEN')"
	echo "   times it played audio towards the radio: $(count 'Turning the transmitter ON')   (includes one when a module is switched on)"
	echo "   EchoLink login:      $(grep 'directory status changed' "$SVX_LOG" 2>/dev/null | tail -1)"
	echo "   EchoLink connection: $(grep 'QSO state changed' "$SVX_LOG" 2>/dev/null | tail -1)"
	echo "== SvxLink errors and warnings"
	grep -E 'ERROR|WARNING|rror|ailed|istortion' "$SVX_LOG" 2>/dev/null | grep -v 'Could not find audio clip' | sort | uniq -c | tail -12
	echo "== last lines of the SvxLink log"
	grep -v 'Could not find audio clip' "$SVX_LOG" 2>/dev/null | tail -30
	echo "== sbitx log"
	grep -E 'EchoLink|rror|ailed|nderrun|verrun|oopback' "$STATE/sbitx.log" 2>/dev/null | sort | uniq -c | sort -rn | head -15
	;;
net)
	echo "== this Pi"
	ip -4 -o addr show scope global 2>/dev/null | awk '{print "   " $2 ": " $4}'
	echo "   default route: $(ip route show default 2>/dev/null | head -1)"
	echo "== who has the EchoLink ports open here (expect svxlink on 5198 and 5199)"
	ss -ulnp 2>/dev/null | grep -E ':(5198|5199) ' | awk '{print "   " $4 "  " $NF}'
	echo "== the router's port forwards (UPnP)"
	if command -v upnpc >/dev/null 2>&1; then
		u=$(timeout 20 upnpc -l 2>&1)
		ext=$(echo "$u" | sed -n 's/^ExternalIPAddress = //p' | head -1)
		if [ -z "$ext" ]; then
			echo "   the router does not answer UPnP, so 'upnpc -r' cannot have added a forward."
			echo "   Forwards would have to be set in the router itself, if it allows any."
		else
			# the address itself is not printed, so this report can be shared
			echo "   router's outside address is: $("$EL_DIR/netcheck.py" --classify "${ext:-none}")"
			echo "$u" | grep -E '^ *[0-9]+ +(UDP|TCP) ' | grep -E '519[89]' | sed 's/^/   forward: /'
			echo "$u" | grep -E '^ *[0-9]+ +(UDP|TCP) ' | grep -qE '519[89]' ||
				echo "   NO forward for 5198/5199. Add them with: upnpc -r 5198 UDP 5199 UDP"
		fi
	else
		echo "   upnpc not installed (sudo apt install miniupnpc), so the router was not asked"
	fi
	echo "== EchoLink packets (SvxLink dials every 30 s when started with --connect)"
	sudo python3 "$EL_DIR/netcheck.py" 45
	echo "== SvxLink in the same time"
	grep -E 'QSO state changed|Trying autoconnect|Incoming EchoLink|WARNING|ERROR' "$SVX_LOG" 2>/dev/null |
		grep -v 'Could not find audio clip' | tail -6 | sed 's/^/   /'
	;;
proxy)
	[ -f "$STATION" ] || { echo "echolink: no $STATION yet. Run echolink/start.sh --svxlink once to create it." >&2; exit 1; }
	case ${2:-} in
	auto|off)
		sed -i '/^#\{0,1\}PROXY_\(SERVER\|PORT\|PASSWORD\)=/d' "$STATION"
		if [ "$2" = auto ]; then
			echo "PROXY_SERVER=auto" >>"$STATION"
			echo "echolink: from the next start, EchoLink goes through a free public proxy."
			echo "          Restart with: echolink/start.sh --svxlink --connect NODE --replace"
		else
			printf '#PROXY_SERVER=\n#PROXY_PORT=8100\n#PROXY_PASSWORD=PUBLIC\n' >>"$STATION"
			echo "echolink: no proxy from the next start on."
		fi
		;;
	'')
		p=$(station_get PROXY_SERVER)
		echo "proxy setting in $STATION: ${p:-none}"
		grep -E 'EchoLink proxy' "$SVX_LOG" 2>/dev/null | tail -3 | sed 's/^/   /'
		;;
	*)
		echo "usage: echolink/svx.sh proxy [auto|off]" >&2; exit 1 ;;
	esac
	;;
cmd)
	svx_cmd "${2:?digits}"
	;;
*)
	sed -n 2,15p "$0"
	exit 1
	;;
esac
