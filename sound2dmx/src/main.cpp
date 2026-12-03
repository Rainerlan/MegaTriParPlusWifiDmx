/*
  sound2dmx – gemeinsame Firmware für alle Scheinwerfer-Boxen (Master/Slave automatisch)
  Ein Quelltext für zwei Boards; die Auswahl erfolgt über die PlatformIO-Umgebung
  (platformio.ini): env:d1_mini32 oder env:heltec_v2. Boxen mit beiden Boards
  lassen sich beliebig mischen.
  ----------------------------------------------------------------------
  Rollenwahl:
    - Jede Box startet als SLAVE und sucht das WLAN des Masters (AP_SSID).
    - Wird kein Master gefunden, übernimmt die Box nach TAKEOVER_MS (30 s) plus
      einer kleinen, von der MAC abhängigen Wartezeit (0..9 s) selbst die
      Master-Rolle. Durch die unterschiedliche Wartezeit wird bei gleichzeitigem
      Einschalten nur eine Box Master, die anderen finden sie.
    - Externen Taster beim Einschalten gedrückt halten = sofort Master
      (nicht PRG: die startet beim Einschalten den Download-Modus).
    - Taster lang drücken, solange kein Master gefunden ist = sofort Master.
    - Fällt der Master im Betrieb aus, übernimmt nach derselben Zeit ein Slave.
    - Hören sich zwei Master gegenseitig, gibt der mit der kleineren Kennung
      nach und startet als Slave neu.

  Hardware (bei beiden Boards: SP3485 VCC und RTS an 3V3, TX-O offen; INMP441 VDD an 3V3, L/R an GND)

                        | WEMOS D1 Mini ESP32        | Heltec WiFi Kit 32 V2
    --------------------+----------------------------+-----------------------------
    SP3485 RX-I (= DI)  | D3 / IO17                  | GPIO17
    DMX-RX (frei lassen)| D4 / IO16                  | GPIO13
    Taster gegen GND    | D0 / IO26                  | GPIO27 (+ PRG-Taste im Betrieb)
    OLED SDA / SCL      | D2 / IO21, D1 / IO22 (ext.)| intern (GPIO4 / 15, RST 16, Vext 21)
    INMP441 SCK/WS/SD   | D5 / IO18, D6 / IO19, D7 / IO23 | GPIO18 / 19 / 23
                                  (nur nötig in der Box, die Master wird – ohne
                                  Mikro funktionieren nur "Farbe statisch" und
                                  "Geräte-Programm")
  Scheinwerfer: ADJ Mega Tripar Profile Plus, 10-Kanal-Modus, Adresse d001
  Kanalbelegung:
    1 Rot | 2 Grün | 3 Blau | 4 UV
    5 Strobe (0 = LED aus, 64/128/192 + Speed 0..31 = Strobe/Puls/Zufall, 255 = LED ein)
    6 Master-Dimmer
    7 Betriebsart (25 Dimmer | 75 Farbton | 125 Farbwechsel | 175 Farb-Fade | 225 Musik intern)
    8 Farbton (bei 75) bzw. Programm 0..15 * 16 (bei 125/175/225)
    9 Programm-Speed / Musik-Empfindlichkeit
   10 Dimmerkurve (10 Standard | 30 Bühne | 50 TV | 70 Architektur | 90 Kino | 200 Gerät)

  Master   : eigenes WLAN + Weboberfläche (http://192.168.4.1), automatische
             Kanalwahl (1/6/11), Musikanalyse, sendet Lichtwerte per ESP-NOW
  Slave    : empfängt Lichtwerte, gibt sie per DMX aus, meldet sich beim Master
  Taster   : kurz = nächste Betriebsart, lang (1 s) = Aus/Ein (an jeder Box)

  Bibliotheken: "esp_dmx" (someweisguy, v4.x),
                "ESP8266 and ESP32 OLED driver for SSD1306 displays" (ThingPulse)
  Boards      : wemos_d1_mini32 bzw. heltec_wifi_kit_32, Arduino-ESP32-Core 2.x oder 3.x
                (Signalstärke wird nur mit Core 3.x angezeigt)
*/

#include <Arduino.h>
#include <esp_arduino_version.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <esp_system.h>
#include <driver/i2s.h>
#include <driver/gpio.h>
#include <esp_dmx.h>
#include <Wire.h>
#include "SSD1306Wire.h"

// ===================== WLAN / Funk (bei allen Boxen gleich) =====================
const char   *AP_SSID = "Partylicht";
const char   *AP_PASS = "partylicht";  // mind. 8 Zeichen
const uint8_t MAGIC   = 0xD7;
const uint8_t GROUP   = 1;

// ===================== Rollenwahl =====================
const uint32_t TAKEOVER_MS = 30000;    // so lange ohne Master -> selbst Master werden
const uint32_t JITTER_MS   = 1000;     // pro Schritt der MAC-abhängigen Zusatzwartezeit (0..9 Schritte)

// ===================== Pins (je nach Board, siehe platformio.ini) =====================
#if defined(BOARD_HELTEC_V2)
// ---- Heltec WiFi Kit 32 V2 ----
const char *BOARD_NAME = "Heltec WiFi Kit 32 V2";
const int PIN_DMX_TX   = 17;   // -> RX-I (= DI) des SP3485
const int PIN_DMX_RX   = 13;   // wird nicht benutzt, nicht beschalten
const int PIN_BUTTON   = 27;   // externer Taster gegen GND
const int PIN_PRG      = 0;    // PRG-Taste on board (zusätzlich, nur im Betrieb)
const int PIN_OLED_SDA = 4;    // intern verdrahtet
const int PIN_OLED_SCL = 15;   // intern verdrahtet
const int PIN_OLED_RST = 16;   // intern verdrahtet
const int PIN_VEXT     = 21;   // Vext-Steuerung, LOW = an
#elif defined(BOARD_D1_MINI32)
// ---- WEMOS D1 Mini ESP32, alles auf der inneren Pinreihe ----
const char *BOARD_NAME = "D1 Mini ESP32";
const int PIN_DMX_TX   = 17;   // D3 -> RX-I (= DI) des SP3485
const int PIN_DMX_RX   = 16;   // D4, wird nicht benutzt, nicht beschalten
const int PIN_BUTTON   = 26;   // D0, Taster gegen GND
const int PIN_PRG      = -1;   // keine PRG-Taste
const int PIN_OLED_SDA = 21;   // D2, externes OLED GM009605
const int PIN_OLED_SCL = 22;   // D1
const int PIN_OLED_RST = -1;   // GM009605 hat keinen Reset-Pin
const int PIN_VEXT     = -1;   // kein Vext
#else
#error "Board nicht gewählt: in platformio.ini -D BOARD_D1_MINI32 oder -D BOARD_HELTEC_V2 setzen"
#endif
// ---- bei beiden Boards gleich ----
const int PIN_DMX_DE   = -1;   // -1 = DE/RE fest an 3V3; sonst GPIO-Nummer eintragen
const int PIN_I2S_SCK  = 18;   // INMP441 SCK
const int PIN_I2S_WS   = 19;   // INMP441 WS
const int PIN_I2S_SD   = 23;   // INMP441 SD (L/R-Pin an GND)

const bool OLED_FLIP = false;  // auf true setzen, falls die Anzeige auf dem Kopf steht

// ===================== DMX =====================
const int START_ADDR = 1;      // d001
const int NUM_CH     = 10;     // 10-Kanal-Modus

