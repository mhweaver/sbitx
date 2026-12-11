#!/bin/bash
# Build sBitx for a machine with no radio hardware (x86_64 Linux, no Pi, no sound card).
#
# The application sources under src/ are compiled unmodified. Only the hardware
# libraries are swapped at build time:
#   <wiringPi.h>, -lwiringPi   -> sim/include/*.h + sim/wiringpi_stub.c
#   -lasound                   -> sim/alsa_stub.c (feeds a recorded/synthetic IF file)
#   bit-banged I2C writes      -> sim/i2c_wrap.c via -Wl,--wrap
#
# Output: sim/build/sbitx (or $SBITX_SIM_OUT/sbitx)
#
# Usage: sim/build.sh [--deps]     (--deps also apt-installs the build dependencies)
set -euo pipefail

SIM=$(cd "$(dirname "$0")" && pwd)
# SBITX_SIM_SRC: the sBitx source tree to build (default: the one this script sits in).
# Point it at a checkout of another branch to build that with the same stand-ins;
# set SBITX_SIM_OUT too so the two builds do not share object files.
ROOT=${SBITX_SIM_SRC:-$(dirname "$SIM")}
OUT=${SBITX_SIM_OUT:-$SIM/build}
cd "$ROOT"

if [ "${1:-}" = "--deps" ]; then
	export DEBIAN_FRONTEND=noninteractive
	apt-get update -qq
	apt-get install -y -qq --no-install-recommends \
		libgtk-3-dev libfftw3-dev libasound2-dev libsqlite3-dev sqlite3 \
		libssl-dev libpcre2-dev libnsl-dev xvfb xdotool x11-utils imagemagick
fi

[ -f ft8_lib/Makefile ] && [ -f clu/src/dxcc.c ] || git submodule update --init --depth 1

make -s -C ft8_lib

CC=${CC:-gcc}
OPT=${OPT:--O2}
GTK_CFLAGS=$(pkg-config --cflags gtk+-3.0)
GTK_LIBS=$(pkg-config --libs gtk+-3.0)
# -I$SIM/include comes first so the stand-in wiringPi headers are the ones found
CFLAGS="$OPT -w -I$SIM/include $GTK_CFLAGS -I. -Iclu/src"
MONGOOSE_FLAGS="-DMG_ENABLE_OPENSSL=1 -DMG_ENABLE_MBEDTLS=0 -DMG_ENABLE_LINES=1 -DMG_TLS=MG_TLS_OPENSSL -DMG_ENABLE_SSI=0 -DMG_ENABLE_IPV6=0"

mkdir -p "$OUT/obj"
compile() { # compile <source> <object> [extra flags]
	local src=$1 obj=$2
	shift 2
	if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ]; then
		echo "  CC $src"
		$CC -c $CFLAGS "$@" -o "$obj" "$src"
	fi
}

OBJS=()
pids=()
for src in src/*.c clu/src/awards_enum.c clu/src/dxcc.c clu/src/locator.c \
	"$SIM/wiringpi_stub.c" "$SIM/alsa_stub.c" "$SIM/i2c_wrap.c"; do
	obj=$OUT/obj/$(basename "${src%.c}").o
	OBJS+=("$obj")
	if [ "$src" = src/mongoose.c ]; then
		compile "$src" "$obj" $MONGOOSE_FLAGS &
	else
		compile "$src" "$obj" &
	fi
	pids+=($!)
	# keep at most $(nproc) compilers running
	if [ "${#pids[@]}" -ge "$(nproc)" ]; then
		wait "${pids[0]}"
		pids=("${pids[@]:1}")
	fi
done
for p in "${pids[@]}"; do wait "$p"; done

echo "  LINK $OUT/sbitx"
$CC -o "$OUT/sbitx" "${OBJS[@]}" \
	ft8_lib/.build/fft/kiss_fft.o ft8_lib/.build/fft/kiss_fftr.o \
	-Wl,--wrap=i2cbb_write_byte_data \
	-lm -lfftw3 -lfftw3f -pthread -lsqlite3 -lnsl -lrt -lssl -lcrypto -lpcre2-8 \
	ft8_lib/libft8.a $GTK_LIBS
echo "built $OUT/sbitx"
