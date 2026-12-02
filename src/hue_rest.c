#include "hue_rest.h"
#include "log.h"
#include "tls_common.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#define REST_TIMEOUT_MS 5000

static int write_all(mbedtls_ssl_context *ssl, const char *data, size_t len)
{
    while (len > 0) {
        int rc = mbedtls_ssl_write(ssl, (const unsigned char *)data, len);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (rc <= 0) return rc ? rc : -1;
        data += rc;
        len -= (size_t)rc;
    }
    return 0;
}

/* "Transfer-Encoding: chunked" among the headers in [resp, end). */
static int header_is_chunked(const char *resp, const char *end)
{
    static const char name[] = "transfer-encoding:";
    for (const char *line = resp; line && line < end; ) {
        size_t i = 0;
        while (name[i] && line + i < end && tolower((unsigned char)line[i]) == name[i]) i++;
        if (!name[i]) {
            for (const char *v = line + i; v + 7 <= end && *v != '\r'; v++)
                if (!strncasecmp(v, "chunked", 7)) return 1;
            return 0;
        }
        line = strstr(line, "\r\n");
        if (line) line += 2;
    }
    return 0;
}

/* Decodes an HTTP/1.1 chunked body in place (it only shrinks). */
static void dechunk(char *p)
{
    char *out = p;
    for (;;) {
        char *end;
        unsigned long size = strtoul(p, &end, 16);
        if (end == p) break;
        char *data = strstr(end, "\r\n");   /* skips chunk extensions too */
        if (!data || size == 0) break;
        data += 2;
        size_t avail = strlen(data);
        if (size > avail) size = avail;    /* truncated read: keep what arrived */
        memmove(out, data, size);
        out += size;
        p = data + size;
        if (p[0] == '\r' && p[1] == '\n') p += 2;
        else break;
    }
    *out = 0;
}

static int check_pin(const ha_config *cfg, mbedtls_ssl_context *ssl, uint8_t *cert_out,
                     char *err, size_t errlen)
{
    const mbedtls_x509_crt *crt = mbedtls_ssl_get_peer_cert(ssl);
    if (!crt) {
        snprintf(err, errlen, "bridge sent no certificate");
        return HUE_ERR_PIN;
    }
    uint8_t digest[32];
    if (mbedtls_sha256(crt->raw.p, crt->raw.len, digest, 0) != 0) {
        snprintf(err, errlen, "cannot hash the bridge certificate");
        return HUE_ERR_NET;
    }
    if (cert_out) memcpy(cert_out, digest, sizeof(digest));
    if (cfg->have_cert_pin && memcmp(digest, cfg->cert_sha256, sizeof(digest)) != 0) {
        snprintf(err, errlen, "%s:%u is not the bridge paired earlier (its certificate differs)",
                 cfg->bridge_ip, cfg->rest_port);
        return HUE_ERR_PIN;
    }
    return 0;
}

int hue_rest(const ha_config *cfg, const char *method, const char *path,
             const char *json, char *body, size_t body_cap, char *err, size_t errlen)
{
    return hue_rest_ex(cfg, method, path, json, body, body_cap, NULL, REST_TIMEOUT_MS, err, errlen);
}

