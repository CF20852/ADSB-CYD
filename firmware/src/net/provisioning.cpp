#include "provisioning.h"
#include "prov_validate.h"
#include "../data/storage.h"
#include "../../config.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <esp_attr.h>

#define BOOT_BTN              0
#define BOOT_HOLD_MS          3000
#define PORTAL_IDLE_MS        (5UL * 60UL * 1000UL)
#define PORTAL_MAGIC          0x5E7A9B1Du
#define MAX_NETS              20

static const IPAddress AP_IP(192, 168, 4, 1);

// Survives ESP.restart() (not power-off): "open the portal after reboot"
static RTC_NOINIT_ATTR uint32_t s_portal_magic;

// ---- Colors (match the green radar theme) ----

static constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
static const uint16_t C_BG    = TFT_BLACK;
static const uint16_t C_TITLE = rgb(0, 255, 0);
static const uint16_t C_TEXT  = rgb(0, 200, 0);
static const uint16_t C_DIM   = rgb(0, 110, 0);
static const uint16_t C_HI    = TFT_WHITE;
static const uint16_t C_WARN  = rgb(255, 170, 0);

// ---- Request flag / BOOT button ----

void provisioning_init() {
    pinMode(BOOT_BTN, INPUT_PULLUP);
}

bool provisioning_requested() {
    bool req = (s_portal_magic == PORTAL_MAGIC);
    s_portal_magic = 0;
    return req;
}

void provisioning_request_on_reboot() {
    Serial.println("Setup portal requested, restarting");
    s_portal_magic = PORTAL_MAGIC;
    delay(100);
    ESP.restart();
    while (true) delay(100);
}

void provisioning_check_button() {
    static uint32_t down_since = 0;
    if (digitalRead(BOOT_BTN) == LOW) {
        if (down_since == 0) down_since = millis() | 1;
        else if (millis() - down_since >= BOOT_HOLD_MS) provisioning_request_on_reboot();
    } else {
        down_since = 0;
    }
}

// ---- Connect to the saved network ----

bool provisioning_connect(TFT_eSPI &tft, uint32_t timeout_ms, char *reason, size_t reason_len) {
    reason[0] = '\0';
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin(g_config.wifi_ssid, g_config.wifi_pass);
    Serial.printf("Connecting to [%s]\n", g_config.wifi_ssid);

    tft.fillScreen(C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_TITLE, C_BG);
    tft.drawString("Connecting to Wi-Fi", 160, 80, 4);
    tft.setTextColor(C_HI, C_BG);
    tft.drawString(g_config.wifi_ssid, 160, 112, 2);
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("Hold BOOT for 3 s to change Wi-Fi or location", 160, 220, 1);

    uint32_t start = millis();
    uint32_t boot_down = 0;
    wl_status_t last_bad = WL_IDLE_STATUS;
    int dots = 0;
    uint32_t last_dot = 0;

    while (true) {
        wl_status_t st = WiFi.status();
        if (st == WL_CONNECTED) {
            Serial.printf("Wi-Fi connected, IP %s\n", WiFi.localIP().toString().c_str());
            return true;
        }
        if (st == WL_NO_SSID_AVAIL || st == WL_CONNECT_FAILED) last_bad = st;

        if (millis() - start > timeout_ms) {
            if (last_bad == WL_NO_SSID_AVAIL)
                snprintf(reason, reason_len, "Couldn't find network \"%s\".", g_config.wifi_ssid);
            else if (last_bad == WL_CONNECT_FAILED)
                snprintf(reason, reason_len, "Couldn't join \"%s\". Check the password.", g_config.wifi_ssid);
            else
                snprintf(reason, reason_len, "Couldn't connect to \"%s\".", g_config.wifi_ssid);
            Serial.println(reason);
            return false;
        }

        // BOOT held: go straight to setup
        if (digitalRead(BOOT_BTN) == LOW) {
            if (boot_down == 0) boot_down = millis() | 1;
            else if (millis() - boot_down >= BOOT_HOLD_MS) {
                snprintf(reason, reason_len, "Setup opened with the BOOT button.");
                return false;
            }
        } else {
            boot_down = 0;
        }

        if (millis() - last_dot > 400) {
            last_dot = millis();
            dots = (dots + 1) % 4;
            const char *d[] = {"   ", ".  ", ".. ", "..."};
            tft.setTextColor(C_TEXT, C_BG);
            tft.drawString(d[dots], 160, 140, 4);
        }
        delay(50);
    }
}

// ---- Portal ----