enum { CH_R = 0, CH_G, CH_B, CH_UV, CH_STROBE, CH_DIM, CH_MODE, CH_PROG, CH_SPEED, CH_CURVE };

const uint8_t DEV_DIMMER_MODE = 25;
const uint8_t DEV_MODES[4]    = { 75, 125, 175, 225 };   // Farbton, Farbwechsel, Farb-Fade, Musik intern
const uint8_t STROBE_BASE[4]  = { 255, 64, 128, 192 };   // aus (LED ein), Strobe, Puls, Zufall

// ===================== Betriebsarten =====================
enum Mode : uint8_t { M_SPECTRUM = 0, M_BEAT = 1, M_STATIC = 2, M_DEVICE = 3, M_OFF = 4 };
const char *MODE_NAMES[5] = { "Musik Spektrum", "Musik Beat", "Farbe statisch", "Geräte-Programm", "Aus" };

// ===================== Funkprotokoll =====================
const uint8_t PKT_LIGHT  = 1;  // Master -> alle Slaves
const uint8_t PKT_HELLO  = 2;  // Slave  -> Master (Lebenszeichen)
const int     MAX_SLAVES = 6;

struct __attribute__((packed)) LightPacket {
  uint8_t  magic, group, type, seq;
  uint8_t  mode;               // aktuelle Betriebsart (für die Anzeige der Slaves)
  uint8_t  slaveCount;         // Anzahl verbundener Slaves
  uint16_t ack[MAX_SLAVES];    // Kennungen (letzte 2 MAC-Bytes) der bestätigten Slaves
  uint8_t  ch[NUM_CH];
};

struct __attribute__((packed)) HelloPacket {
  uint8_t magic, group, type;
  uint8_t cmdSeq;              // Zähler für Tasterbefehle
  uint8_t cmd;                 // 0 nichts, 1 nächste Betriebsart, 2 Aus/Ein
  uint8_t rate;                // empfangene Pakete/s vom Master
  int8_t  rssi;                // Signalstärke des Masters beim Slave (0 = unbekannt)
};

const uint8_t BROADCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

// ===================== gemeinsam =====================
enum Role : uint8_t { ROLE_SLAVE = 0, ROLE_MASTER = 1 };
Role role = ROLE_SLAVE;

// überlebt einen Software-Neustart (nicht aber Stromausfall)
const uint32_t RTC_MASTER_MAGIC = 0x4D415354;   // "MAST"
RTC_NOINIT_ATTR uint32_t rtcRole;

SSD1306Wire display(0x3c, PIN_OLED_SDA, PIN_OLED_SCL);
dmx_port_t  dmxPort = 1;
uint8_t     dmxData[DMX_PACKET_SIZE] = { 0 };

uint16_t myId        = 0;      // letzte 2 Bytes der eigenen MAC
uint8_t  wifiChannel = 1;

uint16_t macId(const uint8_t *mac) { return (mac[4] << 8) | mac[5]; }

// Sendet immer ein volles DMX-Paket (Startcode + 512 Kanäle) – manche Geräte
// werten kurze Pakete nicht zuverlässig aus. Höchstens alle DMX_MIN_FRAME_MS.
const uint32_t DMX_MIN_FRAME_MS = 25;   // ~40 Hz

void sendDmx(const uint8_t *values) {
  static uint32_t lastSent = 0;
  memcpy(&dmxData[START_ADDR], values, NUM_CH);
  uint32_t now = millis();
  if (now - lastSent < DMX_MIN_FRAME_MS) return;   // Werte merken, nächstes Paket schickt sie
  lastSent = now;
  dmxData[0] = 0;                                  // Startcode
  dmx_wait_sent(dmxPort, DMX_TIMEOUT_TICK);
  dmx_write(dmxPort, dmxData, DMX_PACKET_SIZE);
  dmx_send_num(dmxPort, DMX_PACKET_SIZE);
}

void setupDMX() {
  dmx_config_t config = DMX_CONFIG_DEFAULT;
  dmx_personality_t personalities[] = { { 1, "Default" } };
  dmx_driver_install(dmxPort, &config, personalities, 1);
  dmx_set_pin(dmxPort, PIN_DMX_TX, PIN_DMX_RX, PIN_DMX_DE >= 0 ? PIN_DMX_DE : DMX_PIN_NO_CHANGE);
  gpio_set_pull_mode((gpio_num_t)PIN_DMX_RX, GPIO_PULLUP_ONLY);   // unbeschalteten RX-Pin ruhig halten
}

void setupDisplay() {
  if (PIN_VEXT >= 0) {         // Vext einschalten (Heltec)
    pinMode(PIN_VEXT, OUTPUT);
    digitalWrite(PIN_VEXT, LOW);
    delay(50);
  }
  if (PIN_OLED_RST >= 0) {     // OLED-Reset (Heltec)
    pinMode(PIN_OLED_RST, OUTPUT);
    digitalWrite(PIN_OLED_RST, LOW);
    delay(20);
    digitalWrite(PIN_OLED_RST, HIGH);
    delay(20);
  }
  display.init();
  if (OLED_FLIP) display.flipScreenVertically();
  display.setFont(ArialMT_Plain_10);
}

void showMessage(const String &l1, const String &l2) {
  display.clear();
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(0, 8, l1);
  display.setFont(ArialMT_Plain_10);
  display.drawString(0, 34, l2);
  display.display();
}

// Entprellter Taster: 0 = nichts, 1 = kurz (beim Loslassen), 2 = lang (nach 1 s Halten)
uint8_t pollButton() {
  static bool     stable = HIGH, lastRaw = HIGH, longFired = false;
  static uint32_t tChange = 0, downAt = 0;
  bool pressed = digitalRead(PIN_BUTTON) == LOW;
  if (PIN_PRG >= 0 && digitalRead(PIN_PRG) == LOW) pressed = true;
  bool raw = pressed ? LOW : HIGH;
  uint32_t now = millis();
  if (raw != lastRaw) { lastRaw = raw; tChange = now; }
  if (now - tChange < 30) return 0;
  if (raw != stable) {
    stable = raw;
    if (stable == LOW) { downAt = now; longFired = false; }
    else if (!longFired) return 1;
  } else if (stable == LOW && !longFired && now - downAt > 1000) {
    longFired = true;
    return 2;
  }
  return 0;
}

// Rolle wechseln: Wunsch merken und neu starten (sauberer als WLAN zur Laufzeit umzubauen)
void restartAs(Role r, const char *reason) {
  uint8_t off[NUM_CH] = { 0 };
  sendDmx(off);
  delay(DMX_MIN_FRAME_MS + 5);
  sendDmx(off);              // sicher mindestens ein Paket mit "aus" senden
  Serial.printf("Rollenwechsel -> %s (%s)\n", r == ROLE_MASTER ? "MASTER" : "SLAVE", reason);
  showMessage(r == ROLE_MASTER ? "Werde Master" : "Werde Slave", reason);
  rtcRole = (r == ROLE_MASTER) ? RTC_MASTER_MAGIC : 0;
  delay(800);
  ESP.restart();
}

// =====================================================================
// ===================== MASTER ========================================
// =====================================================================

