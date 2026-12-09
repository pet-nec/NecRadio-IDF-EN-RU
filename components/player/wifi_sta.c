#include "wifi_sta.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nr_lang.h"
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

static const char *TAG = "wifi";

#define WIFI_GOT_IP BIT0
#define WIFI_FAIL   BIT1

static EventGroupHandle_t s_ev;
static bool s_ready;
static bool s_wifi_initialized;
static bool s_wifi_started;
static bool s_setup_mode;
static volatile int s_sta_drop;
static volatile int s_last_reason;   /* last STA disconnect reason (wifi_err_reason_t) */
static volatile bool s_trying;       /* setup screen is testing a network right now */
static char s_ssid[33];
static char s_ap_status[64];  /* ensure_wifi() */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data);

static esp_err_t ensure_wifi(void)
{
    if (s_wifi_initialized) {
        return ESP_OK;
    }
    strlcpy(s_ap_status, TR("AP: запуск", "AP starting"), sizeof(s_ap_status));
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        snprintf(s_ap_status, sizeof(s_ap_status), "WiFi init %s int=%u", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        ESP_LOGE(TAG, "%s", s_ap_status);
        return err;
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    s_wifi_initialized = true;
    return ESP_OK;
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (!s_setup_mode) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        s_last_reason = d ? d->reason : 0;
        s_ready = false;
        s_sta_drop = 1;
        if (s_setup_mode) {
            /* setup portal: the station side is off, do not hop channels; only the
             * network test from the screen waits for this */
            if (s_trying && s_ev) {
                xEventGroupSetBits(s_ev, WIFI_FAIL);
            }
            return;
        }
        ESP_LOGW(TAG, "disconnected (reason %d), retry", s_last_reason);
        esp_wifi_connect();
        if (s_ev) {
            xEventGroupSetBits(s_ev, WIFI_FAIL);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&ev->ip_info.ip));
        s_ready = true;
        if (s_ev) {
            xEventGroupSetBits(s_ev, WIFI_GOT_IP);
        }
    }
}

static esp_err_t read_arduino_wifi(char *ssid, size_t ssid_sz, char *pass, size_t pass_sz)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("wifi", NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs wifi: %s (Arduino prefs namespace)", esp_err_to_name(err));
        return err;
    }
    size_t n = ssid_sz;
    err = nvs_get_str(nvs, "ssid", ssid, &n);
    if (err != ESP_OK) {
        nvs_close(nvs);
        ESP_LOGE(TAG, "nvs ssid: %s", esp_err_to_name(err));
        return err;
    }
    n = pass_sz;
    err = nvs_get_str(nvs, "pass", pass, &n);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        pass[0] = 0;
        return ESP_OK;
    }
    return err;
}

