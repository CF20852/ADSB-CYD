#include "fetcher.h"
#include "error_log.h"
#include "http_mutex.h"
#include "../../config.h"
#include "storage.h"
#include "chunked_stream.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <math.h>

static volatile NetType _active_net = NET_NONE;

static AircraftList *_aircraft_list = nullptr;
static uint32_t _last_update = 0;
static TaskHandle_t _fetch_task_handle = nullptr;
static TaskHandle_t _route_task_handle = nullptr;
static FetcherStats _fstats = {};

// Military alert dedup
#define ALERTED_MAX 64
static char _alerted_hexes[ALERTED_MAX][7];
static int _alerted_count = 0;
static int _alerted_write = 0;

static bool already_alerted(const char *hex) {
    for (int i = 0; i < _alerted_count; i++) {
        if (strcmp(_alerted_hexes[i], hex) == 0) return true;
    }
    return false;
}

static void mark_alerted(const char *hex) {
    strlcpy(_alerted_hexes[_alerted_write], hex, 7);
    _alerted_write = (_alerted_write + 1) % ALERTED_MAX;
    if (_alerted_count < ALERTED_MAX) _alerted_count++;
}

static bool check_military(const char *hex) {
    uint32_t h = strtoul(hex, nullptr, 16);
    if (h >= 0xADF7C8 && h <= 0xAFFFFF) return true;
    if (h >= 0xA00001 && h <= 0xA00FFF) return true;
    if (h >= 0x43C000 && h <= 0x43CFFF) return true;
    if (h >= 0x3B0000 && h <= 0x3BFFFF) return true;
    if (h >= 0x3F4000 && h <= 0x3F7FFF) return true;
    if (h >= 0xC0CDF9 && h <= 0xC0FFFF) return true;
    if (h >= 0x7C8000 && h <= 0x7CBFFF) return true;
    if (h >= 0x0A4000 && h <= 0x0A4FFF) return true;
    return false;
}

static bool check_emergency(uint16_t squawk) {
    return squawk == 7500 || squawk == 7600 || squawk == 7700;
}

static int find_aircraft(const char *hex) {
    for (int i = 0; i < _aircraft_list->count; i++) {
        if (strcmp(_aircraft_list->aircraft[i].icao_hex, hex) == 0)
            return i;
    }
    return -1;
}

struct ParsedEntry {
    char hex[7];
    char callsign[9];
    char registration[9];
    char type_code[5];
    char category[3];
    char desc[40];
    char owner_op[32];
    float lat, lon;
    int32_t altitude;
    int16_t speed, heading, vert_rate;
    uint16_t squawk;
    bool on_ground;
    float mach;
    int16_t ias, tas;
    int32_t nav_altitude;
    float roll;
    float nav_qnh;
};

static void apply_parsed(Aircraft &a, const ParsedEntry &p, bool is_new) {
    strlcpy(a.icao_hex, p.hex, sizeof(a.icao_hex));
    strlcpy(a.callsign, p.callsign, sizeof(a.callsign));
    strlcpy(a.registration, p.registration, sizeof(a.registration));
    strlcpy(a.type_code, p.type_code, sizeof(a.type_code));
    strlcpy(a.category, p.category, sizeof(a.category));
    strlcpy(a.desc, p.desc, sizeof(a.desc));
    strlcpy(a.owner_op, p.owner_op, sizeof(a.owner_op));
    a.lat = p.lat;
    a.lon = p.lon;
    a.altitude = p.altitude;
    a.speed = p.speed;
    a.heading = p.heading;
    a.vert_rate = p.vert_rate;
    a.squawk = p.squawk;
    a.on_ground = p.on_ground;
    a.mach = p.mach;
    a.ias = p.ias;
    a.tas = p.tas;
    a.nav_altitude = p.nav_altitude;
    a.roll = p.roll;
    a.nav_qnh = p.nav_qnh;
    a.is_military = check_military(a.icao_hex);
    a.is_emergency = check_emergency(a.squawk);
    a.is_watched = false;
    a.last_seen = millis();
    a.stale_since = 0;

    if (is_new) a.trail_count = 0;

    if (a.lat != 0.0f || a.lon != 0.0f) {
        if (a.trail_count < TRAIL_LENGTH) {
            a.trail[a.trail_count] = {a.lat, a.lon, a.altitude, a.last_seen};
            a.trail_count++;
        } else {
            memmove(&a.trail[0], &a.trail[1], (TRAIL_LENGTH - 1) * sizeof(TrailPoint));
            a.trail[TRAIL_LENGTH - 1] = {a.lat, a.lon, a.altitude, a.last_seen};
        }
    }
}

