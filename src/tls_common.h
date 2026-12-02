#ifndef HA_TLS_COMMON_H
#define HA_TLS_COMMON_H

#include <stddef.h>
#include <stdint.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ssl.h>

/* Process-wide DRBG, seeded once. 0 on success. */
int tls_rng_init(void);
mbedtls_ctr_drbg_context *tls_rng(void);
void tls_rng_free(void);

/*
 * Socket connected to an IPv4 address (or hostname) and port.
 * type is SOCK_STREAM or SOCK_DGRAM. Returns the fd, or -1 with err filled.
 */
int net_connect(const char *host, uint16_t port, int type, int timeout_ms,
                char *err, size_t errlen);

/* mbedTLS BIO callbacks; ctx points at an int file descriptor. */
int net_bio_send(void *ctx, const unsigned char *buf, size_t len);
int net_bio_recv(void *ctx, unsigned char *buf, size_t len);
int net_bio_recv_timeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeout_ms);

/* DTLS retransmission timer (mbedtls_ssl_set_timer_cb). */
typedef struct tls_timer {
    uint64_t start_ms;
    uint32_t int_ms;
    uint32_t fin_ms;
} tls_timer;

void tls_timer_set(void *ctx, uint32_t int_ms, uint32_t fin_ms);
int tls_timer_get(void *ctx);

/* Readable mbedTLS error text. */
const char *tls_strerror(int rc, char *buf, size_t len);

#endif
