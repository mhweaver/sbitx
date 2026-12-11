#!/bin/bash
# Start sBitx in EchoLink mode, with an EchoLink client: EchoLink Web in Chromium (the
# default, with the PTT bridge) or SvxLink.
#
#   echolink/start.sh [--replace] [--no-browser] [sbitx options, e.g. -f]
#   echolink/start.sh --svxlink [--connect NODE] [--replace] [sbitx options]
#
#   --replace       stop an sbitx that is already running (the codec cannot be shared)
#   --no-browser    start only sbitx and the PTT bridge (for qtel, or a browser you start)
#   --svxlink       use SvxLink instead of the browser: no Chromium, no PTT bridge
#   --connect NODE  with --svxlink: stay connected to this EchoLink node (9999 is the
#                   echo test server). SvxLink dials once logged in, and again every 30 s
#                   for as long as the connection is down.
#   --parrot        with --svxlink: local echo test, no EchoLink and no network. Hold the
#                   PTT, speak, release: SvxLink plays your words back through the radio.
#
# Everything this starts is stopped again when sbitx exits, or by echolink/stop.sh.
# Normal operation is unaffected: start sbitx the usual way afterwards.
set -u
. "$(dirname "$0")/common.sh"

REPLACE=0; BROWSER=1; SVX=0; PARROT=0; NODE=; SBITX_ARGS=()
while [ $# -gt 0 ]; do
	case $1 in
	--replace) REPLACE=1 ;;
	--no-browser) BROWSER=0 ;;
	--svxlink) SVX=1 ;;
	--parrot) SVX=1; PARROT=1; SVX_MODULES=ModuleParrot ;;
	--connect) NODE=${2:-}; shift ;;
	--connect=*) NODE=${1#--connect=} ;;
	-h|--help) sed -n 2,17p "$0"; exit 0 ;;
	*) SBITX_ARGS+=("$1") ;;
	esac
	shift
done

say() { echo "echolink: $*"; }
die() { echo "echolink: $*" >&2; exit 1; }
# Load a sound-server module, printing its index. tsched=0 (interrupt-driven timing) is
# what PulseAudio needs to run cleanly on a loopback card; a server that does not know
# the option gets a second try without it.
load_module() { pactl load-module "$@" tsched=0 2>/dev/null || pactl load-module "$@"; }

[ -x "$SBITX_DIR/sbitx" ] || die "$SBITX_DIR/sbitx not found: build it first (cd $SBITX_DIR && make)"
"$SBITX_DIR/sbitx" --help | grep -q -- --echolink || die "this sbitx has no --echolink option: rebuild from this branch"
for card in 1 2; do
	grep -q Loopback "/proc/asound/card$card/id" 2>/dev/null ||
		die "ALSA card $card is not a loopback. Load them with: sudo modprobe snd-aloop enable=1,1,1 index=1,2,3"
done

if [ "$SVX" = 1 ]; then
	SVXLINK=$(find_svxlink) || die "svxlink not found. Install it with: sudo apt install svxlink-server
          then stop the service the package starts: sudo systemctl disable --now svxlink"
	if pgrep -x svxlink >/dev/null && ! kill -0 "$(cat "$STATE/svxlink.pid" 2>/dev/null)" 2>/dev/null; then
		die "another svxlink is running (the packaged service?). Stop it with: sudo systemctl disable --now svxlink"
	fi
	if [ "$PARROT" = 0 ]; then
		if [ ! -f "$STATION" ]; then
			write_station_template
			die "created $STATION: put your EchoLink callsign and password in it, then run this again"
		fi
		[ -n "$(station_get CALLSIGN)" ] && [ -n "$(station_get PASSWORD)" ] ||
			die "CALLSIGN and PASSWORD are not both set in $STATION"
		resolve_proxy || die "no EchoLink proxy found. Try again, or put one from echolink.org/proxylist.jsp in $STATION as PROXY_SERVER"
		[ -n "$SVX_PROXY_HOST" ] && say "EchoLink goes through the proxy $SVX_PROXY_HOST port $SVX_PROXY_PORT"
	fi
	case $NODE in *[!0-9]*) die "--connect takes a node number, got '$NODE'" ;; esac
elif [ -n "$NODE" ]; then
	die "--connect only works with --svxlink (in the browser, connect on EchoLink's own page)"
fi

