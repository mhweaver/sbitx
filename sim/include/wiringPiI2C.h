/* Stand-in for <wiringPiI2C.h> (only si570.c uses it; that driver is never initialised). */
#ifndef SIM_WIRINGPII2C_H
#define SIM_WIRINGPII2C_H
int wiringPiI2CSetup(int devId);
int wiringPiI2CReadReg8(int fd, int reg);
int wiringPiI2CWriteReg8(int fd, int reg, int data);
#endif
