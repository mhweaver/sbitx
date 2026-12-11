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

# ---- SvxLink as the EchoLink client (start.sh --svxlink) ---------------------------
# Callsign and password live outside the repository, in $STATION.
STATION=${ECHOLINK_STATION_FILE:-$HOME/.config/sbitx-echolink/station.conf}
SVX_DIR=$STATE/svxlink
SQL_PTY=$SVX_DIR/sql      # sbitx writes O (PTT down) and Z (PTT up) here
DTMF_PTY=$SVX_DIR/dtmf    # commands to SvxLink, as if keyed on a DTMF pad
SVX_LOG=$STATE/svxlink.log
SVX_RX_DEV=${ECHOLINK_SVX_RX_DEV:-alsa:plug$FROM_SBITX_HW}   # the mic, from sbitx
SVX_TX_DEV=${ECHOLINK_SVX_TX_DEV:-alsa:plug$TO_SBITX_HW}     # received audio, to sbitx
SVX_MODULES=${ECHOLINK_SVX_MODULES-ModuleEchoLink}
SVX_EVENTS=${ECHOLINK_SVX_EVENTS:-/usr/share/svxlink/events.tcl}

find_svxlink() { command -v "${SVXLINK:-svxlink}" 2>/dev/null; }

# value of KEY in the station file: everything after "KEY=", so a password may contain
# any character. No quotes, no comment on the same line.
station_get() { [ -r "$STATION" ] && sed -n "s/^$1=//p" "$STATION" | tail -1 | sed 's/[[:space:]]*$//'; }

write_station_template() {
	mkdir -p "$(dirname "$STATION")"
	(umask 077; cat >"$STATION" <<'EOT'
# EchoLink login used by SvxLink (echolink/start.sh --svxlink). Keep this file private.
# Write each value straight after the "=", without quotes.
# The callsign must be validated with EchoLink. Only one program can be logged in with
# it at a time: log out of the EchoLink phone app and web page while this runs.
CALLSIGN=
PASSWORD=
# Your first name, and a line that others see in the station list
SYSOPNAME=
LOCATION=Santa on the Air
# Only if this network cannot pass UDP ports 5198 and 5199 to the Pi: an EchoLink proxy
# (see echolink/README.md). PROXY_SERVER=auto picks a free public one at every start
# (echolink/svx.sh proxy auto sets that). Public proxies use the password PUBLIC.
#PROXY_SERVER=
#PROXY_PORT=8100
#PROXY_PASSWORD=PUBLIC
EOT
	)
}

