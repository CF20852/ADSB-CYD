#pragma once

// ADS-B settings — reduced for CYD (no PSRAM, 320KB DRAM)
#define ADSB_RADIUS_NM 75
#define ADSB_POLL_INTERVAL_MS 5000
#define MAX_AIRCRAFT 50
#define TRAIL_LENGTH 15

// CYD display
#define LCD_H_RES 320
#define LCD_V_RES 240

// CYD touch calibration (landscape rotation 1)
// Use CYD-Touch-Calibrate to measure these.
// TOUCH_SWAP_XY 1 = panel reports X/Y exchanged relative to the screen.
#define TOUCH_SWAP_XY 1
#define TOUCH_X_MIN 182
#define TOUCH_X_MAX 3742
#define TOUCH_Y_MIN 264
#define TOUCH_Y_MAX 3812

// Range options (nm)
static const float RANGES[] = {150, 100, 75, 50, 20, 10, 5};
static const int NUM_RANGES = 7;
static int range_idx = 5;