struct NetInfo {
    String ssid;
    int32_t rssi;
    bool locked;
};
static NetInfo s_nets[MAX_NETS];
static int s_net_count = 0;

static void scan_networks() {
    Serial.println("Scanning for networks...");
    s_net_count = 0;
    int n = WiFi.scanNetworks();
    for (int i = 0; i < n; i++) {
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) continue;  // hidden
        int32_t rssi = WiFi.RSSI(i);
        bool locked = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;

        int found = -1;
        for (int j = 0; j < s_net_count; j++)
            if (s_nets[j].ssid == ssid) { found = j; break; }
        if (found >= 0) {
            if (rssi > s_nets[found].rssi) s_nets[found].rssi = rssi;
            continue;
        }
        if (s_net_count < MAX_NETS) {
            s_nets[s_net_count++] = {ssid, rssi, locked};
        } else {
            // List full: replace the weakest if this one is stronger
            int weakest = 0;
            for (int j = 1; j < MAX_NETS; j++)
                if (s_nets[j].rssi < s_nets[weakest].rssi) weakest = j;
            if (rssi > s_nets[weakest].rssi) s_nets[weakest] = {ssid, rssi, locked};
        }
    }
    WiFi.scanDelete();

    // Strongest first
    for (int i = 1; i < s_net_count; i++) {
        NetInfo tmp = s_nets[i];
        int j = i - 1;
        while (j >= 0 && s_nets[j].rssi < tmp.rssi) { s_nets[j + 1] = s_nets[j]; j--; }
        s_nets[j + 1] = tmp;
    }
    Serial.printf("Found %d networks\n", s_net_count);
}

static String html_escape(const String &s) {
    String out;
    out.reserve(s.length() + 8);
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}

// Values shown in the form
struct FormValues {
    String ssid;
    String pass;
    String lat;
    String lon;
    String radius;
};