struct Settings {
  uint8_t version;
  uint8_t mode;
  uint8_t dimmer;        // Kanal 6
  uint8_t strobeMode;    // 0 aus, 1 Strobe, 2 Puls, 3 Zufall
  uint8_t strobeSpeed;   // 0..31
  uint8_t dimCurve;      // Kanal 10
  uint8_t sens;          // Empfindlichkeit 0..100
  uint8_t rel;           // Nachleuchten 0..100
  uint8_t uvMusic;       // UV reagiert auf Höhen (0/1)
  uint8_t r, g, b, uv;   // "Farbe statisch"
  uint8_t devMode;       // 0 Farbton, 1 Farbwechsel, 2 Farb-Fade, 3 Musik intern
  uint8_t devProg;       // 0..15
  uint8_t devHue;        // 0..255
  uint8_t devSpeed;      // 0..255
  uint8_t wifiCh;        // 0 = Auto, 1..13 = fest
};
const uint8_t SETTINGS_VERSION = 3;
Settings S;

void defaultSettings() {
  memset(&S, 0, sizeof(S));
  S.version     = SETTINGS_VERSION;
  S.mode        = M_BEAT;
  S.dimmer      = 255;
  S.dimCurve    = 200;
  S.sens        = 40;
  S.rel         = 30;
  S.r = 255; S.g = 80; S.b = 0;
  S.devMode     = 2;
  S.devProg     = 7;
  S.devSpeed    = 127;
}

struct SlaveInfo {
  bool     used;
  uint8_t  mac[6];
  uint32_t lastSeen;
  int8_t   rssiMaster;         // Signal des Slaves beim Master
  int8_t   rssiSlave;          // Signal des Masters beim Slave
  uint8_t  rate;
  uint8_t  lastCmdSeq;
};

const uint32_t SLAVE_TIMEOUT_MS = 3000;

SlaveInfo    slaves[MAX_SLAVES];
portMUX_TYPE slaveMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint8_t  pendingCmd = 0;
volatile uint16_t rivalMaster = 0;     // Kennung eines anderen Masters, falls gehört
uint8_t txSeq = 0;

// Effekt-Konstanten
const float THRESHOLD       = 0.15f;
const float ATTACK          = 0.6f;
const float PEAK_DECAY      = 0.995f;
const float BEAT_FACTOR     = 1.5f;
const uint32_t BEAT_HOLD_MS = 180;

// Audio
const int SAMPLE_RATE = 16000;
const int BLOCK       = 256;   // 16 ms pro Block
int32_t   i2sBuf[BLOCK];

WebServer   server(80);
Preferences prefs;

bool     dirty = false;
uint32_t dirtyAt = 0;
uint8_t  lastOnMode = M_BEAT;
uint8_t  fixture[NUM_CH];

struct Band { float env = 0, peak = 1e-4f; };
Band bass, mid, high;
float lpDc = 0, lp200 = 0, lp2k = 0, aDc, a200, a2k;
float bassAvg = 0, hue = 0;
uint32_t lastBeat = 0;
float lvlB = 0, lvlM = 0, lvlH = 0;

