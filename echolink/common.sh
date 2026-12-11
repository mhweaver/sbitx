# Shared settings for the EchoLink scripts. Sourced, not run.
#
# Card numbers are the ones sbitx itself uses (src/sbitx_sound.c):
#   sbitx plays to   hw:1,0  ->  an app records from hw:1,1   (the mic, in EchoLink mode)
#   an app plays to  hw:2,0  ->  sbitx records from  hw:2,1   (EchoLink's received audio)
EL_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SBITX_DIR=${SBITX_DIR:-$(dirname "$EL_DIR")}
STATE=${XDG_RUNTIME_DIR:-/tmp}/sbitx-echolink
PROFILE=${ECHOLINK_PROFILE:-$HOME/.config/sbitx-echolink-chromium}
CDP_PORT=${ECHOLINK_CDP_PORT:-9222}
ECHOLINK_URL=${ECHOLINK_URL:-https://webapp.echolink.org/}
TO_SBITX_HW=${ECHOLINK_TO_SBITX_HW:-hw:2,0,0}      # EchoLink's "speaker"
FROM_SBITX_HW=${ECHOLINK_FROM_SBITX_HW:-hw:1,1,0}  # EchoLink's "microphone"
SINK_NAME=echolink_to_sbitx
SOURCE_NAME=echolink_from_sbitx

find_chromium() {
	local c
	for c in "${CHROMIUM:-}" chromium-browser chromium; do
		[ -n "$c" ] && command -v "$c" >/dev/null 2>&1 && { command -v "$c"; return 0; }
	done
	return 1
}

have_sound_server() { command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; }

# stop a process we started, recorded as $STATE/<name>.pid
stop_pid() {
	local f=$STATE/$1.pid pid
	[ -f "$f" ] || return 0
	pid=$(cat "$f")
	rm -f "$f"
	kill "$pid" 2>/dev/null || return 0
	for _ in $(seq 30); do kill -0 "$pid" 2>/dev/null || return 0; sleep 0.1; done
	kill -9 "$pid" 2>/dev/null || true
}