// Parsed results for one fetch, kept to the MAX_AIRCRAFT closest
static ParsedEntry parsed[MAX_AIRCRAFT];
static float parsed_dist[MAX_AIRCRAFT];

static float dist_sq_nm(float lat, float lon) {
    float nm_north = (lat - g_config.home_lat) * 60.0f;
    float nm_east = (lon - g_config.home_lon) * 60.0f * cosf(g_config.home_lat * M_PI / 180.0f);
    return nm_north * nm_north + nm_east * nm_east;
}

// Fill p from one aircraft object. Returns false if it has no position.
static bool parse_entry(JsonObjectConst obj, ParsedEntry &p) {
    float lat = obj["lat"] | 0.0f;
    float lon = obj["lon"] | 0.0f;
    if (lat == 0.0f && lon == 0.0f) return false;

    {
        strlcpy(p.hex, obj["hex"] | "", sizeof(p.hex));
        strlcpy(p.callsign, obj["flight"] | "", sizeof(p.callsign));
        for (int i = strlen(p.callsign) - 1; i >= 0 && p.callsign[i] == ' '; i--)
            p.callsign[i] = '\0';
        strlcpy(p.registration, obj["r"] | "", sizeof(p.registration));
        strlcpy(p.type_code, obj["t"] | "", sizeof(p.type_code));
        strlcpy(p.category, obj["category"] | "", sizeof(p.category));
        strlcpy(p.desc, obj["desc"] | "", sizeof(p.desc));
        strlcpy(p.owner_op, obj["ownOp"] | "", sizeof(p.owner_op));
        p.lat = lat;
        p.lon = lon;
        p.altitude = obj["alt_baro"].is<int>() ? obj["alt_baro"].as<int>() : 0;
        p.speed = (int16_t)(obj["gs"] | 0.0f);
        p.heading = (int16_t)(obj["track"] | 0.0f);
        p.vert_rate = (int16_t)(obj["baro_rate"] | 0.0f);
        p.squawk = strtoul(obj["squawk"] | "0", nullptr, 10);
        p.on_ground = obj["alt_baro"] == "ground";
        p.mach = obj["mach"] | 0.0f;
        p.ias = (int16_t)(obj["ias"] | 0.0f);
        p.tas = (int16_t)(obj["tas"] | 0.0f);
        p.nav_altitude = obj["nav_altitude_mcp"] | 0;
        p.roll = obj["roll"] | 0.0f;
        p.nav_qnh = obj["nav_qnh"] | 0.0f;
    }
    return true;
}

// Wait for the next non-whitespace character without consuming it.
static int peek_nonspace(Stream &s, uint32_t timeout_ms) {
    uint32_t deadline = millis() + timeout_ms;
    while ((int32_t)(deadline - millis()) > 0) {
        int c = s.peek();
        if (c < 0) { vTaskDelay(1); continue; }
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') { s.read(); continue; }
        return c;
    }
    return -1;
}

