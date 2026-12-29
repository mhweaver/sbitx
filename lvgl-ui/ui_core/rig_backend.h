#ifndef UNIFIED_RIG_BACKEND_H
#define UNIFIED_RIG_BACKEND_H

/* Pluggable rig_backend_t abstraction for Unified sBitx & QMX Console.
 * STRICT BOUNDARY: zero #include dependencies on src/ or daemon/.
 * Compiles identically on Desktop SDL2, WebAssembly, Linux DRM/Pi, and ESP32-P4 Tab5.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RIG_SPECTRUM_MAX_BINS 2048
#define RIG_MAX_DECODES       24
#define RIG_MAX_LOGS          64
#define RIG_MAX_CMD_LINES     32
#define RIG_MAX_SWR_POINTS    41

typedef enum {
	RIG_PROFILE_SBITX = 0,
	RIG_PROFILE_QMX   = 1,
} rig_profile_t;

/* Capability bitmask driving declarative softkey masking in ui_tiles.c */
typedef enum {
	RIG_CAP_BAND      = (1ULL << 0),
	RIG_CAP_MODE      = (1ULL << 1),
	RIG_CAP_STEP      = (1ULL << 2),
	RIG_CAP_BW        = (1ULL << 3),
	RIG_CAP_AF        = (1ULL << 4),
	RIG_CAP_MUTE      = (1ULL << 5),
	RIG_CAP_AGC       = (1ULL << 6),
	RIG_CAP_RIT       = (1ULL << 7),
	RIG_CAP_SPLIT     = (1ULL << 8),
	RIG_CAP_NR        = (1ULL << 9),
	RIG_CAP_NB        = (1ULL << 10),
	RIG_CAP_NOTCH     = (1ULL << 11),
	RIG_CAP_WPM       = (1ULL << 12),
	RIG_CAP_PITCH     = (1ULL << 13),
	RIG_CAP_AB_SWAP   = (1ULL << 14),
	RIG_CAP_VFO_LOCK  = (1ULL << 15),
	RIG_CAP_PAD       = (1ULL << 16),
	RIG_CAP_TUNE      = (1ULL << 17),
	/* sBitx-specific controls */
	RIG_CAP_IF_GAIN   = (1ULL << 18),
	RIG_CAP_DRIVE     = (1ULL << 19),
	RIG_CAP_MIC       = (1ULL << 20),
	RIG_CAP_COMP      = (1ULL << 21),
	RIG_CAP_CESSB     = (1ULL << 22),
	RIG_CAP_SQUELCH   = (1ULL << 23),
	RIG_CAP_APF       = (1ULL << 24),
	RIG_CAP_REC       = (1ULL << 25),
	RIG_CAP_LOW_HIGH  = (1ULL << 26),
	RIG_CAP_TX_EQ     = (1ULL << 27),
	RIG_CAP_RX_EQ     = (1ULL << 28),
	RIG_CAP_SIDETONE  = (1ULL << 29),
	RIG_CAP_TXMON     = (1ULL << 30),
	RIG_CAP_CW_DECODE = (1ULL << 31),
	/* QMX / QMX+-specific controls */
	RIG_CAP_ATT       = (1ULL << 32),
	RIG_CAP_RF_GAIN   = (1ULL << 33),
	RIG_CAP_QSK       = (1ULL << 34),
	RIG_CAP_PWR_W     = (1ULL << 35),
	RIG_CAP_IQ_MODE   = (1ULL << 36),
	RIG_CAP_CW_SEND   = (1ULL << 37),
} rig_cap_bits_t;

typedef struct {
	rig_profile_t profile;
	char rig_id[32];         /* "sbitx", "qmx", "qmx+" */
	char rig_label[48];      /* "sBitx v5 (Sim)", "QMX+ USB CAT+IQ" */
	bool rx_panadapter;
	bool tx_panadapter;
	bool ftx_queue;
	bool cat_connected;
	bool iq_streaming;
	int32_t native_span_hz;  /* 96000 for sBitx, 48000 for QMX */
	int32_t iq_if_offset_hz; /* 0 for sBitx, +12000 for QMX (dial = center + 12 kHz) */
	uint64_t control_mask;   /* Bitmask of rig_cap_bits_t */
} rig_caps_t;