if pgrep -x sbitx >/dev/null; then
	[ "$REPLACE" = 1 ] || die "sbitx is already running. Close it, or run this with --replace."
	say "stopping the running sbitx"
	pkill -x sbitx
	for _ in $(seq 50); do pgrep -x sbitx >/dev/null || break; sleep 0.2; done
fi

mkdir -p "$STATE"
"$EL_DIR/stop.sh" --quiet
trap '"$EL_DIR/stop.sh" --quiet' EXIT
trap 'exit 0' INT TERM

# ---- sbitx first: it opens its ends of the loopbacks and so fixes their format
# (48 kHz, 32-bit, stereo); the other ends then have to match it.
say "starting sbitx --echolink ${SBITX_ARGS[*]:-}"
# (SBITX_EL_SQL_PTY: with SvxLink, sbitx reports the PTT straight to its squelch input)
[ "$SVX" = 1 ] && export SBITX_EL_SQL_PTY=$SQL_PTY
(cd "$SBITX_DIR" && exec ./sbitx --echolink "${SBITX_ARGS[@]}") >"$STATE/sbitx.log" 2>&1 &
SBITX_PID=$!
echo "$SBITX_PID" >"$STATE/sbitx.pid"
for _ in $(seq 120); do
	kill -0 "$SBITX_PID" 2>/dev/null || die "sbitx exited during startup, see $STATE/sbitx.log"
	grep -q 'state: RUNNING' /proc/asound/card2/pcm1c/sub0/status 2>/dev/null && break
	sleep 0.5
done
grep -q 'state: RUNNING' /proc/asound/card2/pcm1c/sub0/status 2>/dev/null ||
	say "warning: sbitx does not seem to be reading the loopback (hw:2,1); carrying on"
grep -q 'EchoLink mode: RF transmit is disabled' "$STATE/sbitx.log" ||
	die "sbitx did not report EchoLink mode, see $STATE/sbitx.log"

# ---- SvxLink: reads the mic from one loopback, plays EchoLink audio into the other
if [ "$SVX" = 1 ]; then
	[ "$PARROT" = 0 ] && SVX_AUTOCON=$NODE
	write_svxlink_conf
	: >"$SVX_LOG"
	"$SVXLINK" --config="$SVX_DIR/svxlink.conf" >"$SVX_LOG" 2>&1 &
	SVX_PID=$!
	echo "$SVX_PID" >"$STATE/svxlink.pid"
	if [ "$PARROT" = 1 ]; then
		say "starting SvxLink for a local echo test (log: $SVX_LOG)"
		for _ in $(seq 40); do
			kill -0 "$SVX_PID" 2>/dev/null || { tail -5 "$SVX_LOG" >&2; die "SvxLink exited during startup, see $SVX_LOG"; }
			[ -e "$SQL_PTY" ] && [ -e "$DTMF_PTY" ] && break
			sleep 0.5
		done
		sleep 1
		svx_cmd '1#'
		sleep 1.5
		grep -q 'Activating module Parrot' "$SVX_LOG" || say "WARNING: SvxLink did not switch its echo module on, see: echolink/svx.sh diag"
		say "ECHO TEST: hold the PTT, speak for a few seconds, release. Your words should come"
		say "back from the radio's speaker about a second later. Then run: echolink/svx.sh diag"
		wait "$SBITX_PID"
		exit 0
	fi
	say "starting SvxLink as $(station_get CALLSIGN) (log: $SVX_LOG)"
	for _ in $(seq 60); do
		kill -0 "$SVX_PID" 2>/dev/null || { tail -5 "$SVX_LOG" >&2; die "SvxLink exited during startup, see $SVX_LOG"; }
		[ -e "$SQL_PTY" ] && [ -e "$DTMF_PTY" ] && grep -q 'EchoLink directory status changed to ON' "$SVX_LOG" && break
		sleep 0.5
	done
	if grep -q 'EchoLink directory status changed to ON' "$SVX_LOG"; then
		say "logged in to EchoLink"
	else
		say "WARNING: no EchoLink login after 30 s (wrong callsign or password, or no network)."
		[ -n "${SVX_PROXY_HOST:-}" ] && say "         Or the proxy refused: it may have been taken since. Starting again picks another."
		say "         SvxLink keeps trying."
	fi
	if [ -n "$NODE" ]; then
		say "SvxLink will connect to node $NODE by itself and keep trying every 30 s."
		say "CONNECTED below means it worked. If it only ever shows CONNECTING and"
		say "DISCONNECTED, no answer is coming back: run echolink/svx.sh net, and see the"
		say "SvxLink section of echolink/README.md"
	else
		say "connect to a station with: echolink/svx.sh connect NODE   (9999 = echo test)"
	fi
	say "running. Close sbitx (or run echolink/stop.sh) to end. Connection events follow."
	svx_watch &
	echo $! >"$STATE/svxwatch.pid"
	wait "$SBITX_PID"
	exit 0
