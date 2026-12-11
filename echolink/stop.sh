#!/bin/bash
# Stop what echolink/start.sh started and put the audio defaults back.
#   echolink/stop.sh [--quiet]
. "$(dirname "$0")/common.sh"
QUIET=0; [ "${1:-}" = --quiet ] && QUIET=1
[ -d "$STATE" ] || exit 0

# SvxLink: close its squelch first, so it is not left "talking" to the EchoLink station
[ -e "$SQL_PTY" ] && [ -f "$STATE/svxlink.pid" ] && printf Z >"$SQL_PTY" 2>/dev/null
stop_pid svxwatch
stop_pid svxlink
rm -f "$SVX_DIR/svxlink.conf" "$SVX_DIR/svxlink.d/ModuleEchoLink.conf"   # they hold the password
stop_pid bridge
stop_pid chromium
stop_pid sbitx

if [ -f "$STATE/modules" ] && have_sound_server; then
	old_sink=$(cat "$STATE/old_sink" 2>/dev/null); old_source=$(cat "$STATE/old_source" 2>/dev/null)
	[ -n "$old_sink" ] && pactl set-default-sink "$old_sink" 2>/dev/null
	[ -n "$old_source" ] && pactl set-default-source "$old_source" 2>/dev/null
	while read -r m; do [ -n "$m" ] && pactl unload-module "$m" 2>/dev/null; done <"$STATE/modules"
fi
rm -f "$STATE/modules" "$STATE/old_sink" "$STATE/old_source"
[ "$QUIET" = 1 ] || echo "echolink: stopped. Start sbitx the usual way for normal operation."
exit 0