typedef struct {
	char vfo_active;         /* 'A' or 'B' */
	uint64_t vfo_a_hz;
	uint64_t vfo_b_hz;
	char vfo_a_mode[12];
	char vfo_b_mode[12];
	bool vfo_lock;

	uint64_t freq_hz;
	char mode[12];           /* USB, LSB, CW, CWR, FT8, FT4, DIGI, AM, FM */
	char band[8];            /* 80M..10M */
	int32_t step_hz;
	int32_t bw_low_hz;
	int32_t bw_high_hz;

	int32_t af_gain;         /* 0..100 % */
	bool mute;
	bool rec;
	int32_t if_gain;         /* 0..100 % (sBitx) */
	int32_t rf_gain_db;      /* 0..80 dB (QMX RG command) */
	int32_t att_db;          /* 0, -10, -20 dB (QMX) */
	char agc[8];             /* OFF, SLOW, MED, FAST */

	int32_t drive;           /* 1..100 % (sBitx) */
	int32_t pwr_w;           /* 1..5 W (QMX) */
	int32_t mic_gain;        /* 0..100 % */
	int32_t comp;            /* 0..10 */
	bool cessb;
	bool qsk_full;           /* false=SEMI, true=FULL (QMX) */
	bool iq_mode;            /* QMX Q91; 48 kHz I/Q stream enabled */

	bool rit_on;
	int32_t rit_hz;          /* -5000..+5000 Hz */
	bool split;
	bool nr;
	bool nb;
	bool apf;
	bool notch_on;
	int32_t notch_hz;        /* 200..4000 Hz */
	bool tx_eq;
	bool rx_eq;
	bool cw_decode;

	int32_t squelch;         /* 0..20 */
	int32_t wpm;             /* 5..50 */
	int32_t pitch_hz;        /* 300..1200 */
	int32_t sidetone;        /* 0..100 */
	int32_t txmon;           /* 0..100 */
	int32_t tx_pitch_hz;     /* 200..3000 (FT8/FT4) */

	bool tx;
	bool tune;
	bool vswr_tripped;
	char tx_source[24];
	char mfk_target[24];     /* Default "AF", tracks focused scalar control */

	char mycall[24];
	char mygrid[12];
	char pota_ref[24];
	char sota_ref[24];
	char iota_ref[24];
	uint32_t watchdog_ms;
	uint64_t state_version;
} rig_state_t;

typedef struct {
	float s_units;           /* 0..9 */
	float s_over_db;         /* 0..40 dB over S9 */
	float s_dbm;             /* -127..-33 dBm */
	float fwd_w;             /* 0..40 W (sBitx) or 0..6 W (QMX) */
	float vswr;              /* 1.0..10.0 */
	float alc;               /* 0..1 */
	float volts;             /* 8..16 V */
	float amps;              /* 0..5 A */
	float temp_c;            /* PA temp */
	float voip_dbfs;         /* -60..0 dBFS */
	bool tx;
} rig_meter_t;

/* Native frequency-calibrated spectrum frame (NEVER arbitrarily resampled!) */
typedef struct {
	int32_t count;           /* Valid bins in bins_db[] (<= RIG_SPECTRUM_MAX_BINS) */
	double first_hz;         /* RF offset (Hz relative to dial) of bin[0] */
	double bin_step_hz;      /* Signed Hz per bin (negative or positive) */
	int32_t fft_bins;
	int32_t decimation;
	int32_t valid_min_hz;    /* Lowest audible/valid RF offset (e.g. -36000 on QMX) */
	int32_t valid_max_hz;    /* Highest valid RF offset (e.g. +12000 on QMX, +48000 sBitx) */
	uint64_t sample_end_ms;
	bool is_tx;
	bool is_cw;
	float bins_db[RIG_SPECTRUM_MAX_BINS];
} rig_spectrum_frame_t;

typedef struct {
	uint32_t row_id;
	char utc[10];
	int32_t snr_db;
	int32_t freq_hz;
	char call[16];
	char grid[8];
	char text[72];
	bool is_cq;
	bool is_tx;
} rig_decode_row_t;

