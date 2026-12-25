#ifndef MOCK_WIRINGSERIAL_H
#define MOCK_WIRINGSERIAL_H

int serialOpen(const char *device, int baud);
void serialClose(int fd);

#endif /* MOCK_WIRINGSERIAL_H */