// Read the "ac" array straight off the network one aircraft at a time, so
// RAM use is one aircraft object rather than the whole response (which can
// be 100KB+ and won't fit in the CYD's heap once WiFi/TLS are running).
// Keeps the MAX_AIRCRAFT closest aircraft. Returns how many were kept, or -1.
static int stream_parse_aircraft(Stream &s, const JsonDocument &filter,
                                 int &total_in_feed, DeserializationError &err) {
    total_in_feed = 0;
    err = DeserializationError::Ok;
    if (!s.find("\"ac\"") || !s.find("[")) {
        err = DeserializationError::EmptyInput;
        return -1;
    }
    if (peek_nonspace(s, 5000) == ']') return 0;  // no aircraft in range

    int count = 0;
    do {
        JsonDocument item;
        err = deserializeJson(item, s, DeserializationOption::Filter(filter));
        if (err) return -1;
        total_in_feed++;

        ParsedEntry tmp;
        if (!parse_entry(item.as<JsonObjectConst>(), tmp)) continue;
        float d = dist_sq_nm(tmp.lat, tmp.lon);

        if (count < MAX_AIRCRAFT) {
            parsed[count] = tmp;
            parsed_dist[count] = d;
            count++;
        } else {
            int far = 0;
            for (int i = 1; i < MAX_AIRCRAFT; i++)
                if (parsed_dist[i] > parsed_dist[far]) far = i;
            if (d < parsed_dist[far]) {
                parsed[far] = tmp;
                parsed_dist[far] = d;
            }
        }
    } while (s.findUntil(",", "]"));
    return count;
}

// Merge freshly parsed aircraft into the shared list
static void merge_parsed(int parsed_count) {
    if (!_aircraft_list->aircraft || !_aircraft_list->lock()) return;

    uint32_t now = millis();
    bool seen[MAX_AIRCRAFT] = {};

    for (int p = 0; p < parsed_count; p++) {
        int idx = find_aircraft(parsed[p].hex);
        if (idx >= 0) {
            apply_parsed(_aircraft_list->aircraft[idx], parsed[p], false);
            seen[idx] = true;
        } else if (_aircraft_list->count < MAX_AIRCRAFT) {
            int new_idx = _aircraft_list->count;
            _aircraft_list->aircraft[new_idx].clear();
            apply_parsed(_aircraft_list->aircraft[new_idx], parsed[p], true);
            _aircraft_list->count++;
            seen[new_idx] = true;
        }
    }

    int write = 0;
    for (int i = 0; i < _aircraft_list->count; i++) {
        Aircraft &a = _aircraft_list->aircraft[i];
        if (!seen[i]) {
            if (a.stale_since == 0) a.stale_since = now;
            if (now - a.stale_since > GHOST_TIMEOUT_MS) continue;
        }
        if (write != i) _aircraft_list->aircraft[write] = _aircraft_list->aircraft[i];
        write++;
    }
    _aircraft_list->count = write;

    _aircraft_list->unlock();
    _last_update = millis();
}

static bool network_connected() {
    if (WiFi.status() == WL_CONNECTED) {
        _active_net = NET_WIFI;
        return true;
    }
    _active_net = NET_NONE;
    return false;
}

static void update_ip_addr() {
    if (_active_net == NET_WIFI)
        strlcpy(_fstats.ip_addr, WiFi.localIP().toString().c_str(), sizeof(_fstats.ip_addr));
    else
        strlcpy(_fstats.ip_addr, "N/A", sizeof(_fstats.ip_addr));
}