const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="de"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Partylicht</title><style>
body{font-family:system-ui,sans-serif;margin:0;padding:16px;background:#111;color:#eee;max-width:520px}
h1{font-size:20px;margin:0 0 12px;display:flex;justify-content:space-between;align-items:center}
h1 small{font-size:13px;font-weight:400;color:#aaa}
h2{font-size:15px;color:#aaa;margin:22px 0 8px;font-weight:500}
.modes{display:grid;grid-template-columns:1fr 1fr;gap:8px}
button{padding:12px;border:1px solid #444;border-radius:8px;background:#222;color:#eee;font-size:15px}
button.on{background:#2a5bd7;border-color:#2a5bd7}
.row{display:flex;align-items:center;gap:10px;margin:8px 0}
.row label{width:110px;font-size:14px;color:#ccc}.row input[type=range],.row select{flex:1}
.row span{width:34px;text-align:right;font-size:13px;color:#aaa}
select{background:#222;color:#eee;border:1px solid #444;border-radius:6px;padding:6px;font-size:14px}
.vu{display:flex;gap:6px;height:10px}.vu div{flex:1;background:#333;border-radius:4px;overflow:hidden}
.vu i{display:block;height:100%;width:0;background:#4c8}
input[type=color]{width:100%;height:44px;border:none;background:none}
.sec{display:none}.sec.show{display:block}
.hint{font-size:12px;color:#888;margin:4px 0}
</style></head><body>
<h1>Partylicht <small id="sl"></small></h1>
<div class="vu"><div><i id="vb"></i></div><div><i id="vm"></i></div><div><i id="vh"></i></div></div>

<h2>Betriebsart</h2>
<div class="modes">
<button data-m="0">Musik Spektrum</button><button data-m="1">Musik Beat</button>
<button data-m="2">Farbe statisch</button><button data-m="3">Geräte-Programm</button>
<button data-m="4">Aus</button></div>

<h2>Allgemein</h2>
<div class="row"><label>Master-Dimmer</label><input type="range" id="dim" min="0" max="255"><span id="dim_v"></span></div>
<div class="row"><label>Strobe</label><select id="sm">
<option value="0">aus</option><option value="1">Strobe</option><option value="2">Puls</option><option value="3">Zufall</option></select></div>
<div class="row"><label>Strobe-Speed</label><input type="range" id="ss" min="0" max="31"><span id="ss_v"></span></div>
<div class="row"><label>Dimmerkurve</label><select id="dc">
<option value="10">Standard</option><option value="30">Bühne</option><option value="50">TV</option>
<option value="70">Architektur</option><option value="90">Kino/Theater</option><option value="200">Einstellung am Gerät</option></select></div>

<div class="sec" id="sec_music">
<h2>Musik</h2>
<div class="row"><label>Empfindlichkeit</label><input type="range" id="sens" min="0" max="100"><span id="sens_v"></span></div>
<div class="row"><label>Nachleuchten</label><input type="range" id="rel" min="0" max="100"><span id="rel_v"></span></div>
<div class="row"><label>UV mit Höhen</label><select id="uvm"><option value="0">aus</option><option value="1">ein</option></select></div>
</div>

<div class="sec" id="sec_static">
<h2>Farbe</h2>
<input type="color" id="color">
<div class="row"><label>UV</label><input type="range" id="uv" min="0" max="255"><span id="uv_v"></span></div>
</div>

<div class="sec" id="sec_device">
<h2>Geräte-Programm</h2>
<div class="row"><label>Programmart</label><select id="dm">
<option value="0">Farbton</option><option value="1">Farbwechsel</option>
<option value="2">Farb-Fade</option><option value="3">Musik (Gerätemikro)</option></select></div>
<div class="row" id="row_dp"><label>Programm</label><input type="range" id="dp" min="0" max="15"><span id="dp_v"></span></div>
<div class="row" id="row_dh"><label>Farbton</label><input type="range" id="dh" min="0" max="255"><span id="dh_v"></span></div>
<div class="row" id="row_dsp"><label id="lbl_dsp">Speed</label><input type="range" id="dsp" min="0" max="255"><span id="dsp_v"></span></div>
<p class="hint">Die Geräte-Programme laufen in jedem Scheinwerfer selbst ab und sind daher nicht exakt synchron.</p>
</div>

<h2>WLAN</h2>
<div class="row"><label>Kanal</label><select id="wc"><option value="0">Auto</option></select><span id="cur"></span></div>
<p class="hint">Änderung wirkt nach Neustart. Die Slaves suchen den neuen Kanal selbst.</p>
<button id="rst" style="width:100%">Neu starten</button>

<script>
const $=id=>document.getElementById(id),T={};
function set(k,v){fetch('/set?'+k+'='+encodeURIComponent(v))}
function setD(k,v){clearTimeout(T[k]);T[k]=setTimeout(()=>set(k,v),60)}
function hex(n){return n.toString(16).padStart(2,'0')}
const ranges=['dim','ss','sens','rel','uv','dp','dh','dsp'],selects=['sm','dc','uvm','dm','wc'];
for(let c=1;c<=13;c++)$('wc').insertAdjacentHTML('beforeend',`<option value="${c}">${c}</option>`);
$('rst').onclick=()=>{if(confirm('Master neu starten?'))fetch('/restart').then(()=>setTimeout(()=>location.reload(),6000))};
function showMode(m){
 m=+m;document.querySelectorAll('[data-m]').forEach(b=>b.classList.toggle('on',+b.dataset.m==m));
 $('sec_music').classList.toggle('show',m<=1);$('sec_static').classList.toggle('show',m==2);
 $('sec_device').classList.toggle('show',m==3)}
function showDev(d){d=+d;
 $('row_dp').style.display=d==0?'none':'flex';$('row_dh').style.display=d==0?'flex':'none';
 $('row_dsp').style.display=d==0?'none':'flex';$('lbl_dsp').textContent=d==3?'Empfindlichkeit':'Speed'}
function showStrobe(v){$('ss').disabled=(+v==0)}
document.querySelectorAll('[data-m]').forEach(b=>b.onclick=()=>{set('mode',b.dataset.m);showMode(b.dataset.m)});
ranges.forEach(k=>$(k).oninput=()=>{$(k+'_v').textContent=$(k).value;setD(k,$(k).value)});
selects.forEach(k=>$(k).onchange=()=>{set(k,$(k).value);if(k=='dm')showDev($(k).value);if(k=='sm')showStrobe($(k).value)});
$('color').oninput=()=>setD('color',$('color').value.slice(1));
fetch('/state').then(r=>r.json()).then(s=>{
 ranges.forEach(k=>{$(k).value=s[k];$(k+'_v').textContent=s[k]});
 selects.forEach(k=>$(k).value=s[k]);
 $('color').value='#'+hex(s.r)+hex(s.g)+hex(s.b);
 showMode(s.mode);showDev(s.dm);showStrobe(s.sm);$('cur').textContent=s.cur;
});
setInterval(()=>fetch('/lvl').then(r=>r.json()).then(d=>{
 $('vb').style.width=d.l[0]+'%';$('vm').style.width=d.l[1]+'%';$('vh').style.width=d.l[2]+'%';
 $('sl').textContent=d.n==1?'1 Slave verbunden':d.n+' Slaves verbunden';
 showMode(d.m)}).catch(()=>{}),300);
</script></body></html>)HTML";

// ---- Einstellungen ----
void markDirty() { dirty = true; dirtyAt = millis(); }

void loadSettings() {
  prefs.begin("sound2dmx", false);
  if (prefs.getBytesLength("s") == sizeof(S)) {
    prefs.getBytes("s", &S, sizeof(S));
    if (S.version != SETTINGS_VERSION) defaultSettings();
  } else {
    defaultSettings();
  }
  lastOnMode = (S.mode != M_OFF) ? S.mode : M_BEAT;
}

void saveSettingsIfNeeded() {
  if (dirty && millis() - dirtyAt > 2000) {   // erst speichern, wenn 2 s nichts mehr geändert wurde
    prefs.putBytes("s", &S, sizeof(S));
    dirty = false;
  }
}

// ---- Betriebsart per Taster / Slave-Befehl ----
void nextMode() {
  S.mode = (S.mode == M_OFF) ? lastOnMode : (S.mode + 1) % 4;   // Aus wird beim Durchschalten übersprungen
  lastOnMode = S.mode;
  markDirty();
}

void toggleOff() {
  if (S.mode == M_OFF) S.mode = lastOnMode;
  else { lastOnMode = S.mode; S.mode = M_OFF; }
  markDirty();
}

void runCommand(uint8_t cmd) {
  if (cmd == 1) nextMode();
  else if (cmd == 2) toggleOff();
}

// ---- Slaves verwalten ----
int countSlaves() {
  int n = 0;
  uint32_t now = millis();
  portENTER_CRITICAL(&slaveMux);
  for (int i = 0; i < MAX_SLAVES; i++)
    if (slaves[i].used && now - slaves[i].lastSeen < SLAVE_TIMEOUT_MS) n++;
  portEXIT_CRITICAL(&slaveMux);
  return n;
}

int activeSlaves(SlaveInfo *out) {
  int n = 0;
  uint32_t now = millis();
  portENTER_CRITICAL(&slaveMux);
  for (int i = 0; i < MAX_SLAVES; i++)
    if (slaves[i].used && now - slaves[i].lastSeen < SLAVE_TIMEOUT_MS) out[n++] = slaves[i];
  portEXIT_CRITICAL(&slaveMux);
  return n;
}

void masterHandleRx(const uint8_t *mac, const uint8_t *data, int len, int8_t rssi) {
  if (len < 3 || data[0] != MAGIC || data[1] != GROUP) return;

  // anderer Master in Hörweite?
  if (data[2] == PKT_LIGHT && len == sizeof(LightPacket)) {
    rivalMaster = macId(mac);
    return;
  }
  if (data[2] != PKT_HELLO || len != sizeof(HelloPacket)) return;
  const HelloPacket *h = (const HelloPacket *)data;

  uint32_t now = millis();
  portENTER_CRITICAL(&slaveMux);
  int slot = -1;
  for (int i = 0; i < MAX_SLAVES; i++)
    if (slaves[i].used && memcmp(slaves[i].mac, mac, 6) == 0) { slot = i; break; }

  bool isNew = (slot < 0);
  if (isNew) {
    for (int i = 0; i < MAX_SLAVES && slot < 0; i++)
      if (!slaves[i].used || now - slaves[i].lastSeen > SLAVE_TIMEOUT_MS) slot = i;
  }
  if (slot >= 0) {
    SlaveInfo &s = slaves[slot];
    if (isNew) {
      memcpy(s.mac, mac, 6);
      s.used = true;
      s.lastCmdSeq = h->cmdSeq;          // alte Befehle nach (Neu-)Verbindung nicht ausführen
    } else if (h->cmdSeq != s.lastCmdSeq) {
      s.lastCmdSeq = h->cmdSeq;
      if (h->cmd) pendingCmd = h->cmd;   // wird im loop() ausgeführt
    }
    s.lastSeen   = now;
    s.rssiMaster = rssi;
    s.rssiSlave  = h->rssi;
    s.rate       = h->rate;
  }
  portEXIT_CRITICAL(&slaveMux);
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void masterOnRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  masterHandleRx(info->src_addr, data, len, info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0);
}
#else
void masterOnRecv(const uint8_t *mac, const uint8_t *data, int len) { masterHandleRx(mac, data, len, 0); }
#endif

// ---- Webserver ----
void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleState() {
  char j[320];
  snprintf(j, sizeof(j),
           "{\"mode\":%u,\"dim\":%u,\"sm\":%u,\"ss\":%u,\"dc\":%u,\"sens\":%u,\"rel\":%u,\"uvm\":%u,"
           "\"r\":%u,\"g\":%u,\"b\":%u,\"uv\":%u,\"dm\":%u,\"dp\":%u,\"dh\":%u,\"dsp\":%u,"
           "\"wc\":%u,\"cur\":%u}",
           S.mode, S.dimmer, S.strobeMode, S.strobeSpeed, S.dimCurve, S.sens, S.rel, S.uvMusic,
           S.r, S.g, S.b, S.uv, S.devMode, S.devProg, S.devHue, S.devSpeed,
           S.wifiCh, wifiChannel);
  server.send(200, "application/json", j);
}

void handleLevels() {
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"l\":[%d,%d,%d],\"n\":%d,\"m\":%u}",
           (int)(lvlB * 100), (int)(lvlM * 100), (int)(lvlH * 100), countSlaves(), S.mode);
  server.send(200, "application/json", buf);
}

bool validCurve(int v) { return v == 10 || v == 30 || v == 50 || v == 70 || v == 90 || v == 200; }

void handleSet() {
  for (int i = 0; i < server.args(); i++) {
    String k = server.argName(i);
    int v = server.arg(i).toInt();
    if (k == "mode") {
      S.mode = constrain(v, 0, 4);
      if (S.mode != M_OFF) lastOnMode = S.mode;
    }
    else if (k == "dim")  S.dimmer      = constrain(v, 0, 255);
    else if (k == "sm")   S.strobeMode  = constrain(v, 0, 3);
    else if (k == "ss")   S.strobeSpeed = constrain(v, 0, 31);
    else if (k == "dc")   { if (validCurve(v)) S.dimCurve = v; }
    else if (k == "sens") S.sens        = constrain(v, 0, 100);
    else if (k == "rel")  S.rel         = constrain(v, 0, 100);
    else if (k == "uvm")  S.uvMusic     = v ? 1 : 0;
    else if (k == "uv")   S.uv          = constrain(v, 0, 255);
    else if (k == "dm")   S.devMode     = constrain(v, 0, 3);
    else if (k == "dp")   S.devProg     = constrain(v, 0, 15);
    else if (k == "dh")   S.devHue      = constrain(v, 0, 255);
    else if (k == "dsp")  S.devSpeed    = constrain(v, 0, 255);
    else if (k == "wc")   S.wifiCh      = constrain(v, 0, 13);
    else if (k == "color") {
      long c = strtol(server.arg(i).c_str(), NULL, 16);
      S.r = (c >> 16) & 0xFF; S.g = (c >> 8) & 0xFF; S.b = c & 0xFF;
    }
  }
  markDirty();
  server.send(200, "text/plain", "ok");
}

void handleRestart() {
  prefs.putBytes("s", &S, sizeof(S));
  dirty = false;
  server.send(200, "text/plain", "restart");
  delay(300);
  rtcRole = RTC_MASTER_MAGIC;   // nach Neustart über die Weboberfläche wieder Master
  ESP.restart();
}

// ---- OLED ----
void masterDisplay() {
  SlaveInfo list[MAX_SLAVES];
  int n = activeSlaves(list);

  display.clear();
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.drawString(0, 0, "MASTER");
  display.setTextAlignment(TEXT_ALIGN_RIGHT);
  display.drawString(128, 0, "Kanal " + String(wifiChannel));
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.drawString(0, 12, MODE_NAMES[S.mode]);

  display.setFont(ArialMT_Plain_16);
  if (n > 0) {
    display.fillCircle(6, 34, 5);
    display.drawString(16, 25, n == 1 ? "1 Slave OK" : String(n) + " Slaves OK");
  } else {
    display.drawCircle(6, 34, 5);
    display.drawString(16, 25, "Keine Slaves");
  }

  display.setFont(ArialMT_Plain_10);
  for (int i = 0; i < n && i < 2; i++) {
    char line[40];
    int8_t rssi = list[i].rssiMaster ? list[i].rssiMaster : list[i].rssiSlave;
    char rs[10];
    if (rssi) snprintf(rs, sizeof(rs), "%d dBm", rssi); else snprintf(rs, sizeof(rs), "-- dBm");
    snprintf(line, sizeof(line), "%04X  %s  %u/s%s", macId(list[i].mac), rs, list[i].rate,
             (i == 1 && n > 2) ? "  +" : "");
    display.drawString(0, 42 + i * 11, line);
  }
  display.display();
}

// ---- Audio / Effekt ----
float onePoleCoeff(float fc) { return 1.0f - expf(-2.0f * PI * fc / SAMPLE_RATE); }
// Mindestpegel, ab dem das Licht reagiert (Anteil vom Vollausschlag):
// Empfindlichkeit 0 -> 0,05 (ca. -26 dBFS, nur laute Musik), 50 -> 0,005 (-46 dBFS),
// 100 -> 0,0005 (-66 dBFS, reagiert schon auf leise Geräusche)
float noiseFloor() { return 0.05f * powf(0.01f, S.sens / 100.0f); }
float releaseCoeff() { return 0.30f - S.rel / 100.0f * 0.28f; }

// Die automatische Verstärkung hebt höchstens so weit an, dass ein Pegel von
// DYN_RANGE x Schwelle volle Helligkeit ergibt. Leise Geräusche knapp über der
// Schwelle bleiben dadurch dunkel bzw. glimmen nur schwach.
const float DYN_RANGE = 10.0f;   // = 20 dB

float processBand(Band &b, float rms) {
  float nf = noiseFloor();
  b.peak = max(rms, b.peak * PEAK_DECAY);
  if (b.peak < nf * DYN_RANGE) b.peak = nf * DYN_RANGE;
  float v = rms / b.peak;
  v = (v - THRESHOLD) / (1.0f - THRESHOLD);
  v = constrain(v, 0.0f, 1.0f);
  b.env += (v - b.env) * (v > b.env ? ATTACK : releaseCoeff());
  return b.env;
}

void hsvToRgb(float h, float v, uint8_t &r, uint8_t &g, uint8_t &b) {
  float i = floorf(h * 6.0f), f = h * 6.0f - i;
  float p = 0, q = v * (1 - f), t = v * f, R, G, B;
  switch ((int)i % 6) {
    case 0: R = v; G = t; B = p; break;
    case 1: R = q; G = v; B = p; break;
    case 2: R = p; G = v; B = t; break;
    case 3: R = p; G = q; B = v; break;
    case 4: R = t; G = p; B = v; break;
    default: R = v; G = p; B = q; break;
  }
  r = R * 255; g = G * 255; b = B * 255;
}

uint8_t level(float x) { return (uint8_t)(constrain(x, 0.0f, 1.0f) * 255); }

uint8_t strobeValue() {
  if (S.strobeMode == 0) return 255;
  return STROBE_BASE[S.strobeMode] + S.strobeSpeed;
}

void computeFixture(float vB, float vM, float vH) {
  memset(fixture, 0, NUM_CH);
  fixture[CH_STROBE] = strobeValue();
  fixture[CH_DIM]    = S.dimmer;
  fixture[CH_MODE]   = DEV_DIMMER_MODE;
  fixture[CH_CURVE]  = S.dimCurve;

  switch (S.mode) {
    case M_SPECTRUM:
      fixture[CH_R]  = level(vB);
      fixture[CH_G]  = level(vM);
      fixture[CH_B]  = level(vH);
      fixture[CH_UV] = S.uvMusic ? level(vH) : 0;
      break;

    case M_BEAT: {
      bassAvg += (vB - bassAvg) * 0.05f;
      uint32_t now = millis();
      if (vB > 0.3f && vB > bassAvg * BEAT_FACTOR && now - lastBeat > BEAT_HOLD_MS) {
        lastBeat = now;
        hue += 0.17f + random(0, 100) / 1000.0f;
        if (hue >= 1.0f) hue -= 1.0f;
      }
      uint8_t r, g, b;
      hsvToRgb(hue, 1.0f, r, g, b);
      float lv = max(vB, vM * 0.5f);
      fixture[CH_R]  = r * lv;
      fixture[CH_G]  = g * lv;
      fixture[CH_B]  = b * lv;
      fixture[CH_UV] = S.uvMusic ? level(vH) : 0;
      break;
    }

    case M_STATIC:
      fixture[CH_R]  = S.r;
      fixture[CH_G]  = S.g;
      fixture[CH_B]  = S.b;
      fixture[CH_UV] = S.uv;
      break;

    case M_DEVICE:
      fixture[CH_MODE]  = DEV_MODES[S.devMode];
      fixture[CH_PROG]  = (S.devMode == 0) ? S.devHue : S.devProg * 16;
      fixture[CH_SPEED] = S.devSpeed;
      break;

    case M_OFF:
    default:
      memset(fixture, 0, NUM_CH);   // Kanal 5 = 0 -> LED aus
      break;
  }
}

// ---- Setup ----
bool micRight = true;    // INMP441 liefert mit diesem Treiber meist rechts; wird automatisch umgeschaltet
uint8_t micSettle = 0;   // so viele Blöcke nach dem Start verwerfen (Einschwing-Störimpuls)

// Pegelanpassung und Filter zurücksetzen (nach Mikro-Start oder Kanalwechsel)
void resetAudio() {
  bass = Band(); mid = Band(); high = Band();
  lpDc = lp200 = lp2k = 0;
  bassAvg = 0;
  lvlB = lvlM = lvlH = 0;
  micSettle = 20;        // ~0,3 s
}

void setupI2S() {
  resetAudio();
  i2s_config_t cfg = {};
  cfg.mode                 = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  cfg.sample_rate          = SAMPLE_RATE;
  cfg.bits_per_sample      = I2S_BITS_PER_SAMPLE_32BIT;
  cfg.channel_format       = micRight ? I2S_CHANNEL_FMT_ONLY_RIGHT : I2S_CHANNEL_FMT_ONLY_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count        = 6;
  cfg.dma_buf_len          = BLOCK;
  cfg.use_apll             = false;

  i2s_pin_config_t pins = {};
  pins.mck_io_num   = I2S_PIN_NO_CHANGE;
  pins.bck_io_num   = PIN_I2S_SCK;
  pins.ws_io_num    = PIN_I2S_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num  = PIN_I2S_SD;

  i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pins);
}

// Liefert den am wenigsten belegten der Kanäle 1, 6 und 11.
// Findet der Scan schon ein Partylicht-WLAN, gibt es einen anderen Master -> 0.
uint8_t pickChannel() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  int n = WiFi.scanNetworks(false, true);
  float load[14] = { 0 };
  bool otherMaster = false;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == AP_SSID) { otherMaster = true; continue; }
    int ch = WiFi.channel(i);
    if (ch < 1 || ch > 13) continue;
    float w = max(1, WiFi.RSSI(i) + 100);   // -90 dBm -> 10, -40 dBm -> 60
    for (int k = 1; k <= 13; k++) {
      int d = abs(k - ch);
      if (d <= 4) load[k] += w * (5 - d) / 5.0f;
    }
    Serial.printf("  Netz \"%s\" Kanal %d, %d dBm\n", WiFi.SSID(i).c_str(), ch, WiFi.RSSI(i));
  }
  WiFi.scanDelete();
  if (otherMaster) return 0;

  const uint8_t candidates[3] = { 1, 6, 11 };
  uint8_t best = 1;
  for (uint8_t c : candidates) {
    Serial.printf("  Kanal %2u: Belastung %.0f\n", c, load[c]);
    if (load[c] < load[best]) best = c;
  }
  return best;
}

void masterSetup() {
  showMessage("Partylicht", "Master startet ...");
  loadSettings();
  aDc  = onePoleCoeff(50);   // Hochpass 50 Hz: filtert Lüfterbrummen und Tischvibrationen
  a200 = onePoleCoeff(200);
  a2k  = onePoleCoeff(2000);
  micRight = prefs.getBool("micR", true);
  setupI2S();

  if (S.wifiCh >= 1 && S.wifiCh <= 13) {
    wifiChannel = S.wifiCh;
    Serial.printf("WLAN-Kanal fest: %u\n", wifiChannel);
  } else {
    showMessage("Kanalsuche ...", "WLAN-Umgebung wird geprüft");
    Serial.println("Suche freien WLAN-Kanal ...");
    uint8_t ch = pickChannel();
    if (ch == 0) restartAs(ROLE_SLAVE, "anderer Master aktiv");
    wifiChannel = ch;
    Serial.printf("WLAN-Kanal automatisch: %u\n", wifiChannel);
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, wifiChannel);
  esp_wifi_set_ps(WIFI_PS_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW Init fehlgeschlagen");
    showMessage("Fehler", "ESP-NOW Init fehlgeschlagen");
    return;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;                // aktueller Kanal des Access Points
  peer.ifidx   = WIFI_IF_AP;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  esp_now_register_recv_cb(masterOnRecv);

  server.on("/",        handleRoot);
  server.on("/state",   handleState);
  server.on("/lvl",     handleLevels);
  server.on("/set",     handleSet);
  server.on("/restart", handleRestart);
  server.begin();

  Serial.printf("sound2dmx MASTER %04X – WLAN \"%s\" auf Kanal %u, http://%s\n",
                myId, AP_SSID, wifiChannel, WiFi.softAPIP().toString().c_str());
}

void masterLoop() {
  server.handleClient();
  saveSettingsIfNeeded();

  // ---- zweiter Master gehört? Der mit der kleineren Kennung gibt nach ----
  uint16_t rival = rivalMaster;
  if (rival) {
    rivalMaster = 0;
    if (rival > myId) {
      prefs.putBytes("s", &S, sizeof(S));
      restartAs(ROLE_SLAVE, "zweiter Master gefunden");
    }
  }

  // ---- Taster und Befehle der Slaves ----
  uint8_t btn = pollButton();
  if (btn == 1) nextMode();
  else if (btn == 2) toggleOff();
  if (pendingCmd) {
    uint8_t c = pendingCmd;
    pendingCmd = 0;
    runCommand(c);
  }

  // ---- Audio lesen ----
  size_t bytesRead = 0;
  i2s_read(I2S_NUM_0, i2sBuf, sizeof(i2sBuf), &bytesRead, pdMS_TO_TICKS(50));
  int n = bytesRead / sizeof(int32_t);

  // ---- Mikro-Diagnose: Rohwerte beobachten, bei toten Daten Kanal wechseln ----
  static int32_t  rawMin = INT32_MAX, rawMax = INT32_MIN;
  static uint32_t lastDiag = 0, deadSince = 0, readsInWindow = 0;
  static bool     micSaved = false;

  if (n > 0 && micSettle) {                        // Einschwingphase: Block verwerfen
    micSettle--;
    n = 0;
  }
  for (int i = 0; i < n; i++) {
    int32_t s = i2sBuf[i] >> 8;
    if (s < rawMin) rawMin = s;
    if (s > rawMax) rawMax = s;
  }
  if (n > 0) readsInWindow++;
  if (millis() - lastDiag >= 1000) {
    lastDiag = millis();
    bool dead = (readsInWindow == 0) || (rawMax - rawMin < 4);   // keine Daten oder konstanter Wert
    Serial.printf("Mikro (%s): %lu Blöcke/s, Rohwert %ld..%ld  Pegel B/M/H %.2f/%.2f/%.2f%s\n",
                  micRight ? "rechts" : "links", (unsigned long)readsInWindow,
                  (long)(readsInWindow ? rawMin : 0), (long)(readsInWindow ? rawMax : 0),
                  lvlB, lvlM, lvlH, dead ? "  <- KEINE DATEN" : "");
    if (dead) {
      if (!deadSince) deadSince = millis();
      if (millis() - deadSince >= 3000) {          // 3 s tot -> anderen Kanal probieren
        micRight = !micRight;
        Serial.printf("Mikro: wechsle auf %s Kanal\n", micRight ? "rechten" : "linken");
        i2s_driver_uninstall(I2S_NUM_0);
        setupI2S();
        deadSince = 0;
        micSaved = false;
      }
    } else {
      deadSince = 0;
      if (!micSaved) {                             // funktionierenden Kanal dauerhaft merken
        prefs.putBool("micR", micRight);
        micSaved = true;
      }
    }
    rawMin = INT32_MAX; rawMax = INT32_MIN; readsInWindow = 0;
  }

  if (n > 0) {
    float sB = 0, sM = 0, sH = 0;
    for (int i = 0; i < n; i++) {
      float x = (i2sBuf[i] >> 8) / 8388608.0f;
      lpDc += aDc * (x - lpDc);  x -= lpDc;
      lp200 += a200 * (x - lp200);
      lp2k  += a2k  * (x - lp2k);
      float b = lp200, m = lp2k - lp200, h = x - lp2k;
      sB += b * b; sM += m * m; sH += h * h;
    }
    lvlB = processBand(bass, sqrtf(sB / n));
    lvlM = processBand(mid,  sqrtf(sM / n));
    lvlH = processBand(high, sqrtf(sH / n));
  }

  computeFixture(lvlB, lvlM, lvlH);

  // ---- per Funk an alle Slaves (mit Bestätigung der bekannten Slaves) ----
  SlaveInfo list[MAX_SLAVES];
  int cnt = activeSlaves(list);

  LightPacket pkt = {};
  pkt.magic      = MAGIC;
  pkt.group      = GROUP;
  pkt.type       = PKT_LIGHT;
  pkt.seq        = txSeq++;
  pkt.mode       = S.mode;
  pkt.slaveCount = cnt;
  for (int i = 0; i < cnt; i++) pkt.ack[i] = macId(list[i].mac);
  memcpy(pkt.ch, fixture, NUM_CH);
  esp_now_send(BROADCAST, (uint8_t *)&pkt, sizeof(pkt));

  // ---- eigener Scheinwerfer per DMX ----
  sendDmx(fixture);

  // ---- OLED ----
  static uint32_t lastDisp = 0;
  if (millis() - lastDisp > 250) {
    lastDisp = millis();
    masterDisplay();
  }
}

// =====================================================================
// ===================== SLAVE =========================================
// =====================================================================

uint8_t failsafeValues[NUM_CH] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };   // alles 0 = LED aus
const uint32_t TIMEOUT_MS   = 1000;  // nach so langer Funkstille -> failsafeValues
const uint32_t RESCAN_MS    = 5000;  // ohne Master: alle 5 s Kanal neu suchen
const uint32_t DMX_FRAME_MS = 25;    // DMX-Wiederholrate (~40 Hz)
const uint32_t HELLO_MS     = 500;   // Lebenszeichen an den Master

portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;
uint8_t  rxValues[NUM_CH];
uint8_t  rxMode       = 0;
uint8_t  rxSlaveCount = 0;
bool     rxAcked      = false;        // Master hat diesen Slave bestätigt
int8_t   rxRssi       = 0;
volatile uint32_t lastRx   = 0;
volatile uint32_t rxCount  = 0;
volatile bool     haveData = false;

uint32_t lastScan    = 0;
uint32_t lastMasterAt = 0;            // letzter Kontakt zum Master (oder Startzeit)
uint32_t takeoverMs   = TAKEOVER_MS;  // inkl. MAC-abhängiger Zusatzzeit
uint8_t  rate        = 0;             // empfangene Pakete/s
uint8_t  cmdSeq      = 0;
uint8_t  cmd         = 0;
uint32_t cmdShownAt  = 0;

void slaveHandleRx(const uint8_t *data, int len, int8_t rssi) {
  if (len != sizeof(LightPacket)) return;
  const LightPacket *p = (const LightPacket *)data;
  if (p->magic != MAGIC || p->group != GROUP || p->type != PKT_LIGHT) return;

  bool acked = false;
  for (int i = 0; i < MAX_SLAVES && i < p->slaveCount; i++)
    if (p->ack[i] == myId) acked = true;

  portENTER_CRITICAL(&rxMux);
  memcpy(rxValues, p->ch, NUM_CH);
  rxMode       = p->mode;
  rxSlaveCount = p->slaveCount;
  rxAcked      = acked;
  if (rssi) rxRssi = rssi;
  lastRx   = millis();
  haveData = true;
  rxCount++;
  portEXIT_CRITICAL(&rxMux);
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void slaveOnRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  slaveHandleRx(data, len, info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0);
}
#else
void slaveOnRecv(const uint8_t *mac, const uint8_t *data, int len) { slaveHandleRx(data, len, 0); }
#endif

void sendHello() {
  HelloPacket h;
  h.magic  = MAGIC;
  h.group  = GROUP;
  h.type   = PKT_HELLO;
  h.cmdSeq = cmdSeq;
  h.cmd    = cmd;
  h.rate   = rate;
  portENTER_CRITICAL(&rxMux);
  h.rssi   = rxRssi;
  portEXIT_CRITICAL(&rxMux);
  esp_now_send(BROADCAST, (uint8_t *)&h, sizeof(h));
}

// Befehl an den Master: 1 = nächste Betriebsart, 2 = Aus/Ein
void sendCommand(uint8_t c) {
  cmd = c;
  cmdSeq++;
  cmdShownAt = millis();
  sendHello();               // sofort senden, die folgenden Lebenszeichen wiederholen ihn
}

int secondsToTakeover() {
  uint32_t waited = millis() - lastMasterAt;
  return waited >= takeoverMs ? 0 : (takeoverMs - waited + 999) / 1000;
}

void drawSlaveHeader() {
  char id[16];
  snprintf(id, sizeof(id), "SLAVE %04X", myId);
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.drawString(0, 0, id);
  display.setTextAlignment(TEXT_ALIGN_RIGHT);
  display.drawString(128, 0, "Kanal " + String(wifiChannel));
  display.setTextAlignment(TEXT_ALIGN_LEFT);
}

void showScanning() {
  display.clear();
  drawSlaveHeader();
  display.drawCircle(6, 22, 5);
  display.setFont(ArialMT_Plain_16);
  display.drawString(16, 13, "Suche Master");
  display.setFont(ArialMT_Plain_10);
  display.drawString(0, 36, "Selbst Master in " + String(secondsToTakeover()) + " s");
  display.drawString(0, 48, "Taste lang = sofort Master");
  display.display();
}

void slaveDisplay(bool alive) {
  uint8_t mode, slaveCount;
  bool    acked;
  int8_t  rssi;
  portENTER_CRITICAL(&rxMux);
  mode = rxMode; slaveCount = rxSlaveCount; acked = rxAcked; rssi = rxRssi;
  portEXIT_CRITICAL(&rxMux);

  display.clear();
  drawSlaveHeader();

  // Status: gefüllter Kreis = gegenseitig verbunden, halber Kreis = nur Empfang, leer = nichts
  display.setFont(ArialMT_Plain_16);
  if (alive && acked) {
    display.fillCircle(6, 22, 5);
    display.drawString(16, 13, "Verbunden");
  } else if (alive) {
    display.drawCircle(6, 22, 5);
    display.fillRect(1, 22, 11, 6);
    display.drawString(16, 13, "Nur Empfang");
  } else {
    display.drawCircle(6, 22, 5);
    display.drawString(16, 13, "Kein Master");
  }

  display.setFont(ArialMT_Plain_10);
  if (alive) {
    char line[40];
    if (rssi) snprintf(line, sizeof(line), "Master: %d dBm  %u/s", rssi, rate);
    else      snprintf(line, sizeof(line), "Master: %u Pakete/s", rate);
    display.drawString(0, 32, line);

    if (millis() - cmdShownAt < 1500 && cmdShownAt) {
      display.drawString(0, 43, cmd == 1 ? "> Nächste Betriebsart" : "> Aus/Ein");
    } else {
      display.drawString(0, 43, MODE_NAMES[mode < 5 ? mode : 4]);
    }
    snprintf(line, sizeof(line), acked ? "Master sieht %u Slave(s)" : "Warte auf Bestätigung", slaveCount);
    display.drawString(0, 54, line);
  } else {
    display.drawString(0, 32, "Licht aus, suche neu ...");
    display.drawString(0, 43, "Selbst Master in " + String(secondsToTakeover()) + " s");
    display.drawString(0, 54, "Taste lang = sofort Master");
  }
  display.display();
}

// Sucht das WLAN des Masters und stellt ESP-NOW auf dessen Kanal ein.
bool findMasterChannel() {
  sendDmx(failsafeValues);   // während des Scans definierter Zustand
  showScanning();
  Serial.printf("Suche \"%s\" ...\n", AP_SSID);
  int n = WiFi.scanNetworks(false, true);
  int bestRssi = -1000, bestCh = 0;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == AP_SSID && WiFi.RSSI(i) > bestRssi) {
      bestRssi = WiFi.RSSI(i);
      bestCh   = WiFi.channel(i);
    }
  }
  WiFi.scanDelete();

  if (bestCh > 0) {
    wifiChannel = bestCh;
    lastMasterAt = millis();  // Master existiert -> Übernahme-Uhr zurücksetzen
    Serial.printf("Master gefunden: Kanal %u, %d dBm\n", wifiChannel, bestRssi);
  } else {
    Serial.printf("Master nicht gefunden (Übernahme in %d s)\n", secondsToTakeover());
  }
  esp_wifi_set_channel(wifiChannel, WIFI_SECOND_CHAN_NONE);
  return bestCh > 0;
}

void slaveSetup() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW Init fehlgeschlagen");
    showMessage("Fehler", "ESP-NOW Init fehlgeschlagen");
    return;
  }
  esp_now_register_recv_cb(slaveOnRecv);

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;          // aktueller Kanal
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);

  takeoverMs   = TAKEOVER_MS + (myId % 10) * JITTER_MS;
  lastMasterAt = millis();
  Serial.printf("sound2dmx SLAVE %04X gestartet, Übernahme nach %lu s ohne Master\n",
                myId, (unsigned long)(takeoverMs / 1000));
  findMasterChannel();
  lastScan = millis();
}