esp_err_t wifi_sta_connect(int timeout_ms)
{
    char ssid[33] = {0};
    char pass[65] = {0};
    esp_err_t err = read_arduino_wifi(ssid, sizeof(ssid), pass, sizeof(pass));
    if (err != ESP_OK || ssid[0] == 0) {
        ESP_LOGE(TAG, "no SSID in NVS namespace wifi");
        return ESP_ERR_NOT_FOUND;
    }

    s_ev = xEventGroupCreate();
    esp_netif_create_default_wifi_sta();

    err = ensure_wifi();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi init %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t wcfg = {0};
    strlcpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid));
    strlcpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password));
    wcfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    wcfg.sta.pmf_cfg.capable = true;
    wcfg.sta.pmf_cfg.required = false;
    wcfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;  /* WPA3 / WPA2-WPA3 routers */
    wcfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;  /* strongest AP of that name, not the first */
    wcfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wcfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    s_wifi_started = true;
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    ESP_LOGI(TAG, "STA %s (pass %d chars)", ssid, (int)strlen(pass));
    EventBits_t bits = xEventGroupWaitBits(s_ev, WIFI_GOT_IP, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if (!(bits & WIFI_GOT_IP)) {
        ESP_LOGE(TAG, "no IP in %d ms (last reason %d)", timeout_ms, s_last_reason);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t wifi_start_setup_ap(void)
{
    esp_err_t err = ensure_wifi();
    if (err != ESP_OK) {
        return err;
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF")) {
        esp_netif_create_default_wifi_ap();
    }
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.ap.ssid, "NecRadio-Setup", sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = strlen((char *)cfg.ap.ssid);
    cfg.ap.channel = 1;
    cfg.ap.max_connection = 4;
    cfg.ap.authmode = WIFI_AUTH_OPEN;
    /* The station was still retrying the saved network (scan on every channel, reconnect
     * from the event handler). Stop it completely first, then bring the AP up alone;
     * errors are returned instead of ESP_ERROR_CHECK, which rebooted the radio in a loop. */
    s_setup_mode = true;
    s_ready = false;
    if (s_wifi_started) {
        (void)esp_wifi_disconnect();
        (void)esp_wifi_stop();
        s_wifi_started = false;
    }
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        snprintf(s_ap_status, sizeof(s_ap_status), "AP %s int=%u", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        ESP_LOGE(TAG, "setup %s", s_ap_status);
        return err;
    }
    s_wifi_started = true;
    snprintf(s_ap_status, sizeof(s_ap_status), TR("AP ок, канал 1, int=%u", "AP ok, ch 1, int=%u"),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    (void)esp_wifi_set_ps(WIFI_PS_NONE);
    strlcpy(s_ssid, "NecRadio-Setup", sizeof(s_ssid));
    ESP_LOGW(TAG, "setup AP ready: NecRadio-Setup http://192.168.4.1");
    return ESP_OK;
}

static bool reason_is_auth(int r)
{
    return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_MIC_FAILURE ||
           r == WIFI_REASON_802_1X_AUTH_FAILED || r == WIFI_REASON_AUTH_EXPIRE;
}

static bool reason_is_not_found(int r)
{
    return r == WIFI_REASON_NO_AP_FOUND || r == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY ||
           r == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD ||
           r == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD;
}

esp_err_t wifi_sta_try(const char *ssid, const char *pass, int timeout_ms, char *why, size_t why_n)
{
    if (why && why_n) {
        why[0] = 0;
    }
    if (!ssid || !ssid[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!pass) {
        pass = "";
    }
    esp_err_t err = ensure_wifi();
    if (err != ESP_OK) {
        if (why) {
            snprintf(why, why_n, TR("Запуск WiFi: %s", "WiFi init: %s"), esp_err_to_name(err));
        }
        return err;
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        esp_netif_create_default_wifi_sta();
    }
    if (!s_ev) {
        s_ev = xEventGroupCreate();
    }
    wifi_mode_t m = WIFI_MODE_NULL;
    (void)esp_wifi_get_mode(&m);
    if (m == WIFI_MODE_AP) {
        (void)esp_wifi_set_mode(WIFI_MODE_APSTA);
    } else if (m == WIFI_MODE_NULL) {
        (void)esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (!s_wifi_started) {
        err = esp_wifi_start();
        if (err != ESP_OK) {
            if (why) {
                snprintf(why, why_n, TR("Старт WiFi: %s", "WiFi start: %s"), esp_err_to_name(err));
            }
            return err;
        }
        s_wifi_started = true;
    }
    (void)esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(300)); /* let that disconnect event pass before the test */

    wifi_config_t wcfg = {0};
    strlcpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid));
    strlcpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password));
    wcfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    wcfg.sta.pmf_cfg.capable = true;
    wcfg.sta.pmf_cfg.required = false;
    wcfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    wcfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wcfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    err = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
    if (err != ESP_OK) {
        if (why) {
            snprintf(why, why_n, TR("Настройка: %s", "config: %s"), esp_err_to_name(err));
        }
        return err;
    }

    ESP_LOGW(TAG, "testing '%s' (pass %d chars)", ssid, (int)strlen(pass));
    s_last_reason = 0;
    s_trying = true;
    TickType_t t0 = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(timeout_ms > 3000 ? timeout_ms : 3000);
    bool ok = false;
    int tries = 0;
    for (;;) {
        xEventGroupClearBits(s_ev, WIFI_GOT_IP | WIFI_FAIL);
        tries++;
        (void)esp_wifi_connect();
        TickType_t spent = xTaskGetTickCount() - t0;
        if (spent >= limit) {
            break;
        }
        EventBits_t bits = xEventGroupWaitBits(s_ev, WIFI_GOT_IP | WIFI_FAIL, pdTRUE, pdFALSE, limit - spent);
        if (bits & WIFI_GOT_IP) {
            ok = true;
            break;
        }
        if (!(bits & WIFI_FAIL)) {
            break; /* timeout */
        }
        ESP_LOGW(TAG, "test try %d failed, reason %d", tries, s_last_reason);
        /* a wrong password fails the handshake again and again: 2 tries are enough */
        if ((reason_is_auth(s_last_reason) && tries >= 2) || tries >= 5) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    s_trying = false;
    if (ok) {
        ESP_LOGW(TAG, "test '%s' ok", ssid);
        return ESP_OK;
    }
    int r = s_last_reason;
    (void)esp_wifi_disconnect();
    if (why) {
        if (reason_is_auth(r)) {
            snprintf(why, why_n, TR("Неверный пароль (код %d)", "Wrong password (code %d)"), r);
        } else if (reason_is_not_found(r)) {
            snprintf(why, why_n, TR("Сеть не найдена (код %d)", "Network not found (code %d)"), r);
        } else if (r == 0) {
            snprintf(why, why_n, TR("Нет ответа от роутера", "No answer from the router"));
        } else {
            snprintf(why, why_n, TR("Ошибка подключения (код %d)", "Connection error (code %d)"), r);
        }
    }
    ESP_LOGW(TAG, "test '%s' failed: reason %d", ssid, r);
    return ESP_FAIL;
}

const char *wifi_setup_status(void)
{
    return s_ap_status;
}

bool wifi_setup_mode(void)
{
    return s_setup_mode;
}

bool wifi_sta_ready(void)
{
    return s_ready;
}

static bool tcp_probe_ms(const char *ip, uint16_t port, int timeout_ms)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        /* all lwIP sockets busy (stream, web, MQTT, DLNA...): that says nothing about
         * the internet - it used to count as "no internet" */
        ESP_LOGW(TAG, "probe: no free socket (errno %d)", errno);
        return true;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = inet_addr(ip);
    int r = connect(fd, (struct sockaddr *)&a, sizeof(a));
    if (r == 0) {
        close(fd);
        return true;
    }
    if (errno != EINPROGRESS && errno != EALREADY && errno != EWOULDBLOCK) {
        close(fd);
        return false;
    }
    fd_set w;
    FD_ZERO(&w);
    FD_SET(fd, &w);
    struct timeval tv = {
        .tv_sec = timeout_ms / 1000,
        .tv_usec = (long)(timeout_ms % 1000) * 1000,
    };
    r = select(fd + 1, NULL, &w, NULL, &tv);
    bool ok = false;
    if (r > 0) {
        int err = 0;
        socklen_t n = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &n) == 0 && err == 0) {
            ok = true;
        }
    }
    close(fd);
    return ok;
}

