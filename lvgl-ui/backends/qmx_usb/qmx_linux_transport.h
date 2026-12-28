#ifndef UNIFIED_QMX_LINUX_TRANSPORT_H
#define UNIFIED_QMX_LINUX_TRANSPORT_H

#include "qmx_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opens a real POSIX serial/PTY device (raw 8N1, no CR/LF translation) and optional
 * ALSA 48 kHz stereo I/Q capture device (when compiled with -DHAVE_ALSA). */
rig_backend_t *qmx_linux_backend_open(const char *tty_path, int baud, const char *alsa_dev);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_QMX_LINUX_TRANSPORT_H */
