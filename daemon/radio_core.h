#ifndef SBITXD_RADIO_CORE_H
#define SBITXD_RADIO_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "ptt_watchdog.h"
#include "sdr_ui.h"

#define RADIO_CONSOLE_RING_CAP 256
#define RADIO_MAX_QSO_QUERY    100

typedef struct {
	char vfo_active[4];     /* "A" or "B" */
	uint64_t vfo_a_hz;
	uint64_t vfo_b_hz;
	char vfo_a_mode[16];
	char vfo_b_mode[16];
	uint64_t freq_hz;
	char mode[16];
	char band[16];
	int step_hz;
	int bw_low_hz;
	int bw_high_hz;
	int af_gain;
	bool mute;
	int if_gain;
	char agc[16];
	int drive;
	int mic_gain;
	int comp;
	bool cessb;
	bool rit_on;
	int rit_hz;
	bool split;
	bool nr;
	bool nb;
	bool notch_on;
	int notch_hz;
	int squelch;
	int wpm;
	int pitch_hz;
	int tx_pitch_hz;
	int rx_pitch_hz;
	bool tx;
	char tx_source[24];
	bool tune;
	bool vswr_tripped;
	char mycall[24];
	char mygrid[16];
	char pota_ref[24];
	char ftx_auto[16];
	char ftx_tx1st[8];
	char call[24];
	char grid[16];
	char sent[16];
	char rcvd[16];
	uint32_t watchdog_ms;
	uint64_t state_version;
} radio_state_snapshot_t;

typedef struct {
	int s_units;
	int s_over_db;
	double s_dbm;
	double fwd_watts;
	double vswr;
	double alc;
	double volts;
	double amps;
	int zerobeat_hz;
	double voip_dbfs;
} radio_meter_t;

typedef struct {
	uint32_t row;
	char text[256];
	int len;
	int sem_count;
	text_span_semantic spans[MAX_CONSOLE_LINE_STYLES];
	bool is_digi_decode;
} radio_console_entry_t;

typedef struct {
	int id;
	char qso_date[16];
	char qso_time[16];
	char freq[24];
	char mode[16];
	char call[24];
	char rst_sent[16];
	char exch_sent[16];
	char rst_recv[16];
	char exch_recv[16];
	int tx_power;
	int vswr;
	char comments[96];
} radio_qso_row_t;

typedef struct {
	bool mock_hw;
	bool sim_rf;
	uint32_t watchdog_ms;
	const char *db_path;
	const char *passkey;
} radio_core_opts_t;

int radio_core_init(const radio_core_opts_t *opts);
void radio_core_shutdown(void);

ptt_watchdog_t *radio_core_watchdog(void);
const char *radio_core_passkey(void);

void radio_core_get_state(radio_state_snapshot_t *out);
void radio_core_get_meters(radio_meter_t *out);
uint64_t radio_core_state_version(void);

/* Structured setters (thread-safe, push through sdr_request() & bump state_version) */
int radio_core_set_freq(uint64_t freq_hz);
int radio_core_set_mode(const char *mode);
int radio_core_set_band(const char *band);
int radio_core_set_vfo(const char *vfo);
int radio_core_vfo_swap(void);
int radio_core_vfo_copy_ab(void);
int radio_core_set_bw(int low_hz, int high_hz);
int radio_core_set_step(int step_hz);
int radio_core_set_af_gain(int val);
int radio_core_set_mute(bool on);
int radio_core_set_if_gain(int val);
int radio_core_set_agc(const char *agc);
int radio_core_set_drive(int val);
int radio_core_set_mic_gain(int val);
int radio_core_set_comp(int val);
int radio_core_set_cessb(bool on);
int radio_core_set_rit(bool on, int rit_hz);
int radio_core_set_split(bool on);
int radio_core_set_nr(bool on);
int radio_core_set_nb(bool on);
int radio_core_set_notch(bool on, int notch_hz);
int radio_core_set_squelch(int val);
int radio_core_set_wpm(int wpm);
int radio_core_set_pitch(int pitch_hz);
int radio_core_set_tx_pitch(int pitch_hz);
int radio_core_set_station(const char *mycall, const char *mygrid, const char *pota_ref);
int radio_core_set_watchdog_ms(uint32_t ms);

/* TX control (always synchronized with ptt_watchdog) */
int radio_core_tx_acquire(ptt_source_t src, const char *owner_id, uint32_t req_ttl_ms,
                          bool is_tune, char *out_lease, size_t lease_sz, uint32_t *out_ttl);
int radio_core_tx_heartbeat(const char *owner_id, const char *lease_id);
int radio_core_tx_release(const char *owner_id, const char *lease_id);
bool radio_core_tx_owner_disconnected(const char *owner_id, ptt_wd_trip_t *trip);
bool radio_core_tx_poll_watchdog(ptt_wd_trip_t *trip);
void radio_core_tx_force_off(const char *reason, ptt_wd_trip_t *trip);

/* Digi / ftx-queue helpers */
int radio_core_digi_click_row(uint32_t row);
void radio_core_digi_update_selected(const char *call, const char *grid,
                                     const char *sent, const char *rcvd, int tone_hz);
void radio_core_digi_set_auto(const char *auto_mode);
void radio_core_digi_set_even_odd(const char *even_odd);
void radio_core_digi_request_cq(const char *cq_text);
void radio_core_digi_send_free_text(const char *text, int tone_hz);
bool radio_core_digi_queue_remove(int rank);
void radio_core_digi_queue_clear(void);
void radio_core_digi_end_qso(void);
void radio_core_digi_log_qso(void);

/* Console stream retrieval (returns count copied into out[0..max_out-1]) */
int radio_core_console_since(uint32_t last_row, radio_console_entry_t *out, int max_out);

/* SQLite logbook & ADIF export */
int radio_core_log_query(const char *search, int from_id, int limit,
                         radio_qso_row_t *out, int max_out);
char *radio_core_export_adif_alloc(size_t *out_len);

/* Remote audio RX/TX (16 kHz PCM16 frames) */
int radio_core_audio_rx_pop(int16_t *out_pcm16, int max_samples);
int radio_core_audio_tx_push(const char *owner_id, const int16_t *pcm16,
                             int sample_count, int sample_rate_hz);

/* Command console execution */
void radio_core_cmd_exec(const char *cmd, char *reply, size_t reply_sz);

#endif /* SBITXD_RADIO_CORE_H */
