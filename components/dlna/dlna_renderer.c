/* UPnP / DLNA MediaRenderer: lets a control point (Music Assistant, Home Assistant,
 * BubbleUPnP...) play an HTTP stream on this radio.
 *
 * - SSDP on 239.255.255.250:1900: answers M-SEARCH, sends ssdp:alive.
 * - Description, SCPDs and SOAP control live on the main web server (port 80) under
 *   /dlna/. No GENA eventing: SUBSCRIBE gets 404, so control points poll
 *   GetTransportInfo / GetPositionInfo instead (Music Assistant does that).
 * - No SetNextAVTransportURI: Music Assistant then sends one continuous "flow" stream
 *   for its whole queue (track titles come as ICY metadata), which suits the single
 *   stream pipeline of the player.
 * - The stream is played as SRC_DLNA through player_play_renderer(). It stays ours while
 *   player_gen() is unchanged; any other play / stop on the radio makes it STOPPED. */

#include "dlna.h"

#include "app_cores.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nr_svc.h"
#include "player.h"
#include "wifi_sta.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char *TAG = "dmr";

#define DMR_NAME     "NecRadio"
#define DMR_URI_MAX  768
#define DMR_META_MAX 4096
#define DMR_BODY_MAX 16384
#define DMR_RESP_MAX 16384
#define SSDP_AGE     1800

static SemaphoreHandle_t s_mux;
static char s_udn[48];  /* "uuid:..." from the Wi-Fi MAC */
static char *s_uri;     /* AVTransportURI (unescaped), PSRAM */
static char *s_meta;    /* AVTransportURIMetaData (unescaped DIDL-Lite), PSRAM */
EXT_RAM_BSS_ATTR static char s_title[128];
EXT_RAM_BSS_ATTR static char s_artist[96];
static uint32_t s_own_gen; /* player_gen() of our stream, 0 = none */
static int s_mute;
static int s_mute_vol = -1;
static httpd_handle_t s_httpd;

