/*
 * Stand-in for <wiringPi.h> used by the hardware-free simulator build (sim/).
 * Only the subset of the wiringPi API that the sBitx sources call is declared.
 * Implementations live in sim/wiringpi_stub.c.
 */
#ifndef SIM_WIRINGPI_H
#define SIM_WIRINGPI_H

#define INPUT 0
#define OUTPUT 1
#define LOW 0
#define HIGH 1
#define PUD_OFF 0
#define PUD_DOWN 1
#define PUD_UP 2
#define INT_EDGE_SETUP 0
#define INT_EDGE_FALLING 1
#define INT_EDGE_RISING 2
#define INT_EDGE_BOTH 3

#ifdef __cplusplus
extern "C" {
#endif

int wiringPiSetup(void);
void pinMode(int pin, int mode);
void pullUpDnControl(int pin, int pud);
int digitalRead(int pin);
void digitalWrite(int pin, int value);
int wiringPiISR(int pin, int mode, void (*function)(void));
unsigned int millis(void);
unsigned int micros(void);
void delay(unsigned int ms);
void delayMicroseconds(unsigned int us);

#ifdef __cplusplus
}
#endif
#endif
