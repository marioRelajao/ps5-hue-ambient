#include "setup.h"
#include "hue_rest.h"
#include "json.h"
#include "log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define SCAN_BATCH       64
#define SCAN_WAIT_MS     1500
#define PROBE_TIMEOUT_MS 3000

int ha_stop_requested(void)
{
    static const char *path = HA_DATA_DIR "/stop";
    if (access(path, F_OK) != 0) return 0;
    remove(path);
    return 1;
}

/* ---------------------------------------------------------------- network */

static int parse_cidr(const char *text, uint32_t *base, int *prefix)
{
    char ip[32];
    int p = 24;
    const char *slash = strchr(text, '/');
    size_t n = slash ? (size_t)(slash - text) : strlen(text);
    if (n >= sizeof(ip)) return -1;
    memcpy(ip, text, n);
    ip[n] = 0;
    if (slash) p = atoi(slash + 1);
    struct in_addr a;
    if (inet_pton(AF_INET, ip, &a) != 1 || p < 8 || p > 30) return -1;
    uint32_t mask = p ? 0xFFFFFFFFu << (32 - p) : 0;
    *base = ntohl(a.s_addr) & mask;
    *prefix = p;
    return 0;
}

static int is_private(uint32_t a)
{
    return (a >> 24) == 10 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8;
}

/* The console's own LAN address and prefix. */
static int local_network(uint32_t *self, int *prefix)
{
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0) return -1;
    int found = 0;
    for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) continue;
        if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
        uint32_t a = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        uint32_t m = ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr);
        int p = 0;
        while (p < 32 && (m & (0x80000000u >> p))) p++;
        if (!found || (is_private(a) && !is_private(*self))) {
            *self = a;
            *prefix = p;
            found = 1;
        }
    }
    freeifaddrs(ifs);
    return found ? 0 : -1;
}

/* Which of hosts[0..n) have the TCP port open; flags in is_open[]. */
static void scan_batch(const uint32_t *hosts, int n, uint16_t port, int *is_open)
{
    int fds[SCAN_BATCH];
    struct pollfd pfd[SCAN_BATCH];
    for (int k = 0; k < n; k++) {
        is_open[k] = 0;
        fds[k] = -1;
        pfd[k].fd = -1;
        pfd[k].events = POLLOUT;
        pfd[k].revents = 0;
        int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (fd < 0) continue;
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        sa.sin_addr.s_addr = htonl(hosts[k]);
        if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 && errno != EINPROGRESS) {
            close(fd);
            continue;
        }
        fds[k] = fd;
        pfd[k].fd = fd;
    }
    uint64_t deadline = ha_now_ms() + SCAN_WAIT_MS;
    for (;;) {
        int pending = 0;
        for (int k = 0; k < n; k++) pending += pfd[k].fd >= 0;
        int64_t left = (int64_t)deadline - (int64_t)ha_now_ms();
        if (!pending || left <= 0) break;
        if (poll(pfd, (unsigned)n, (int)left) <= 0) break;
        for (int k = 0; k < n; k++) {
            if (pfd[k].fd < 0 || !pfd[k].revents) continue;
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            getsockopt(fds[k], SOL_SOCKET, SO_ERROR, &soerr, &sl);
            is_open[k] = soerr == 0 && (pfd[k].revents & POLLOUT);
            pfd[k].fd = -1;  /* poll ignores it from now on */
        }
    }
    for (int k = 0; k < n; k++)
        if (fds[k] >= 0) close(fds[k]);
}

static void ip_text(uint32_t host, char *out, size_t len)
{
    struct in_addr a;
    a.s_addr = htonl(host);
    inet_ntop(AF_INET, &a, out, (socklen_t)len);
}

/*
 * Asks ip whether it is a Hue bridge (GET /api/0/config, no key needed).
 * 1 = bridge (id and pin filled), 0 = something else (why filled).
 */
static int probe_bridge(const ha_config *cfg, const char *ip, char *id_out, size_t id_len,
                        uint8_t pin_out[32], char *why, size_t why_len)
{
    ha_config probe = *cfg;
    snprintf(probe.bridge_ip, sizeof(probe.bridge_ip), "%s", ip);
    probe.have_cert_pin = 0;
    probe.app_key[0] = 0;
    char body[4096], err[256];
    int status = hue_rest_ex(&probe, "GET", "/api/0/config", NULL, body, sizeof(body), pin_out,
                             PROBE_TIMEOUT_MS, err, sizeof(err));
    if (status < 0) {
        snprintf(why, why_len, "%.190s", err);
        return 0;
    }
    if (status != 200) {
        snprintf(why, why_len, "HTTP %d on /api/0/config", status);
        return 0;
    }
    jval *j = json_parse(body);
    const char *id = json_str(json_get(j, "bridgeid"), NULL);
    if (!id) {
        snprintf(why, why_len, "no bridge id in its answer: %.60s", body);
        json_free(j);
        return 0;
    }
    snprintf(id_out, id_len, "%s", id);
    json_free(j);
    return 1;
}

