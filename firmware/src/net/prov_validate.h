#pragma once
// Input validation for the Wi-Fi setup portal.
// Plain C/C++ (no Arduino dependencies) so it can be unit-tested on a PC.
// Each check returns nullptr when the input is OK, otherwise a message
// suitable for showing on the setup page.

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define PROV_RADIUS_MIN 1
#define PROV_RADIUS_MAX 250

// Copy src into dst (size n), trimming leading/trailing whitespace.
// Returns false if it doesn't fit.
static inline bool prov_copy_trim(char *dst, size_t n, const char *src) {
    while (*src && isspace((unsigned char)*src)) src++;
    size_t len = strlen(src);
    while (len && isspace((unsigned char)src[len - 1])) len--;
    if (len >= n) return false;
    memcpy(dst, src, len);
    dst[len] = '\0';
    return true;
}

// Whole string must be a decimal number (surrounding spaces already trimmed)
static inline bool prov_parse_number(const char *s, double &out) {
    if (!*s) return false;
    char *end = nullptr;
    out = strtod(s, &end);
    return end != s && *end == '\0';
}

// Parse latitude/longitude. A pair pasted into the latitude box
// ("33.4484, -112.0740" or "33.4484 -112.0740") is accepted when the
// longitude box is empty.
static inline const char *prov_parse_location(const char *lat_in, const char *lon_in,
                                              double &lat, double &lon) {
    char a[48], b[48];
    if (!prov_copy_trim(a, sizeof(a), lat_in ? lat_in : "") ||
        !prov_copy_trim(b, sizeof(b), lon_in ? lon_in : ""))
        return "Latitude or longitude is too long.";

    if (!b[0] && a[0]) {
        char *sep = strchr(a, ',');
        if (!sep) {
            sep = a;
            while (*sep && !isspace((unsigned char)*sep)) sep++;
            if (!*sep) sep = nullptr;
        }
        if (sep) {
            *sep = '\0';
            char rest[48];
            prov_copy_trim(rest, sizeof(rest), sep + 1);
            strcpy(b, rest);
            char first[48];
            prov_copy_trim(first, sizeof(first), a);
            strcpy(a, first);
        }
    }

    if (!a[0] && !b[0]) return "Enter your latitude and longitude.";
    if (!prov_parse_number(a, lat)) return "Latitude must be a decimal number, e.g. 33.4484";
    if (!b[0]) return "Enter your longitude too.";
    if (!prov_parse_number(b, lon)) return "Longitude must be a decimal number, e.g. -112.0740";
    // Written this way so NaN fails too
    if (!(lat >= -90.0 && lat <= 90.0)) return "Latitude must be between -90 and 90.";
    if (!(lon >= -180.0 && lon <= 180.0)) return "Longitude must be between -180 and 180.";
    if (lat == 0.0 && lon == 0.0) return "0, 0 is in the ocean. Check both numbers.";
    return nullptr;
}

static inline const char *prov_check_wifi(const char *ssid, const char *pass) {
    size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl == 0) return "Choose a Wi-Fi network.";
    if (sl > 32) return "Network name is too long (32 characters max).";
    if (pl > 0 && pl < 8) return "Wi-Fi passwords are at least 8 characters.";
    if (pl > 64) return "Password is too long (64 characters max).";
    return nullptr;
}

// Empty input keeps the default
static inline const char *prov_parse_radius(const char *in, int def, int &out) {
    char a[16];
    if (!prov_copy_trim(a, sizeof(a), in ? in : "")) return "Radius is too long.";
    if (!a[0]) { out = def; return nullptr; }
    char *end = nullptr;
    long v = strtol(a, &end, 10);
    if (end == a || *end != '\0' || v < PROV_RADIUS_MIN || v > PROV_RADIUS_MAX)
        return "Radius must be a whole number from 1 to 250.";
    out = (int)v;
    return nullptr;
}
