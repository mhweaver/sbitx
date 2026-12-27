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
	bool rec;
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
	bool apf;
	int txmon;
	int sidetone;
	bool zerobeat;
	bool cw_decode;
	bool tx_eq;
	bool rx_eq;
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
	bool vfo_lock;
	char ctcss_tx[12];
	char ctcss_rx[12];
	int notch_bw_hz;
	int apf_gain_db;
	int apf_width_hz;
	int dsp_threshold;
	int dsp_interval;
	char cw_input[16];
	int cw_delay_ms;
	int zero_sens;
	int bfo_offset_hz;
	int tune_power;
	int tune_duration_s;
	double max_vswr;
	bool vswr_on;
	double warn_voltage;
	double crit_voltage;
	int ftx_repeat;
	char ftx_cq[24];
	bool ftx_auto_freq;
	int ftx_queue_max;
	char ftx_queue_full[24];
	char ftx_click_behavior[16];
	int recent_qso_age;
	char xota[16];
	char sent_exchange[32];
	int contest_serial;
	char exch_rcvd[32];
	char usb_audio_out[64];
	char usb_audio_in[64];
	char telnet_url[128];
	bool udp_enable;
	char udp_destinations[128];
	bool adif_enable;
	char adif_destinations[128];
	char mycall[24];
	char mygrid[16];
	char pota_ref[24];
	char ftx_auto[16];
	char ftx_tx1st[8];
	char call[24];
	char grid[16];
	char sent[16];
	char rcvd[16];
	char mfk_target[24];
	uint32_t watchdog_ms;
	uint64_t state_version;
} radio_state_snapshot_t;

typedef struct {
	double freq_hz;
	double gain_db;
	double bandwidth;
} radio_eq_band_t;

typedef struct {
	bool tx_enabled;
	bool rx_enabled;
	radio_eq_band_t tx_bands[5];
	radio_eq_band_t rx_bands[5];
} radio_eq_state_t;

typedef struct {
	uint64_t freq_hz;
	double vswr;
	double fwd_watts;
} radio_swr_point_t;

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
int radio_core_set_vfo_lock(bool locked);
int radio_core_set_bw(int low_hz, int high_hz);
int radio_core_set_step(int step_hz);
int radio_core_set_af_gain(int val);
int radio_core_set_mute(bool on);
int radio_core_set_rec(bool on);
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
int radio_core_set_apf(bool on);
int radio_core_set_apf_params(int gain_db, int width_hz);
int radio_core_set_txmon(int val);
int radio_core_set_sidetone(int val);
int radio_core_set_zerobeat(bool on);
int radio_core_set_cw_decode(bool on);
int radio_core_set_tx_eq(bool on);
int radio_core_set_rx_eq(bool on);
int radio_core_set_notch(bool on, int notch_hz);
int radio_core_set_notch_bw(int bw_hz);
int radio_core_set_ctcss(const char *tx_tone, const char *rx_tone);
int radio_core_set_dsp_params(int threshold, int interval);
int radio_core_set_cw_params(const char *cw_input, int cw_delay_ms);
int radio_core_set_zero_sens(int sens);
int radio_core_set_bfo_offset(int offset_hz);
int radio_core_set_tune_params(int power_pct, int duration_s);
int radio_core_set_vswr_params(double max_swr, bool enabled, bool reset_trip);
int radio_core_set_voltage_limits(double warn_v, double crit_v);
int radio_core_set_ftx_config(int repeat, const char *cq_type, int auto_freq,
                              int queue_max, const char *queue_full,
                              const char *click_behavior, int recent_age);
int radio_core_set_contest_meta(const char *xota, const char *sent_exch, int serial);
int radio_core_set_net_audio_config(const char *usb_out, const char *usb_in,
                                    const char *telnet_url,
                                    int udp_en, const char *udp_dest,
                                    int adif_en, const char *adif_dest);
int radio_core_set_passkey(const char *new_passkey);
int radio_core_set_squelch(int val);
int radio_core_set_wpm(int wpm);
int radio_core_set_pitch(int pitch_hz);
int radio_core_set_tx_pitch(int pitch_hz);
int radio_core_set_station(const char *mycall, const char *mygrid, const char *pota_ref);
int radio_core_set_watchdog_ms(uint32_t ms);

/* 5-Band Parametric EQ (TX & RX) */
void radio_core_get_eq(radio_eq_state_t *out);
int radio_core_set_eq_band(bool is_rx, int band_idx, double freq_hz, double gain_db, double bw);

/* CW TX queue & emergency abort */
int radio_core_cw_send_text(const char *text);
void radio_core_abort_all_tx(void);

/* Multi-Function Knob (ENC1): defaults to AF, temporarily tracks focused UI control */
int radio_core_set_mfk_target(const char *control_id);
int radio_core_apply_mfk_delta(int ticks);
int radio_core_mfk_button_press(void);

/* SWR sweep (returns number of points written, <= max_pts) */
int radio_core_swr_sweep(uint64_t start_hz, uint64_t stop_hz, int steps,
                         radio_swr_point_t *out_pts, int max_pts);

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
int radio_core_log_add_manual(const char *call, const char *rst_sent, const char *exch_sent,
                              const char *rst_recv, const char *exch_recv,
                              uint64_t freq_hz, const char *mode, const char *comments);
int radio_core_log_delete(int qso_id);
char *radio_core_export_adif_alloc(size_t *out_len);

/* Remote audio RX/TX (16 kHz PCM16 frames) */
int radio_core_audio_rx_pop(int16_t *out_pcm16, int max_samples);
int radio_core_audio_tx_push(const char *owner_id, const int16_t *pcm16,
                             int sample_count, int sample_rate_hz);

/* Command console execution */
void radio_core_cmd_exec(const char *cmd, char *reply, size_t reply_sz);

#endif /* SBITXD_RADIO_CORE_H */
