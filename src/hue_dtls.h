#ifndef HA_HUE_DTLS_H
#define HA_HUE_DTLS_H

#include <stddef.h>
#include <stdint.h>

typedef struct hue_dtls hue_dtls;

/*
 * DTLS 1.2 handshake with the bridge's entertainment endpoint.
 *   identity: the application key (CLIP "username")
 *   psk:      the clientkey from pairing, decoded from hex (16 bytes)
 * The only cipher suite offered is TLS_PSK_WITH_AES_128_GCM_SHA256, which is
 * what the bridge requires. Returns NULL with err filled on failure.
 */
hue_dtls *hue_dtls_connect(const char *host, uint16_t port, const char *identity,
                           const uint8_t *psk, size_t psk_len, int timeout_ms,
                           char *err, size_t errlen);

/* Sends one HueStream packet as one DTLS record. 0 on success. */
int hue_dtls_send(hue_dtls *s, const uint8_t *data, size_t len, char *err, size_t errlen);

/* Sends close_notify and frees everything. Safe with NULL. */
void hue_dtls_close(hue_dtls *s);

#endif