/*
 * Looks for the Hue bridge on the network. With want_pin, only the bridge
 * with that certificate counts; with want_id (and no pin), only that bridge
 * id. The console's own /24 is tried first, and every device that answers
 * is asked straight away, so the scan stops as soon as the bridge is found.
 * 0 found (ip, id, pin filled), -1 not (where/summary filled).
 */
static int discover(const ha_config *cfg, const uint8_t *want_pin, const char *want_id,
                    char *ip_out, size_t ip_len, char *id_out, size_t id_len, uint8_t pin_out[32],
                    char *where, size_t where_len)
{
    uint32_t self = 0, base = 0;
    int prefix = 24;
    if (cfg->discovery_subnet[0]) {
        if (parse_cidr(cfg->discovery_subnet, &base, &prefix) != 0) {
            snprintf(where, where_len, "bad discovery_subnet %s", cfg->discovery_subnet);
            return -1;
        }
    } else {
        if (local_network(&self, &prefix) != 0) {
            snprintf(where, where_len, "the PS5 has no network address");
            return -1;
        }
        /* Big networks: scan the /24 (or /22 at most) around the console. */
        if (prefix < 22) prefix = 24;
        base = self & (0xFFFFFFFFu << (32 - prefix));
    }
    int span = (int)(1u << (32 - prefix));
    char base_text[32], self_text[32] = "";
    ip_text(base, base_text, sizeof(base_text));
    if (self) ip_text(self, self_text, sizeof(self_text));

    /* Host order: the console's own /24 first, then the rest of the range. */
    uint32_t *hosts = malloc(sizeof(uint32_t) * (size_t)span);
    if (!hosts) return -1;
    int count = 0;
    uint32_t near = self ? (self & 0xFFFFFF00u) : base;
    uint32_t last = base + (uint32_t)span - 1;  /* broadcast */
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t h = base + 1; h < last; h++) {
            int in_near = (h & 0xFFFFFF00u) == near;
            if (in_near != (pass == 0) || h == self) continue;
            hosts[count++] = h;
        }
    }
    snprintf(where, where_len, "%s/%d", base_text, prefix);
    ha_log("discovery: PS5 at %s, scanning %s (%d addresses) for port %u",
           self_text[0] ? self_text : "?", where, count, cfg->rest_port);

    uint64_t t0 = ha_now_ms();
    int answered = 0, found = 0;
    for (int startk = 0; startk < count && !found; startk += SCAN_BATCH) {
        int n = count - startk < SCAN_BATCH ? count - startk : SCAN_BATCH;
        int is_open[SCAN_BATCH];
        scan_batch(hosts + startk, n, cfg->rest_port, is_open);
        for (int k = 0; k < n && !found; k++) {
            if (!is_open[k]) continue;
            answered++;
            char ip[64], id[32], why[200];
            uint8_t pin[32];
            ip_text(hosts[startk + k], ip, sizeof(ip));
            if (!probe_bridge(cfg, ip, id, sizeof(id), pin, why, sizeof(why))) {
                ha_log("discovery: %s answers on port %u but is not a Hue bridge (%s)", ip,
                       cfg->rest_port, why);
                continue;
            }
            int match = 1;
            if (want_pin) match = memcmp(pin, want_pin, 32) == 0;
            else if (want_id && *want_id) match = strcasecmp(id, want_id) == 0;
            ha_log("discovery: Hue bridge %s at %s%s", id, ip,
                   match ? "" : (want_pin ? " (different certificate: not ours, skipped)"
                                          : " (different bridge id, skipped)"));
            if (match) {
                snprintf(ip_out, ip_len, "%s", ip);
                snprintf(id_out, id_len, "%s", id);
                memcpy(pin_out, pin, 32);
                found = 1;
            }
        }
    }
    ha_log("discovery: %s after %llu ms, %d device(s) answered on port %u",
           found ? "found" : "nothing found", (unsigned long long)(ha_now_ms() - t0), answered,
           cfg->rest_port);
    free(hosts);
    if (!found) {
        size_t used = strlen(where);
        snprintf(where + used, where_len - used, " (%d device%s answered, none was a Hue bridge)",
                 answered, answered == 1 ? "" : "s");
    }
    return found ? 0 : -1;
}

