#ifndef UNIFIED_QMX_CAT_H
#define UNIFIED_QMX_CAT_H

/* QRP Labs QMX / QMX+ Kenwood TS-480 CAT Protocol Engine.
 *
 * CRITICAL QMX INVARIANT:
 *   QMX treats ANY incoming '\r' (0x0D) byte as a trigger to switch the USB
 *   virtual COM port from CAT mode into Terminal Menu mode!
 *   Every command emitted by this module MUST end strictly with ';' and NEVER
 *   contain '\r' or '\n'.
 */

#include "rig_backend.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*qmx_serial_write_fn)(void *io_ctx, const uint8_t *data, size_t len);
typedef int (*qmx_serial_read_fn)(void *io_ctx, uint8_t *buf, size_t cap);

typedef struct {
	qmx_serial_write_fn write;
	qmx_serial_read_fn read;
	void *io_ctx;

	char rx_buf[512];
	size_t rx_len;

	char id_str[32];
	bool connected;
	bool iq_enabled;
	bool watchdog_armed;
	uint32_t error_count;
	uint64_t last_rx_ms;
	uint64_t last_poll_ms;
	uint64_t last_hb_ms;
	uint64_t poll_interval_ms;

	rig_state_t state;
	rig_meter_t meter;
	char last_reply[96];
} qmx_cat_t;

void qmx_cat_init(qmx_cat_t *c, qmx_serial_write_fn write_fn, qmx_serial_read_fn read_fn, void *io_ctx);
int  qmx_cat_send_raw(qmx_cat_t *c, const char *cmd);
int  qmx_cat_connect_init(qmx_cat_t *c, bool enable_iq, uint64_t now_ms);
int  qmx_cat_poll(qmx_cat_t *c, uint64_t now_ms);
void qmx_cat_feed_bytes(qmx_cat_t *c, const uint8_t *data, size_t len, uint64_t now_ms);

/* Command helpers */
int  qmx_cat_set_freq(qmx_cat_t *c, uint64_t freq_hz);
int  qmx_cat_set_vfo_b(qmx_cat_t *c, uint64_t freq_hz);
int  qmx_cat_set_mode(qmx_cat_t *c, const char *mode);
int  qmx_cat_set_vfo_active(qmx_cat_t *c, char vfo);
int  qmx_cat_set_split(qmx_cat_t *c, bool on);
int  qmx_cat_set_af_gain(qmx_cat_t *c, int32_t pct);
int  qmx_cat_set_rf_gain(qmx_cat_t *c, int32_t db);
int  qmx_cat_set_rit(qmx_cat_t *c, bool on, int32_t rit_hz);
int  qmx_cat_set_wpm(qmx_cat_t *c, int32_t wpm);
int  qmx_cat_send_cw(qmx_cat_t *c, const char *text);
int  qmx_cat_set_tx(qmx_cat_t *c, bool tx_on, uint64_t now_ms);
void qmx_cat_heartbeat(qmx_cat_t *c, uint64_t now_ms);
int  qmx_cat_set_iq_mode(qmx_cat_t *c, bool on);

/* Mode mapping helpers */
char qmx_mode_to_cat_code(const char *mode);
const char *qmx_cat_code_to_mode(char code);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_QMX_CAT_H */