# Which EchoLink proxy to use, if any, into SVX_PROXY_HOST/_PORT/_PASS. With
# PROXY_SERVER=auto a free public proxy is chosen from EchoLink's list now: a public proxy
# serves one station at a time, so the one that was free yesterday may not be today.
resolve_proxy() {
	local pick
	SVX_PROXY_HOST=$(station_get PROXY_SERVER)
	SVX_PROXY_PORT=$(station_get PROXY_PORT); SVX_PROXY_PORT=${SVX_PROXY_PORT:-8100}
	SVX_PROXY_PASS=$(station_get PROXY_PASSWORD); SVX_PROXY_PASS=${SVX_PROXY_PASS:-PUBLIC}
	[ "$SVX_PROXY_HOST" = auto ] || return 0
	echo "echolink: looking for a free public EchoLink proxy ..."
	pick=$("$EL_DIR/proxypick.py") || return 1
	SVX_PROXY_HOST=${pick% *}; SVX_PROXY_PORT=${pick#* }; SVX_PROXY_PASS=PUBLIC
}

# Write SvxLink's configuration into $SVX_DIR from the station file. It is written
# afresh at every start and removed by stop.sh, because it holds the password.
write_svxlink_conf() {
	local call pass name loc proxy=${SVX_PROXY_HOST:-}
	call=$(station_get CALLSIGN); pass=$(station_get PASSWORD)
	name=$(station_get SYSOPNAME); loc=$(station_get LOCATION)
	mkdir -p "$SVX_DIR/svxlink.d"
	chmod 700 "$SVX_DIR"
	(umask 077
	cat >"$SVX_DIR/svxlink.conf" <<EOT
# Written by echolink/start.sh. Do not edit: change echolink/common.sh or $STATION.
[GLOBAL]
LOGICS=SimplexLogic
CFG_DIR=svxlink.d
TIMESTAMP_FORMAT="%H:%M:%S"
CARD_SAMPLE_RATE=48000

[SimplexLogic]
TYPE=Simplex
RX=Rx1
TX=Tx1
${SVX_MODULES:+MODULES=$SVX_MODULES}
CALLSIGN=${call:-NOCALL}
EVENT_HANDLER=$SVX_EVENTS
DEFAULT_LANG=en_US
# no roger beep, no periodic identification: sbitx is the only listener
RGR_SOUND_DELAY=-1
SHORT_IDENT_INTERVAL=0
LONG_IDENT_INTERVAL=0
# half duplex: the mic is ignored while the other station is heard
MUTE_RX_ON_TX=1
DTMF_CTRL_PTY=$DTMF_PTY

# "Receiver" = the hand mic, as sbitx plays it into the loopback. The squelch is the PTT.
[Rx1]
TYPE=Local
AUDIO_DEV=$SVX_RX_DEV
AUDIO_CHANNEL=0
SQL_DET=PTY
PTY_PATH=$SQL_PTY
SQL_START_DELAY=0
SQL_DELAY=0
SQL_HANGTIME=0
# longest single transmission, seconds (also the limit if sbitx dies with the PTT down)
SQL_TIMEOUT=300
DEEMPHASIS=0
PEAK_METER=1
DTMF_DEC_TYPE=INTERNAL
DTMF_MUTING=0
DTMF_HANGTIME=40

# "Transmitter" = audio from the EchoLink station, played into the loopback that sbitx
# receives. There is no PTT line: sbitx never transmits.
[Tx1]
TYPE=Local
AUDIO_DEV=$SVX_TX_DEV
AUDIO_CHANNEL=0
PTT_TYPE=NONE
TIMEOUT=600
TX_DELAY=0
PREEMPHASIS=0
EOT
	# local echo, for testing without the network (start.sh --svxlink --parrot): it
	# records while the PTT is down and plays it back on release
	case $SVX_MODULES in *ModuleParrot*) cat >"$SVX_DIR/svxlink.d/ModuleParrot.conf" <<EOT
[ModuleParrot]
NAME=Parrot
ID=1
FIFO_LEN=60
REPEAT_DELAY=500
EOT
	esac
	case $SVX_MODULES in *ModuleEchoLink*) ;; *) exit 0 ;; esac
	cat >"$SVX_DIR/svxlink.d/ModuleEchoLink.conf" <<EOT
[ModuleEchoLink]
NAME=EchoLink
ID=2
SERVERS=${ECHOLINK_SERVERS:-servers.echolink.org}
CALLSIGN=$call
PASSWORD=$pass
SYSOPNAME=$name
LOCATION=$loc
# Nobody can call in (REJECT_INCOMING). The limits are not 1 because SvxLink also
# counts a station it has just disconnected from, and then refuses to dial again.
MAX_QSOS=4
MAX_CONNECTIONS=5
REJECT_INCOMING=^.*\$
LINK_IDLE_TIMEOUT=0
DESCRIPTION="sBitx in EchoLink mode (no RF)\n"
${SVX_AUTOCON:+# stay connected to this node: dial when logged in, and again whenever the}
${SVX_AUTOCON:+# connection is lost or does not come up}
${SVX_AUTOCON:+AUTOCON_ECHOLINK_ID=$SVX_AUTOCON}
${SVX_AUTOCON:+AUTOCON_TIME=30}
${proxy:+PROXY_SERVER=$proxy}
${proxy:+PROXY_PORT=$SVX_PROXY_PORT}
${proxy:+PROXY_PASSWORD=$SVX_PROXY_PASS}
EOT
	)
}

# send DTMF digits to SvxLink ("9999#")
svx_running() { kill -0 "$(cat "$STATE/svxlink.pid" 2>/dev/null)" 2>/dev/null; }

