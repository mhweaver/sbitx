#ifndef SBITXD_WS_PROTOCOL_H
#define SBITXD_WS_PROTOCOL_H

#include <stdint.h>

typedef struct {
	uint16_t http_port;
	const char *web_root;
} ws_server_opts_t;

int ws_server_init(const ws_server_opts_t *opts);
void ws_server_poll(int timeout_ms);
void ws_server_shutdown(void);

#endif /* SBITXD_WS_PROTOCOL_H */