typedef struct {
	int32_t id;
	char date[12];
	char time_utc[8];
	char freq_khz[16];
	char mode[10];
	char call[16];
	char rst_sent[8];
	char rst_rcvd[8];
	char grid[8];
	char comments[48];
} rig_qso_row_t;

typedef struct {
	uint64_t freq_hz;
	float vswr;
	float fwd_w;
} rig_swr_point_t;

typedef struct {
	bool enabled;
	int32_t display_span_hz;
	int32_t center_hz;
	int32_t display_width_px;
	int32_t refresh_ms;
} rig_pan_config_t;

typedef struct rig_backend rig_backend_t;

typedef struct {
	int  (*poll)(rig_backend_t *b, uint64_t now_ms);
	void (*destroy)(rig_backend_t *b);

	void (*get_caps)(rig_backend_t *b, rig_caps_t *out);
	void (*get_state)(rig_backend_t *b, rig_state_t *out);
	void (*get_meter)(rig_backend_t *b, rig_meter_t *out);
	bool (*get_spectrum)(rig_backend_t *b, rig_spectrum_frame_t *out);

	/* Radio control mutations */
	int  (*set_freq)(rig_backend_t *b, uint64_t freq_hz);
	int  (*set_mode)(rig_backend_t *b, const char *mode);
	int  (*set_band)(rig_backend_t *b, const char *band);
	int  (*vfo_swap)(rig_backend_t *b);
	int  (*set_vfo_lock)(rig_backend_t *b, bool locked);
	int  (*set_step)(rig_backend_t *b, int32_t step_hz);
	int  (*set_bw)(rig_backend_t *b, int32_t low_hz, int32_t high_hz);
	int  (*set_af_gain)(rig_backend_t *b, int32_t pct);
	int  (*set_mute)(rig_backend_t *b, bool mute);
	int  (*set_if_gain)(rig_backend_t *b, int32_t pct);
	int  (*set_rf_gain)(rig_backend_t *b, int32_t db);
	int  (*set_att)(rig_backend_t *b, int32_t att_db);
	int  (*set_agc)(rig_backend_t *b, const char *agc);
	int  (*set_drive)(rig_backend_t *b, int32_t pct);
	int  (*set_pwr_w)(rig_backend_t *b, int32_t watts);
	int  (*set_mic_gain)(rig_backend_t *b, int32_t pct);
	int  (*set_comp)(rig_backend_t *b, int32_t level);
	int  (*set_cessb)(rig_backend_t *b, bool on);
	int  (*set_qsk)(rig_backend_t *b, bool full);
	int  (*set_iq_mode)(rig_backend_t *b, bool on);
	int  (*set_rit)(rig_backend_t *b, bool on, int32_t rit_hz);
	int  (*set_split)(rig_backend_t *b, bool on);
	int  (*set_nr)(rig_backend_t *b, bool on);
	int  (*set_nb)(rig_backend_t *b, bool on);
	int  (*set_apf)(rig_backend_t *b, bool on);
	int  (*set_notch)(rig_backend_t *b, bool on, int32_t hz);
	int  (*set_squelch)(rig_backend_t *b, int32_t level);
	int  (*set_wpm)(rig_backend_t *b, int32_t wpm);
	int  (*set_pitch)(rig_backend_t *b, int32_t hz);
	int  (*set_sidetone)(rig_backend_t *b, int32_t pct);
	int  (*set_txmon)(rig_backend_t *b, int32_t pct);
	int  (*set_tx_eq)(rig_backend_t *b, bool on);
	int  (*set_rx_eq)(rig_backend_t *b, bool on);
	int  (*set_cw_decode)(rig_backend_t *b, bool on);
	int  (*set_rec)(rig_backend_t *b, bool on);
	int  (*set_station)(rig_backend_t *b, const char *call, const char *grid,
	                    const char *pota, const char *sota, const char *iota);
	int  (*set_watchdog_ms)(rig_backend_t *b, uint32_t ms);

	/* MFK (ENC1) focus routing: defaults to AF, follows active UI scalar control */
	int  (*set_mfk_target)(rig_backend_t *b, const char *control_id);
	int  (*apply_mfk_delta)(rig_backend_t *b, int32_t ticks);
	int  (*mfk_press)(rig_backend_t *b);

	/* Mandatory RF-safe PTT / Tune lifecycle */
	int  (*ptt_set)(rig_backend_t *b, bool tx_on, bool is_tune);
	int  (*ptt_heartbeat)(rig_backend_t *b);
	int  (*tx_abort)(rig_backend_t *b);

	/* Panadapter viewport configuration */
	int  (*pan_configure)(rig_backend_t *b, const rig_pan_config_t *cfg);

	/* CW / Digi / Logbook / Command / SWR sweep */
	int  (*cw_send)(rig_backend_t *b, const char *text);
	int  (*digi_send)(rig_backend_t *b, const char *text);
	int  (*cmd_exec)(rig_backend_t *b, const char *cmd, char *reply, size_t reply_sz);
	int  (*get_decodes)(rig_backend_t *b, rig_decode_row_t *out, int max_rows);
	int  (*get_logs)(rig_backend_t *b, rig_qso_row_t *out, int max_rows);
	int  (*log_add)(rig_backend_t *b, const char *call, const char *rst_s,
	                const char *rst_r, const char *grid, const char *comments);
	int  (*log_update)(rig_backend_t *b, int32_t id, const char *call, const char *rst_s,
	                   const char *rst_r, const char *grid, const char *comments);
	int  (*log_delete)(rig_backend_t *b, int32_t id);
	int  (*swr_sweep)(rig_backend_t *b, uint64_t start_hz, uint64_t stop_hz,
	                  int steps, rig_swr_point_t *out, int max_pts);
} rig_backend_ops_t;

