/*
 * Minimal mDNS responder: answers A queries for "necradio.local" with the STA address,
 * so the web page opens as http://necradio.local/ (Windows 10+, macOS, iOS, Android 12+,
 * Linux with Avahi). One UDP socket, one small task; no service discovery (DNS-SD) -
 * the full espressif mdns component would add a large task and tens of KB for that.
 */
#include "mdns_lite.h"

#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "wifi_sta.h"

static const char *TAG = "mdns";

#define MDNS_PORT 5353
#define MDNS_GROUP "224.0.0.251"
#define MDNS_TTL 120

static const char k_host[] = "necradio";
static TaskHandle_t s_task;
static uint8_t s_buf[512];  /* internal RAM: the task works on one packet at a time */
static uint8_t s_out[128];

static uint32_t sta_ip(void)
{
    esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (!n || esp_netif_get_ip_info(n, &ip) != ESP_OK) {
        return 0;
    }
    return ip.ip.addr;
}

/* Reads a (maybe compressed) name at *off into "a.b.c", moves *off past it. */
static bool read_name(const uint8_t *p, int len, int *off, char *out, size_t n)
{
    int o = *off;
    int jumped = 0;
    size_t w = 0;
    for (int guard = 0; guard < 32; guard++) {
        if (o >= len) {
            return false;
        }
        uint8_t l = p[o];
        if (l == 0) {
            if (!jumped) {
                *off = o + 1;
            }
            out[w] = 0;
            return true;
        }
        if ((l & 0xC0) == 0xC0) {
            if (o + 1 >= len) {
                return false;
            }
            if (!jumped) {
                *off = o + 2;
            }
            jumped = 1;
            o = ((l & 0x3F) << 8) | p[o + 1];
            continue;
        }
        if (o + 1 + l > len || w + l + 2 > n) {
            return false;
        }
        if (w) {
            out[w++] = '.';
        }
        memcpy(out + w, p + o + 1, l);
        w += l;
        o += 1 + l;
    }
    return false;
}

static int put_answer(uint8_t *o, uint32_t ip, int cache_flush)
{
    int k = 0;
    o[k++] = (uint8_t)(sizeof(k_host) - 1);
    memcpy(o + k, k_host, sizeof(k_host) - 1);
    k += sizeof(k_host) - 1;
    o[k++] = 5;
    memcpy(o + k, "local", 5);
    k += 5;
    o[k++] = 0;
    o[k++] = 0;
    o[k++] = 1;  /* type A */
    o[k++] = cache_flush ? 0x80 : 0x00;
    o[k++] = 1;  /* class IN */
    o[k++] = 0;
    o[k++] = 0;
    o[k++] = (MDNS_TTL >> 8) & 0xFF;
    o[k++] = MDNS_TTL & 0xFF;
    o[k++] = 0;
    o[k++] = 4;
    memcpy(o + k, &ip, 4);  /* already network order */
    k += 4;
    return k;
}

static void send_announce(int s, uint32_t ip)
{
    memset(s_out, 0, 12);
    s_out[2] = 0x84;  /* response, authoritative */
    s_out[7] = 1;     /* one answer */
    int n = 12 + put_answer(s_out + 12, ip, 1);
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = htons(MDNS_PORT);
    to.sin_addr.s_addr = inet_addr(MDNS_GROUP);
    sendto(s, s_out, n, 0, (struct sockaddr *)&to, sizeof(to));
}

static int open_sock(uint32_t ip)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s < 0) {
        return -1;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(MDNS_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(s);
        return -1;
    }
    struct ip_mreq mr = {0};
    mr.imr_multiaddr.s_addr = inet_addr(MDNS_GROUP);
    mr.imr_interface.s_addr = ip;
    if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) != 0) {
        ESP_LOGW(TAG, "join %s failed", MDNS_GROUP);
    }
    unsigned char ttl = 255;  /* RFC 6762 */
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return s;
}

static void handle_query(int s, int len, const struct sockaddr_in *from, uint32_t ip)
{
    const uint8_t *p = s_buf;
    if (len < 12 || (p[2] & 0x80) || (p[2] & 0x78)) {
        return;  /* a response, or not a standard query */
    }
    int qd = (p[4] << 8) | p[5];
    int off = 12;
    char name[96];
    for (int q = 0; q < qd && q < 8; q++) {
        int qstart = off;
        if (!read_name(p, len, &off, name, sizeof(name)) || off + 4 > len) {
            return;
        }
        int type = (p[off] << 8) | p[off + 1];
        int qclass = ((p[off + 2] << 8) | p[off + 3]);
        off += 4;
        if ((type != 1 && type != 255) || strcasecmp(name, "necradio.local") != 0) {
            continue;
        }
        int legacy = ntohs(from->sin_port) != MDNS_PORT;  /* nslookup-style: plain DNS reply */
        int unicast = legacy || (qclass & 0x8000);        /* QU bit */
        int n = 0;
        memset(s_out, 0, 12);
        if (legacy) {
            s_out[0] = p[0];
            s_out[1] = p[1];
            s_out[5] = 1;  /* the question goes back too */
        }
        s_out[2] = 0x84;
        s_out[7] = 1;
        n = 12;
        if (legacy) {
            int ql = off - qstart;
            if (ql > (int)sizeof(s_out) - 12 - 40 || (p[qstart] & 0xC0)) {
                return;
            }
            memcpy(s_out + n, p + qstart, (size_t)ql);
            n += ql;
        }
        n += put_answer(s_out + n, ip, !legacy);
        struct sockaddr_in to = {0};
        to.sin_family = AF_INET;
        if (unicast) {
            to = *from;
        } else {
            to.sin_port = htons(MDNS_PORT);
            to.sin_addr.s_addr = inet_addr(MDNS_GROUP);
        }
        sendto(s, s_out, n, 0, (struct sockaddr *)&to, sizeof(to));
        return;
    }
}

static void mdns_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t ip = 0;
        while (!wifi_sta_ready() || (ip = sta_ip()) == 0) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
        int s = open_sock(ip);
        if (s < 0) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        ESP_LOGI(TAG, "http://%s.local/ -> " IPSTR, k_host, IP2STR((esp_ip4_addr_t *)&ip));
        send_announce(s, ip);
        vTaskDelay(pdMS_TO_TICKS(1000));
        send_announce(s, ip);
        while (wifi_sta_ready() && sta_ip() == ip) {
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int len = recvfrom(s, s_buf, sizeof(s_buf), 0, (struct sockaddr *)&from, &fl);
            if (len > 0) {
                handle_query(s, len, &from, ip);
            }
        }
        close(s);  /* Wi-Fi dropped or the address changed: join again */
    }
}

void mdns_lite_start(void)
{
    if (s_task) {
        return;
    }
    if (xTaskCreate(mdns_task, "mdns", 3072, NULL, 3, &s_task) != pdPASS) {
        s_task = NULL;
        ESP_LOGW(TAG, "task not started");
    }
}
