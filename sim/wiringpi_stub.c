/*
 * wiringPi stand-in for running sBitx with no Raspberry Pi GPIO.
 *
 * What the "hardware" looks like to the app:
 *   - every input pin reads HIGH. All sBitx inputs are active-low with pull-ups
 *     (PTT, key, encoder switches), so HIGH means "nothing pressed, not transmitting".
 *     (A test can press the PTT: see SBITX_SIM_GPIO below.)
 *   - outputs (T/R line, LPF relays, bit-banged I2C lines) are accepted and ignored.
 *   - no pin-change interrupts ever fire (the tuning encoder never moves).
 *   - millis()/micros()/delay() keep real time, because the UI tick and CW timing use them.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "wiringPi.h"

static struct timespec t0;

int wiringPiSetup(void)
{
	clock_gettime(CLOCK_MONOTONIC, &t0);
	return 0;
}

void pinMode(int pin, int mode) { (void)pin; (void)mode; }
void pullUpDnControl(int pin, int pud) { (void)pin; (void)pud; }
int wiringPiISR(int pin, int mode, void (*function)(void))
{
	(void)pin; (void)mode; (void)function;
	return 0;
}

static uint64_t elapsed_us(void)
{
	struct timespec t;
	if (t0.tv_sec == 0 && t0.tv_nsec == 0)
		clock_gettime(CLOCK_MONOTONIC, &t0);
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)(t.tv_sec - t0.tv_sec) * 1000000ull + (t.tv_nsec - t0.tv_nsec) / 1000;
}

/*
 * Test hooks, active when $SBITX_SIM_GPIO names a directory:
 *   - the hand-mic PTT (wiringPi pin 7, active low) reads LOW while the file
 *     $SBITX_SIM_GPIO/ptt exists, so a test can press and release it;
 *   - every write to the T/R line (pin 4) and the external PTT (pin 26) is appended to
 *     $SBITX_SIM_GPIO/tx_line.log as "<ms> <pin> <value>", so a test can prove that
 *     the transmitter was never keyed.
 */
#define SIM_PIN_PTT 7
#define SIM_PIN_TX_LINE 4
#define SIM_PIN_EXT_PTT 26

static const char *gpio_dir(void)
{
	static const char *dir;
	static int looked;
	if (!looked) {
		dir = getenv("SBITX_SIM_GPIO");
		looked = 1;
	}
	return (dir && *dir) ? dir : NULL;
}

int digitalRead(int pin)
{
	static uint64_t checked_at;
	static int ptt = HIGH;
	const char *dir = gpio_dir();
	if (pin != SIM_PIN_PTT || !dir)
		return HIGH;
	uint64_t now = elapsed_us();
	if (now - checked_at > 5000 || checked_at == 0) {
		char path[512];
		snprintf(path, sizeof(path), "%s/ptt", dir);
		ptt = access(path, F_OK) == 0 ? LOW : HIGH;
		checked_at = now;
	}
	return ptt;
}

void digitalWrite(int pin, int value)
{
	const char *dir = gpio_dir();
	if (!dir || (pin != SIM_PIN_TX_LINE && pin != SIM_PIN_EXT_PTT))
		return;
	char path[512];
	snprintf(path, sizeof(path), "%s/tx_line.log", dir);
	FILE *f = fopen(path, "a");
	if (f) {
		fprintf(f, "%llu %d %d\n", (unsigned long long)(elapsed_us() / 1000), pin, value);
		fclose(f);
	}
}

unsigned int millis(void) { return (unsigned int)(elapsed_us() / 1000); }
unsigned int micros(void) { return (unsigned int)elapsed_us(); }
void delay(unsigned int ms) { usleep((useconds_t)ms * 1000); }
void delayMicroseconds(unsigned int us) { (void)us; /* only used to slow the bit-banged I2C clock */ }

/* wiringPiI2C: no device present */
int wiringPiI2CSetup(int devId) { (void)devId; return -1; }
int wiringPiI2CReadReg8(int fd, int reg) { (void)fd; (void)reg; return -1; }
int wiringPiI2CWriteReg8(int fd, int reg, int data) { (void)fd; (void)reg; (void)data; return -1; }