struct rig_backend {
	const rig_backend_ops_t *ops;
	void *ctx;
};

/* Helpers */
static inline bool rig_has_cap(const rig_caps_t *caps, rig_cap_bits_t bit)
{
	return caps && ((caps->control_mask & (uint64_t)bit) != 0);
}

static inline uint64_t rig_caps_mask_sbitx(void)
{
	return (uint64_t)(
		RIG_CAP_BAND | RIG_CAP_MODE | RIG_CAP_STEP | RIG_CAP_BW |
		RIG_CAP_AF | RIG_CAP_MUTE | RIG_CAP_AGC | RIG_CAP_RIT |
		RIG_CAP_SPLIT | RIG_CAP_NR | RIG_CAP_NB | RIG_CAP_NOTCH |
		RIG_CAP_WPM | RIG_CAP_PITCH | RIG_CAP_AB_SWAP | RIG_CAP_VFO_LOCK |
		RIG_CAP_PAD | RIG_CAP_TUNE |
		RIG_CAP_IF_GAIN | RIG_CAP_DRIVE | RIG_CAP_MIC | RIG_CAP_COMP |
		RIG_CAP_CESSB | RIG_CAP_SQUELCH | RIG_CAP_APF | RIG_CAP_REC |
		RIG_CAP_LOW_HIGH | RIG_CAP_TX_EQ | RIG_CAP_RX_EQ |
		RIG_CAP_SIDETONE | RIG_CAP_TXMON | RIG_CAP_CW_DECODE | RIG_CAP_CW_SEND
	);
}

static inline uint64_t rig_caps_mask_qmx(void)
{
	return (uint64_t)(
		RIG_CAP_BAND | RIG_CAP_MODE | RIG_CAP_STEP | RIG_CAP_BW |
		RIG_CAP_AF | RIG_CAP_MUTE | RIG_CAP_AGC | RIG_CAP_RIT |
		RIG_CAP_SPLIT | RIG_CAP_WPM | RIG_CAP_PITCH |
		RIG_CAP_AB_SWAP | RIG_CAP_VFO_LOCK | RIG_CAP_PAD | RIG_CAP_TUNE |
		RIG_CAP_ATT | RIG_CAP_RF_GAIN | RIG_CAP_QSK | RIG_CAP_PWR_W |
		RIG_CAP_IQ_MODE | RIG_CAP_CW_SEND
	);
}

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_RIG_BACKEND_H */