/* ---------------------------------------------------------------- pairing */

static void hex_upper(const uint8_t *in, size_t n, char *out)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = digits[in[i] >> 4];
        out[i * 2 + 1] = digits[in[i] & 15];
    }
    out[n * 2] = 0;
}

static int pair(ha_config *cfg)
{
    char err[256], body[2048];
    cfg->app_key[0] = 0;
    cfg->have_psk = 0;
    uint64_t deadline = ha_now_ms() + (uint64_t)cfg->pair_timeout_s * 1000u;
    uint64_t next_notice = 0;
    while (ha_now_ms() < deadline) {
        if (ha_stop_requested()) return -1;
        int status = hue_rest(cfg, "POST", "/api",
                              "{\"devicetype\":\"ps5-hue-ambient#ps5\",\"generateclientkey\":true}",
                              body, sizeof(body), err, sizeof(err));
        if (status < 0) {
            ha_notify("Hue Ambient: lost the Hue bridge while pairing (%.80s).", err);
            return -1;
        }
        jval *j = json_parse(body);
        const jval *item = json_at(j, 0);
        const jval *ok = json_get(item, "success");
        const char *user = json_str(json_get(ok, "username"), NULL);
        const char *key = json_str(json_get(ok, "clientkey"), NULL);
        if (user && key && strlen(user) < sizeof(cfg->app_key) &&
            parse_hex_bytes(key, cfg->psk, sizeof(cfg->psk)) == 0) {
            snprintf(cfg->app_key, sizeof(cfg->app_key), "%s", user);
            cfg->have_psk = 1;
            json_free(j);
            ha_notify("Hue Ambient: paired with the Hue bridge.");
            return 0;
        }
        const jval *e = json_get(item, "error");
        int type = (int)json_num(json_get(e, "type"), -1);
        if (type != 101) {
            ha_notify("Hue Ambient: the bridge refused pairing (%.100s).",
                      json_str(json_get(e, "description"), "unexpected answer"));
            json_free(j);
            return -1;
        }
        json_free(j);
        uint64_t now = ha_now_ms();
        if (now >= next_notice) {
            unsigned left = (unsigned)((deadline - now) / 1000u);
            ha_notify("Hue Ambient: press the round link button on top of your Hue bridge "
                      "(%s). %u s left.", cfg->bridge_ip, left);
            next_notice = now + 30000;
        }
        ha_sleep_ms(2000);
    }
    ha_notify("Hue Ambient: the link button wasn't pressed in time. Load Hue Ambient again to retry.");
    return -1;
}

/* ---------------------------------------------------------------- areas */

static const char *area_name(const jval *a)
{
    const char *n = json_str(json_get(json_get(a, "metadata"), "name"), NULL);
    return n ? n : json_str(json_get(a, "name"), json_str(json_get(a, "id"), "?"));
}

static int load_channels_from(ha_config *cfg, const jval *area)
{
    const jval *ch = json_get(area, "channels");
    int n = json_len(ch);
    if (n <= 0) return -1;
    if (n > HA_MAX_CHANNELS) n = HA_MAX_CHANNELS;
    int ids[HA_MAX_CHANNELS];
    float xyz[HA_MAX_CHANNELS][3];
    for (int i = 0; i < n; i++) {
        const jval *c = json_at(ch, i);
        const jval *pos = json_get(c, "position");
        ids[i] = (int)json_num(json_get(c, "channel_id"), i);
        xyz[i][0] = (float)json_num(json_get(pos, "x"), 0);
        xyz[i][1] = (float)json_num(json_get(pos, "y"), 0);
        xyz[i][2] = (float)json_num(json_get(pos, "z"), 0);
    }
    config_set_channels(cfg, ids, (const float (*)[3])xyz, n);
    return 0;
}

/* GET with the body on the heap (area lists can be large). */
static int get_json(const ha_config *cfg, const char *path, jval **out, char *err, size_t errlen)
{
    size_t cap = 131072;
    char *body = malloc(cap);
    if (!body) return HUE_ERR_NET;
    int status = hue_rest(cfg, "GET", path, NULL, body, cap, err, errlen);
    *out = status == 200 ? json_parse(body) : NULL;
    free(body);
    if (status == 200 && !*out) {
        snprintf(err, errlen, "unreadable answer from the bridge on %s", path);
        return HUE_ERR_HTTP;
    }
    return status;
}

