#ifndef MOCK_WIRINGPI_H
#define MOCK_WIRINGPI_H

#include <stdint.h>

#ifndef LOW
#define LOW 0
#endif
#ifndef HIGH
#define HIGH 1
#endif
#ifndef INPUT
#define INPUT 0
#endif
#ifndef OUTPUT
#define OUTPUT 1
#endif
#ifndef PUD_UP
#define PUD_UP 2
#endif
#ifndef INT_EDGE_BOTH
#define INT_EDGE_BOTH 3
#endif

int wiringPiSetup(void);
void pinMode(int pin, int mode);
void pullUpDnControl(int pin, int pud);
void digitalWrite(int pin, int value);
int digitalRead(int pin);
void delay(unsigned int howLong);
void delayMicroseconds(unsigned int howLong);
unsigned int millis(void);
unsigned int micros(void);
int wiringPiISR(int pin, int mode, void (*function)(void));

#endif /* MOCK_WIRINGPI_H */
