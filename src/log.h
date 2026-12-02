#ifndef HA_LOG_H
#define HA_LOG_H

#include <stdint.h>

/* Data folder on the console (config.ini, log.txt, stop file). */
#ifdef HA_PS5
#define HA_DATA_DIR "/data/hue-ambient"
#else
#define HA_DATA_DIR "."
#endif

void ha_log_open(const char *path);
void ha_log_close(void);

/* One line to the log file and stderr. */
void ha_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* A pop-up on the console (stderr on the host build), also logged. */
void ha_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

uint64_t ha_now_ms(void);
void ha_sleep_ms(unsigned ms);

#endif