static int choose_area(ha_config *cfg, char *err, size_t errlen)
{
    jval *j = NULL;
    int status = get_json(cfg, "/clip/v2/resource/entertainment_configuration", &j, err, errlen);
    if (status != 200) return status;
    const jval *data = json_get(j, "data");
    int n = json_len(data);
    const jval *pick = NULL;
    if (cfg->area_choice[0]) {
        for (int i = 0; i < n && !pick; i++) {
            const jval *a = json_at(data, i);
            if (!strcasecmp(area_name(a), cfg->area_choice) ||
                !strcmp(json_str(json_get(a, "id"), ""), cfg->area_choice))
                pick = a;
        }
        if (!pick) ha_log("no area called \"%s\"; picking one", cfg->area_choice);
    }
    for (int i = 0; i < n && !pick; i++) {
        const jval *a = json_at(data, i);
        if (!strcmp(json_str(json_get(a, "configuration_type"), ""), "screen")) pick = a;
    }
    if (!pick) pick = json_at(data, 0);
    if (!pick) {
        json_free(j);
        ha_notify("Hue Ambient: your bridge has no entertainment area. In the Hue app: "
                  "Settings > Entertainment areas > add a TV area, then load Hue Ambient again.");
        return -100;
    }
    const char *id = json_str(json_get(pick, "id"), "");
    if (strlen(id) != 36 || load_channels_from(cfg, pick) != 0) {
        json_free(j);
        ha_notify("Hue Ambient: entertainment area \"%s\" has no lights.", area_name(pick));
        return -100;
    }
    snprintf(cfg->area_id, sizeof(cfg->area_id), "%s", id);
    if (n > 1)
        ha_notify("Hue Ambient: using entertainment area \"%.40s\" (%d lights). To use another, "
                  "add  area = <name>  to config.ini.", area_name(pick), cfg->channel_count);
    else
        ha_notify("Hue Ambient: using entertainment area \"%.40s\" (%d lights).", area_name(pick),
                  cfg->channel_count);
    json_free(j);
    return 200;
}

/* Reads the current channel positions of cfg->area_id. HTTP status or HUE_ERR_*. */
static int refresh_channels(ha_config *cfg, char *err, size_t errlen)
{
    char path[128];
    snprintf(path, sizeof(path), "/clip/v2/resource/entertainment_configuration/%s", cfg->area_id);
    jval *j = NULL;
    int status = get_json(cfg, path, &j, err, errlen);
    if (status != 200) return status;
    int rc = load_channels_from(cfg, json_at(json_get(j, "data"), 0));
    json_free(j);
    if (rc != 0) {
        snprintf(err, errlen, "the entertainment area has no channels");
        return HUE_ERR_HTTP;
    }
    return 200;
}

/* ---------------------------------------------------------------- orchestration */

static int save(const char *path, const ha_config *cfg)
{
    char hex[33] = "", err[256];
    if (cfg->have_psk) hex_upper(cfg->psk, sizeof(cfg->psk), hex);
    if (config_save_bridge(path, cfg, hex, err, sizeof(err)) != 0) {
        ha_notify("Hue Ambient: couldn't save the bridge settings (%s).", err);
        return -1;
    }
    ha_log("saved bridge settings to %s", path);
    return 0;
}

int setup_rediscover(ha_config *cfg, const char *config_path)
{
    char ip[64], id[32], where[64];
    uint8_t pin[32];
    const uint8_t *want_pin = cfg->have_cert_pin ? cfg->cert_sha256 : NULL;
    if (discover(cfg, want_pin, cfg->bridge_id, ip, sizeof(ip), id, sizeof(id), pin,
                 where, sizeof(where)) != 0)
        return 0;
    if (!strcmp(ip, cfg->bridge_ip)) return 0;
    ha_notify("Hue Ambient: your Hue bridge moved to %s.", ip);
    snprintf(cfg->bridge_ip, sizeof(cfg->bridge_ip), "%s", ip);
    snprintf(cfg->bridge_id, sizeof(cfg->bridge_id), "%s", id);
    memcpy(cfg->cert_sha256, pin, 32);
    cfg->have_cert_pin = 1;
    save(config_path, cfg);
    return 1;
}

