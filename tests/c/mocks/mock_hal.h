#ifndef MOCK_HAL_H
#define MOCK_HAL_H

#include <stdbool.h>
#include <stdint.h>

#define MOCK_MAX_EVENTS 512
#define MOCK_MAX_PINS 64

typedef enum {
	MOCK_EVT_GPIO_WRITE = 1,
	MOCK_EVT_MIXER_SET,
	MOCK_EVT_USB_VOL,
	MOCK_EVT_USB_CAP,
	MOCK_EVT_USB_CAP_EN,
	MOCK_EVT_SI5351_FREQ,
	MOCK_EVT_DELAY
} mock_event_kind_t;

typedef struct {
	mock_event_kind_t kind;
	int pin_or_clk;
	int value;
	uint32_t u32_value;
	char name[48];
} mock_hal_event_t;

void mock_hal_reset(void);
int mock_hal_setup_sandbox_home(void);
void mock_hal_set_millis(unsigned long ms);
void mock_hal_advance_millis(unsigned long delta_ms);
void mock_hal_set_pin_input(int pin, int value);
int mock_hal_get_pin(int pin);
int mock_hal_get_pin_mode(int pin);

uint32_t mock_hal_get_si5351_freq(uint8_t clknum);
int mock_hal_si5351_reset_count(void);
void mock_hal_set_i2c_read_response(int32_t ret, const uint8_t *data, uint8_t len);

int mock_hal_get_mixer(const char *element, int *found);
int mock_hal_event_count(void);
const mock_hal_event_t *mock_hal_event_at(int index);

/* Find first event index >= start_index matching kind + optional pin/name/value (-1 = wildcard) */
int mock_hal_find_event(int start_index, mock_event_kind_t kind, int pin_or_clk,
                        const char *name, int value);

#endif /* MOCK_HAL_H */
