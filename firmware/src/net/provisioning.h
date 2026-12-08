#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>

// Wi-Fi + location setup through a captive portal.
//
// The device starts an open access point "ADSB-CYD-XXXX" at 192.168.4.1
// and serves a page for choosing a Wi-Fi network and entering the home
// latitude/longitude and search radius. Settings are saved to NVS
// (g_config) and the board restarts.

// Call once in setup() (configures the BOOT button input)
void provisioning_init();

// True if setup was requested from the menu / BOOT button before the last
// restart. Clears the request.
bool provisioning_requested();

// Ask for the setup portal and restart. Does not return.
void provisioning_request_on_reboot();

// Connect to the saved network, showing progress on screen.
// Returns false on timeout/failure (reason filled in) or if the BOOT
// button is held during the attempt.
bool provisioning_connect(TFT_eSPI &tft, uint32_t timeout_ms,
                          char *reason, size_t reason_len);

// Run the setup portal. Does not return: restarts after the settings are
// saved, or (if allow_timeout) after 5 minutes without any page requests.
// status_msg (optional) is shown on screen and on the setup page.
void provisioning_portal(TFT_eSPI &tft, const char *status_msg, bool allow_timeout);

// Call from loop(): holding BOOT for 3 s opens the setup portal.
void provisioning_check_button();