int setup_bridge(ha_config *cfg, const char *config_path)
{
    char err[256];
    int changed = 0;

    for (int attempt = 0; attempt < 6; attempt++) {
        /* 1a. An address given by hand (bridge_ip = ... in config.ini) but
         *     never checked: make sure it is a bridge and remember its
         *     certificate before trusting it with pairing. */
        if (cfg->bridge_ip[0] && !cfg->have_cert_pin) {
            char id[32], why[200];
            uint8_t pin[32];
            if (probe_bridge(cfg, cfg->bridge_ip, id, sizeof(id), pin, why, sizeof(why))) {
                snprintf(cfg->bridge_id, sizeof(cfg->bridge_id), "%s", id);
                memcpy(cfg->cert_sha256, pin, 32);
                cfg->have_cert_pin = 1;
                ha_notify("Hue Ambient: found the Hue bridge at %s.", cfg->bridge_ip);
                changed = 1;
            } else {
                ha_notify("Hue Ambient: %s doesn't answer like a Hue bridge (%.80s). Searching "
                          "the network instead.", cfg->bridge_ip, why);
                cfg->bridge_ip[0] = 0;
            }
        }

        /* 1b. Where is the bridge? */
        if (!cfg->bridge_ip[0]) {
            char ip[64], id[32], where[64];
            uint8_t pin[32];
            ha_notify("Hue Ambient: looking for your Hue bridge...");
            const uint8_t *want_pin = cfg->have_cert_pin ? cfg->cert_sha256 : NULL;
            if (discover(cfg, want_pin, cfg->bridge_id, ip, sizeof(ip), id, sizeof(id), pin,
                         where, sizeof(where)) != 0) {
                ha_notify("Hue Ambient: no Hue bridge found on %s. If you know its IP, put "
                          "bridge_ip = <ip> in %s/config.ini.", where, HA_DATA_DIR);
                return -1;
            }
            snprintf(cfg->bridge_ip, sizeof(cfg->bridge_ip), "%s", ip);
            snprintf(cfg->bridge_id, sizeof(cfg->bridge_id), "%s", id);
            memcpy(cfg->cert_sha256, pin, 32);
            cfg->have_cert_pin = 1;
            ha_notify("Hue Ambient: found the Hue bridge at %s.", ip);
            changed = 1;
        }

        /* 2. Are we paired? */
        if (!cfg->app_key[0] || !cfg->have_psk) {
            if (pair(cfg) != 0) {
                if (changed) save(config_path, cfg);
                return -1;
            }
            changed = 1;
            save(config_path, cfg);  /* keep the keys even if a later step fails */
        }

        /* 3. Which area? */
        if (!cfg->area_id[0]) {
            int rc = choose_area(cfg, err, sizeof(err));
            if (rc == -100) {
                if (changed) save(config_path, cfg);
                return -1;
            }
            if (rc == 200) {
                changed = 1;
                break;
            }
            /* Fall through to the error handling below with rc. */
            if (rc == 401 || rc == 403) goto unauthorized;
            if (rc == HUE_ERR_NET || rc == HUE_ERR_PIN) goto unreachable;
            ha_notify("Hue Ambient: the bridge gave an error (%.100s).", err);
            return -1;
        }

        /* 4. Fresh channel positions (they change when the area is edited in the Hue app). */
        {
            int rc = refresh_channels(cfg, err, sizeof(err));
            if (rc == 200) break;
            if (rc == 401 || rc == 403) goto unauthorized;
            if (rc == 404) {
                ha_log("entertainment area %s no longer exists", cfg->area_id);
                cfg->area_id[0] = 0;
                continue;
            }
            if (rc == HUE_ERR_NET || rc == HUE_ERR_PIN) goto unreachable;
            ha_notify("Hue Ambient: the bridge gave an error (%.100s).", err);
            return -1;
        }

    unauthorized:
        ha_notify("Hue Ambient: the bridge no longer accepts its key (removed in the Hue app?). "
                  "Pairing again.");
        cfg->app_key[0] = 0;
        cfg->have_psk = 0;
        continue;

    unreachable:
        ha_log("bridge at %s: %s", cfg->bridge_ip, err);
        if (setup_rediscover(cfg, config_path)) continue;
        ha_notify("Hue Ambient: can't reach your Hue bridge (%.100s).", err);
        if (changed) save(config_path, cfg);
        return -1;
    }

    if (!config_has_bridge(cfg) || cfg->channel_count == 0) {
        ha_notify("Hue Ambient: setup didn't finish. See %s/log.txt.", HA_DATA_DIR);
        return -1;
    }
    if (changed) save(config_path, cfg);
    return 0;
}
