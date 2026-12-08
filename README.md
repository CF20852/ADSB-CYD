# ADSB-CYD: ADS-B radar for the Cheap Yellow Display

A live aircraft radar for the ESP32-2432S028R ("Cheap Yellow Display", CYD).
It shows planes near your home on a 320×240 touchscreen, using free
community ADS-B data from [adsb.lol](https://adsb.lol). No antenna or SDR receiver needed.

## How it works

- **Fetching** (`src/data/fetcher.cpp`): a background task asks adsb.lol
  every 5 seconds for all aircraft within your search radius. The reply can
  be 100 KB or more, so it's parsed straight off the network one aircraft at a
  time (`chunked_stream.h` removes the HTTP chunk markers). The 50 closest
  are kept. Trails, closest approach and a flight log are tracked over time.
- **Details** (`enrichment.cpp`): when you open an aircraft, its route and
  type details are looked up from adsbdb.com and planespotters.net.
- **Display** (`ADSB-CYD.ino`): draws the views with TFT_eSPI. The touch
  controller runs on its own SPI bus.
- **Setup** (`src/net/provisioning.cpp`): a Wi-Fi setup page at 192.168.4.1
  for choosing your network and entering your location.
- **Settings** (`storage.cpp`) are saved on the board and survive power-off.

## Install

1. **Arduino IDE:** add the board package **esp32 by Espressif Systems**
   (Boards Manager). Versions 2.0.x and 3.x both work.
2. **Libraries** (Library Manager): **TFT_eSPI** by Bodmer and
   **ArduinoJson** by Benoit Blanchon (version 7 or later).
3. **Display setup:** copy `extras/User_Setup_CYD.h` over
   `Arduino/libraries/TFT_eSPI/User_Setup.h`. Back up the original first, and
   redo this step after updating TFT_eSPI.
4. **Tools menu:** Board **ESP32 Dev Module**, Partition Scheme
   **Huge APP (3MB No OTA/1MB SPIFFS)**.
5. Open `ADSB-CYD/ADSB-CYD.ino` and upload.

## First-time setup

1. The screen shows **Wi-Fi setup**. On your phone, join the open network
   **ADSB-CYD-XXXX** shown on the screen.
2. A setup page pops up. If it doesn't, browse to **http://192.168.4.1**.
3. Pick your Wi-Fi network (2.4 GHz only) and enter the password, your latitude
   and longitude in decimal degrees (you can paste `33.4484, -112.0740` from
   Google Maps), and a search radius. Tap **Save and connect**.

The board restarts and connects. If it can't connect, the setup network
comes back and shows why.

## Using it

The screen has three touch zones: **left**, **centre** and **right**.
Tapping the centre moves to the next view.

| View | Left | Right | Centre |
|---|---|---|---|
| Radar | Filter: all / airline / military / emergency / heli / fast / slow / odd | Zoom: 150 → 5 nm | Next view |
| Arrivals list | Sort: distance / altitude / speed | Zoom | Tap a row for details |
| Stats | Dimmer | Brighter | **Hold:** night mode |
| Details | Previous aircraft | Next aircraft | Back to radar |
| Flight log | Previous page | Next page | Next view |
| Settings | Previous row | Next row | **Hold:** change the selected row |

Settings include auto-cycling through views, military and emergency alerts,
and trail style. To change Wi-Fi or location, hold **WI-FI / LOCATION** in
Settings, or hold the board's **BOOT** button for 3 seconds.

## Touch calibration

If taps land in the wrong place, upload the separate **CYD-Touch-Calibrate**
sketch. Touch the four crosshairs, then copy the five `TOUCH_*` lines it
prints into `config.h` and upload ADSB-CYD again.

## Troubleshooting

Open the Serial Monitor at 115200 baud. Each fetch logs the HTTP status and
how many aircraft were received. Common problems:

- **Stuck on the radar sweep at startup:** this is the loading screen, which
  stays up until the first fetch succeeds. Check the Serial log.
- **White or garbled screen:** you may have the ST7789 board variant. See the
  comments in `extras/User_Setup_CYD.h`.
- **Upload fails:** lower Upload Speed to 460800.