svx_cmd() {
	# SvxLink sometimes replaces its command PTY; give a new one a moment to appear
	for _ in 1 2 3 4 5 6; do [ -e "$DTMF_PTY" ] && break; sleep 0.5; done
	if [ ! -e "$DTMF_PTY" ]; then
		if svx_running; then
			echo "echolink: SvxLink is running but its command channel ($DTMF_PTY) is gone." >&2
			echo "          Restart with echolink/start.sh; echolink/svx.sh diag shows why." >&2
		else
			echo "echolink: SvxLink is not running. Start it with echolink/start.sh --svxlink" >&2
		fi
		return 1
	fi
	# nocreat: never leave an ordinary file where SvxLink wants to put its PTY
	printf '%s' "$1" | dd of="$DTMF_PTY" conv=nocreat,notrunc status=none
}

# Print SvxLink's login and connection events as they happen (runs until stopped)
SVX_WATCH_RE='QSO state changed|directory status changed|Trying autoconnect|EchoLink proxy|\*\*\* ERROR'
svx_watch() {
	local seen=0 n
	while sleep 2; do
		n=$(grep -cE "$SVX_WATCH_RE" "$SVX_LOG" 2>/dev/null)
		[ "${n:-0}" -gt "$seen" ] || continue
		grep -E "$SVX_WATCH_RE" "$SVX_LOG" | tail -n $((n - seen)) | sed 's/^/echolink: SvxLink: /'
		seen=$n
	done
}

# is the EchoLink module the active one? (SvxLink logs each change)
svx_module_active() {
	grep -E 'ctivating module EchoLink' "$SVX_LOG" 2>/dev/null | tail -1 | grep -q ': Activating'
}

# Why a connection can fail to complete, most likely first (printed when it does)
svx_connect_help() {
	cat >&2 <<EOT
echolink: SvxLink asked the station to connect and got no answer. Usual reasons:
  1. The login is too fresh for the other side to know about it. Wait a minute, then:
       echolink/svx.sh connect $1
  2. The same callsign is logged in somewhere else (EchoLink phone app, EchoLink Web in
     a browser). Log out there.
  3. The network does not pass the replies (echolink/svx.sh net shows whether any arrive).
     Forward UDP ports 5198 and 5199 to this Pi on the router, or go through an EchoLink
     proxy (echolink/svx.sh proxy auto, then start again),
     or use the browser client (echolink/start.sh without --svxlink).
EOT
}

# Connect to a node and wait until SvxLink reports the connection. Sending the command
# is not a connection: a station that does not answer leaves SvxLink at CONNECTING, so
# drop that attempt and try again, a few times.
svx_connect() {
	local node=$1 tries=${ECHOLINK_CONNECT_TRIES:-4} n before
	case $node in ''|*[!0-9]*) echo "echolink: node number expected, got '$node'" >&2; return 1 ;; esac
	[ ${#node} -ge 4 ] || { echo "echolink: SvxLink takes node numbers of 4 digits or more" >&2; return 1; }
	for n in $(seq "$tries"); do
		if ! svx_module_active; then
			svx_cmd '2#' || return 1
			sleep 1.5
		fi
		before=$(grep -c 'QSO state changed to CONNECTED' "$SVX_LOG" 2>/dev/null)
		svx_cmd "$node#" || return 1
		for _ in $(seq 40); do
			if [ "$(grep -c 'QSO state changed to CONNECTED' "$SVX_LOG" 2>/dev/null)" -gt "${before:-0}" ]; then
				echo "echolink: connected: $(grep 'QSO state changed to CONNECTED' "$SVX_LOG" | tail -1)"
				return 0
			fi
			sleep 0.5
		done
		[ "$n" -lt "$tries" ] || break
		echo "echolink: no answer from node $node after 20 s, trying again ($((n + 1)) of $tries)"
		# "#" drops the attempt that is still pending (SvxLink will not dial a station it
		# is already connecting to). If nothing was pending it switches the EchoLink
		# module off instead; the next round switches it back on.
		svx_cmd '#' || return 1
		sleep 3
	done
	echo "echolink: NOT CONNECTED to node $node after $tries attempts. What SvxLink logged last:" >&2
	grep -E 'Connecting to|QSO state changed|ERROR|directory status' "$SVX_LOG" | tail -4 >&2
	if grep 'directory status changed' "$SVX_LOG" | tail -1 | grep -q 'to ON$'; then
		svx_connect_help "$node"
	else
		echo "echolink: SvxLink is not logged in to EchoLink (callsign, password or network)." >&2
	fi
	return 1
}
