#include "tls_common.h"
#include "log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>  /* only for the MBEDTLS_ERR_NET_* codes */

/* ---- entropy and DRBG ---- */

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static int g_rng_ready;

/*
 * Strong entropy source. The PS5 libc's arc4random is seeded from the
 * kernel's /dev/random; mbedTLS's own platform source does not know the
 * x86_64-sie-ps5 target, so it is replaced by this one.
 */
static int strong_source(void *data, unsigned char *out, size_t len, size_t *olen)
{
    (void)data;
#ifdef HA_PS5
    arc4random_buf(out, len);
    *olen = len;
    return 0;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    size_t got = fread(out, 1, len, f);
    fclose(f);
    if (got != len) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
#endif
}

int tls_rng_init(void)
{
    if (g_rng_ready) return 0;
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    int rc = mbedtls_entropy_add_source(&g_entropy, strong_source, NULL, 32,
                                        MBEDTLS_ENTROPY_SOURCE_STRONG);
    if (rc != 0) return rc;
    static const char pers[] = "ps5-hue-ambient";
    rc = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                               (const unsigned char *)pers, sizeof(pers) - 1);
    if (rc != 0) return rc;
    g_rng_ready = 1;
    return 0;
}

mbedtls_ctr_drbg_context *tls_rng(void)
{
    return &g_drbg;
}

void tls_rng_free(void)
{
    if (!g_rng_ready) return;
    mbedtls_ctr_drbg_free(&g_drbg);
    mbedtls_entropy_free(&g_entropy);
    g_rng_ready = 0;
}

/* ---- sockets ---- */

static int resolve_ipv4(const char *host, struct in_addr *out)
{
    if (inet_pton(AF_INET, host, out) == 1) return 0;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    *out = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    return 0;
}

int net_connect(const char *host, uint16_t port, int type, int timeout_ms,
                char *err, size_t errlen)
{
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (resolve_ipv4(host, &addr.sin_addr) != 0) {
        snprintf(err, errlen, "cannot resolve %s", host);
        return -1;
    }

    int fd = socket(AF_INET, type, type == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);
    if (fd < 0) {
        snprintf(err, errlen, "socket: %s", strerror(errno));
        return -1;
    }

    if (type == SOCK_DGRAM) {
        /* A connected UDP socket: send/recv talk to the bridge only. */
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            snprintf(err, errlen, "connect udp %s:%u: %s", host, port, strerror(errno));
            close(fd);
            return -1;
        }
        return fd;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc != 0 && errno != EINPROGRESS) {
        snprintf(err, errlen, "connect %s:%u: %s", host, port, strerror(errno));
        close(fd);
        return -1;
    }
    if (rc != 0) {
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        rc = poll(&p, 1, timeout_ms);
        int soerr = 0;
        socklen_t sl = sizeof(soerr);
        if (rc <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
            snprintf(err, errlen, "connect %s:%u: %s", host, port,
                     rc == 0 ? "timed out" : strerror(soerr ? soerr : errno));
            close(fd);
            return -1;
        }
    }
    fcntl(fd, F_SETFL, flags);

    /* Bound blocking reads/writes on the REST socket. */
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

int net_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int fd = *(int *)ctx;
    ssize_t n = send(fd, buf, len, 0);
    if (n >= 0) return (int)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (errno == ECONNREFUSED) return MBEDTLS_ERR_NET_CONN_RESET;
    return MBEDTLS_ERR_NET_SEND_FAILED;
}

int net_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    int fd = *(int *)ctx;
    ssize_t n = recv(fd, buf, len, 0);
    if (n >= 0) return (int)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
    if (errno == ECONNREFUSED || errno == ECONNRESET) return MBEDTLS_ERR_NET_CONN_RESET;
    return MBEDTLS_ERR_NET_RECV_FAILED;
}

int net_bio_recv_timeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeout_ms)
{
    int fd = *(int *)ctx;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    int rc = poll(&p, 1, timeout_ms == 0 ? -1 : (int)timeout_ms);
    if (rc == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (rc < 0) return errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
    return net_bio_recv(ctx, buf, len);
}

/* ---- DTLS timer ---- */

void tls_timer_set(void *ctx, uint32_t int_ms, uint32_t fin_ms)
{
    tls_timer *t = ctx;
    t->int_ms = int_ms;
    t->fin_ms = fin_ms;
    if (fin_ms != 0) t->start_ms = ha_now_ms();
}

int tls_timer_get(void *ctx)
{
    tls_timer *t = ctx;
    if (t->fin_ms == 0) return -1;
    uint64_t elapsed = ha_now_ms() - t->start_ms;
    if (elapsed >= t->fin_ms) return 2;
    if (elapsed >= t->int_ms) return 1;
    return 0;
}

const char *tls_strerror(int rc, char *buf, size_t len)
{
    char text[128];
    mbedtls_strerror(rc, text, sizeof(text));
    snprintf(buf, len, "-0x%04x %s", (unsigned)(-rc), text);
    return buf;
}
