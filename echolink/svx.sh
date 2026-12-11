#!/bin/bash
# Talk to the SvxLink that echolink/start.sh --svxlink started.
#
#   echolink/svx.sh connect NODE   connect to an EchoLink node (9999 = echo test server)
#   echolink/svx.sh disconnect     end the current connection
#   echolink/svx.sh status         what SvxLink has logged lately
#   echolink/svx.sh diag           a report for fault-finding: who holds which sound
#                                  device, and how often audio went each way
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
cmd)
	svx_cmd "${2:?digits}"
	;;
*)
	sed -n 2,9p "$0"
	exit 1
	;;
esac
