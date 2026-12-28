#include "qmx_linux_transport.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#ifdef HAVE_ALSA
#include <alsa/asoundlib.h>
#endif

typedef struct {
	int tty_fd;
#ifdef HAVE_ALSA
	snd_pcm_t *pcm;
#endif
} qmx_linux_io_t;

static speed_t baud_to_speed(int baud)
{
	switch (baud) {
	case 4800:   return B4800;
	case 19200:  return B19200;
	case 38400:  return B38400;
	case 57600:  return B57600;
	case 115200: return B115200;
	default:     return B9600;
	}
}

static int linux_serial_write(void *io_ctx, const uint8_t *data, size_t len)
{
	qmx_linux_io_t *io = (qmx_linux_io_t *)io_ctx;
	if (!io || io->tty_fd < 0) return -1;
	size_t sent = 0;
	while (sent < len) {
		ssize_t n = write(io->tty_fd, data + sent, len - sent);
		if (n > 0) {
			sent += (size_t)n;
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			break;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			return -1;
		}
	}
	return (int)sent;
}

static int linux_serial_read(void *io_ctx, uint8_t *buf, size_t cap)
{
	qmx_linux_io_t *io = (qmx_linux_io_t *)io_ctx;
	if (!io || io->tty_fd < 0) return -1;
	ssize_t n = read(io->tty_fd, buf, cap);
	if (n > 0) return (int)n;
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
	return -1;
}

static int linux_iq_read(void *io_ctx, int16_t *stereo_out, int max_frames)
{
#ifdef HAVE_ALSA
	qmx_linux_io_t *io = (qmx_linux_io_t *)io_ctx;
	if (!io || !io->pcm || !stereo_out || max_frames <= 0) return 0;
	snd_pcm_sframes_t n = snd_pcm_readi(io->pcm, stereo_out, (snd_pcm_uframes_t)max_frames);
	if (n == -EAGAIN) return 0;
	if (n == -EPIPE) {
		snd_pcm_prepare(io->pcm);
		return 0;
	}
	return n > 0 ? (int)n : 0;
#else
	(void)io_ctx;
	(void)stereo_out;
	(void)max_frames;
	return 0;
#endif
}

static void linux_close_io(void *io_ctx)
{
	qmx_linux_io_t *io = (qmx_linux_io_t *)io_ctx;
	if (!io) return;
#ifdef HAVE_ALSA
	if (io->pcm) {
		snd_pcm_close(io->pcm);
		io->pcm = NULL;
	}
#endif
	if (io->tty_fd >= 0) {
		close(io->tty_fd);
		io->tty_fd = -1;
	}
	free(io);
}

rig_backend_t *qmx_linux_backend_open(const char *tty_path, int baud, const char *alsa_dev)
{
	if (!tty_path || !tty_path[0]) return NULL;
	int fd = open(tty_path, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) return NULL;

	struct termios tio;
	if (tcgetattr(fd, &tio) == 0) {
		cfmakeraw(&tio);
		speed_t spd = baud_to_speed(baud);
		cfsetispeed(&tio, spd);
		cfsetospeed(&tio, spd);
		tio.c_cflag |= (CLOCAL | CREAD | CS8);
		tio.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS);
		tio.c_iflag &= ~(IXON | IXOFF | IXANY | ICRNL | INLCR | IGNCR);
		tio.c_oflag &= ~(OPOST | ONLCR | OCRNL);
		tio.c_cc[VMIN] = 0;
		tio.c_cc[VTIME] = 0;
		tcsetattr(fd, TCSANOW, &tio);
	}

	qmx_linux_io_t *io = (qmx_linux_io_t *)calloc(1, sizeof(*io));
	if (!io) {
		close(fd);
		return NULL;
	}
	io->tty_fd = fd;

#ifdef HAVE_ALSA
	if (alsa_dev && alsa_dev[0]) {
		snd_pcm_t *pcm = NULL;
		if (snd_pcm_open(&pcm, alsa_dev, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK) == 0) {
			if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
			                       2, 48000, 1, 50000) == 0) {
				io->pcm = pcm;
			} else {
				snd_pcm_close(pcm);
			}
		}
	}
#else
	(void)alsa_dev;
#endif

	qmx_transport_t tr = {
		.serial_write = linux_serial_write,
		.serial_read = linux_serial_read,
		.iq_read_s16 = linux_iq_read,
		.close_io = linux_close_io,
		.io_ctx = io,
		.enable_iq_on_connect = true,
		.rig_label = "QMX/QMX+ USB CAT+IQ",
	};
	return qmx_backend_create(&tr);
}
