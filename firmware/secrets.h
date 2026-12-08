#pragma once

// OPTIONAL developer shortcut. Normally leave this all commented out.
//
// On first boot the display starts a setup network ("ADSB-CYD-XXXX") with
// a page at http://192.168.4.1 for choosing Wi-Fi and entering your
// location. Settings are saved on the board.
//
// If all four values below are defined, the board skips that setup on first
// boot and uses them instead. Settings later changed through the setup page
// take priority over these.

// #define WIFI_SSID "your network"
// #define WIFI_PASS "your password"
// #define HOME_LAT 33.4484     // decimal degrees, + = North
// #define HOME_LON -112.0740   // decimal degrees, + = East