void slaveLoop() {
  uint32_t now = millis();

  // ---- Taster: Befehl an den Master ----
  uint8_t btn = pollButton();
  bool masterSeen = haveData && (now - lastRx < TIMEOUT_MS);
  if (btn == 2 && !masterSeen) restartAs(ROLE_MASTER, "per Taster");
  if (btn) sendCommand(btn);   // 1 = nächste Betriebsart, 2 = Aus/Ein

  // ---- Lebenszeichen ----
  static uint32_t lastHello = 0;
  if (now - lastHello >= HELLO_MS) {
    lastHello = now;
    sendHello();
  }

  // ---- DMX ausgeben ----
  static uint32_t lastFrame = 0;
  if (now - lastFrame < DMX_FRAME_MS) { delay(1); return; }
  lastFrame = now;

  uint8_t values[NUM_CH];
  bool alive;
  portENTER_CRITICAL(&rxMux);
  alive = haveData && (now - lastRx < TIMEOUT_MS);
  memcpy(values, alive ? rxValues : failsafeValues, NUM_CH);
  portEXIT_CRITICAL(&rxMux);

  if (alive) lastMasterAt = now;
  sendDmx(values);

  // ---- Empfangsrate ----
  static uint32_t lastRate = 0, lastCount = 0;
  if (now - lastRate >= 1000) {
    uint32_t c = rxCount;
    rate = (uint8_t)min<uint32_t>(c - lastCount, 255);
    lastCount = c;
    lastRate = now;
    Serial.printf("%s | Kanal %u | %u Pakete/s\n",
                  alive ? (rxAcked ? "VERBUNDEN" : "NUR EMPFANG") : "KEIN MASTER", wifiChannel, rate);
  }

  // ---- OLED ----
  static uint32_t lastDisp = 0;
  if (now - lastDisp >= 250) {
    lastDisp = now;
    slaveDisplay(alive);
  }

  if (alive) return;

  // ---- Master zu lange weg? Letzter Scan, dann selbst übernehmen ----
  if (now - lastMasterAt >= takeoverMs) {
    if (!findMasterChannel()) restartAs(ROLE_MASTER, "kein Master gefunden");
    lastScan = millis();
    return;
  }

  // ---- sonst regelmäßig neu suchen ----
  if (now - lastScan > RESCAN_MS) {
    findMasterChannel();
    lastScan = millis();
  }
}

// =====================================================================
// ===================== Start =========================================
// =====================================================================

void setup() {
  Serial.begin(115200);
  Serial.printf("sound2dmx auf %s\n", BOARD_NAME);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  if (PIN_PRG >= 0) pinMode(PIN_PRG, INPUT_PULLUP);
  setupDisplay();
  setupDMX();

  WiFi.mode(WIFI_STA);
  uint8_t mac[6];
  WiFi.macAddress(mac);
  myId = macId(mac);

  // Rolle bestimmen
  bool wantMaster = (esp_reset_reason() == ESP_RST_SW && rtcRole == RTC_MASTER_MAGIC);
  rtcRole = 0;
  delay(50);
  if (digitalRead(PIN_BUTTON) == LOW) {   // Taster beim Einschalten gedrückt -> sofort Master
    wantMaster = true;
    showMessage("Master erzwungen", "Taster loslassen");
    while (digitalRead(PIN_BUTTON) == LOW) delay(10);
    delay(50);
  }

  role = wantMaster ? ROLE_MASTER : ROLE_SLAVE;
  if (role == ROLE_MASTER) masterSetup();
  else                     slaveSetup();
}

void loop() {
  if (role == ROLE_MASTER) masterLoop();
  else                     slaveLoop();
}
