#include "mqttlink.h"

#include "app_features.h"
#include "esp_log.h"
#include "mqtt_client.h"
#include "player.h"
#include "settings.h"
#include "stations.h"
#include "nr_lang.h"
#include "nr_svc.h"
#include "yamusic.h"
#include "audius.h"
#include "jamendo.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "mqtt";

static esp_mqtt_client_handle_t s_cli;
static volatile bool s_connected;
static volatile bool s_discovery;
static int s_rc = -1;
static char s_err[64];  /* mqtt_link_start() */
static char s_pending_req[64]; /* a request made before the broker connection was up */

static void publish(const char *topic, const char *payload, int retain)
{
    if (!s_cli || !s_connected) {
        return;
    }
    esp_mqtt_client_publish(s_cli, topic, payload ? payload : "", 0, 0, retain);
}

void mqtt_link_publish_state(void)
{
    if (!s_connected) {
        return;
    }
    publish("necradio/state", player_is_playing() ? "playing" : "idle", 1);
    char vol[8];
    snprintf(vol, sizeof(vol), "%d", player_volume());
    publish("necradio/volume_state", vol, 1);
    publish("necradio/availability", "online", 1);
    char attrs[256];
    snprintf(attrs, sizeof(attrs),
             "{\"station\":\"%s\",\"title\":\"%s\",\"artist\":\"%s\"}",
             player_source() == SRC_YANDEX ? "Yandex Music" :
             player_source() == SRC_AUDIUS ? "Audius" :
             player_source() == SRC_JAMENDO ? "Jamendo" : stations_name(player_index()),
             player_title(), player_artist());
    publish("necradio/attributes", attrs, 1);
}

bool mqtt_link_publish_discovery(void)
{
    if (!s_connected) {
        return false;
    }
    const char *dev =
        "\"device\":{\"identifiers\":[\"necradio\"],\"name\":\"NecRadio\","
        "\"manufacturer\":\"NecRadio\",\"model\":\"ESP32-S3 Web Radio\",\"sw_version\":\"" FW_VERSION "\"},"
        "\"availability_topic\":\"necradio/availability\","
        "\"payload_available\":\"online\",\"payload_not_available\":\"offline\"";
    char body[700];
    snprintf(body, sizeof(body),
             "{\"name\":\"Play\",\"unique_id\":\"necradio_play\",\"command_topic\":\"necradio/command\","
             "\"state_topic\":\"necradio/state\",\"payload_on\":\"play\",\"payload_off\":\"stop\","
             "\"state_on\":\"playing\",\"state_off\":\"idle\",%s}",
             dev);
    publish("homeassistant/switch/necradio/play/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Play\",\"unique_id\":\"necradio_btn_play\",\"command_topic\":\"necradio/command\","
             "\"payload_press\":\"play\",%s}",
             dev);
    publish("homeassistant/button/necradio/play/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Stop\",\"unique_id\":\"necradio_btn_stop\",\"command_topic\":\"necradio/command\","
             "\"payload_press\":\"stop\",%s}",
             dev);
    publish("homeassistant/button/necradio/stop/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Next\",\"unique_id\":\"necradio_btn_next\",\"command_topic\":\"necradio/command\","
             "\"payload_press\":\"next\",%s}",
             dev);
    publish("homeassistant/button/necradio/next/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Previous\",\"unique_id\":\"necradio_btn_prev\",\"command_topic\":\"necradio/command\","
             "\"payload_press\":\"prev\",%s}",
             dev);
    publish("homeassistant/button/necradio/prev/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Volume\",\"unique_id\":\"necradio_volume\",\"command_topic\":\"necradio/volume_set\","
             "\"state_topic\":\"necradio/volume_state\",\"min\":0,\"max\":100,\"step\":1,%s}",
             dev);
    publish("homeassistant/number/necradio/volume/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Station\",\"unique_id\":\"necradio_station\",\"state_topic\":\"necradio/attributes\","
             "\"value_template\":\"{{ value_json.station }}\",%s}",
             dev);
    publish("homeassistant/sensor/necradio/station/config", body, 1);
    snprintf(body, sizeof(body),
             "{\"name\":\"Doorbell\",\"unique_id\":\"necradio_doorbell\",\"command_topic\":\"necradio/command\","
             "\"payload_press\":\"doorbell\",%s}",
             dev);
    publish("homeassistant/button/necradio/doorbell/config", body, 1);
    /* device triggers of an earlier test build (Yandex via Home Assistant): removed */
    static const char *const k_old_trig[] = {"wave", "play", "stop", "next", "prev"};
    for (size_t i = 0; i < sizeof(k_old_trig) / sizeof(k_old_trig[0]); i++) {
        char topic[80];
        snprintf(topic, sizeof(topic), "homeassistant/device_automation/necradio/%s/config", k_old_trig[i]);
        publish(topic, "", 1);
    }
    mqtt_link_publish_state();
    s_discovery = true;
    return true;
}

