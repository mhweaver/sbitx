#!/bin/bash
# Show what EchoLink mode depends on, without changing anything.
#
#   echolink/preflight.sh          sound cards, sound server, Chromium, GPIO levels
#   echolink/preflight.sh --mic    also record 5 s from the codec and print the level of
#                                  each channel (speak into the hand mic, PTT NOT pressed;
#                                  sbitx must not be running). The right channel is the mic.
. "$(dirname "$0")/common.sh"

echo "== ALSA cards (expect: 0 audioinjectorpi, 1 Loopback, 2 Loopback_1)"
cat /proc/asound/cards 2>/dev/null || echo "   no /proc/asound/cards"

echo; echo "== loopback ends in use"
for s in card1/pcm0p card1/pcm1c card2/pcm0p card2/pcm1c; do
	f=/proc/asound/$s/sub0/status
	[ -r "$f" ] && echo "   $s: $(head -1 "$f")"
done

echo; echo "== sound server"
if have_sound_server; then
	pactl info | grep -E 'Server Name|Server Version|Default Sink|Default Source' | sed 's/^/   /'
else
	echo "   none answering pactl (Chromium will be pointed at ALSA directly)"
fi
pgrep -a 'pulseaudio|pipewire|wireplumber' | sed 's/^/   /'

echo; echo "== programs"
if c=$(find_chromium); then echo "   $c: $("$c" --version 2>/dev/null)"; else echo "   Chromium: NOT FOUND"; fi
echo "   $(python3 --version 2>&1)"
if [ -x "$SBITX_DIR/sbitx" ] && "$SBITX_DIR/sbitx" --help | grep -q -- --echolink; then
	echo "   $SBITX_DIR/sbitx: has --echolink"
else
	echo "   $SBITX_DIR/sbitx: missing, or built without --echolink"
fi
if v=$(find_svxlink); then
	echo "   $v: found (only needed for start.sh --svxlink)"
	if pgrep -x svxlink >/dev/null && ! kill -0 "$(cat "$STATE/svxlink.pid" 2>/dev/null)" 2>/dev/null; then
		echo "   WARNING: a svxlink not started by start.sh is running. The packaged service uses the"
		echo "            radio's sound card. Stop it with: sudo systemctl disable --now svxlink"
	fi
	[ -f "$STATION" ] && echo "   $STATION: callsign $(station_get CALLSIGN)" || echo "   $STATION: not created yet"
else
	echo "   svxlink: not installed (only needed for start.sh --svxlink)"
fi
pgrep -x sbitx >/dev/null && echo "   sbitx is running (pid $(pgrep -x sbitx | tr '\n' ' '))"

echo; echo "== GPIO (BCM 23 = T/R line, must read lo; BCM 4 = hand-mic PTT, lo while pressed)"
if command -v pinctrl >/dev/null 2>&1; then
	pinctrl get 23 | sed 's/^/   /'; pinctrl get 4 | sed 's/^/   /'
elif command -v raspi-gpio >/dev/null 2>&1; then
	raspi-gpio get 23 | sed 's/^/   /'; raspi-gpio get 4 | sed 's/^/   /'
else
	echo "   neither pinctrl nor raspi-gpio found"
fi

if [ "${1:-}" = --mic ]; then
	echo; echo "== mic test: speak into the hand mic for 5 seconds, PTT not pressed"
	if pgrep -x sbitx >/dev/null; then
		echo "   sbitx is running and owns the codec: close it first"; exit 1
	fi
	tmp=$(mktemp --suffix=.raw)
	arecord -q -D plughw:CARD=audioinjectorpi,DEV=0 -t raw -c 2 -r 96000 -f S32_LE -d 5 "$tmp" || exit 1
	python3 - "$tmp" <<'PY'
import array, math, sys
a = array.array("i"); a.frombytes(open(sys.argv[1], "rb").read())
for name, ch in (("left  (receiver IF)", a[0::2]), ("right (mic)        ", a[1::2])):
    mean = sum(ch) / len(ch)
    rms = math.sqrt(sum((x - mean) ** 2 for x in ch[::8]) / (len(ch) / 8))
    peak = max(abs(x - mean) for x in ch[::8])
    print(f"   {name}: rms {20 * math.log10(rms / 2**31 + 1e-12):6.1f} dBFS, peak {20 * math.log10(peak / 2**31 + 1e-12):6.1f} dBFS")
print("   A live mic shows the right channel well above its level in a silent room\n"
      "   (run this twice, once silent and once speaking, to compare).")
PY
	rm -f "$tmp"
fi
