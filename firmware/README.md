# ADSB-CYD: Arduino IDE build notes

ADS-B radar for the ESP32-2432S028R "Cheap Yellow Display".

## Folder layout

The Arduino IDE compiles only the sketch folder's root and its `src/` folder,
so the code is arranged like this:

```
ADSB-CYD/
├── ADSB-CYD.ino          main sketch (folder name must match)
├── config.h              radius, poll rate, touch calibration
├── secrets.h             optional Wi-Fi/location defaults
├── src/
│   ├── data/             fetcher, storage, enrichment, error log, mutex
│   ├── net/              Wi-Fi setup portal
│   └── ui/               filters
└── extras/
    └── User_Setup_CYD.h  TFT_eSPI configuration for the CYD
```

## 1. Install the board package

Tools → Board → Boards Manager → **esp32 by Espressif Systems**.
The code supports both the 2.0.x and 3.x cores.

## 2. Install libraries (Library Manager)

| Library | Author | Version |
|---|---|---|
| TFT_eSPI | Bodmer | 2.5.x |
| ArduinoJson | Benoit Blanchon | **7.x** (the code uses the v7 API) |

WiFi, WiFiClientSecure, HTTPClient, Preferences and SPI come with the ESP32 core.

## 3. Configure TFT_eSPI

TFT_eSPI reads its pin and driver setup from its own library folder, not from the sketch.

1. Find `Arduino/libraries/TFT_eSPI/User_Setup.h`. The Arduino folder is
   usually in Documents.
2. Back it up, then replace its contents with `extras/User_Setup_CYD.h`.

If you skip this step, the sketch stops with
`TFT_eSPI is not set up for the CYD`.
Updating TFT_eSPI overwrites `User_Setup.h`, so redo this step after every update.

If the screen stays white or shows garbage, you may have the ST7789 board
variant. See the comments at the top of `User_Setup_CYD.h`.

## 4. First-time setup (no code editing needed)

On first boot the display shows **Wi-Fi setup**:

1. On a phone or computer, join the Wi-Fi network shown on screen
   (`ADSB-CYD-XXXX`, open, no password).
2. A setup page should pop up. If it doesn't, browse to **http://192.168.4.1**.
3. Choose your network (2.4 GHz only), enter the password, your latitude
   and longitude in decimal degrees, and a search radius. Tap **Save and connect**.

The board restarts and connects. If it can't connect within 30 seconds
(network not found, wrong password), the setup network comes back with the
reason shown at the top.

**To change Wi-Fi or location later**, use either of these:
- Settings view → **WI-FI / LOCATION** row → hold the centre of the screen.
- Hold the **BOOT** button for 3 seconds while the radar is running.

When you open setup again, the page is filled in with your current
settings. Leave the password blank to keep the saved one. If nobody uses the
page for 5 minutes, the board goes back to the saved network.

`secrets.h` is now optional. If you define all four values there, a new board
skips setup and uses them.

## 5. Board settings (Tools menu)

- Board: **ESP32 Dev Module**
- Partition Scheme: **Huge APP (3MB No OTA/1MB SPIFFS)**. With TLS, HTTP,
  JSON and the display driver, the sketch is close to the 1.2 MB limit of the
  default partition scheme.
- Upload Speed: 921600. Drop to 460800 if uploads fail.

Then Verify / Upload.

## Troubleshooting (Serial Monitor at 115200 baud)

On boot the sketch shows a loading screen with a radar sweep. It moves to
the live radar only after the first successful fetch. Touch is ignored
until then.

Each fetch logs a line like:

```
Fetch: HTTP 200, len=-1 (chunked), 850ms, heap=95000 largest=60000
Fetched 112 in feed, kept 50, list=50, heap=94000
```

- `HTTP 426`: the server refused the HTTP version. This build uses HTTP/1.1, which adsb.lol accepts.
- `HTTP -1` or another negative code: TLS or connection failure. Check Wi-Fi
  and the free heap number.
- `JSON error: ...`: the response was cut off or malformed. The message says
  how many aircraft were read before the error.
- `Touch down at x=.. y=..`: printed on every tap. If taps print nothing,
  the touch controller isn't responding. If the coordinates look wrong,
  adjust `TOUCH_*` in `config.h`.