void mqtt_link_request(const char *what)
{
    if (!what || !what[0]) {
        return;
    }
    if (!s_connected) {
        strlcpy(s_pending_req, what, sizeof(s_pending_req));
        ESP_LOGW(TAG, "request %s: not connected, sent on connect", what);
        return;
    }
    s_pending_req[0] = 0;
    publish("necradio/request", what, 0);
    ESP_LOGI(TAG, "request %s", what);
}


static void handle_cmd(const char *payload)
{
    if (!payload) {
        return;
    }
    ESP_LOGI(TAG, "command %s", payload);
    if (player_source() == SRC_AUDIUS) {
        if (strcmp(payload, "play") == 0) {
            if (!au_playing()) {
                au_pp();
            }
            mqtt_link_publish_state();
            return;
        }
        if (strcmp(payload, "stop") == 0 || strcmp(payload, "next") == 0 || strcmp(payload, "prev") == 0) {
            (payload[0] == 's' ? au_stop() : payload[0] == 'n' ? au_next() : au_prev());
            mqtt_link_publish_state();
            return;
        }
    }
    if (player_source() == SRC_JAMENDO) {
        if (strcmp(payload, "play") == 0) {
            if (!ja_playing()) {
                ja_pp();
            }
            mqtt_link_publish_state();
            return;
        }
        if (strcmp(payload, "stop") == 0 || strcmp(payload, "next") == 0 || strcmp(payload, "prev") == 0) {
            (payload[0] == 's' ? ja_stop() : payload[0] == 'n' ? ja_next() : ja_prev());
            mqtt_link_publish_state();
            return;
        }
    }
    if (player_source() == SRC_YANDEX) {
        /* Yandex Music is the source: the same keys drive the wave */
        if (strcmp(payload, "play") == 0) {
            if (!ya_playing()) {
                ya_pp();
            }
        } else if (strcmp(payload, "stop") == 0) {
            ya_stop();
        } else if (strcmp(payload, "next") == 0) {
            ya_next();
        } else if (strcmp(payload, "prev") == 0) {
            ya_prev();
        } else if (strcmp(payload, "doorbell") == 0 || strcmp(payload, "dingdong") == 0 ||
                   strcmp(payload, "door") == 0) {
            player_play_doorbell();
            return;
        }
        mqtt_link_publish_state();
        return;
    }
    if (strcmp(payload, "play") == 0) {
        player_play_index(player_index());
    } else if (strcmp(payload, "stop") == 0) {
        player_stop();
    } else if (strcmp(payload, "next") == 0) {
        player_play_index(stations_step(1));
    } else if (strcmp(payload, "prev") == 0) {
        player_play_index(stations_step(-1));
    } else if (strcmp(payload, "doorbell") == 0 || strcmp(payload, "dingdong") == 0 ||
               strcmp(payload, "door") == 0) {
        player_play_doorbell();
        return;
    }
    mqtt_link_publish_state();
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    if (id == MQTT_EVENT_CONNECTED) {
        s_connected = true;
        s_rc = 0;
        s_err[0] = 0;
        esp_mqtt_client_subscribe(s_cli, "necradio/command", 0);
        esp_mqtt_client_subscribe(s_cli, "necradio/volume_set", 0);
        esp_mqtt_client_subscribe(s_cli, "homeassistant/status", 0);
        mqtt_link_publish_discovery();
        ESP_LOGI(TAG, "connected");
        if (s_pending_req[0]) {
            char req[sizeof(s_pending_req)];
            strlcpy(req, s_pending_req, sizeof(req));
            mqtt_link_request(req);
        }

    } else if (id == MQTT_EVENT_DISCONNECTED) {
        s_connected = false;
        s_discovery = false;
        strlcpy(s_err, TR("отключён", "disconnected"), sizeof(s_err));
    } else if (id == MQTT_EVENT_DATA) {
        char topic[80] = {0};
        char payload[80] = {0};
        int tlen = ev->topic_len < (int)sizeof(topic) - 1 ? ev->topic_len : (int)sizeof(topic) - 1;
        int plen = ev->data_len < (int)sizeof(payload) - 1 ? ev->data_len : (int)sizeof(payload) - 1;
        memcpy(topic, ev->topic, tlen);
        memcpy(payload, ev->data, plen);
        if (strcmp(topic, "necradio/command") == 0) {
            handle_cmd(payload);
        } else if (strcmp(topic, "necradio/volume_set") == 0) {
            player_set_volume(atoi(payload));
            mqtt_link_publish_state();
        } else if (strcmp(topic, "homeassistant/status") == 0 && strstr(payload, "online")) {
            mqtt_link_publish_discovery();
        }
    } else if (id == MQTT_EVENT_ERROR) {
        strlcpy(s_err, TR("ошибка", "error"), sizeof(s_err));
        s_rc = -1;
    }
}