bool wifi_internet_probe_ms(int timeout_ms)
{
    if (!s_ready) {
        return false;
    }
    if (timeout_ms < 150) {
        timeout_ms = 150;
    }
    if (tcp_probe_ms("1.1.1.1", 443, timeout_ms) || tcp_probe_ms("8.8.8.8", 53, timeout_ms) ||
        tcp_probe_ms("1.0.0.1", 443, timeout_ms)) {
        return true;
    }
    return false;
}

bool wifi_internet_probe(void)
{
    return wifi_internet_probe_ms(1000);
}

bool wifi_sta_drop(void)
{
    int d = s_sta_drop;
    s_sta_drop = 0;
    return d != 0;
}

void wifi_sta_ip(char *buf, size_t n)
{
    if (!buf || n == 0) {
        return;
    }
    buf[0] = 0;
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!nif) {
        return;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(nif, &ip) == ESP_OK) {
        snprintf(buf, n, IPSTR, IP2STR(&ip.ip));
    }
}

void wifi_sta_ssid(char *buf, size_t n)
{
    if (!buf || n == 0) {
        return;
    }
    strlcpy(buf, s_ssid, n);
}

static volatile int s_rssi;

int wifi_sta_rssi(void)
{
    return s_rssi;
}

void wifi_sta_poll(void)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s_rssi = ap.rssi;
    }
}

esp_err_t wifi_sta_save(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("wifi", NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_str(nvs, "ssid", ssid);
    nvs_set_str(nvs, "pass", pass ? pass : "");
    err = nvs_commit(nvs);
    nvs_close(nvs);
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    return err;
}

int wifi_scan_networks(wifi_scan_item_t *out, int max)
{
    if (!out || max <= 0 || ensure_wifi() != ESP_OK) {
        return -1;
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        esp_netif_create_default_wifi_sta();
    }
    wifi_mode_t m = WIFI_MODE_NULL;
    (void)esp_wifi_get_mode(&m);
    if (m == WIFI_MODE_AP) {
        (void)esp_wifi_set_mode(WIFI_MODE_APSTA);
    } else if (m == WIFI_MODE_NULL) {
        (void)esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (!s_wifi_started) {
        if (esp_wifi_start() != ESP_OK) {
            return -1;
        }
        s_wifi_started = true;
    }
    wifi_scan_config_t sc = {0};
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan %s", esp_err_to_name(err));
        return -1;
    }
    uint16_t n = 0;
    (void)esp_wifi_scan_get_ap_num(&n);
    if (n == 0) {
        return 0;
    }
    wifi_ap_record_t *rec = calloc(n, sizeof(*rec));
    if (!rec) {
        (void)esp_wifi_clear_ap_list();
        return -1;
    }
    (void)esp_wifi_scan_get_ap_records(&n, rec);
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        const char *id = (const char *)rec[i].ssid;
        if (!id[0]) {
            continue;
        }
        int j = 0;
        while (j < cnt && strcmp(out[j].ssid, id) != 0) {
            j++;
        }
        if (j < cnt) {
            if (rec[i].rssi > out[j].rssi) {
                out[j].rssi = rec[i].rssi;
            }
            continue;
        }
        if (cnt >= max) {
            continue;
        }
        strlcpy(out[cnt].ssid, id, sizeof(out[cnt].ssid));
        out[cnt].rssi = rec[i].rssi;
        out[cnt].secure = rec[i].authmode != WIFI_AUTH_OPEN;
        cnt++;
    }
    free(rec);
    for (int i = 1; i < cnt; i++) {
        wifi_scan_item_t t = out[i];
        int j = i - 1;
        while (j >= 0 && out[j].rssi < t.rssi) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = t;
    }
    return cnt;
}

void wifi_sta_erase(void)
{
    nvs_handle_t nvs;
    if (nvs_open("wifi", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_erase_key(nvs, "ssid");
    nvs_erase_key(nvs, "pass");
    nvs_commit(nvs);
    nvs_close(nvs);
}
