#include "hue_dtls.h"
#include "log.h"
#include "tls_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/ssl.h>

struct hue_dtls {
    int fd;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    tls_timer timer;
};

/* The bridge only accepts this suite on the entertainment port. */
static const int k_hue_ciphers[] = {
    MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256,
    0
};

hue_dtls *hue_dtls_connect(const char *host, uint16_t port, const char *identity,
                           const uint8_t *psk, size_t psk_len, int timeout_ms,
                           char *err, size_t errlen)
{
    char ebuf[160];
    if (tls_rng_init() != 0) {
        snprintf(err, errlen, "random generator init failed");
        return NULL;
    }

    hue_dtls *s = calloc(1, sizeof(*s));
    if (!s) {
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    s->fd = -1;
    mbedtls_ssl_config_init(&s->conf);
    mbedtls_ssl_init(&s->ssl);

    int rc = mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        snprintf(err, errlen, "dtls config: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto fail;
    }
    mbedtls_ssl_conf_rng(&s->conf, mbedtls_ctr_drbg_random, tls_rng());
    mbedtls_ssl_conf_ciphersuites(&s->conf, k_hue_ciphers);
    mbedtls_ssl_conf_min_tls_version(&s->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&s->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    /* PSK auth only: no certificate is exchanged on this port. */
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_NONE);
    /* First retransmit after 400 ms, give up after the overall timeout. */
    mbedtls_ssl_conf_handshake_timeout(&s->conf, 400, (uint32_t)timeout_ms);
    mbedtls_ssl_conf_read_timeout(&s->conf, 1000);

    rc = mbedtls_ssl_conf_psk(&s->conf, psk, psk_len,
                              (const unsigned char *)identity, strlen(identity));
    if (rc != 0) {
        snprintf(err, errlen, "dtls psk: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto fail;
    }

    rc = mbedtls_ssl_setup(&s->ssl, &s->conf);
    if (rc != 0) {
        snprintf(err, errlen, "dtls setup: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto fail;
    }

    s->fd = net_connect(host, port, SOCK_DGRAM, timeout_ms, err, errlen);
    if (s->fd < 0) goto fail;

    mbedtls_ssl_set_bio(&s->ssl, &s->fd, net_bio_send, net_bio_recv, net_bio_recv_timeout);
    mbedtls_ssl_set_timer_cb(&s->ssl, &s->timer, tls_timer_set, tls_timer_get);
    /* Fits one HueStream packet per datagram on any LAN. */
    mbedtls_ssl_set_mtu(&s->ssl, 1200);

    uint64_t started = ha_now_ms();
    do {
        rc = mbedtls_ssl_handshake(&s->ssl);
        if (ha_now_ms() - started > (uint64_t)timeout_ms) break;
    } while (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (rc != 0) {
        snprintf(err, errlen, "dtls handshake with %s:%u: %s", host, port,
                 tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto fail;
    }
    ha_log("DTLS up with %s:%u (%s)", host, port, mbedtls_ssl_get_ciphersuite(&s->ssl));
    return s;

fail:
    hue_dtls_close(s);
    return NULL;
}

int hue_dtls_send(hue_dtls *s, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    int rc;
    do {
        rc = mbedtls_ssl_write(&s->ssl, data, len);
    } while (rc == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (rc < 0) {
        char ebuf[160];
        snprintf(err, errlen, "dtls send: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        return -1;
    }
    if ((size_t)rc != len) {
        snprintf(err, errlen, "dtls send: short write %d of %zu", rc, len);
        return -1;
    }
    return 0;
}

void hue_dtls_close(hue_dtls *s)
{
    if (!s) return;
    if (s->fd >= 0) {
        mbedtls_ssl_close_notify(&s->ssl);
        close(s->fd);
    }
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->conf);
    free(s);
}