void mqtt_link_apply(void)
{
    settings_t *s = settings_get();
    const bool off = !nr_svc_on(NR_SVC_MQTT);
    if (off || !s->mqtt_broker[0]) {
        if (s_cli) {
            publish("necradio/availability", "offline", 1); /* a clean stop sends no last will */
            esp_mqtt_client_stop(s_cli);
            s_connected = false;
            s_discovery = false;
        }
        strlcpy(s_err, off ? TR("отключён в настройках", "switched off in the settings")
                           : TR("не задан брокер", "empty broker"), sizeof(s_err));
        return;
    }
    char uri[128];
    snprintf(uri, sizeof(uri), "mqtt://%s:%d", s->mqtt_broker, s->mqtt_port ? s->mqtt_port : 1883);
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = uri,
        .credentials.username = s->mqtt_user[0] ? s->mqtt_user : NULL,
        .credentials.authentication.password = s->mqtt_pass[0] ? s->mqtt_pass : NULL,
        .session.last_will.topic = "necradio/availability",
        .session.last_will.msg = "offline",
        .session.last_will.retain = 1,
    };
    if (!s_cli) {
        s_cli = esp_mqtt_client_init(&cfg);
        if (!s_cli) {
            strlcpy(s_err, TR("ошибка запуска", "init failed"), sizeof(s_err));
            return;
        }
        esp_mqtt_client_register_event(s_cli, ESP_EVENT_ANY_ID, on_mqtt, NULL);
        esp_mqtt_client_start(s_cli);
    } else {
        /* set_uri + reconnect only acted in the WAIT_RECONNECT state and never applied new
         * credentials: a connected client stayed on the old broker, a stopped one stayed
         * stopped. Stop, apply the whole config, start again. */
        esp_mqtt_client_stop(s_cli);
        s_connected = false;
        if (esp_mqtt_set_config(s_cli, &cfg) != ESP_OK) {
            strlcpy(s_err, TR("ошибка настройки", "config failed"), sizeof(s_err));
            return;
        }
        esp_mqtt_client_start(s_cli);
    }
}

esp_err_t mqtt_link_start(void)
{
    strlcpy(s_err, TR("не запущен", "not started"), sizeof(s_err));
    if (settings_get()->mqtt_broker[0]) {
        mqtt_link_apply();
    } else {
        strlcpy(s_err, TR("не настроен", "not configured"), sizeof(s_err));
    }
    return ESP_OK;
}

bool mqtt_link_connected(void) { return s_connected; }
bool mqtt_link_discovery(void) { return s_discovery; }
int mqtt_link_rc(void) { return s_rc; }
const char *mqtt_link_error(void) { return s_err; }

void mqtt_link_status_json(char *buf, size_t n)
{
    settings_t *s = settings_get();
    snprintf(buf, n,
             "{\"enabled\":%s,\"connected\":%s,\"broker\":\"%s\",\"port\":%d,\"user\":\"%s\","
             "\"rc\":%d,\"error\":\"%s\",\"discovery\":%s}",
             s->mqtt_broker[0] ? "true" : "false",
             s_connected ? "true" : "false",
             s->mqtt_broker, s->mqtt_port, s->mqtt_user,
             s_rc, s_err, s_discovery ? "true" : "false");
}
