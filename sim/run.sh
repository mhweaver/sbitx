#!/bin/bash
# Start the hardware-free sBitx (sim/build/sbitx) under a headless X server.
#
# Usage: sim/run.sh start <if-file> [WIDTHxHEIGHT]   start Xvfb + sbitx (default 1280x720)
#        sim/run.sh stop                             stop both
#        sim/run.sh shot <out.png>                   screenshot the whole screen
#
# The app runs from a private copy of data/ and web/ in $SBITX_SIM_RUN (default
# /tmp/sbitx-sim) with HOME pointed there, so the checkout's data/ is never written.
# /home/pi/sbitx (hardcoded in a few places in the sources) is symlinked to the copy
# when it does not already exist.
set -euo pipefail

SIM=$(cd "$(dirname "$0")" && pwd)
# SBITX_SIM_SRC / SBITX_SIM_OUT: as for build.sh. Use a different SBITX_SIM_RUN per source
# tree, because data/ and web/ are copied from the tree only once.
ROOT=${SBITX_SIM_SRC:-$(dirname "$SIM")}
OUT=${SBITX_SIM_OUT:-$SIM/build}
RUN=${SBITX_SIM_RUN:-/tmp/sbitx-sim}
APP=$RUN/home/sbitx
export DISPLAY=${SBITX_SIM_DISPLAY:-:99}

case "${1:-}" in
start)
	IF_FILE=${2:-}
	GEOM=${3:-1280x720}
	"$0" stop >/dev/null 2>&1 || true
	mkdir -p "$APP"
	for d in data web ssl; do
		[ -d "$APP/$d" ] || cp -a "$ROOT/$d" "$APP/$d"
	done
	mkdir -p "$APP/clu/share" "$APP/audio"
	cp -a "$ROOT/clu/share/." "$APP/clu/share/"
	cp -a "$ROOT/sbitx_icon.png" "$APP/" 2>/dev/null || true
	printf '#!/bin/sh\nexit 0\n' > "$APP/update-cty.sh"   # no network fetches from the sim
	chmod +x "$APP/update-cty.sh"
	cp "$OUT/sbitx" "$APP/sbitx"
	if [ ! -f "$APP/data/sbitx.db" ]; then
		(cd "$APP/data" && sqlite3 sbitx.db < create_db.sql && sqlite3 sbitx.db < add_ftx_rules.sql)
	fi
	# Always start from default_settings.ini. The app's saved user_settings.ini contains the
	# CTCSS tone fields, and loading those overruns a 100-byte buffer in set_field()
	# (src/sbitx_gtk.c, "char b[100]" vs a ~290-character selection list). The Pi build
	# survives that; this hardened x86-64 build aborts on it. Not loading the file avoids it.
	rm -f "$APP/data/user_settings.ini"
	# ui_scale 1.0: the 800x480 layout's field sizes, stretched to the X screen like a desktop/VNC session
	printf 'display_type=1\n' > "$APP/data/display_settings.ini"
	[ -e /home/pi/sbitx ] || { mkdir -p /home/pi && ln -s "$APP" /home/pi/sbitx; } 2>/dev/null || true

	Xvfb "$DISPLAY" -screen 0 "${GEOM}x24" -nolisten tcp >"$RUN/xvfb.log" 2>&1 &
	echo $! > "$RUN/xvfb.pid"
	for _ in $(seq 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done

	cd "$APP"
	HOME=$RUN/home SBITX_SIM_IF=$IF_FILE GDK_BACKEND=x11 NO_AT_BRIDGE=1 \
		nohup ./sbitx ${SBITX_SIM_ARGS:-} >"$RUN/sbitx.log" 2>&1 &
	echo $! > "$RUN/sbitx.pid"
	# There is no window manager, so stretch the main window over the whole screen ourselves
	# (on the radio the desktop does this). The window title gains the version once the UI is up.
	for _ in $(seq 120); do
		WIN=$(xdotool search --name '^sbitx v' 2>/dev/null | head -1) && [ -n "$WIN" ] && break
		sleep 0.5
	done
	[ -n "${WIN:-}" ] || { echo "sbitx window never appeared, see $RUN/sbitx.log" >&2; exit 1; }
	xdotool windowmove "$WIN" 0 0 windowsize "$WIN" "${GEOM%x*}" "${GEOM#*x}"
	# wait for the sound thread (the app starts it last)
	for _ in $(seq 120); do grep -q 'IF file\|input is silence' "$RUN/sbitx.log" && break; sleep 0.5; done
	echo "sbitx pid $(cat "$RUN/sbitx.pid") on $DISPLAY (${GEOM}), log $RUN/sbitx.log"
	;;
stop)
	# Wait for each process to be gone: the app holds a lock on /tmp/sbitx.pid and a new
	# instance exits silently while the old one is still shutting down.
	for f in sbitx xvfb; do
		[ -f "$RUN/$f.pid" ] || continue
		pid=$(cat "$RUN/$f.pid")
		kill "$pid" 2>/dev/null || true
		for _ in $(seq 50); do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
		kill -9 "$pid" 2>/dev/null || true
		rm -f "$RUN/$f.pid"
	done
	;;
shot)
	import -window root "${2:?output file}"
	;;
*)
	sed -n 2,12p "$0"
	exit 1
	;;
esac
