#include "sbitx_ws_backend.h"
#include "ws_v1_codec.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void put_u16_le(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xff); p[1] = (uint8_t)((v >> 8) & 0xff); }
static void put_u64_le(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)((v >> (8 * i)) & 0xff); }
static void put_f64_le(uint8_t *p, double d) { uint64_t b = 0; memcpy(&b, &d, sizeof(b)); put_u64_le(p, b); }

static char g_last_tx[512];
static int capture_tx(void *ctx, const char *json, size_t len)
{
	(void)ctx;
	if (len >= sizeof(g_last_tx)) len = sizeof(g_last_tx) - 1;
	memcpy(g_last_tx, json, len);
	g_last_tx[len] = '\0';
	return (int)len;
}

int main(void)
{
	ws_transport_t tr = { .send_text = capture_tx, .passkey = "123" };
	rig_backend_t *be = sbitx_ws_backend_create(&tr);
	assert(be != NULL);

	sbitx_ws_backend_on_open(be);
	assert(strstr(g_last_tx, "\"type\":\"session.hello\"") != NULL);

	const char *welcome = "{\"v\":1,\"type\":\"session.welcome\",\"payload\":{\"rig_id\":\"sbitx\",\"watchdog_default_ms\":4000}}";
	sbitx_ws_backend_on_text(be, welcome, strlen(welcome), 100);

	const char *snap =
		"{\"v\":1,\"type\":\"state.snapshot\",\"payload\":{"
		"\"freq_hz\":14074000,\"mode\":\"FT8\",\"af_gain\":65,\"if_gain\":52,"
		"\"mfk_target\":\"IF\",\"tx\":false,\"vfo_lock\":true}}";
	sbitx_ws_backend_on_text(be, snap, strlen(snap), 110);

	rig_state_t st;
	be->ops->get_state(be, &st);
	assert(st.freq_hz == 14074000ULL);
	assert(strcmp(st.mode, "FT8") == 0);
	assert(st.af_gain == 65);
	assert(st.if_gain == 52);
	assert(strcmp(st.mfk_target, "IF") == 0);
	assert(st.vfo_lock == true);
	assert(st.watchdog_ms == 4000);

	/* MFK focus encoding */
	be->ops->set_mfk_target(be, "DRIVE");
	assert(strstr(g_last_tx, "\"type\":\"mfk.focus\"") != NULL);
	assert(strstr(g_last_tx, "\"control\":\"DRIVE\"") != NULL);

	/* Exact 48-byte binary 0x01 tenths-of-dB native spectrum frame (matching daemon/ws_protocol.c) */
	const int n = 256;
	uint8_t pkt[48 + 256 * 2];
	pkt[0] = 0x01;
	pkt[1] = 0x02; /* is_cw = true, is_tx = false */
	put_u16_le(pkt + 2, (uint16_t)n);
	put_u16_le(pkt + 4, 2048);
	put_u16_le(pkt + 6, 4);
	put_f64_le(pkt + 8, 24000.0);
	put_f64_le(pkt + 16, -187.5);
	put_u64_le(pkt + 24, 14074000ULL);
	put_u64_le(pkt + 32, 999999ULL);
	put_u64_le(pkt + 40, 123456ULL);
	for (int i = 0; i < n; i++) {
		int16_t tenths = (int16_t)((i == 128) ? -615 : -1080); /* -61.5 dB peak, -108.0 dB floor */
		put_u16_le(pkt + 48 + i * 2, (uint16_t)tenths);
	}
	sbitx_ws_backend_on_binary(be, pkt, sizeof(pkt));

	rig_spectrum_frame_t sf;
	assert(be->ops->get_spectrum(be, &sf));
	assert(sf.count == n);
	assert(sf.fft_bins == 2048);
	assert(sf.decimation == 4);
	assert(fabs(sf.first_hz - 24000.0) < 1e-6);
	assert(fabs(sf.bin_step_hz - (-187.5)) < 1e-6);
	assert(sf.is_cw == true && sf.is_tx == false);
	assert(fabsf(sf.bins_db[128] - (-61.5f)) < 0.11f);
	assert(fabsf(sf.bins_db[0] - (-108.0f)) < 0.11f);

	/* PTT lease, heartbeat cadence, and watchdog trip */
	const char *granted = "{\"v\":1,\"type\":\"ptt.granted\",\"payload\":{\"lease_id\":\"L-7\",\"ttl_ms\":3000,\"heartbeat_interval_ms\":1000}}";
	const char *tx_on = "{\"v\":1,\"type\":\"state.patch\",\"payload\":{\"tx\":true}}";
	sbitx_ws_backend_on_text(be, granted, strlen(granted), 1000);
	sbitx_ws_backend_on_text(be, tx_on, strlen(tx_on), 1000);
	g_last_tx[0] = '\0';
	be->ops->poll(be, 1500);
	assert(g_last_tx[0] == '\0'); /* Not due yet */
	be->ops->poll(be, 2050);
	assert(strstr(g_last_tx, "\"type\":\"ptt.heartbeat\"") != NULL);
	assert(strstr(g_last_tx, "L-7") != NULL);

	const char *trip = "{\"v\":1,\"type\":\"ptt.watchdog_trip\",\"payload\":{\"reason\":\"heartbeat_timeout\"}}";
	sbitx_ws_backend_on_text(be, trip, strlen(trip), 4000);
	be->ops->get_state(be, &st);
	assert(st.tx == false);

	/* Disconnect while transmitting drops local TX state */
	sbitx_ws_backend_on_text(be, tx_on, strlen(tx_on), 5000);
	sbitx_ws_backend_on_close(be);
	be->ops->get_state(be, &st);
	assert(st.tx == false);

	be->ops->destroy(be);
	printf("  [PASS] sbitx_ws_codec_json_binary_0x01_and_ptt_watchdog\n");
	printf("sBitx WS Codec suite: 1/1 passed\n");
	return 0;
}