/* ---------------------------------------------------------------- helpers */

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static void xml_unescape_inplace(char *s)
{
    char *w = s;
    for (char *r = s; *r;) {
        if (*r == '&') {
            if (!strncmp(r, "&lt;", 4)) { *w++ = '<'; r += 4; continue; }
            if (!strncmp(r, "&gt;", 4)) { *w++ = '>'; r += 4; continue; }
            if (!strncmp(r, "&amp;", 5)) { *w++ = '&'; r += 5; continue; }
            if (!strncmp(r, "&quot;", 6)) { *w++ = '"'; r += 6; continue; }
            if (!strncmp(r, "&apos;", 6)) { *w++ = '\''; r += 6; continue; }
            if (r[1] == '#') {
                char *end = NULL;
                long cp = r[2] == 'x' || r[2] == 'X' ? strtol(r + 3, &end, 16) : strtol(r + 2, &end, 10);
                if (end && *end == ';' && cp > 0) {
                    if (cp < 0x80) {
                        *w++ = (char)cp;
                    } else if (cp < 0x800) {
                        *w++ = (char)(0xC0 | (cp >> 6));
                        *w++ = (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        *w++ = (char)(0xE0 | (cp >> 12));
                        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                        *w++ = (char)(0x80 | (cp & 0x3F));
                    } else {
                        *w++ = (char)(0xF0 | (cp >> 18));
                        *w++ = (char)(0x80 | ((cp >> 12) & 0x3F));
                        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                        *w++ = (char)(0x80 | (cp & 0x3F));
                    }
                    r = end + 1;
                    continue;
                }
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

/* Append in XML-escaped, never past cap. Returns the new length. */
static size_t put_esc(char *buf, size_t len, size_t cap, const char *in)
{
    for (; in && *in && len + 7 < cap; in++) {
        const char *e = NULL;
        switch (*in) {
        case '<': e = "&lt;"; break;
        case '>': e = "&gt;"; break;
        case '&': e = "&amp;"; break;
        case '"': e = "&quot;"; break;
        default: break;
        }
        if (e) {
            size_t n = strlen(e);
            memcpy(buf + len, e, n);
            len += n;
        } else {
            buf[len++] = *in;
        }
    }
    buf[len] = 0;
    return len;
}

static size_t put(char *buf, size_t len, size_t cap, const char *fmt, ...)
{
    if (len >= cap) {
        return len;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + len, cap - len, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return len;
    }
    len += (size_t)n;
    return len < cap ? len : cap - 1;
}

/* Content of <name>...</name> (any namespace prefix on the tag), unescaped once.
 * Returns false if the element is missing. */
static bool xml_get(const char *xml, const char *name, char *out, size_t n)
{
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = strchr(xml, '<'); p; p = strchr(p + 1, '<')) {
        const char *t = p + 1;
        if (*t == '/' || *t == '?' || *t == '!') {
            continue;
        }
        const char *colon = NULL;
        const char *e = t;
        while (*e && *e != '>' && *e != ' ' && *e != '/' && *e != '\t' && *e != '\r' && *e != '\n') {
            if (*e == ':') {
                colon = e;
            }
            e++;
        }
        const char *local = colon ? colon + 1 : t;
        if ((size_t)(e - local) != nl || strncmp(local, name, nl) != 0) {
            continue;
        }
        const char *gt = strchr(e, '>');
        if (!gt) {
            return false;
        }
        if (gt[-1] == '/') {
            return true; /* <name/> */
        }
        const char *body = gt + 1;
        /* closing tag with the same (prefixed) name */
        char close[64];
        snprintf(close, sizeof(close), "</%.*s>", (int)(e - t), t);
        const char *end = strstr(body, close);
        if (!end) {
            return false;
        }
        size_t len = (size_t)(end - body);
        if (len >= n) {
            len = n - 1;
        }
        memcpy(out, body, len);
        out[len] = 0;
        xml_unescape_inplace(out);
        return true;
    }
    return false;
}

static void fmt_time(char *buf, size_t n, int ms)
{
    if (ms < 0) {
        ms = 0;
    }
    int s = ms / 1000;
    snprintf(buf, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
}

/* ---------------------------------------------------------------- state */

static bool owns_locked(void)
{
    return s_own_gen != 0 && player_gen() == s_own_gen && player_source() == SRC_DLNA;
}

bool dlna_renderer_owns(void)
{
    if (!s_mux) {
        return false;
    }
    lock();
    bool r = owns_locked();
    unlock();
    return r;
}


static const char *transport_state_locked(void)
{
    if (owns_locked()) {
        if (player_is_paused()) {
            return "PAUSED_PLAYBACK";
        }
        if (player_is_playing()) {
            return "PLAYING";
        }
        return "STOPPED";
    }
    if (s_own_gen) {
        s_own_gen = 0; /* the radio played something else or stopped */
    }
    return s_uri && s_uri[0] ? "STOPPED" : "NO_MEDIA_PRESENT";
}

static const char *transport_actions_locked(void)
{
    const char *st = transport_state_locked();
    if (!strcmp(st, "PLAYING")) {
        return "Stop,Pause";
    }
    if (!strcmp(st, "PAUSED_PLAYBACK")) {
        return "Play,Stop";
    }
    if (!strcmp(st, "STOPPED")) {
        return "Play";
    }
    return "";
}

/* Title / artist from DIDL-Lite metadata (already unescaped once). */
static void parse_didl_locked(void)
{
    s_title[0] = 0;
    s_artist[0] = 0;
    if (!s_meta || !s_meta[0]) {
        return;
    }
    xml_get(s_meta, "title", s_title, sizeof(s_title));
    if (!xml_get(s_meta, "artist", s_artist, sizeof(s_artist)) || !s_artist[0]) {
        xml_get(s_meta, "creator", s_artist, sizeof(s_artist));
    }
}

static void start_locked(void)
{
    if (!s_uri || !s_uri[0]) {
        return;
    }
    ESP_LOGI(TAG, "play %s", s_uri);
    s_own_gen = player_play_renderer(s_uri, s_title, s_artist);
}

/* ---------------------------------------------------------------- XML documents */

static const char k_desc_fmt[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<root xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">"
    "<specVersion><major>1</major><minor>0</minor></specVersion>"
    "<device>"
    "<deviceType>urn:schemas-upnp-org:device:MediaRenderer:1</deviceType>"
    "<friendlyName>" DMR_NAME "</friendlyName>"
    "<manufacturer>NecRadio</manufacturer>"
    "<modelName>NecRadio ESP32-S3</modelName>"
    "<modelDescription>Internet radio</modelDescription>"
    "<modelNumber>" FW_VERSION "</modelNumber>"
    "<UDN>%s</UDN>"
    "<dlna:X_DLNADOC>DMR-1.50</dlna:X_DLNADOC>"
    "<serviceList>"
    "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:AVTransport</serviceId>"
    "<SCPDURL>/dlna/avt.xml</SCPDURL><controlURL>/dlna/avt</controlURL>"
    "<eventSubURL>/dlna/avt/evt</eventSubURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:RenderingControl</serviceId>"
    "<SCPDURL>/dlna/rc.xml</SCPDURL><controlURL>/dlna/rc</controlURL>"
    "<eventSubURL>/dlna/rc/evt</eventSubURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:ConnectionManager</serviceId>"
    "<SCPDURL>/dlna/cm.xml</SCPDURL><controlURL>/dlna/cm</controlURL>"
    "<eventSubURL>/dlna/cm/evt</eventSubURL></service>"
    "</serviceList>"
    "</device></root>";

#define SCPD_HEAD "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" \
    "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">" \
    "<specVersion><major>1</major><minor>0</minor></specVersion><actionList>"
#define ACT(name, args) "<action><name>" name "</name><argumentList>" args "</argumentList></action>"
#define ACT0(name) "<action><name>" name "</name></action>"
#define IN(n, v) "<argument><name>" n "</name><direction>in</direction><relatedStateVariable>" v "</relatedStateVariable></argument>"
#define OUT(n, v) "<argument><name>" n "</name><direction>out</direction><relatedStateVariable>" v "</relatedStateVariable></argument>"
#define SV(n, t) "<stateVariable sendEvents=\"no\"><name>" n "</name><dataType>" t "</dataType></stateVariable>"
#define SVE(n, t) "<stateVariable sendEvents=\"yes\"><name>" n "</name><dataType>" t "</dataType></stateVariable>"

static const char k_scpd_avt[] =
    SCPD_HEAD
    ACT("SetAVTransportURI", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("CurrentURI", "AVTransportURI")
        IN("CurrentURIMetaData", "AVTransportURIMetaData"))
    ACT("GetMediaInfo", IN("InstanceID", "A_ARG_TYPE_InstanceID") OUT("NrTracks", "NumberOfTracks")
        OUT("MediaDuration", "CurrentMediaDuration") OUT("CurrentURI", "AVTransportURI")
        OUT("CurrentURIMetaData", "AVTransportURIMetaData") OUT("NextURI", "NextAVTransportURI")
        OUT("NextURIMetaData", "NextAVTransportURIMetaData") OUT("PlayMedium", "PlaybackStorageMedium")
        OUT("RecordMedium", "RecordStorageMedium") OUT("WriteStatus", "RecordMediumWriteStatus"))
    ACT("GetTransportInfo", IN("InstanceID", "A_ARG_TYPE_InstanceID")
        OUT("CurrentTransportState", "TransportState") OUT("CurrentTransportStatus", "TransportStatus")
        OUT("CurrentSpeed", "TransportPlaySpeed"))
    ACT("GetPositionInfo", IN("InstanceID", "A_ARG_TYPE_InstanceID") OUT("Track", "CurrentTrack")
        OUT("TrackDuration", "CurrentTrackDuration") OUT("TrackMetaData", "CurrentTrackMetaData")
        OUT("TrackURI", "CurrentTrackURI") OUT("RelTime", "RelativeTimePosition")
        OUT("AbsTime", "AbsoluteTimePosition") OUT("RelCount", "RelativeCounterPosition")
        OUT("AbsCount", "AbsoluteCounterPosition"))
    ACT("GetDeviceCapabilities", IN("InstanceID", "A_ARG_TYPE_InstanceID")
        OUT("PlayMedia", "PossiblePlaybackStorageMedia") OUT("RecMedia", "PossibleRecordStorageMedia")
        OUT("RecQualityModes", "PossibleRecordQualityModes"))
    ACT("GetTransportSettings", IN("InstanceID", "A_ARG_TYPE_InstanceID")
        OUT("PlayMode", "CurrentPlayMode") OUT("RecQualityMode", "CurrentRecordQualityMode"))
    ACT("GetCurrentTransportActions", IN("InstanceID", "A_ARG_TYPE_InstanceID")
        OUT("Actions", "CurrentTransportActions"))
    ACT("Stop", IN("InstanceID", "A_ARG_TYPE_InstanceID"))
    ACT("Play", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("Speed", "TransportPlaySpeed"))
    ACT("Pause", IN("InstanceID", "A_ARG_TYPE_InstanceID"))
    "</actionList><serviceStateTable>"
    "<stateVariable sendEvents=\"no\"><name>TransportState</name><dataType>string</dataType><allowedValueList>"
    "<allowedValue>STOPPED</allowedValue><allowedValue>PLAYING</allowedValue>"
    "<allowedValue>PAUSED_PLAYBACK</allowedValue><allowedValue>TRANSITIONING</allowedValue>"
    "<allowedValue>NO_MEDIA_PRESENT</allowedValue></allowedValueList></stateVariable>"
    "<stateVariable sendEvents=\"no\"><name>TransportStatus</name><dataType>string</dataType><allowedValueList>"
    "<allowedValue>OK</allowedValue><allowedValue>ERROR_OCCURRED</allowedValue></allowedValueList></stateVariable>"
    SV("TransportPlaySpeed", "string")
    SV("PlaybackStorageMedium", "string")
    SV("RecordStorageMedium", "string")
    SV("PossiblePlaybackStorageMedia", "string")
    SV("PossibleRecordStorageMedia", "string")
    SV("PossibleRecordQualityModes", "string")
    SV("CurrentPlayMode", "string")
    SV("CurrentRecordQualityMode", "string")
    SV("RecordMediumWriteStatus", "string")
    SV("NumberOfTracks", "ui4")
    SV("CurrentTrack", "ui4")
    SV("CurrentTrackDuration", "string")
    SV("CurrentMediaDuration", "string")
    SV("CurrentTrackMetaData", "string")
    SV("CurrentTrackURI", "string")
    SV("AVTransportURI", "string")
    SV("AVTransportURIMetaData", "string")
    SV("NextAVTransportURI", "string")
    SV("NextAVTransportURIMetaData", "string")
    SV("RelativeTimePosition", "string")
    SV("AbsoluteTimePosition", "string")
    SV("RelativeCounterPosition", "i4")
    SV("AbsoluteCounterPosition", "i4")
    SV("CurrentTransportActions", "string")
    SVE("LastChange", "string")
    SV("A_ARG_TYPE_InstanceID", "ui4")
    "</serviceStateTable></scpd>";

static const char k_scpd_rc[] =
    SCPD_HEAD
    ACT("GetVolume", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("Channel", "A_ARG_TYPE_Channel")
        OUT("CurrentVolume", "Volume"))
    ACT("SetVolume", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("Channel", "A_ARG_TYPE_Channel")
        IN("DesiredVolume", "Volume"))
    ACT("GetMute", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("Channel", "A_ARG_TYPE_Channel")
        OUT("CurrentMute", "Mute"))
    ACT("SetMute", IN("InstanceID", "A_ARG_TYPE_InstanceID") IN("Channel", "A_ARG_TYPE_Channel")
        IN("DesiredMute", "Mute"))
    "</actionList><serviceStateTable>"
    "<stateVariable sendEvents=\"no\"><name>Volume</name><dataType>ui2</dataType>"
    "<allowedValueRange><minimum>0</minimum><maximum>100</maximum><step>1</step></allowedValueRange></stateVariable>"
    SV("Mute", "boolean")
    "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_Channel</name><dataType>string</dataType>"
    "<allowedValueList><allowedValue>Master</allowedValue></allowedValueList></stateVariable>"
    SVE("LastChange", "string")
    SV("A_ARG_TYPE_InstanceID", "ui4")
    "</serviceStateTable></scpd>";

static const char k_scpd_cm[] =
    SCPD_HEAD
    ACT("GetProtocolInfo", OUT("Source", "SourceProtocolInfo") OUT("Sink", "SinkProtocolInfo"))
    ACT("GetCurrentConnectionIDs", OUT("ConnectionIDs", "CurrentConnectionIDs"))
    "</actionList><serviceStateTable>"
    SVE("SourceProtocolInfo", "string")
    SVE("SinkProtocolInfo", "string")
    SVE("CurrentConnectionIDs", "string")
    "</serviceStateTable></scpd>";

/* what the decoders play (player.c: MP3 / AAC / FLAC / Ogg / WAV / M4A) */
static const char k_sink[] =
    "http-get:*:audio/mpeg:*,http-get:*:audio/mp3:*,http-get:*:audio/flac:*,"
    "http-get:*:audio/x-flac:*,http-get:*:audio/aac:*,http-get:*:audio/aacp:*,"
    "http-get:*:audio/mp4:*,http-get:*:audio/x-m4a:*,http-get:*:audio/ogg:*,"
    "http-get:*:audio/wav:*,http-get:*:audio/x-wav:*";

/* ---------------------------------------------------------------- HTTP */

static esp_err_t send_xml(httpd_req_t *req, const char *xml, size_t len)
{
    httpd_resp_set_type(req, "text/xml; charset=\"utf-8\"");
    httpd_resp_set_hdr(req, "Server", "ESP-IDF UPnP/1.0 NecRadio/" FW_VERSION);
    return httpd_resp_send(req, xml, (ssize_t)len);
}

static esp_err_t h_desc(httpd_req_t *req)
{
    char *buf = heap_caps_malloc(sizeof(k_desc_fmt) + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return httpd_resp_send_500(req);
    }
    int n = snprintf(buf, sizeof(k_desc_fmt) + 64, k_desc_fmt, s_udn);
    esp_err_t r = send_xml(req, buf, (size_t)n);
    free(buf);
    return r;
}

static esp_err_t h_scpd(httpd_req_t *req)
{
    const char *x = req->user_ctx;
    return send_xml(req, x, strlen(x));
}

static esp_err_t soap_fault(httpd_req_t *req, int code, const char *desc)
{
    char buf[640];
    int n = snprintf(buf, sizeof(buf),
                     "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                     "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                     "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><s:Fault>"
                     "<faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>"
                     "<UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>%d</errorCode>"
                     "<errorDescription>%s</errorDescription></UPnPError></detail></s:Fault></s:Body></s:Envelope>",
                     code, desc);
    httpd_resp_set_status(req, "500 Internal Server Error");
    return send_xml(req, buf, (size_t)n);
}

/* Action name from SOAPACTION: "urn:...:AVTransport:1#Play" */
static bool soap_action(httpd_req_t *req, char *out, size_t n)
{
    char hdr[160];
    if (httpd_req_get_hdr_value_str(req, "SOAPACTION", hdr, sizeof(hdr)) != ESP_OK) {
        return false;
    }
    const char *h = strchr(hdr, '#');
    if (!h) {
        return false;
    }
    h++;
    size_t i = 0;
    while (*h && *h != '"' && i + 1 < n) {
        out[i++] = *h++;
    }
    out[i] = 0;
    return i > 0;
}

static char *read_body(httpd_req_t *req)
{
    size_t len = req->content_len;
    if (len == 0 || len > DMR_BODY_MAX) {
        return NULL;
    }
    char *b = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) {
        return NULL;
    }
    size_t got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, b + got, len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            free(b);
            return NULL;
        }
        got += (size_t)r;
    }
    b[got] = 0;
    return b;
}

typedef enum { SVC_AVT, SVC_RC, SVC_CM } svc_t;

static const char *k_svc_type[] = {
    "urn:schemas-upnp-org:service:AVTransport:1",
    "urn:schemas-upnp-org:service:RenderingControl:1",
    "urn:schemas-upnp-org:service:ConnectionManager:1",
};

/* Body of the response, between <u:ActionResponse> and </u:ActionResponse>.
 * Returns -1 for an unknown action, -2 for a refused transition. */
static int do_action(svc_t svc, const char *act, const char *body, char *out, size_t cap)
{
    size_t len = 0;
    out[0] = 0;
    char tmp[16];
    if (svc == SVC_AVT) {
        if (!strcmp(act, "SetAVTransportURI")) {
            char *uri = heap_caps_malloc(DMR_URI_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            char *meta = heap_caps_malloc(DMR_META_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!uri || !meta) {
                free(uri);
                free(meta);
                return -2;
            }
            xml_get(body, "CurrentURI", uri, DMR_URI_MAX);
            xml_get(body, "CurrentURIMetaData", meta, DMR_META_MAX);
            lock();
            bool was_playing = owns_locked() && (player_is_playing() || player_is_paused());
            strlcpy(s_uri, uri, DMR_URI_MAX);
            strlcpy(s_meta, meta, DMR_META_MAX);
            parse_didl_locked();
            ESP_LOGI(TAG, "uri %s (%s%s%s)", s_uri, s_artist, s_artist[0] ? " - " : "", s_title);
            if (!s_uri[0]) {
                if (owns_locked()) {
                    player_stop();
                }
                s_own_gen = 0;
            } else if (was_playing) {
                start_locked(); /* a new URI while playing replaces the stream */
            }
            unlock();
            free(uri);
            free(meta);
            return 0;
        }
        if (!strcmp(act, "Play")) {
            lock();
            if (owns_locked() && player_is_paused()) {
                player_resume();
            } else if (!(owns_locked() && player_is_playing())) {
                if (!s_uri[0]) {
                    unlock();
                    return -2;
                }
                start_locked();
            }
            unlock();
            return 0;
        }
        if (!strcmp(act, "Pause")) {
            lock();
            if (owns_locked()) {
                player_pause();
            }
            unlock();
            return 0;
        }
        if (!strcmp(act, "Stop")) {
            lock();
            if (owns_locked()) {
                player_stop();
            }
            s_own_gen = 0;
            unlock();
            return 0;
        }
        if (!strcmp(act, "GetTransportInfo")) {
            lock();
            len = put(out, len, cap,
                      "<CurrentTransportState>%s</CurrentTransportState>"
                      "<CurrentTransportStatus>OK</CurrentTransportStatus><CurrentSpeed>1</CurrentSpeed>",
                      transport_state_locked());
            unlock();
            return 0;
        }
        if (!strcmp(act, "GetCurrentTransportActions")) {
            lock();
            len = put(out, len, cap, "<Actions>%s</Actions>", transport_actions_locked());
            unlock();
            return 0;
        }
        if (!strcmp(act, "GetMediaInfo")) {
            lock();
            bool has = s_uri[0] != 0;
            len = put(out, len, cap, "<NrTracks>%d</NrTracks><MediaDuration>0:00:00</MediaDuration><CurrentURI>",
                      has ? 1 : 0);
            len = put_esc(out, len, cap, s_uri);
            len = put(out, len, cap, "</CurrentURI><CurrentURIMetaData>");
            len = put_esc(out, len, cap, s_meta);
            len = put(out, len, cap,
                      "</CurrentURIMetaData><NextURI></NextURI><NextURIMetaData></NextURIMetaData>"
                      "<PlayMedium>%s</PlayMedium><RecordMedium>NOT_IMPLEMENTED</RecordMedium>"
                      "<WriteStatus>NOT_IMPLEMENTED</WriteStatus>",
                      has ? "NETWORK" : "NONE");
            unlock();
            return 0;
        }
        if (!strcmp(act, "GetPositionInfo")) {
            int pos = 0, dur = 0, pm = -1;
            char rel[16], tdur[16];
            lock();
            bool own = owns_locked();
            if (own) {
                (void)player_track_pos(&pos, &dur, &pm);
            }
            fmt_time(rel, sizeof(rel), own ? pos : 0);
            fmt_time(tdur, sizeof(tdur), own ? dur : 0);
            len = put(out, len, cap, "<Track>%d</Track><TrackDuration>%s</TrackDuration><TrackMetaData>",
                      s_uri[0] ? 1 : 0, tdur);
            len = put_esc(out, len, cap, s_meta);
            len = put(out, len, cap, "</TrackMetaData><TrackURI>");
            len = put_esc(out, len, cap, s_uri);
            len = put(out, len, cap,
                      "</TrackURI><RelTime>%s</RelTime><AbsTime>%s</AbsTime>"
                      "<RelCount>2147483647</RelCount><AbsCount>2147483647</AbsCount>",
                      rel, rel);
            unlock();
            return 0;
        }
        if (!strcmp(act, "GetDeviceCapabilities")) {
            put(out, 0, cap,
                "<PlayMedia>NETWORK</PlayMedia><RecMedia>NOT_IMPLEMENTED</RecMedia>"
                "<RecQualityModes>NOT_IMPLEMENTED</RecQualityModes>");
            return 0;
        }
        if (!strcmp(act, "GetTransportSettings")) {
            put(out, 0, cap, "<PlayMode>NORMAL</PlayMode><RecQualityMode>NOT_IMPLEMENTED</RecQualityMode>");
            return 0;
        }
        return -1;
    }
    if (svc == SVC_RC) {
        if (!strcmp(act, "GetVolume")) {
            put(out, 0, cap, "<CurrentVolume>%d</CurrentVolume>", player_volume());
            return 0;
        }
        if (!strcmp(act, "SetVolume")) {
            xml_get(body, "DesiredVolume", tmp, sizeof(tmp));
            int v = atoi(tmp);
            v = v < 0 ? 0 : v > 100 ? 100 : v;
            player_set_volume(v);
            s_mute = 0;
            return 0;
        }
        if (!strcmp(act, "GetMute")) {
            put(out, 0, cap, "<CurrentMute>%d</CurrentMute>", (s_mute && player_volume() == 0) ? 1 : 0);
            return 0;
        }
        if (!strcmp(act, "SetMute")) {
            xml_get(body, "DesiredMute", tmp, sizeof(tmp));
            bool m = tmp[0] == '1' || !strcasecmp(tmp, "true") || !strcasecmp(tmp, "yes");
            if (m && !s_mute) {
                s_mute_vol = player_volume();
                player_set_volume(0);
                s_mute = 1;
            } else if (!m && s_mute) {
                if (player_volume() == 0 && s_mute_vol > 0) {
                    player_set_volume(s_mute_vol);
                }
                s_mute = 0;
            }
            return 0;
        }
        return -1;
    }
    if (!strcmp(act, "GetProtocolInfo")) {
        len = put(out, 0, cap, "<Source></Source><Sink>%s</Sink>", k_sink);
        return 0;
    }
    if (!strcmp(act, "GetCurrentConnectionIDs")) {
        put(out, 0, cap, "<ConnectionIDs>0</ConnectionIDs>");
        return 0;
    }
    return -1;
}

static esp_err_t h_ctrl(httpd_req_t *req)
{
    svc_t svc = (svc_t)(intptr_t)req->user_ctx;
    char act[48];
    if (!nr_svc_on(SRC_DLNA)) {
        return soap_fault(req, 701, "Transition not available");
    }
    if (!soap_action(req, act, sizeof(act))) {
        return soap_fault(req, 401, "Invalid Action");
    }
    char *body = read_body(req);
    if (!body) {
        return soap_fault(req, 402, "Invalid Args");
    }
    char *out = heap_caps_malloc(DMR_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *resp = heap_caps_malloc(DMR_RESP_MAX + 512, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out || !resp) {
        free(body);
        free(out);
        free(resp);
        return httpd_resp_send_500(req);
    }
    int rc = do_action(svc, act, body, out, DMR_RESP_MAX);
    free(body);
    esp_err_t r;
    if (rc == -1) {
        ESP_LOGW(TAG, "unknown action %s", act);
        r = soap_fault(req, 401, "Invalid Action");
    } else if (rc < 0) {
        r = soap_fault(req, 701, "Transition not available");
    } else {
        int n = snprintf(resp, DMR_RESP_MAX + 512,
                         "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                         "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                         "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
                         "<u:%sResponse xmlns:u=\"%s\">%s</u:%sResponse></s:Body></s:Envelope>",
                         act, k_svc_type[svc], out, act);
        if (n >= DMR_RESP_MAX + 512) {
            n = DMR_RESP_MAX + 511;
        }
        r = send_xml(req, resp, (size_t)n);
    }
    free(out);
    free(resp);
    return r;
}

/* ---------------------------------------------------------------- SSDP */

static const char *k_nts[] = {
    "upnp:rootdevice",
    NULL, /* the UDN itself */
    "urn:schemas-upnp-org:device:MediaRenderer:1",
    "urn:schemas-upnp-org:service:AVTransport:1",
    "urn:schemas-upnp-org:service:RenderingControl:1",
    "urn:schemas-upnp-org:service:ConnectionManager:1",
};
#define NT_COUNT (sizeof(k_nts) / sizeof(k_nts[0]))

static void usn_for(const char *nt, char *out, size_t n)
{
    if (!nt || !strcmp(nt, s_udn)) {
        strlcpy(out, s_udn, n);
    } else {
        snprintf(out, n, "%s::%s", s_udn, nt);
    }
}

static int ssdp_open(void)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s < 0) {
        return -1;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(1900);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        ESP_LOGW(TAG, "bind 1900 failed");
        close(s);
        return -1;
    }
    struct ip_mreq mr = {0};
    mr.imr_multiaddr.s_addr = inet_addr("239.255.255.250");
    mr.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) != 0) {
        ESP_LOGW(TAG, "join multicast failed");
    }
    unsigned char ttl = 2;
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return s;
}

static void ssdp_notify_all(int s, const char *ip, const char *nts)
{
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = htons(1900);
    to.sin_addr.s_addr = inet_addr("239.255.255.250");
    char pkt[512];
    char usn[160];
    for (size_t i = 0; i < NT_COUNT; i++) {
        const char *nt = k_nts[i] ? k_nts[i] : s_udn;
        usn_for(nt, usn, sizeof(usn));
        int n = snprintf(pkt, sizeof(pkt),
                         "NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                         "CACHE-CONTROL: max-age=%d\r\nLOCATION: http://%s/dlna/dmr.xml\r\n"
                         "NT: %s\r\nNTS: %s\r\nSERVER: ESP-IDF UPnP/1.0 NecRadio/" FW_VERSION "\r\n"
                         "USN: %s\r\n\r\n",
                         SSDP_AGE, ip, nt, nts, usn);
        sendto(s, pkt, n, 0, (struct sockaddr *)&to, sizeof(to));
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void ssdp_reply(int s, const struct sockaddr_in *from, const char *ip, const char *st)
{
    char pkt[512];
    char usn[160];
    usn_for(st, usn, sizeof(usn));
    int n = snprintf(pkt, sizeof(pkt),
                     "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=%d\r\nEXT:\r\n"
                     "LOCATION: http://%s/dlna/dmr.xml\r\nSERVER: ESP-IDF UPnP/1.0 NecRadio/" FW_VERSION "\r\n"
                     "ST: %s\r\nUSN: %s\r\n\r\n",
                     SSDP_AGE, ip, st, usn);
    sendto(s, pkt, n, 0, (const struct sockaddr *)from, sizeof(*from));
}

static void hdr_value(const char *pkt, const char *name, char *out, size_t n)
{
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = pkt; p && *p; p = strchr(p, '\n')) {
        if (*p == '\n') {
            p++;
        }
        if (!strncasecmp(p, name, nl) && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (*v == ' ' || *v == '\t') {
                v++;
            }
            size_t i = 0;
            while (v[i] && v[i] != '\r' && v[i] != '\n' && i + 1 < n) {
                out[i] = v[i];
                i++;
            }
            out[i] = 0;
            return;
        }
    }
}

static void ssdp_handle(int s, const char *pkt, const struct sockaddr_in *from, const char *ip)
{
    if (strncmp(pkt, "M-SEARCH", 8) != 0) {
        return;
    }
    char st[128];
    hdr_value(pkt, "ST", st, sizeof(st));
    if (!st[0]) {
        return;
    }
    if (!strcmp(st, "ssdp:all")) {
        for (size_t i = 0; i < NT_COUNT; i++) {
            ssdp_reply(s, from, ip, k_nts[i] ? k_nts[i] : s_udn);
        }
        return;
    }
    if (!strcmp(st, s_udn)) {
        ssdp_reply(s, from, ip, s_udn);
        return;
    }
    for (size_t i = 0; i < NT_COUNT; i++) {
        if (k_nts[i] && !strcmp(st, k_nts[i])) {
            ssdp_reply(s, from, ip, st);
            return;
        }
    }
}

static void ssdp_task(void *arg)
{
    (void)arg;
    int s = -1;
    char ip[20] = {0};
    int64_t next_alive = 0;
    char *buf = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (;;) {
        const bool off = !nr_svc_on(SRC_DLNA); /* switched off: not seen in the network */
        if (off || !wifi_sta_ready()) {
            if (s >= 0) {
                if (off && ip[0]) {
                    ssdp_notify_all(s, ip, "ssdp:byebye");
                }
                close(s);
                s = -1;
            }
            ip[0] = 0;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        char now_ip[20];
        wifi_sta_ip(now_ip, sizeof(now_ip));
        if (!now_ip[0] || !strcmp(now_ip, "0.0.0.0")) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (s < 0 || strcmp(now_ip, ip) != 0) {
            if (s >= 0) {
                close(s);
            }
            s = ssdp_open();
            if (s < 0) {
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            strlcpy(ip, now_ip, sizeof(ip));
            next_alive = 0;
            ESP_LOGI(TAG, "renderer \"%s\" at http://%s/dlna/dmr.xml", DMR_NAME, ip);
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_alive) {
            ssdp_notify_all(s, ip, "ssdp:alive");
            /* twice at start (UDP may be lost), then every 5 minutes */
            next_alive = now + (next_alive == 0 ? 3000000LL : 300000000LL);
        }
        if (!buf) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s, buf, 1023, 0, (struct sockaddr *)&from, &fl);
        if (n > 0) {
            buf[n] = 0;
            ssdp_handle(s, buf, &from, ip);
        }
    }
}

/* ---------------------------------------------------------------- start */

esp_err_t dlna_renderer_start(void *server)
{
    if (s_httpd || !server) {
        return ESP_OK;
    }
    s_mux = xSemaphoreCreateMutex();
    s_uri = heap_caps_calloc(1, DMR_URI_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_meta = heap_caps_calloc(1, DMR_META_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mux || !s_uri || !s_meta) {
        return ESP_ERR_NO_MEM;
    }
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_udn, sizeof(s_udn), "uuid:4e656352-6164-696f-444d-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    const httpd_uri_t uris[] = {
        {.uri = "/dlna/dmr.xml", .method = HTTP_GET, .handler = h_desc},
        {.uri = "/dlna/avt.xml", .method = HTTP_GET, .handler = h_scpd, .user_ctx = (void *)k_scpd_avt},
        {.uri = "/dlna/rc.xml", .method = HTTP_GET, .handler = h_scpd, .user_ctx = (void *)k_scpd_rc},
        {.uri = "/dlna/cm.xml", .method = HTTP_GET, .handler = h_scpd, .user_ctx = (void *)k_scpd_cm},
        {.uri = "/dlna/avt", .method = HTTP_POST, .handler = h_ctrl, .user_ctx = (void *)(intptr_t)SVC_AVT},
        {.uri = "/dlna/rc", .method = HTTP_POST, .handler = h_ctrl, .user_ctx = (void *)(intptr_t)SVC_RC},
        {.uri = "/dlna/cm", .method = HTTP_POST, .handler = h_ctrl, .user_ctx = (void *)(intptr_t)SVC_CM},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t err = httpd_register_uri_handler((httpd_handle_t)server, &uris[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s: %s", uris[i].uri, esp_err_to_name(err));
            return err;
        }
    }
    s_httpd = (httpd_handle_t)server;
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(ssdp_task, "ssdp_dmr", 6144, NULL, NR_PRIO_NET, NULL,
                                                    NR_CORE_NET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