int hue_rest_ex(const ha_config *cfg, const char *method, const char *path, const char *json,
                char *body, size_t body_cap, uint8_t *cert_out, int timeout_ms,
                char *err, size_t errlen)
{
    char ebuf[160];
    int status = HUE_ERR_NET;
    int fd = -1;
    char *resp = NULL;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_init(&ssl);

    if (tls_rng_init() != 0) {
        snprintf(err, errlen, "random generator init failed");
        goto out;
    }
    int rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        snprintf(err, errlen, "tls config: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto out;
    }
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, tls_rng());
    mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
    /* Self-signed bridge certificate: trust comes from the pinned fingerprint. */
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    rc = mbedtls_ssl_setup(&ssl, &conf);
    if (rc != 0) {
        snprintf(err, errlen, "tls setup: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto out;
    }

    fd = net_connect(cfg->bridge_ip, cfg->rest_port, SOCK_STREAM, timeout_ms, err, errlen);
    if (fd < 0) goto out;
    mbedtls_ssl_set_bio(&ssl, &fd, net_bio_send, net_bio_recv, NULL);

    while ((rc = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            snprintf(err, errlen, "tls handshake with %s:%u: %s", cfg->bridge_ip, cfg->rest_port,
                     tls_strerror(rc, ebuf, sizeof(ebuf)));
            goto out;
        }
    }
    if ((rc = check_pin(cfg, &ssl, cert_out, err, errlen)) != 0) {
        status = rc;
        goto out;
    }

    char head[512], key_line[160] = "";
    if (cfg->app_key[0]) snprintf(key_line, sizeof(key_line), "hue-application-key: %s\r\n", cfg->app_key);
    size_t json_len = json ? strlen(json) : 0;
    int head_len = snprintf(head, sizeof(head),
        "%s %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "Accept: application/json\r\n"
        "%s"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        method, path, cfg->bridge_ip, key_line,
        json ? "Content-Type: application/json\r\n" : "", json_len);
    if (head_len <= 0 || (size_t)head_len >= sizeof(head)) {
        snprintf(err, errlen, "request too long");
        goto out;
    }
    if ((rc = write_all(&ssl, head, (size_t)head_len)) != 0 ||
        (json_len && (rc = write_all(&ssl, json, json_len)) != 0)) {
        snprintf(err, errlen, "tls write: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
        goto out;
    }

    /* Read until the bridge closes (Connection: close). */
    size_t cap = 131072, len = 0;
    resp = malloc(cap + 1);
    if (!resp) {
        snprintf(err, errlen, "out of memory");
        goto out;
    }
    for (;;) {
        if (len == cap) break;
        rc = mbedtls_ssl_read(&ssl, (unsigned char *)resp + len, cap - len);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || rc == 0) break;
        if (rc < 0) {
            if (len > 0) break;  /* some bridges drop the socket without close_notify */
            snprintf(err, errlen, "tls read: %s", tls_strerror(rc, ebuf, sizeof(ebuf)));
            goto out;
        }
        len += (size_t)rc;
    }
    resp[len] = 0;

    int code = 0;
    if (sscanf(resp, "HTTP/1.%*d %d", &code) != 1 || code <= 0) {
        snprintf(err, errlen, "bad HTTP response from bridge");
        goto out;
    }
    status = code;
    if (body && body_cap) {
        char *hdr_end = strstr(resp, "\r\n\r\n");
        char *start = hdr_end ? hdr_end + 4 : resp + len;
        if (hdr_end && header_is_chunked(resp, hdr_end)) dechunk(start);
        snprintf(body, body_cap, "%s", start);
    }

out:
    if (fd >= 0) {
        mbedtls_ssl_close_notify(&ssl);
        close(fd);
    }
    free(resp);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    return status;
}

int hue_area_active(const ha_config *cfg, char *err, size_t errlen)
{
    char path[128], body[8192];
    snprintf(path, sizeof(path), "/clip/v2/resource/entertainment_configuration/%s", cfg->area_id);
    int status = hue_rest(cfg, "GET", path, NULL, body, sizeof(body), err, errlen);
    if (status != 200) {
        if (status > 0) snprintf(err, errlen, "bridge answered HTTP %d to a status check", status);
        return -1;
    }
    /* Find "status" : "<value>" (any spacing). */
    const char *p = strstr(body, "\"status\"");
    if (!p) return -1;
    p += 8;
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (!strncmp(p, "\"active\"", 8)) return 1;
    if (!strncmp(p, "\"inactive\"", 10)) return 0;
    return -1;
}

int hue_area_action(const ha_config *cfg, const char *action, char *err, size_t errlen)
{
    char path[128], json[64], body[1024];
    snprintf(path, sizeof(path), "/clip/v2/resource/entertainment_configuration/%s", cfg->area_id);
    snprintf(json, sizeof(json), "{\"action\":\"%s\"}", action);
    int status = hue_rest(cfg, "PUT", path, json, body, sizeof(body), err, errlen);
    if (status < 0) return status;
    if (status != 200) {
        /* CLIP v2 explains failures in {"errors":[{"description":...}]} */
        const char *d = strstr(body, "\"description\"");
        snprintf(err, errlen, "bridge answered HTTP %d to %s%s%.160s", status, action,
                 d ? ": " : "", d ? d : "");
        return HUE_ERR_HTTP;
    }
    ha_log("entertainment area %s: %s", cfg->area_id, action);
    return 0;
}
