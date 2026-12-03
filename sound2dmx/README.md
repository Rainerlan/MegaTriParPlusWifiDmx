# sound2dmx – Master/Slave light sync for ADJ Mega Tripar Profile Plus

Sound-reactive DMX control for several ADJ Mega Tripar Profile Plus fixtures.
Each fixture gets its own small box (ESP32 + RS485 transceiver + 5 V supply) that is
plugged directly into the fixture's power-out (IEC C13) socket and connected to its
DMX input with a short cable. The boxes synchronise wirelessly via ESP-NOW – no
router, no DMX cables between the fixtures.

This is an independent PlatformIO project inside this repository. It does not use
the Art-Net / LittleFS code of the main project. The 10-channel DMX mapping of the
fixture is taken from the main project.

## Features

- **One firmware for all boxes** – automatic master/slave election:
  - Each box starts as a slave and searches for the master's WiFi (`Partylicht`).
  - If no master is found after ~30 s (plus a MAC-dependent delay of 0–9 s, so only
    one box takes over when all are switched on together), the box becomes master.
  - If the master fails during operation, a slave takes over after the same time.
  - If two masters hear each other, the one with the lower ID restarts as slave.
- **Master**
  - own WiFi access point with web interface: `http://192.168.4.1`
    (SSID `Partylicht`, password `partylicht`)
  - automatic WiFi channel selection (least busy of 1 / 6 / 11)
  - audio analysis with an INMP441 I²S microphone (bass / mid / treble), automatic
    gain with adjustable sensitivity, 50 Hz high-pass against fan / floor rumble
  - sends the light values to all slaves via ESP-NOW (~60 packets/s)
- **Slave** – receives the light values, outputs them via DMX and reports back to the
  master (heartbeat). Lights go off if the master is lost.
- **OLED status display** – role, WiFi channel, mode, connection status
  (connected / receive only / no master), signal and packet rate.
- **Button** (works on every box)
  - short press: next mode
  - long press (1 s): off / on
  - hold during power-up, or long press while no master is found: become master now
- **Modes**: music spectrum, music beat, static colour, fixture programme, off.
  Settings are stored in flash.
- DMX output: full 512-channel frames at ~40 Hz.

## Supported fixture

**ADJ Mega Tripar Profile Plus** in **10-channel mode**, DMX start address **d001**.

| Ch | Function |
|---|---|
| 1–4 | Red, Green, Blue, UV |
| 5 | Strobe (0 = LED off, 255 = LED on, 64/128/192 + speed = strobe / pulse / random) |
| 6 | Master dimmer |
| 7 | Operating mode (25 dimmer, 75 colour, 125 colour change, 175 colour fade, 225 sound) |
| 8 | Colour / programme |
| 9 | Programme speed / sound sensitivity |
| 10 | Dimmer curve |

The DMX IN and DMX OUT sockets of this fixture are passively connected, so the box
can be plugged into either of them.

## Supported boards

Select the board via the PlatformIO environment (blue status bar in VS Code):

| Environment | Board |
|---|---|
| `env:d1_mini32` | WEMOS D1 Mini ESP32 + external 0.96" SSD1306 OLED (e.g. GM009605, I²C 0x3C) |
| `env:heltec_v2` | Heltec WiFi Kit 32 V2 (classic ESP32, OLED on board) |

Boxes with different boards can be mixed. The Heltec WiFi Kit 32 **V3** (ESP32-S3)
uses different pins and is not covered by these environments.

## Bill of materials (per box)

