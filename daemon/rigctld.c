#include "rigctld.h"
#include "radio_core.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define RIGCTLD_MAX_CLIENTS 8

typedef struct {
	int fd;
	char owner_id[48];
	char line_buf[512];
	size_t line_len;
} rig_client_t;

static int g_listen_fd = -1;
static volatile bool g_rig_running = false;
static pthread_t g_rig_thread;
static bool g_rig_thread_started = false;
static rig_client_t g_clients[RIGCTLD_MAX_CLIENTS];

static void send_str(int fd, const char *s)
{
	if (fd < 0 || !s) return;
	ssize_t ignored = send(fd, s, strlen(s), MSG_NOSIGNAL);
	(void)ignored;
}

static void handle_rig_command(rig_client_t *cl, char *line)
{
	while (*line == ' ' || *line == '\t') line++;
	if (!*line) return;

	char resp[256];
	radio_state_snapshot_t st;
	radio_core_get_state(&st);

	if (!strcmp(line, "f") || !strcmp(line, "\\get_freq")) {
		snprintf(resp, sizeof(resp), "%llu\n", (unsigned long long)st.freq_hz);
		send_str(cl->fd, resp);
	} else if (!strncmp(line, "F ", 2) || !strncmp(line, "\\set_freq ", 10)) {
		const char *arg = strchr(line, ' ');
		if (arg) {
			uint64_t hz = (uint64_t)strtoull(arg + 1, NULL, 10);
			radio_core_set_freq(hz);
			send_str(cl->fd, "RPRT 0\n");
		} else {
			send_str(cl->fd, "RPRT -1\n");
		}
	} else if (!strcmp(line, "m") || !strcmp(line, "\\get_mode")) {
		const char *m = st.mode;
		if (!strcmp(m, "FT8") || !strcmp(m, "FT4") || !strcmp(m, "DIGI"))
			m = "PKTUSB";
		snprintf(resp, sizeof(resp), "%s\n%d\n", m, st.bw_high_hz - st.bw_low_hz);
		send_str(cl->fd, resp);
	} else if (!strncmp(line, "M ", 2) || !strncmp(line, "\\set_mode ", 10)) {
		char mode_tok[32] = { 0 };
		int bw = 0;
		const char *arg = strchr(line, ' ');
		if (arg && sscanf(arg + 1, "%31s %d", mode_tok, &bw) >= 1) {
			if (!strcasecmp(mode_tok, "PKTUSB"))
				radio_core_set_mode("USB");
			else if (!strcasecmp(mode_tok, "PKTLSB"))
				radio_core_set_mode("LSB");
			else
				radio_core_set_mode(mode_tok);
			if (bw >= 50 && bw <= 6000)
				radio_core_set_bw(200, 200 + bw);
			send_str(cl->fd, "RPRT 0\n");
		} else {
			send_str(cl->fd, "RPRT -1\n");
		}
	} else if (!strcmp(line, "t") || !strcmp(line, "\\get_ptt")) {
		snprintf(resp, sizeof(resp), "%d\n", st.tx ? 1 : 0);
		send_str(cl->fd, resp);
	} else if (!strncmp(line, "T ", 2) || !strncmp(line, "\\set_ptt ", 9)) {
		const char *arg = strchr(line, ' ');
		int ptt = arg ? atoi(arg + 1) : 0;
		if (ptt) {
			char lease[48];
			uint32_t ttl = 0;
			int rc = radio_core_tx_acquire(PTT_SRC_RIGCTLD, cl->owner_id, 0, false,
			                               lease, sizeof(lease), &ttl);
			send_str(cl->fd, rc == 0 ? "RPRT 0\n" : "RPRT -1\n");
		} else {
			radio_core_tx_release(cl->owner_id, NULL);
			send_str(cl->fd, "RPRT 0\n");
		}
	} else if (!strcmp(line, "v") || !strcmp(line, "\\get_vfo")) {
		snprintf(resp, sizeof(resp), "VFO%s\n", st.vfo_active);
		send_str(cl->fd, resp);
	} else if (!strncmp(line, "V ", 2) || !strncmp(line, "\\set_vfo ", 9)) {
		const char *arg = strchr(line, ' ');
		if (arg) {
			if (strstr(arg, "B") || strstr(arg, "b"))
				radio_core_set_vfo("B");
			else
				radio_core_set_vfo("A");
			send_str(cl->fd, "RPRT 0\n");
		}
	} else if (!strcmp(line, "s") || !strcmp(line, "\\get_split_vfo")) {
		snprintf(resp, sizeof(resp), "%d\nVFO%s\n", st.split ? 1 : 0, st.split ? "B" : "A");
		send_str(cl->fd, resp);
	} else if (!strcmp(line, "\\chk_vfo")) {
		send_str(cl->fd, "0\n");
	} else if (!strcmp(line, "\\dump_state")) {
		send_str(cl->fd, "0\n2\n2\n150000.0 30000000.0 0x1ff -1 -1 0x10000003 0x3\n0 0 0 0 0 0 0\n"
		                 "1800000.0 30000000.0 0x1ff 5000 100000 0x10000003 0x3\n0 0 0 0 0 0 0\n"
		                 "0x1ff 1\n0 0\n0x1ff 2400\n0 0\n0\n0\n0\n0\n0\n0\n0\n0\n0\n");
	} else if (!strcmp(line, "q") || !strcmp(line, "Q")) {
		radio_core_tx_owner_disconnected(cl->owner_id, NULL);
		close(cl->fd);
		cl->fd = -1;
	} else {
		send_str(cl->fd, "RPRT 0\n");
	}
}

