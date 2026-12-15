# ESP32 WiFi Range Test

![ESP32 WiFi Range Test](docs/images/hero.png)

Check whether an ESP32 stays connected to your home WiFi as you carry it to different floors (for example, from the ground floor up to the 3rd floor). It shows live signal strength, a quality rating and averages.

## How it works

![How it works](docs/images/how-it-works.png)

## Features
- Connection status, with automatic reconnect and a log of every disconnect
- Live RSSI in dBm and as a percentage
- Quality rating: EXCELLENT / GOOD / FAIR / WEAK / BAD, plus a verdict
- Rolling average over the last 20 seconds, with min and max
- Stats for each floor (Ground / 1st / 2nd / 3rd)
- Three ways to see the results:
  - **Serial Monitor** (115200 baud)
  - **Web page** on your phone at `http://esp32range.local` or the ESP32's IP address
  - **Onboard LED** (GPIO 2): solid = good, slow blink = weak, fast blink = disconnected

## Setup
1. Open `ESP32_WiFi_Range_Test.ino` in the Arduino IDE. You need the ESP32 board package installed.
2. Set `WIFI_SSID` and `WIFI_PASS` to your WiFi name and password.
3. Upload the sketch and open the Serial Monitor at 115200 baud to see the IP address.

## Usage
- Connect your phone to the same WiFi and open the web page.
- Tap the floor button as you reach each floor so readings are saved under that floor.
- In the Serial Monitor you can also type `0`–`3` to set the floor and `r` to reset the stats.

## Phone dashboard

![Phone dashboard](docs/images/phone-dashboard.png)

## Signal guide

![Signal and LED guide](docs/images/signal-guide.png)

| RSSI (dBm) | Quality |
|---|---|
| -55 or stronger | EXCELLENT |
| -56 to -65 | GOOD |
| -66 to -72 | FAIR (still reliable) |
| -73 to -80 | WEAK (may drop) |
| below -80 | BAD |

For a permanent installation, aim for an average of -72 dBm or better at the mounting spot.

> The images in this README are illustrations, and the readings in them are example values.
