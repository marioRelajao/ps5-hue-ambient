/*
 * Mock of the Hue bridge's entertainment endpoint, for host tests.
 *
 *   mock_dtls_bridge [host:]<port> <identity> <psk-hex> <area-id> <seconds> [packets.log]
 *
 * DTLS 1.2 server, TLS_PSK_WITH_AES_128_GCM_SHA256 only, HelloVerifyRequest
 * cookies on (as on a real bridge). Accepts one client at a time, checks the
 * PSK identity, parses every HueStream v2 record and checks its header and
 * area id. Writes "seq channel r g b ..." per packet to the log and prints a
 * summary; exits non-zero if a malformed packet arrived or none did.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_cookie.h>

#include "config.h"
#include "tls_common.h"

static const char *g_identity;
static uint8_t g_psk[16];

static int psk_cb(void *p, mbedtls_ssl_context *ssl, const unsigned char *id, size_t id_len)
{
    (void)p;
    if (id_len != strlen(g_identity) || memcmp(id, g_identity, id_len) != 0) {
        fprintf(stderr, "mock: unknown PSK identity %.*s\n", (int)id_len, id);
        return -1;
    }
    return mbedtls_ssl_set_hs_psk(ssl, g_psk, sizeof(g_psk));
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

typedef struct { int fd; struct sockaddr_in peer; } udp_peer;

static int peer_send(void *ctx, const unsigned char *buf, size_t len)
{
    udp_peer *u = ctx;
    ssize_t n = sendto(u->fd, buf, len, 0, (struct sockaddr *)&u->peer, sizeof(u->peer));
    return n < 0 ? MBEDTLS_ERR_SSL_WANT_WRITE : (int)n;
}

static int peer_recv_timeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeout)
{
    udp_peer *u = ctx;
    struct pollfd p = { .fd = u->fd, .events = POLLIN };
    int rc = poll(&p, 1, timeout ? (int)timeout : 1000);
    if (rc <= 0) return MBEDTLS_ERR_SSL_TIMEOUT;
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    ssize_t n = recvfrom(u->fd, buf, len, 0, (struct sockaddr *)&from, &fl);
    if (n < 0) return MBEDTLS_ERR_SSL_WANT_READ;
    if (u->peer.sin_port == 0) u->peer = from;
    else if (from.sin_port != u->peer.sin_port || from.sin_addr.s_addr != u->peer.sin_addr.s_addr)
        return MBEDTLS_ERR_SSL_WANT_READ;  /* someone else: ignore */
    return (int)n;
}

