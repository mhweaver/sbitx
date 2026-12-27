#ifndef SBITXD_HW_BRIDGE_H
#define SBITXD_HW_BRIDGE_H

#include <stdbool.h>

/* Real-hardware bridge hooks for sbitxd (zero GTK dependencies).
 * In mock builds (sbitxd-mock), weak fallbacks in radio_core.c satisfy these.
 */
int hw_bridge_init(void);
void hw_bridge_shutdown(void);
bool hw_bridge_is_real(void);

/* Optional INA260 I2C voltage/current sensor reader (0x40). Returns true if valid. */
bool hw_bridge_read_ina260(float *out_volts, float *out_amps);

/* Compute 9-tap Gaussian CW Audio Peaking Filter coefficients and toggle apf1.ison */
void hw_bridge_set_apf(bool on, float gain_db, float width_hz);

/* Set fake CW tune key state (used by key_poll() during TUNE in CW/CWR modes) */
void hw_bridge_set_tune_key(bool down);

/* Sync USB headset capture enable switch when operating mode changes */
void hw_bridge_sync_usb_mode(const char *mode);

/* Poll front-panel rotary encoders (ENC1=MFK/AF, ENC2=VFO) and push buttons */
void hw_bridge_poll_encoders(int *out_vfo_ticks, int *out_mfk_ticks,
                             bool *out_enc1_short, bool *out_enc2_short,
                             bool *out_enc2_long);

#endif /* SBITXD_HW_BRIDGE_H */