static const char PAGE_HEAD[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ADS-B Radar setup</title>
<style>
body{font-family:system-ui,-apple-system,sans-serif;background:#071107;color:#cfe8cf;margin:0;padding:16px}
main{max-width:420px;margin:auto}
h1{color:#3f3;font-size:1.4em;margin:.2em 0 .8em}
label{display:block;margin:14px 0 4px;font-weight:600}
input,select,button{width:100%;box-sizing:border-box;font-size:1.05em;padding:10px;border-radius:8px;border:1px solid #2a5;background:#0d1f0d;color:#e8ffe8}
button{background:#1a7a1a;border:0;margin-top:20px;font-weight:700;color:#fff}
.row{display:flex;gap:10px}.row>div{flex:1}
.hint{color:#8a8;font-size:.9em;margin:6px 0}
.err{background:#5a1a00;color:#ffd7b0;padding:10px;border-radius:8px}
.note{background:#12301a;padding:10px;border-radius:8px}
.chk{display:flex;align-items:center;gap:8px;font-weight:400;margin-top:6px}
.chk input{width:auto}
a{color:#6f6}
</style></head><body><main>
)HTML";

static const char PAGE_SCRIPT[] = R"HTML(
<script>
var s=document.getElementById('ssid_sel'),o=document.getElementById('ssid_other');
function t(){o.style.display=s.value=='__other'?'block':'none';}
s.onchange=t;t();
</script>
)HTML";

static String build_form(const FormValues &v, const char *error, const char *status) {
    String h;
    h.reserve(6000);
    h += PAGE_HEAD;
    h += "<h1>ADS-B Radar setup</h1>";
    if (status && status[0]) { h += "<p class=note>"; h += html_escape(status); h += "</p>"; }
    if (error && error[0]) { h += "<p class=err>"; h += html_escape(error); h += "</p>"; }

    h += "<form method=post action=/save>";

    // Network list
    h += "<label for=ssid_sel>Wi-Fi network</label><select id=ssid_sel name=ssid_sel>";
    bool in_list = false;
    if (v.ssid.length() == 0) h += "<option value=''>Choose a network...</option>";
    for (int i = 0; i < s_net_count; i++) {
        String e = html_escape(s_nets[i].ssid);
        bool sel = (s_nets[i].ssid == v.ssid);
        if (sel) in_list = true;
        const char *sig = s_nets[i].rssi > -60 ? "strong" : s_nets[i].rssi > -75 ? "good" : "weak";
        h += "<option value=\""; h += e; h += "\""; if (sel) h += " selected"; h += ">";
        h += e; h += " ("; h += sig; if (!s_nets[i].locked) h += ", open"; h += ")</option>";
    }
    bool other = v.ssid.length() > 0 && !in_list;
    h += "<option value=__other"; if (other) h += " selected"; h += ">Other (type the name)...</option></select>";
    h += "<input id=ssid_other name=ssid_other placeholder='Network name' maxlength=32 value=\"";
    if (other) h += html_escape(v.ssid);
    h += "\">";
    h += "<p class=hint>2.4 GHz networks only. <a href=/scan>Scan again</a></p>";

    // Password
    h += "<label for=pass>Password</label><input id=pass name=pass type=password maxlength=64";
    if (g_config.wifi_pass[0] && v.pass.length() == 0)
        h += " placeholder='Leave blank to keep the saved password'";
    h += " value=\""; h += html_escape(v.pass); h += "\">";
    h += "<label class=chk><input type=checkbox onclick=\"pass.type=this.checked?'text':'password'\">Show password</label>";

    // Location (plain text inputs: numeric keypads on some phones lack a minus key)
    h += "<div class=row><div><label for=lat>Latitude</label><input id=lat name=lat autocomplete=off placeholder='33.4484' value=\"";
    h += html_escape(v.lat);
    h += "\"></div><div><label for=lon>Longitude</label><input id=lon name=lon autocomplete=off placeholder='-112.0740' value=\"";
    h += html_escape(v.lon);
    h += "\"></div></div>";
    h += "<p class=hint>Decimal degrees: north and east are positive, south and west negative. "
         "In Google Maps, long-press your home and copy the numbers. "
         "You can paste both into the Latitude box.</p>";

    // Radius
    h += "<label for=radius>Search radius (nautical miles)</label><input id=radius name=radius type=number min=1 max=250 value=\"";
    h += html_escape(v.radius);
    h += "\">";

    h += "<button type=submit>Save and connect</button></form>";
    h += PAGE_SCRIPT;
    h += "</main></body></html>";
    return h;
}

static void draw_portal_screen(TFT_eSPI &tft, const char *ap_name, const char *status, bool allow_timeout) {
    tft.fillScreen(C_BG);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(C_TITLE, C_BG);
    tft.drawString("Wi-Fi setup", 10, 6, 4);

    int y = 36;
    if (status && status[0]) {
        tft.setTextColor(C_WARN, C_BG);
        tft.drawString(status, 10, y, 2);
    }
    y = 60;
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString("1. On your phone or computer, join:", 10, y, 2);
    tft.setTextColor(C_HI, C_BG);
    tft.drawString(ap_name, 26, y + 18, 4);
    y += 50;
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString("2. A page should pop up. If not, open:", 10, y, 2);
    tft.setTextColor(C_HI, C_BG);
    tft.drawString("http://192.168.4.1", 26, y + 18, 2);
    y += 42;
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString("3. Choose your network and enter your", 10, y, 2);
    tft.drawString("    latitude and longitude.", 10, y + 18, 2);

    tft.setTextColor(C_DIM, C_BG);
    if (allow_timeout)
        tft.drawString("Retries the saved network after 5 min idle.", 10, 226, 1);
}

static void draw_clients(TFT_eSPI &tft, int n) {
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(n > 0 ? C_TITLE : C_DIM, C_BG);
    tft.fillRect(200, 10, 116, 16, C_BG);
    char buf[24];
    if (n > 0) snprintf(buf, sizeof(buf), "%d connected", n);
    else strlcpy(buf, "waiting...", sizeof(buf));
    tft.drawString(buf, 314, 12, 2);
    tft.setTextDatum(TL_DATUM);
}

void provisioning_portal(TFT_eSPI &tft, const char *status_msg, bool allow_timeout) {
    // AP name from the last two MAC bytes so neighbouring boards don't clash
    uint8_t mac[6] = {};
    WiFi.persistent(false);
    WiFi.disconnect();
    WiFi.mode(WIFI_AP_STA);
    WiFi.macAddress(mac);
    char ap_name[24];
    snprintf(ap_name, sizeof(ap_name), "ADSB-CYD-%02X%02X", mac[4], mac[5]);

    String status = status_msg ? status_msg : "";

    tft.fillScreen(C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_TITLE, C_BG);
    tft.drawString("Scanning for Wi-Fi...", 160, 120, 4);
    scan_networks();

    WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
    WiFi.softAP(ap_name);
    delay(200);
    Serial.printf("Setup portal: join \"%s\", open http://%s\n",
                  ap_name, WiFi.softAPIP().toString().c_str());

    DNSServer dns;
    dns.start(53, "*", AP_IP);  // every hostname -> us (captive portal)

    WebServer server(80);
    uint32_t last_activity = millis();
    uint32_t restart_at = 0;

    // Initial form values from the saved config
    FormValues saved;
    saved.ssid = g_config.wifi_ssid;
    if (g_config.provisioned) {
        saved.lat = String(g_config.home_lat, 4);
        saved.lon = String(g_config.home_lon, 4);
    }
    saved.radius = String(g_config.radius_nm > 0 ? g_config.radius_nm : ADSB_RADIUS_NM);

    server.on("/", HTTP_GET, [&]() {
        last_activity = millis();
        server.send(200, "text/html", build_form(saved, nullptr, status.c_str()));
    });

    server.on("/scan", HTTP_GET, [&]() {
        last_activity = millis();
        scan_networks();
        server.sendHeader("Location", "/", true);
        server.send(302, "text/plain", "");
    });

    server.on("/save", HTTP_POST, [&]() {
        last_activity = millis();
        FormValues v;
        v.ssid = server.arg("ssid_sel");
        if (v.ssid == "__other") v.ssid = server.arg("ssid_other");
        v.ssid.trim();
        v.pass = server.arg("pass");
        v.lat = server.arg("lat");
        v.lon = server.arg("lon");
        v.radius = server.arg("radius");

        // Blank password + same network = keep the saved password
        String pass = v.pass;
        if (pass.length() == 0 && v.ssid == g_config.wifi_ssid) pass = g_config.wifi_pass;

        double lat = 0, lon = 0;
        int radius = ADSB_RADIUS_NM;
        const char *err = prov_check_wifi(v.ssid.c_str(), pass.c_str());
        if (!err) err = prov_parse_location(v.lat.c_str(), v.lon.c_str(), lat, lon);
        if (!err) err = prov_parse_radius(v.radius.c_str(), ADSB_RADIUS_NM, radius);
        if (err) {
            server.send(200, "text/html", build_form(v, err, nullptr));
            return;
        }

        strlcpy(g_config.wifi_ssid, v.ssid.c_str(), sizeof(g_config.wifi_ssid));
        strlcpy(g_config.wifi_pass, pass.c_str(), sizeof(g_config.wifi_pass));
        g_config.home_lat = (float)lat;
        g_config.home_lon = (float)lon;
        g_config.radius_nm = radius;
        g_config.provisioned = true;
        storage_save_config(g_config);
        Serial.printf("Setup saved: ssid=[%s] lat=%.4f lon=%.4f radius=%d\n",
                      g_config.wifi_ssid, lat, lon, radius);

        String h;
        h += PAGE_HEAD;
        h += "<h1>Saved</h1><p class=note>The display is restarting and will connect to <b>";
        h += html_escape(v.ssid);
        h += "</b>.</p><p>You can reconnect your phone to your normal Wi-Fi. "
             "If the display can't connect, the <b>";
        h += ap_name;
        h += "</b> setup network will come back in about 30 seconds.</p></main></body></html>";
        server.send(200, "text/html", h);

        tft.fillScreen(C_BG);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(C_TITLE, C_BG);
        tft.drawString("Saved", 160, 100, 4);
        tft.setTextColor(C_TEXT, C_BG);
        tft.drawString("Restarting...", 160, 135, 2);
        restart_at = millis() + 2000;  // let the response reach the phone
    });

    // Captive-portal probes (Android /generate_204, Apple hotspot-detect,
    // Windows connecttest, ...) and anything else: redirect to the form.
    server.onNotFound([&]() {
        last_activity = millis();
        server.sendHeader("Location", "http://192.168.4.1/", true);
        server.send(302, "text/plain", "");
    });

    server.begin();
    draw_portal_screen(tft, ap_name, status.c_str(), allow_timeout);

    int last_clients = -1;
    uint32_t last_client_check = 0;
    while (true) {
        dns.processNextRequest();
        server.handleClient();

        if (restart_at && (int32_t)(millis() - restart_at) >= 0) {
            server.stop();
            dns.stop();
            ESP.restart();
        }

        if (millis() - last_client_check > 1000) {
            last_client_check = millis();
            int n = WiFi.softAPgetStationNum();
            if (n != last_clients) {
                last_clients = n;
                draw_clients(tft, n);
            }
            if (n > 0) last_activity = millis();  // someone is on the setup network
        }

        if (allow_timeout && !restart_at && millis() - last_activity > PORTAL_IDLE_MS) {
            Serial.println("Setup portal idle, restarting to retry saved Wi-Fi");
            ESP.restart();
        }
        delay(2);
    }
}