int main(int argc, char **argv)
{
    if (argc < 6) {
        fprintf(stderr, "usage: %s port identity psk-hex area-id seconds [log]\n", argv[0]);
        return 2;
    }
    const char *bind_host = "127.0.0.1";
    char host_buf[64];
    const char *colon = strchr(argv[1], ':');
    int port;
    if (colon) {
        snprintf(host_buf, sizeof(host_buf), "%.*s", (int)(colon - argv[1]), argv[1]);
        bind_host = host_buf;
        port = atoi(colon + 1);
    } else {
        port = atoi(argv[1]);
    }
    g_identity = argv[2];
    if (parse_hex_bytes(argv[3], g_psk, sizeof(g_psk)) != 0) {
        fprintf(stderr, "bad psk\n");
        return 2;
    }
    const char *area = argv[4];
    double deadline = now_s() + atof(argv[5]);
    FILE *log = argc > 6 ? fopen(argv[6], "w") : NULL;

    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    if (tls_rng_init() != 0) return 1;

    mbedtls_ssl_cookie_ctx cookies;
    mbedtls_ssl_cookie_init(&cookies);
    mbedtls_ssl_cookie_setup(&cookies, mbedtls_ctr_drbg_random, tls_rng());

    static const int ciphers[] = { MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256, 0 };
    mbedtls_ssl_config conf;
    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                MBEDTLS_SSL_PRESET_DEFAULT);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, tls_rng());
    mbedtls_ssl_conf_ciphersuites(&conf, ciphers);
    mbedtls_ssl_conf_psk_cb(&conf, psk_cb, NULL);
    mbedtls_ssl_conf_dtls_cookies(&conf, mbedtls_ssl_cookie_write, mbedtls_ssl_cookie_check, &cookies);
    mbedtls_ssl_conf_read_timeout(&conf, 1000);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    inet_pton(AF_INET, bind_host, &a.sin_addr);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) { perror("bind"); return 1; }
    fprintf(stderr, "mock: DTLS listening on %s:%d\n", bind_host, port);

    long packets = 0, bad = 0, sessions = 0;
    tls_timer timer;

    while (now_s() < deadline) {
        mbedtls_ssl_context ssl;
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_setup(&ssl, &conf);
        mbedtls_ssl_set_timer_cb(&ssl, &timer, tls_timer_set, tls_timer_get);
        udp_peer peer = { .fd = fd };
        mbedtls_ssl_set_bio(&ssl, &peer, peer_send, NULL, peer_recv_timeout);

        /* Wait for a ClientHello to learn the peer address for the cookie. */
        unsigned char probe[1];
        struct pollfd p = { .fd = fd, .events = POLLIN };
        if (poll(&p, 1, 200) <= 0) { mbedtls_ssl_free(&ssl); continue; }
        socklen_t pl = sizeof(peer.peer);
        recvfrom(fd, probe, 0, MSG_PEEK, (struct sockaddr *)&peer.peer, &pl);
        mbedtls_ssl_set_client_transport_id(&ssl, (unsigned char *)&peer.peer.sin_addr, 4);

        int rc;
        do rc = mbedtls_ssl_handshake(&ssl);
        while (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE);
        if (rc == MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED) {
            /* The client retries with the cookie: start a fresh context for it. */
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_init(&ssl);
            mbedtls_ssl_setup(&ssl, &conf);
            mbedtls_ssl_set_timer_cb(&ssl, &timer, tls_timer_set, tls_timer_get);
            mbedtls_ssl_set_bio(&ssl, &peer, peer_send, NULL, peer_recv_timeout);
            mbedtls_ssl_set_client_transport_id(&ssl, (unsigned char *)&peer.peer.sin_addr, 4);
            do rc = mbedtls_ssl_handshake(&ssl);
            while (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE);
        }
        if (rc != 0) {
            char e[128];
            mbedtls_strerror(rc, e, sizeof(e));
            fprintf(stderr, "mock: handshake failed: -0x%04x %s\n", -rc, e);
            mbedtls_ssl_free(&ssl);
            continue;
        }
        sessions++;
        fprintf(stderr, "mock: session %ld up (%s)\n", sessions, mbedtls_ssl_get_ciphersuite(&ssl));

        unsigned char buf[2048];
        while (now_s() < deadline) {
            rc = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
            if (rc == MBEDTLS_ERR_SSL_TIMEOUT || rc == MBEDTLS_ERR_SSL_WANT_READ) continue;
            if (rc <= 0) break;  /* close_notify or error: back to listening */
            int n = rc;
            int ok = n >= 52 && memcmp(buf, "HueStream", 9) == 0 && buf[9] == 2 && buf[10] == 0 &&
                     buf[14] == 0 && memcmp(buf + 16, area, 36) == 0 && (n - 52) % 7 == 0;
            if (!ok) { bad++; continue; }
            packets++;
            if (log) {
                fprintf(log, "%u", buf[11]);
                for (int i = 52; i < n; i += 7)
                    fprintf(log, " %u:%u,%u,%u", buf[i], buf[i + 1] << 8 | buf[i + 2],
                            buf[i + 3] << 8 | buf[i + 4], buf[i + 5] << 8 | buf[i + 6]);
                fprintf(log, "\n");
            }
        }
        fprintf(stderr, "mock: session %ld ended\n", sessions);
        mbedtls_ssl_free(&ssl);
    }

    printf("sessions=%ld packets=%ld malformed=%ld\n", sessions, packets, bad);
    if (log) fclose(log);
    return (packets > 0 && bad == 0) ? 0 : 1;
}
