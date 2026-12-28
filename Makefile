TARGET = sbitx
SOURCES = $(wildcard src/*.c)
CLU_SOURCES = clu/src/awards_enum.c clu/src/dxcc.c clu/src/locator.c
ALL_SOURCES = $(SOURCES) $(CLU_SOURCES)
OBJECTS = $(ALL_SOURCES:.c=.o)
FFTOBJ = ft8_lib/.build/fft/kiss_fft.o ft8_lib/.build/fft/kiss_fftr.o
HEADERS = $(wildcard src/*.h)
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0 2>/dev/null)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0 2>/dev/null)
CFLAGS = $(GTK_CFLAGS) -I. -Iclu/src
LIBS = -lwiringPi -lasound -lm -lfftw3 -lfftw3f -pthread -lsqlite3 -lnsl -lrt -lssl -lcrypto -lpcre2-8 ft8_lib/libft8.a $(GTK_LIBS)
ifdef SBITX_DEBUG
CFLAGS += -ggdb3 -fsanitize=address
LIBS += -fsanitize=address -static-libasan
endif
CC = gcc
LINK = gcc
STRIP = strip
# Define Mongoose SSL flags: ensure OpenSSL is properly enabled
MONGOOSE_FLAGS = -DMG_ENABLE_OPENSSL=1 -DMG_ENABLE_MBEDTLS=0 -DMG_ENABLE_LINES=1 -DMG_TLS=MG_TLS_OPENSSL -DMG_ENABLE_SSI=0 -DMG_ENABLE_IPV6=0
GLIB_CFLAGS = $(shell pkg-config --cflags glib-2.0 2>/dev/null)
GLIB_LIBS = $(shell pkg-config --libs glib-2.0 2>/dev/null)

TEST_BUILD_DIR = /tmp/sbitx-tests
TEST_SAN_FLAGS = -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wno-unused-function
TEST_INC = -Itests/c -Itests/c/mocks/include -Isrc -I. -Iclu/src $(GLIB_CFLAGS)
TEST_COMMON_LIBS = -lfftw3 -lfftw3f $(GLIB_LIBS) -lm -pthread
TEST_MOCK_SRCS = tests/c/mocks/mock_hal.c tests/c/mocks/mock_sdr_ui.c
TEST_SDR_CORE_SRCS = src/sbitx.c src/fft_filter.c src/vfo.c src/queue.c src/ini.c \
	src/para_eq.c src/cessb.c src/squelch.c src/panadapter_fft.c

TEST_C_BINS = \
	$(TEST_BUILD_DIR)/test_sdr_request \
	$(TEST_BUILD_DIR)/test_ftx_queue \
	$(TEST_BUILD_DIR)/test_panadapter_fft \
	$(TEST_BUILD_DIR)/test_audio_pipeline

DAEMON_SRCS = daemon/main.c daemon/ptt_watchdog.c daemon/radio_core.c \
	daemon/ws_protocol.c daemon/rigctld.c
DAEMON_INC = -Idaemon -Isrc -I. -Iclu/src $(GLIB_CFLAGS)
DAEMON_CORE_SRCS = $(TEST_SDR_CORE_SRCS) src/modems.c src/modem_cw.c src/modem_ft8.c $(CLU_SOURCES)
DAEMON_LIBS = $(FFTOBJ) ft8_lib/libft8.a -lsqlite3 -lfftw3 -lfftw3f -lssl -lcrypto $(GLIB_LIBS) -lm -pthread

$(TARGET): $(OBJECTS) ft8_lib/libft8.a
	$(LINK) $(LFLAGS) -o $(TARGET) $(OBJECTS) $(FFTOBJ) $(LIBPATH) $(LIBS)
	sudo setcap CAP_SYS_TIME+ep $(TARGET) # Provide capability to adjust the local system time -W2JON

src/mongoose.o: src/mongoose.c
	$(CC) -c $(CFLAGS) $(DEBUGFLAGS) $(INCPATH) $(MONGOOSE_FLAGS) -o $@ $<

$(TEST_BUILD_DIR)/mongoose_daemon.o: src/mongoose.c | $(TEST_BUILD_DIR)
	$(CC) -O2 -c $(DAEMON_INC) $(MONGOOSE_FLAGS) -o $@ $<

sbitxd-mock: $(DAEMON_SRCS) $(DAEMON_CORE_SRCS) tests/c/mocks/mock_hal.c $(TEST_BUILD_DIR)/mongoose_daemon.o ft8_lib/libft8.a
	$(CC) -std=gnu11 -O2 -g -Wall -Wno-unused-function -Itests/c/mocks/include $(DAEMON_INC) -o $@ \
		$(DAEMON_SRCS) $(DAEMON_CORE_SRCS) tests/c/mocks/mock_hal.c $(TEST_BUILD_DIR)/mongoose_daemon.o $(DAEMON_LIBS)

sbitxd: $(DAEMON_SRCS) daemon/hw_bridge.c $(DAEMON_CORE_SRCS) src/sbitx_sound.c src/si5351v2.c src/i2cbb.c $(TEST_BUILD_DIR)/mongoose_daemon.o ft8_lib/libft8.a
	$(CC) -std=gnu11 -O2 -g -Wall -Wno-unused-function $(DAEMON_INC) -o $@ \
		$(DAEMON_SRCS) daemon/hw_bridge.c $(DAEMON_CORE_SRCS) src/sbitx_sound.c src/si5351v2.c src/i2cbb.c \
		$(TEST_BUILD_DIR)/mongoose_daemon.o $(DAEMON_LIBS) -lwiringPi -lasound

ifndef SBITX_DEBUG
src/panadapter_fft.o: CFLAGS += -O3
endif

.c.o:
	$(CC) -c $(CFLAGS) $(DEBUGFLAGS) $(INCPATH) -o $@ $<

ft8_lib/libft8.a:
ifdef SBITX_DEBUG
	$(MAKE) FT8_DEBUG=1 -C ft8_lib
else
	$(MAKE) -C ft8_lib
endif

clean:
	-rm -f $(OBJECTS)
	-rm -f *~ core *.core
	-rm -f $(TARGET) sbitxd sbitxd-mock
	-rm -rf $(TEST_BUILD_DIR)

$(TEST_BUILD_DIR):
	mkdir -p $(TEST_BUILD_DIR)

$(TEST_BUILD_DIR)/test_sdr_request: tests/c/test_sdr_request.c $(TEST_SDR_CORE_SRCS) $(TEST_MOCK_SRCS) | $(TEST_BUILD_DIR)
	$(CC) $(TEST_SAN_FLAGS) $(TEST_INC) -o $@ tests/c/test_sdr_request.c $(TEST_SDR_CORE_SRCS) $(TEST_MOCK_SRCS) $(TEST_COMMON_LIBS)

$(TEST_BUILD_DIR)/test_audio_pipeline: tests/c/test_audio_pipeline.c $(TEST_SDR_CORE_SRCS) $(TEST_MOCK_SRCS) | $(TEST_BUILD_DIR)
	$(CC) $(TEST_SAN_FLAGS) $(TEST_INC) -o $@ tests/c/test_audio_pipeline.c $(TEST_SDR_CORE_SRCS) $(TEST_MOCK_SRCS) $(TEST_COMMON_LIBS)

$(TEST_BUILD_DIR)/test_panadapter_fft: tests/c/test_panadapter_fft.c src/panadapter_fft.c src/panadapter_view.c src/panadapter_presets.c | $(TEST_BUILD_DIR)
	$(CC) $(TEST_SAN_FLAGS) $(TEST_INC) -o $@ tests/c/test_panadapter_fft.c src/panadapter_fft.c src/panadapter_view.c src/panadapter_presets.c -lfftw3f -lm -pthread

$(TEST_BUILD_DIR)/test_ftx_queue: tests/c/test_ftx_queue.c src/modem_ft8.c $(CLU_SOURCES) $(TEST_MOCK_SRCS) ft8_lib/libft8.a | $(TEST_BUILD_DIR)
	$(CC) $(TEST_SAN_FLAGS) $(TEST_INC) $(GLIB_CFLAGS) -o $@ tests/c/test_ftx_queue.c src/modem_ft8.c $(CLU_SOURCES) $(TEST_MOCK_SRCS) $(FFTOBJ) ft8_lib/libft8.a $(GLIB_LIBS) -lm -pthread

.PHONY: test test-c test-integration test-ui test-lvgl test-wasm
test: test-c test-integration test-ui test-lvgl test-wasm

test-c: $(TEST_C_BINS)
	@status=0; \
	for bin in $(TEST_C_BINS); do \
		echo "=== Running $$bin (ASan+UBSan) ==="; \
		case "$$bin" in \
			*test_sdr_request|*test_audio_pipeline) lsan=0 ;; \
			*) lsan=1 ;; \
		esac; \
		ASAN_OPTIONS="detect_leaks=$$lsan:halt_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" $$bin || status=1; \
	done; \
	exit $$status

test-integration: sbitxd-mock
	@if [ -x tests/integration/run.sh ]; then \
		tests/integration/run.sh; \
	else \
		echo "=== test-integration: no integration harness yet ==="; \
	fi

test-ui: sbitxd-mock
	@if [ -x tests/e2e/run.sh ]; then \
		tests/e2e/run.sh; \
	else \
		echo "=== test-ui: no E2E UI harness yet ==="; \
	fi

test-lvgl:
	$(MAKE) -C lvgl-ui -j$$(nproc) tests snapshots drm

test-wasm:
	$(MAKE) -C lvgl-ui -j$$(nproc) wasm wasm-single
	python3 tests/e2e/test_lvgl_wasm.py
