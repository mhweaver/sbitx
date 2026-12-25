#ifndef MOCK_SDR_UI_H
#define MOCK_SDR_UI_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "sdr_ui.h"

#define MOCK_MAX_QSOS 64
#define MOCK_MAX_CONSOLE 128

typedef struct {
	char callsign[32];
	char rst_sent[16];
	char exch_sent[16];
	char rst_recv[16];
	char exch_recv[16];
	char freq_khz[24];
	char mode[16];
	char adif[512];
} mock_qso_record_t;

void mock_ui_reset(void);
void mock_ui_set_field_pair(const char *cmd, const char *label, const char *value);

int mock_ui_tx_on_count(void);
int mock_ui_tx_off_count(void);
int mock_ui_call_wipe_count(void);
int mock_ui_enter_qso_count(void);
int mock_ui_qso_count(void);
const mock_qso_record_t *mock_ui_qso_at(int index);

int mock_ui_console_count(void);
const char *mock_ui_console_text(int index);

void mock_ui_set_ftx_priority(int pri);
void mock_ui_set_time_sbitx(time_t now);

#endif /* MOCK_SDR_UI_H */
