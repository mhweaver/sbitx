/*
 * Bit-banged I2C bus stand-in, linked with -Wl,--wrap=i2cbb_write_byte_data.
 *
 * src/i2cbb.c drives SDA/SCL through wiringPi. With the GPIO stub every read is HIGH,
 * which an I2C master sees as "no ACK", so all reads fail cleanly (no RTC, no INA260,
 * no power/SWR bridge). Writes need one exception: si5351v2.c retries a failed register
 * write forever, so the Si5351 clock generator (address 0x60) acknowledges every write.
 * The register values are discarded: the simulated IF file already has the tuned
 * frequency at 24 kHz, so there is no oscillator to steer.
 */
#include <stdint.h>

#define SI5351_ADDR 0x60

int32_t __wrap_i2cbb_write_byte_data(uint8_t i2c_address, uint8_t command, uint8_t value)
{
	(void)command; (void)value;
	return i2c_address == SI5351_ADDR ? 0 : -1;
}
