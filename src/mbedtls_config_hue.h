/*
 * Minimal mbedTLS 3.6 configuration for ps5-hue-ambient.
 *
 * Two jobs only:
 *   1. TLS 1.2 client for the bridge's CLIP v2 REST API (HTTPS on port 443),
 *      used to start and stop the entertainment area. The bridge certificate
 *      is self-signed, so the chain is not verified; instead the payload pins
 *      the certificate's SHA-256 fingerprint recorded at pairing time.
 *   2. DTLS 1.2 client with TLS_PSK_WITH_AES_128_GCM_SHA256 for the
 *      entertainment stream (UDP 2100).
 *
 * Sockets and timers are provided by the payload (no NET_C / TIMING_C), and
 * entropy comes from a source registered at runtime (no platform entropy),
 * because neither of those mbedTLS modules knows the PS5 target.
 */
#ifndef MBEDTLS_CONFIG_HUE_H
#define MBEDTLS_CONFIG_HUE_H

/* System */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_NO_PLATFORM_ENTROPY

/* Randomness */
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_CTR_DRBG_C

/* Symmetric crypto and hashes */
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_CHACHA20_C
#define MBEDTLS_POLY1305_C
#define MBEDTLS_CHACHAPOLY_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_MD_C
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA224_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C

/* Public key (needed to complete the HTTPS handshake with the bridge) */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_RSA_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C

/* TLS / DTLS */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_DTLS
#define MBEDTLS_SSL_DTLS_ANTI_REPLAY
#define MBEDTLS_SSL_DTLS_HELLO_VERIFY
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_ENCRYPT_THEN_MAC
#define MBEDTLS_KEY_EXCHANGE_PSK_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED

/* Diagnostics: mbedtls_strerror() for readable log lines */
#define MBEDTLS_ERROR_C

/*
 * Host test build only: the mock bridge in tests/ is a DTLS-PSK server built
 * from the same library. The library and every file that includes mbedTLS
 * headers must agree on this define: it changes the layout of
 * mbedtls_ssl_context.
 */
#if defined(HUE_MBEDTLS_WITH_SERVER)
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_COOKIE_C
#endif

#endif /* MBEDTLS_CONFIG_HUE_H */
