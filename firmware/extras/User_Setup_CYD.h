// TFT_eSPI setup for the ESP32 "Cheap Yellow Display" (ESP32-2432S028R)
//
// Arduino IDE cannot pass build flags to a library, so TFT_eSPI must be
// configured inside its own folder. Copy this file over:
//     <Arduino>/libraries/TFT_eSPI/User_Setup.h
// (Back up the original first. Reinstalling/updating TFT_eSPI overwrites it.)
//
// The touch controller (XPT2046) is driven by the sketch itself on the VSPI
// bus, so TOUCH_CS is intentionally NOT defined here, and the display is
// moved to HSPI with USE_HSPI_PORT so the two buses don't collide.

#define USER_SETUP_INFO "ADSB-CYD ESP32-2432S028R"

// ---- Driver ----
// Most CYD boards use an ILI9341. If the screen stays white/garbled, your
// board may be the ST7789 variant: comment out ILI9341_2_DRIVER and enable
// ST7789_DRIVER (and possibly TFT_INVERSION_ON / TFT_RGB_ORDER below).
#define ILI9341_2_DRIVER
// #define ST7789_DRIVER
// #define TFT_INVERSION_ON
// #define TFT_RGB_ORDER TFT_BGR

#define TFT_WIDTH  240
#define TFT_HEIGHT 320

// ---- Pins (display SPI on HSPI) ----
#define USE_HSPI_PORT
#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1

// Backlight (the sketch drives this with PWM for brightness control)
#define TFT_BL   21
#define TFT_BACKLIGHT_ON HIGH

// ---- Fonts (sketch uses fonts 1, 2 and 4) ----
#define LOAD_GLCD   // Font 1
#define LOAD_FONT2  // Font 2
#define LOAD_FONT4  // Font 4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT

// ---- SPI speeds ----
#define SPI_FREQUENCY       55000000
#define SPI_READ_FREQUENCY  20000000
#define SPI_TOUCH_FREQUENCY  2500000