static void *rigctld_thread_fn(void *arg)
{
	(void)arg;
	static uint64_t cl_seq = 0;

	while (g_rig_running) {
		fd_set rfds;
		FD_ZERO(&rfds);
		int max_fd = g_listen_fd;
		if (g_listen_fd >= 0)
			FD_SET(g_listen_fd, &rfds);

		for (int i = 0; i < RIGCTLD_MAX_CLIENTS; i++) {
			if (g_clients[i].fd >= 0) {
				FD_SET(g_clients[i].fd, &rfds);
				if (g_clients[i].fd > max_fd)
					max_fd = g_clients[i].fd;
			}
		}

		struct timeval tv = { .tv_sec = 0, .tv_usec = 50000 };
		int ready = select(max_fd + 1, &rfds, NULL, NULL, &tv);
		if (ready <= 0)
			continue;

		if (g_listen_fd >= 0 && FD_ISSET(g_listen_fd, &rfds)) {
			int cfd = accept(g_listen_fd, NULL, NULL);
			if (cfd >= 0) {
				int placed = 0;
				for (int i = 0; i < RIGCTLD_MAX_CLIENTS; i++) {
					if (g_clients[i].fd < 0) {
						memset(&g_clients[i], 0, sizeof(g_clients[i]));
						g_clients[i].fd = cfd;
						cl_seq++;
						snprintf(g_clients[i].owner_id, sizeof(g_clients[i].owner_id),
						         "rigctld-%llu", (unsigned long long)cl_seq);
						placed = 1;
						break;
					}
				}
				if (!placed)
					close(cfd);
			}
		}

		for (int i = 0; i < RIGCTLD_MAX_CLIENTS; i++) {
			if (g_clients[i].fd < 0 || !FD_ISSET(g_clients[i].fd, &rfds))
				continue;
			char tmp[256];
			ssize_t n = recv(g_clients[i].fd, tmp, sizeof(tmp), 0);
			if (n <= 0) {
				radio_core_tx_owner_disconnected(g_clients[i].owner_id, NULL);
				close(g_clients[i].fd);
				g_clients[i].fd = -1;
				continue;
			}
			for (ssize_t k = 0; k < n && g_clients[i].fd >= 0; k++) {
				char ch = tmp[k];
				if (ch == '\r') continue;
				if (ch == '\n') {
					g_clients[i].line_buf[g_clients[i].line_len] = '\0';
					handle_rig_command(&g_clients[i], g_clients[i].line_buf);
					g_clients[i].line_len = 0;
				} else if (g_clients[i].line_len + 1 < sizeof(g_clients[i].line_buf)) {
					g_clients[i].line_buf[g_clients[i].line_len++] = ch;
				}
			}
		}
	}

	for (int i = 0; i < RIGCTLD_MAX_CLIENTS; i++) {
		if (g_clients[i].fd >= 0) {
			radio_core_tx_owner_disconnected(g_clients[i].owner_id, NULL);
			close(g_clients[i].fd);
			g_clients[i].fd = -1;
		}
	}
	return NULL;
}

int rigctld_start(uint16_t port)
{
	if (port == 0)
		return 0;
	for (int i = 0; i < RIGCTLD_MAX_CLIENTS; i++)
		g_clients[i].fd = -1;

	g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (g_listen_fd < 0)
		return -1;
	int opt = 1;
	setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);

	if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
	    listen(g_listen_fd, 8) != 0) {
		close(g_listen_fd);
		g_listen_fd = -1;
		return -1;
	}

	g_rig_running = true;
	if (pthread_create(&g_rig_thread, NULL, rigctld_thread_fn, NULL) != 0) {
		g_rig_running = false;
		close(g_listen_fd);
		g_listen_fd = -1;
		return -1;
	}
	g_rig_thread_started = true;
	return 0;
}

void rigctld_stop(void)
{
	g_rig_running = false;
	if (g_rig_thread_started) {
		pthread_join(g_rig_thread, NULL);
		g_rig_thread_started = false;
	}
	if (g_listen_fd >= 0) {
		close(g_listen_fd);
		g_listen_fd = -1;
	}
}