| Part | Notes |
|---|---|
| ESP32 board | WEMOS D1 Mini ESP32 + 0.96" OLED, or Heltec WiFi Kit 32 V2 |
| RS485 transceiver | SP3485 breakout (3.3 V, SparkFun-style) |
| Power supply | Mean Well IRM-05-5 (230 V AC → 5 V DC) |
| Mains inlet | IEC C14 panel plug, screw mounting, solder terminals: Schurter 6162.0040 (series 6048), e.g. [Bürklin order no. 59P7744](https://www.buerklin.com/en/p/schurter/device-connectors/6162-0040/59P7744); plus fuse |
| Screws for the C14 inlet | 2 × self-tapping countersunk screw 3 × 10 mm |
| Push button | panel-mount momentary button |
| DMX cable | ~20 cm, XLR 3-pin (female for DMX IN, male for DMX OUT) |
| Microphone | INMP441 I²S module – only needed in the box that becomes master (recommended in every box) |
| Housing | 3D printed, see below |
| Heat-set inserts | 4 × M3 × 4 × 5 (M3, length 4 mm, Ø 5 mm) |
| Screws | 4 × M3 × 5 mm countersunk |
| Plunger for the PRG button | carbon fibre rod Ø 3 mm, approx. 7 mm long |

## Wiring

All boards:

- Power supply +5 V → `5V`, GND → `GND`
- SP3485 `VCC` → 3V3, `GND` → GND, `RTS` (DE + /RE) → 3V3, `TX-O` (= RO) unconnected
- INMP441 `VDD` → 3V3 (**not 5 V**), `GND` and `L/R` → GND

| Function | D1 Mini ESP32 | Heltec WiFi Kit 32 V2 |
|---|---|---|
| SP3485 `RX-I` (= DI) | D3 / IO17 | GPIO17 |
| DMX RX (reserved, leave unconnected) | D4 / IO16 | GPIO13 |
| Button to GND | D0 / IO26 | GPIO27 (+ on-board PRG during operation) |
| OLED SDA / SCL | D2 / IO21, D1 / IO22 | on board (GPIO4 / 15, RST 16, Vext 21) |
| INMP441 SCK / WS / SD | D5 / IO18, D6 / IO19, D7 / IO23 | GPIO18 / 19 / 23 |

On the D1 Mini ESP32 all used pins are on the inner (D1-mini-compatible) header row.

DMX (XLR):

| SP3485 | XLR pin | Signal |
|---|---|---|
| GND | 1 | Ground / shield |
| B | 2 | Data − |
| A | 3 | Data + |

**Note on the SP3485 breakout:** `TX-O` / `RX-I` are labelled from the board's point of
view – `RX-I` is the driver input **DI**, `TX-O` is the receiver output RO. Connecting
the ESP32 TX to `TX-O` leaves DI floating and gives random colours.

Do not power the box from USB and from the mains supply at the same time – disconnect
mains before flashing.

> ⚠️ The box contains 230 V mains wiring. Only build it if you are qualified to do so;
> keep sufficient clearance between mains and low-voltage parts and use a fuse.

## 3D printed housing

STL files in [`stl/`](stl/):

| File | Part | Size (mm) |
|---|---|---|
| [`DMX_body_vx1.stl`](stl/DMX_body_vx1.stl) | Body | 35 × 72 × 47.6 |
| [`DMX_deckel_vx1.stl`](stl/DMX_deckel_vx1.stl) | Lid | 35 × 72 × 19.3 |

Body and lid are screwed together with 4 M3 × 5 mm countersunk screws into
4 M3 × 4 × 5 heat-set inserts. A short carbon fibre rod (Ø 3 mm, approx. 7 mm long)
serves as a plunger to press the on-board PRG button from outside the housing.
The C14 inlet is fixed to the body with 2 self-tapping countersunk screws 3 × 10 mm.

## Build & flash

1. Open the `sound2dmx` folder in VS Code with the PlatformIO extension.
2. Select `env:d1_mini32` or `env:heltec_v2` in the status bar.
3. Build and upload. The serial monitor (115200 baud) shows the board, role, WiFi
   channel and a microphone diagnosis line once per second on the master.

## Operation

1. Set each fixture to 10-channel mode, address d001.
2. Switch on the boxes. After ~30–40 s one box becomes master
   (or hold the button during power-up to make a box master immediately).
3. Connect a phone to the WiFi `Partylicht` (password `partylicht`) and open
   `http://192.168.4.1`. If the phone complains about missing internet, keep the
   connection anyway.
