#!/bin/bash
# Start sBitx in EchoLink mode, with EchoLink Web in Chromium and the PTT bridge.
#
#   echolink/start.sh [--replace] [--no-browser] [sbitx options, e.g. -f]
#
#   --replace     stop an sbitx that is already running (the codec cannot be shared)
#   --no-browser  start only sbitx and the PTT bridge (for qtel, or a browser you start)
#
# Everything this starts is stopped again when sbitx exits, or by echolink/stop.sh.
# Normal operation is unaffected: start sbitx the usual way afterwards.
set -u
. "$(dirname "$0")/common.sh"

REPLACE=0; BROWSER=1; SBITX_ARGS=()
for a in "$@"; do
	case $a in
	--replace) REPLACE=1 ;;
	--no-browser) BROWSER=0 ;;
	-h|--help) sed -n 2,10p "$0"; exit 0 ;;
	*) SBITX_ARGS+=("$a") ;;
	esac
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
