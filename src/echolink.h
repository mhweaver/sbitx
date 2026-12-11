/*
 * EchoLink mode ("sbitx --echolink").
 *
 * sBitx keeps the WM8731 codec (hand mic, speaker, volume) and all of its receive DSP,
 * but the "band" it listens to is audio from an EchoLink client arriving on the ALSA
 * loopback, and the hand mic goes out on the other loopback instead of to the
 * transmitter. NO RF IS TRANSMITTED in this mode: see tr_switch() in sbitx.c.
 *
 * See echolink/README.md for the whole picture.
 */
#ifndef SBITX_ECHOLINK_H
#define SBITX_ECHOLINK_H

#include <stdint.h>

/* 1 when started with --echolink. Set once in main() before setup(), never changed. */
extern int echolink_mode;

/* Upper limit on the receive AGC gain in EchoLink mode (see agc2() in sbitx.c), so the
   synthetic band noise stays a quiet hiss in the pauses instead of rising to the level
   of the voice. Set from SBITX_EL_AGC_MAX_DB (default 6). */
extern double echolink_agc_max_gain;

/* One-time setup (FFT plans, filter, PTT socket). Call from the main thread before the
   sound threads start. Does nothing unless echolink_mode is set. */
void echolink_init(void);

/* The only thing "transmit" means in EchoLink mode: remember the state, tell the PTT
   bridge. Touches no GPIO and no mixer control. */
void echolink_set_tx(int on);
int echolink_in_tx(void);

/* Sound thread, before the receive DSP: replace the codec's IF samples (input_rx) with a
   synthetic 24 kHz IF made from the EchoLink audio (receive) or the mic (transmit). */
void echolink_inject(int32_t *input_rx, const int32_t *input_mic, int n_samples);

/* Sound thread, after the DSP: silence the transmitter feed, mute the speaker while
   talking. */
void echolink_finish(int32_t *output_speaker, int32_t *output_tx, int n_samples);

/* Sound thread: fill the 48 kHz stereo block that goes to the "sbitx -> app" loopback:
   the mic while transmitting, silence otherwise. */
void echolink_loopback_out(int32_t *line_out, int frames);

/* Debounce the hand-mic PTT: returns the pressed state once it has been steady for
   ECHOLINK_PTT_DEBOUNCE_MS. */
#define ECHOLINK_PTT_DEBOUNCE_MS 40
int echolink_debounce_ptt(int pressed_now, unsigned int now_ms);

#endif
