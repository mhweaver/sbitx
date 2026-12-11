#!/bin/bash
# Talk to the SvxLink that echolink/start.sh --svxlink started.
#
#   echolink/svx.sh connect NODE   connect to an EchoLink node (9999 = echo test server)
#   echolink/svx.sh disconnect     end the current connection
#   echolink/svx.sh status         what SvxLink has logged lately
#   echolink/svx.sh cmd DIGITS     send any DTMF command, e.g. "1#" (say who is connected)
. "$(dirname "$0")/common.sh"

case ${1:-} in
connect)
	svx_connect "${2:-}" || exit 1
	sleep 3
	grep -E 'Connecting to|QSO state changed|ERROR|directory status' "$SVX_LOG" | tail -3
	;;
disconnect)
	# "#" ends the connection; with nothing connected it would switch the module off,
	# which is harmless (connect switches it on again)
	svx_cmd '#' || exit 1
	sleep 1
	grep -E 'QSO state changed|ctivating module' "$SVX_LOG" | tail -2
	;;
status)
	if kill -0 "$(cat "$STATE/svxlink.pid" 2>/dev/null)" 2>/dev/null; then
		echo "SvxLink is running (pid $(cat "$STATE/svxlink.pid"))."
	else
		echo "SvxLink is not running."
	fi
	grep -v 'WARNING: Could not find audio clip' "$SVX_LOG" 2>/dev/null | tail -25
	;;
cmd)
	svx_cmd "${2:?digits}"
	;;
*)
	sed -n 2,7p "$0"
	exit 1
	;;
esac
