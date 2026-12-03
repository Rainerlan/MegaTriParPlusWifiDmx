# sound2dmx – Master/Slave light sync for ADJ Mega Tripar Profile Plus

Sound-reactive DMX control for several ADJ Mega Tripar Profile Plus fixtures.
Each fixture gets its own small box (ESP32 + RS485 transceiver + 5 V supply).
The boxes synchronise wirelessly via ESP-NOW; no router is needed.

This is an independent PlatformIO project inside this repository. It does not
use the Art-Net / LittleFS code of the main project.

## Features

- **One firmware for all boxes.** Each box starts as a slave and searches for the
  master's WiFi (`Partylicht`). If none is found after ~30 s (plus a MAC-dependent
  delay of 0–9 s), the box becomes master itself. If two masters hear each other,
  the one with the lower ID steps back.
- **Master:** own WiFi access point with web interface (`http://192.168.4.1`,
  password `partylicht`), automatic WiFi channel selection (1/6/11), audio
  analysis via INMP441 I²S microphone, sends light values to all slaves via ESP-NOW.
- **Slave:** receives light values, outputs them via DMX, reports back to the master.
  Lights go off if the master is lost.
- **OLED status display:** role, WiFi channel, operating mode, connection status.
- **Button:** short press = next mode, long press (1 s) = off/on (works on every box);
  hold during power-up, or long press while no master is found = become master now.
- **Modes:** music spectrum, music beat, static colour, fixture programme, off.

## Supported boards

Select the board via the PlatformIO environment (blue status bar in VS Code):

| Environment | Board |
|---|---|
| `env:d1_mini32` | WEMOS D1 Mini ESP32 + external 0.96" SSD1306 OLED (I²C) |
| `env:heltec_v2` | Heltec WiFi Kit 32 V2 (OLED on board) |

Boxes with different boards can be mixed.

## Wiring

All boards: SP3485 `VCC` and `RTS` to 3V3, `TX-O` (= RO) unconnected;
INMP441 `VDD` to 3V3, `L/R` to GND. The microphone is only needed in the box
that becomes master.

| Function | D1 Mini ESP32 | Heltec WiFi Kit 32 V2 |
|---|---|---|
| SP3485 `RX-I` (= DI) | D3 / IO17 | GPIO17 |
| DMX RX (leave unconnected) | D4 / IO16 | GPIO13 |
| Button to GND | D0 / IO26 | GPIO27 (+ on-board PRG during operation) |
| OLED SDA / SCL | D2 / IO21, D1 / IO22 | on board (GPIO4 / 15, RST 16, Vext 21) |
| INMP441 SCK / WS / SD | IO18 / IO19 / IO23 | GPIO18 / 19 / 23 |

DMX (XLR): pin 1 = GND, pin 2 = B (Data −), pin 3 = A (Data +).

Note: on the SparkFun-style SP3485 breakout, `TX-O`/`RX-I` are labelled from the
board's point of view: `RX-I` is the driver input DI.

## Fixture settings

ADJ Mega Tripar Profile Plus in **10-channel mode**, DMX address **d001**.
