#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

esp_err_t mqtt_link_start(void);
void mqtt_link_apply(void);
void mqtt_link_publish_state(void);
bool mqtt_link_connected(void);
bool mqtt_link_discovery(void);
int mqtt_link_rc(void);
const char *mqtt_link_error(void);
bool mqtt_link_publish_discovery(void);
void mqtt_link_status_json(char *buf, size_t n);
/* "necradio/request" <what>: a station "mqtt:<what>" asks HA to start something (e.g.
 * Music Assistant on this radio). Kept until the broker connection is up. */
void mqtt_link_request(const char *what);
