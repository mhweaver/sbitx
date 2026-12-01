/*
 * wiringPi stand-in for running sBitx with no Raspberry Pi GPIO.
 *
 * What the "hardware" looks like to the app:
 *   - every input pin reads HIGH. All sBitx inputs are active-low with pull-ups
 *     (PTT, key, encoder switches), so HIGH means "nothing pressed, not transmitting".
 *   - outputs (T/R line, LPF relays, bit-banged I2C lines) are accepted and ignored.
 *   - no pin-change interrupts ever fire (the tuning encoder never moves).
 *   - millis()/micros()/delay() keep real time, because the UI tick and CW timing use them.
 */
#include <stdint.h>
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
int digitalRead(int pin) { (void)pin; return HIGH; }
void digitalWrite(int pin, int value) { (void)pin; (void)value; }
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

unsigned int millis(void) { return (unsigned int)(elapsed_us() / 1000); }
unsigned int micros(void) { return (unsigned int)elapsed_us(); }
void delay(unsigned int ms) { usleep((useconds_t)ms * 1000); }
void delayMicroseconds(unsigned int us) { (void)us; /* only used to slow the bit-banged I2C clock */ }

/* wiringPiI2C: no device present */
int wiringPiI2CSetup(int devId) { (void)devId; return -1; }
int wiringPiI2CReadReg8(int fd, int reg) { (void)fd; (void)reg; return -1; }
int wiringPiI2CWriteReg8(int fd, int reg, int data) { (void)fd; (void)reg; (void)data; return -1; }