static void fetch_task(void *param) {
    // Wait for WiFi with retry and radio recycle
    Serial.print("Fetcher: waiting for WiFi");
    int wait_cycles = 0;
    while (!network_connected()) {
        vTaskDelay(pdMS_TO_TICKS(500));
        Serial.print(".");
        wait_cycles++;
        // After 20s (40 cycles), recycle radio and retry
        if (wait_cycles % 40 == 0) {
            Serial.printf("\nWiFi retry — recycling radio (attempt %d)\n", wait_cycles / 40 + 1);
            WiFi.disconnect(false);
            WiFi.mode(WIFI_OFF);
            vTaskDelay(pdMS_TO_TICKS(500));
            WiFi.mode(WIFI_STA);
            WiFi.begin(g_config.wifi_ssid, g_config.wifi_pass);
        }
    }
    update_ip_addr();
    Serial.printf("\nWiFi connected, IP: %s\n", _fstats.ip_addr);

    char url[128];
    url[0] = '\0';

    while (true) {
        // Built each time from the saved settings (set in the setup portal)
        int radius = g_config.radius_nm;
        if (radius < 1 || radius > 250) radius = ADSB_RADIUS_NM;
        char new_url[128];
        snprintf(new_url, sizeof(new_url), "https://api.adsb.lol/v2/point/%.4f/%.4f/%d",
                 g_config.home_lat, g_config.home_lon, radius);
        if (strcmp(new_url, url) != 0) {
            strlcpy(url, new_url, sizeof(url));
            Serial.printf("ADS-B API URL: %s\n", url);
        }

        if (network_connected()) {
            if (http_mutex_acquire(pdMS_TO_TICKS(15000))) {
                WiFiClientSecure client;
                client.setInsecure();
                client.setHandshakeTimeout(10);

                HTTPClient http;
                // HTTP/1.1 (adsb.lol rejects 1.0 with 426). The body is usually
                // chunked; ChunkedStream strips that framing so it can be
                // parsed as a stream without buffering the whole response.
                static const char *hdr_keys[] = {"Transfer-Encoding"};
                http.begin(client, url);
                http.setReuse(false);
                http.setUserAgent("ADSB-CYD/1.0");
                http.setTimeout(10000);
                http.collectHeaders(hdr_keys, 1);
                uint32_t t0 = millis();
                int httpCode = http.GET();
                int content_len = http.getSize();
                bool chunked = http.header("Transfer-Encoding").equalsIgnoreCase("chunked");
                Serial.printf("Fetch: HTTP %d, len=%d%s, %lums, heap=%lu largest=%lu\n",
                    httpCode, content_len, chunked ? " (chunked)" : "",
                    (unsigned long)(millis() - t0),
                    (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));

                if (httpCode == HTTP_CODE_OK) {
                    // Per-aircraft filter: only the fields we use are stored
                    JsonDocument filter;
                    filter["hex"] = true;
                    filter["flight"] = true;
                    filter["r"] = true;
                    filter["t"] = true;
                    filter["category"] = true;
                    filter["desc"] = true;
                    filter["ownOp"] = true;
                    filter["lat"] = true;
                    filter["lon"] = true;
                    filter["alt_baro"] = true;
                    filter["gs"] = true;
                    filter["track"] = true;
                    filter["baro_rate"] = true;
                    filter["squawk"] = true;
                    filter["mach"] = true;
                    filter["ias"] = true;
                    filter["tas"] = true;
                    filter["nav_altitude_mcp"] = true;
                    filter["roll"] = true;
                    filter["nav_qnh"] = true;

                    int total_in_feed = 0;
                    DeserializationError err;
                    ChunkedStream body(http.getStream(), chunked, 10000);
                    int kept = stream_parse_aircraft(body, filter, total_in_feed, err);

                    if (kept >= 0) {
                        _fstats.fetch_ok++;
                        _fstats.last_fetch_ms = millis() - t0;
                        if (content_len > 0) _fstats.bytes_received += content_len;
                        merge_parsed(kept);
                        Serial.printf("Fetched %d in feed, kept %d, list=%d, heap=%lu\n",
                            total_in_feed, kept, _aircraft_list->count,
                            (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
                    } else {
                        _fstats.fetch_fail++;
                        error_log_add("JSON: %s", err.c_str());
                        Serial.printf("JSON error: %s (after %d aircraft)\n", err.c_str(), total_in_feed);
                    }
                } else {
                    _fstats.fetch_fail++;
                    error_log_add("HTTP %d", httpCode);
                    Serial.printf("HTTP error %d: %s\n", httpCode, http.errorToString(httpCode).c_str());
                }
                http.end();
                http_mutex_release();
            }
        } else {
            error_log_add("Network down");
            WiFi.reconnect();
        }
        vTaskDelay(pdMS_TO_TICKS(ADSB_POLL_INTERVAL_MS));
    }
}

static void route_enrich_task(void *param) {
    while (!network_connected()) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    vTaskDelay(pdMS_TO_TICKS(5000));

    while (true) {
        char callsign[9] = {};
        char icao_hex[7] = {};
        bool found = false;

        if (_aircraft_list->lock(pdMS_TO_TICKS(100))) {
            for (int i = 0; i < _aircraft_list->count; i++) {
                Aircraft &a = _aircraft_list->aircraft[i];
                if (a.callsign[0] && !a.origin[0] && a.stale_since == 0) {
                    strlcpy(callsign, a.callsign, sizeof(callsign));
                    strlcpy(icao_hex, a.icao_hex, sizeof(icao_hex));
                    found = true;
                    break;
                }
            }
            _aircraft_list->unlock();
        }

        if (!found || !network_connected()) {
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }

        char origin[5] = {};
        char dest[5] = {};

        if (http_mutex_acquire(pdMS_TO_TICKS(12000))) {
            char url[128];
            snprintf(url, sizeof(url), "https://api.adsbdb.com/v0/callsign/%s", callsign);
            WiFiClientSecure client;
            client.setInsecure();
            client.setHandshakeTimeout(8);
            HTTPClient http;
            static const char *hdr_keys[] = {"Transfer-Encoding"};
            http.begin(client, url);
            http.setReuse(false);
            http.setUserAgent("ADSB-CYD/1.0");
            http.setTimeout(8000);
            http.collectHeaders(hdr_keys, 1);
            int code = http.GET();

            if (code == HTTP_CODE_OK) {
                bool chunked = http.header("Transfer-Encoding").equalsIgnoreCase("chunked");
                ChunkedStream body(http.getStream(), chunked, 8000);
                JsonDocument doc;
                if (!deserializeJson(doc, body)) {
                    JsonObject route = doc["response"]["flightroute"];
                    strlcpy(origin, route["origin"]["iata_code"] | "", sizeof(origin));
                    strlcpy(dest, route["destination"]["iata_code"] | "", sizeof(dest));
                    _fstats.enrich_ok++;
                } else {
                    _fstats.enrich_fail++;
                }
            } else {
                _fstats.enrich_fail++;
            }
            http.end();
            http_mutex_release();
        }

        if (_aircraft_list->lock(pdMS_TO_TICKS(100))) {
            int idx = find_aircraft(icao_hex);
            if (idx >= 0) {
                Aircraft &a = _aircraft_list->aircraft[idx];
                if (origin[0]) strlcpy(a.origin, origin, sizeof(a.origin));
                else strlcpy(a.origin, "-", sizeof(a.origin));
                if (dest[0]) strlcpy(a.dest, dest, sizeof(a.dest));
                else strlcpy(a.dest, "-", sizeof(a.dest));
                Serial.printf("Route: %s %s->%s\n", callsign, a.origin, a.dest);
            }
            _aircraft_list->unlock();
        }

        vTaskDelay(pdMS_TO_TICKS(1500));
    }
}

void fetcher_init(AircraftList *list) {
    _aircraft_list = list;
    http_mutex_init();

    WiFi.persistent(false);
    WiFi.setAutoReconnect(true);

    // setup() normally connects first (provisioning_connect). Only start
    // Wi-Fi here if that didn't happen; fetch_task handles retry/wait.
    if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("WiFi SSID: [%s]\n", g_config.wifi_ssid);
        WiFi.mode(WIFI_STA);
        WiFi.begin(g_config.wifi_ssid, g_config.wifi_pass);
    }

    xTaskCreatePinnedToCore(fetch_task, "adsb_fetch", 32768, nullptr, 1, &_fetch_task_handle, 1);
    xTaskCreatePinnedToCore(route_enrich_task, "route_enrich", 8192, nullptr, 0, &_route_task_handle, 1);
}

bool fetcher_wifi_connected() {
    return network_connected();
}

NetType fetcher_connection_type() {
    return _active_net;
}

uint32_t fetcher_last_update() {
    return _last_update;
}

const FetcherStats* fetcher_get_stats() {
    return &_fstats;
}
