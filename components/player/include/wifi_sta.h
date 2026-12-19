#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t wifi_sta_connect(int timeout_ms);
esp_err_t wifi_start_setup_ap(void);
bool wifi_setup_mode(void);
/* setup AP state for the screen: "AP ok" or the error that stopped it */
const char *wifi_setup_status(void);
bool wifi_sta_ready(void);
/* 1 = STA just dropped (pulse, consume once) */
bool wifi_sta_drop(void);
/* FM reception: 0 normal, 1 modem power save (fewer 2.4 GHz bursts), 2 radio stopped.
 * Acts only on a change; ignored in setup mode and before the station has started,
 * so the caller simply repeats it. */
void wifi_sta_quiet(int level);
/* true while wifi_sta_quiet(2) keeps the radio off (not a lost network) */
bool wifi_sta_user_off(void);
/* LAN to the router is up, but WAN/DNS may still be dead. */
bool wifi_internet_probe(void);
bool wifi_internet_probe_ms(int timeout_ms);
void wifi_sta_ip(char *buf, size_t n);
void wifi_sta_ssid(char *buf, size_t n);
int wifi_sta_rssi(void);
void wifi_sta_poll(void);
esp_err_t wifi_sta_save(const char *ssid, const char *pass);
/* Setup mode: really join ssid/pass (AP stays up, AP+STA) and wait for an IP.
 * ESP_OK = connected; otherwise a short reason for the screen goes to why. */
esp_err_t wifi_sta_try(const char *ssid, const char *pass, int timeout_ms, char *why, size_t why_n);
void wifi_sta_erase(void);  /* all saved networks */

/* Saved networks (up to 5). Slot 0 = the main one ("ssid"/"pass"). With several saved,
 * the radio joins the strongest one in range at boot and moves to the next saved one
 * after 3 failed reconnects. Changes apply on the next connect. */
typedef struct {
    char ssid[33];
    int slot;
    bool current;  /* connected to this one now */
} wifi_saved_t;
int wifi_saved_list(wifi_saved_t *out, int max);
esp_err_t wifi_saved_add(const char *ssid, const char *pass);  /* known SSID: new password */
esp_err_t wifi_saved_del(int slot);

typedef struct {
    char ssid[33];
    int rssi;
    int secure;
} wifi_scan_item_t;
/* Blocking scan; in setup mode switches to AP+STA so the AP stays up.
 * Unique SSIDs, strongest first. Returns count or -1. */
int wifi_scan_networks(wifi_scan_item_t *out, int max);