fi

# ---- the PTT bridge
# (ECHOLINK_PTT_DOWN / ECHOLINK_PTT_UP: shell commands to run instead of driving EchoLink
# Web, for another client such as qtel; see README.md)
BRIDGE_ARGS=(--cdp "http://127.0.0.1:$CDP_PORT")
if [ -n "${ECHOLINK_PTT_DOWN:-}" ]; then
	BRIDGE_ARGS=(--exec-down "$ECHOLINK_PTT_DOWN" --exec-up "${ECHOLINK_PTT_UP:-true}")
fi
python3 "$EL_DIR/ptt_bridge.py" "${BRIDGE_ARGS[@]}" >"$STATE/bridge.log" 2>&1 &
echo $! >"$STATE/bridge.pid"

# ---- Chromium with EchoLink Web
if [ "$BROWSER" = 1 ]; then
	CHROME=$(find_chromium) || die "Chromium not found (set CHROMIUM=/path/to/chromium)"
	AUDIO_FLAGS=()
	if have_sound_server; then
		# PulseAudio or PipeWire: give EchoLink a sink and a source on the loopbacks and
		# make them the defaults while this runs (EchoLink Web always uses the default
		# devices when it loads). stop.sh puts the old defaults back.
		say "sound server: $(pactl info | sed -n 's/^Server Name: //p')"
		pactl info | sed -n 's/^Default Sink: //p' >"$STATE/old_sink"
		pactl info | sed -n 's/^Default Source: //p' >"$STATE/old_source"
		: >"$STATE/modules"
		if m=$(load_module module-alsa-sink device="$TO_SBITX_HW" sink_name=$SINK_NAME \
			format=s32le rate=48000 channels=2 sink_properties=device.description=EchoLink-to-sBitx); then
			echo "$m" >>"$STATE/modules"
			pactl set-default-sink $SINK_NAME
		else
			say "WARNING: could not create the audio output on $TO_SBITX_HW."
			say "         In EchoLink Web: Settings, Output Device, pick the Loopback device."
		fi
		if m=$(load_module module-alsa-source device="$FROM_SBITX_HW" source_name=$SOURCE_NAME \
			format=s32le rate=48000 channels=2 source_properties=device.description=sBitx-mic-to-EchoLink); then
			echo "$m" >>"$STATE/modules"
			pactl set-default-source $SOURCE_NAME
		else
			say "WARNING: could not create the audio input on $FROM_SBITX_HW."
			say "         In EchoLink Web: Settings, Input Device, pick the Loopback device."
		fi
		export PULSE_SINK=$SINK_NAME PULSE_SOURCE=$SOURCE_NAME
	else
		say "no PulseAudio/PipeWire: pointing Chromium straight at the ALSA loopbacks"
		AUDIO_FLAGS=(--alsa-output-device="plug$TO_SBITX_HW" --alsa-input-device="plug$FROM_SBITX_HW")
	fi
	say "starting Chromium (profile $PROFILE)"
	"$CHROME" --user-data-dir="$PROFILE" --remote-debugging-port="$CDP_PORT" \
		--app="$ECHOLINK_URL" --window-size=780,460 \
		--use-fake-ui-for-media-stream --autoplay-policy=no-user-gesture-required \
		--disable-background-timer-throttling --disable-renderer-backgrounding \
		--disable-backgrounding-occluded-windows --no-first-run --no-default-browser-check \
		"${AUDIO_FLAGS[@]}" >"$STATE/chromium.log" 2>&1 &
	echo $! >"$STATE/chromium.pid"
fi

say "running. Logs are in $STATE. Close sbitx (or run echolink/stop.sh) to end."
say "First time: log in to EchoLink Web in the Chromium window, then connect to a station."
wait "$SBITX_PID"
