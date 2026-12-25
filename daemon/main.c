#include "ptt_watchdog.h"
#include "radio_core.h"
#include "rigctld.h"
#include "ws_protocol.h"

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [OPTIONS]\n"
	       "  --port <N>          HTTP/WebSocket port (default 8080)\n"
	       "  --rigctld-port <N>  Hamlib rigctld TCP port, 0 to disable (default 4532)\n"
	       "  --web-root <DIR>    Static web-ui root directory (default web-ui)\n"
	       "  --passkey <KEY>     Remote auth passkey (default 123)\n"
	       "  --watchdog-ms <MS>  Server-side PTT dead-man timeout (default 5000, 1000..15000)\n"
	       "  --db <PATH>         SQLite logbook path (default /tmp/sbitxd_logbook.db)\n"
	       "  --mock-hw           Run with mocked RF/ALSA/GPIO hardware\n"
	       "  --sim-rf            Generate live simulated HF signals & FT8 decodes\n"
	       "  -h, --help          Show this help\n",
	       prog);
}

int main(int argc, char **argv)
{
	uint16_t http_port = 8080;
	uint16_t rig_port = 4532;
	const char *web_root = "web-ui";
	const char *passkey = "123";
	const char *db_path = "/tmp/sbitxd_logbook.db";
	uint32_t watchdog_ms = PTT_WD_DEFAULT_TTL_MS;
	bool mock_hw = false;
	bool sim_rf = false;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			print_usage(argv[0]);
			return 0;
		} else if (!strcmp(argv[i], "--port") && i + 1 < argc) {
			http_port = (uint16_t)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--rigctld-port") && i + 1 < argc) {
			rig_port = (uint16_t)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--web-root") && i + 1 < argc) {
			web_root = argv[++i];
		} else if (!strcmp(argv[i], "--passkey") && i + 1 < argc) {
			passkey = argv[++i];
		} else if (!strcmp(argv[i], "--watchdog-ms") && i + 1 < argc) {
			watchdog_ms = (uint32_t)atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--db") && i + 1 < argc) {
			db_path = argv[++i];
		} else if (!strcmp(argv[i], "--mock-hw")) {
			mock_hw = true;
		} else if (!strcmp(argv[i], "--sim-rf")) {
			sim_rf = true;
		}
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, SIG_IGN);

	radio_core_opts_t ropts = {
		.mock_hw = mock_hw,
		.sim_rf = sim_rf,
		.watchdog_ms = watchdog_ms,
		.db_path = db_path,
		.passkey = passkey,
	};
	if (radio_core_init(&ropts) != 0) {
		fprintf(stderr, "sbitxd: radio_core_init failed\n");
		return 1;
	}

	ws_server_opts_t wopts = {
		.http_port = http_port,
		.web_root = web_root,
	};
	if (ws_server_init(&wopts) != 0) {
		radio_core_shutdown();
		return 1;
	}

	if (rig_port > 0 && rigctld_start(rig_port) != 0) {
		fprintf(stderr, "sbitxd: failed to start rigctld on port %u\n", rig_port);
		ws_server_shutdown();
		radio_core_shutdown();
		return 1;
	}

	printf("sbitxd ready: http=0.0.0.0:%u ws=/ws/v1 rigctld=%u watchdog=%ums sim_rf=%d web_root=%s\n",
	       http_port, rig_port, ptt_wd_get_default_ttl(radio_core_watchdog()),
	       sim_rf ? 1 : 0, web_root);
	fflush(stdout);

	while (!g_stop)
		ws_server_poll(20);

	printf("sbitxd shutting down cleanly (dropping TX)...\n");
	rigctld_stop();
	ws_server_shutdown();
	radio_core_shutdown();
	return 0;
}
