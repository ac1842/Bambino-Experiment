// Bambino Experiment - flow & pressure profiling controller for the Breville Bambino
// Project page and build guide: see README.md in the repository
//
// Board: ESP32S3 Dev Module | USB CDC On Boot: Disabled (UART port)
// Flash Size: 16MB | PSRAM: OPI PSRAM | Partition: 16M Flash (3MB APP/9.9MB FATFS)
// Libraries: Adafruit ADS1X15, Adafruit ILI9341, Adafruit GFX,
//            ESP32-BLEScale (v2.0+), NimBLE-Arduino (2.5+)
// Firmware version: 7.7  (history in CHANGELOG.md)
// Over-the-air updates: Tools > Port > "bambino at ..." (password from secrets.h)

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <BLEScale.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "driver/gpio.h"
#include "esp_task_wdt.h"
#include "esp_system.h"
#include "FFat.h"
#include <time.h>

// ---------- Wi-Fi / OTA / scale ----------
// Your Wi-Fi name and password, OTA password and scale address live in secrets.h
// (copy secrets.example.h to secrets.h and fill it in; secrets.h is never committed).
#include "secrets.h"
const char* AP_SSID   = "Bambino-Flow";       // fallback network if Wi-Fi fails
const char* AP_PASS   = "espresso123";      // its password (8+ characters)

// ---------- Pins ----------
const int PIN_SDA = 8, PIN_SCL = 9;
const int PIN_FLOW = 4, PIN_ZC = 5, PIN_PSM = 6;
const int PIN_NTC = 7;                 // thermistor (via 10k), S3 ADC1

// ---------- Calibration ----------
const float PULSES_PER_LITER = 2650.0;
const float V_ZERO = 0.483, DIVIDER = 1.5, V_PER_BAR = 0.25;
const float NTC_VSUP = 3.30, NTC_RFIXED = 22000.0, NTC_R0 = 53650.0;
const float NTC_T0 = 22.2, NTC_BETA = 3950.0;

// ---------- Control ----------
const int   MIN_POWER       = 10;
const float SHOT_START_FLOW = 1.5;    // ml/s for 0.5 s (standby noise is ~0.7)
const float SHOT_END_FLOW   = 0.3;
const float MAX_SHOT_SEC    = 120;
const int   MAX_PTS         = 16;

// ---------- Hot water / steam detection ----------
const float CLASSIFY_AT     = 5.0;    // s: decide the type at this point
const float PI_WIN_START    = 2.0;    // s: preinfusion window starts here
const float HOTWATER_FLOW   = 1.8;    // ml/s average in 2-5 s -> hot water
const float STEAM_TEMP      = 110.0;  // degC -> steam
const float PUCK_PRESSURE   = 2.0;    // bar after the surge that proves a puck (1 bar let a flush through)
const float PUCK_WAIT       = 5.0;    // s after preinfusion: no puck by then -> flush/steam
const float SURGE_FLOW      = 2.5;    // ml/s: board's full-power surge (shots/flushes; steam stays ~1.5)
const float FIRM_PRESSURE   = 4.0;    // bar: this much pressure = puck, whatever the flow

enum { MODE_STOCK = 0, MODE_MANUAL = 1, MODE_FLOW = 2, MODE_PRESSURE = 3 };
enum { TYPE_UNKNOWN = 0, TYPE_ESPRESSO = 1, TYPE_HOTWATER = 2, TYPE_STEAM = 3, TYPE_FLUSH = 4 };

struct Profile { float t[MAX_PTS], v[MAX_PTS]; int n = 0; String s; };
struct PIctl   { float kp, ki, integ; };
struct Pt      { float t, f, p, w, tf, tp; };   // one graph point for the display
struct RecPt   { int16_t t, f, p, w, pw, tf, tp; };  // one saved history point (scaled integers)

Adafruit_ADS1115 ads;
bool adsOk = false;
WebServer server(80);
Preferences prefs;
BLEScale scale(false);

// ---------- Settings (saved to flash) ----------
int   mode = MODE_STOCK;
int   manualPower = 100;
PIctl pidF = {8.0, 12.0, 100};     // flow loop:     % per ml/s
PIctl pidP = {5.0, 8.0, 100};      // pressure loop: % per bar
Profile profF, profP;
float pressureLimit = 9.0;         // bar, used in flow mode (0 = off)
float flowLimit     = 3.0;         // ml/s, used in pressure mode (0 = off)
float holdSec = 6.0, doseG = 18.0, targetWeightG = 0;
bool  autoDetect = true;

// ---------- Live state ----------
float flowS = 0, pressureBar = NAN, tempC = NAN;
float targetFlow = NAN, targetPress = NAN;
float weightG = NAN, cupFlow = NAN;
bool  shotActive = false, handedOff = false, weightAlert = false, limitActive = false;
int   shotType = TYPE_UNKNOWN;
bool  puckConfirmed = false;
float peakFlowW = 0, peakPressW = 0;   // peaks from 5 s on, for puck / steam decisions
float piFlowSum = 0; int piFlowN = 0;
uint32_t shotStartMs = 0;
float lastShotSec = 0;
int   aboveTicks = 0;
uint32_t belowMs = 0;
char  lastDecision[96] = "none yet";

// shot recording (saved to flash at the end of each espresso shot)
const int REC_MAX = 480;                 // 120 s at 4 points per second
RecPt rec[REC_MAX];
int   recN = 0;
bool  fsOk = false;
int   historyCount = 0;
const int HISTORY_KEEP = 1000;           // oldest shots are deleted beyond this

// pressure sampling (ADS1115 continuous mode)
float pSum = 0; int pN = 0, pZeroN = 0;
bool  adsCont = false;
bool  pressureFault = false;
uint32_t pressureRecoveries = 0;
int16_t  pLastRaw = 0;
uint32_t pLastChangeMs = 0, pLastGoodMs = 0;
uint32_t pSkipUntilUs = 0;

// ---------- Interrupt data ----------
portMUX_TYPE flowMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t flowPulses = 0;
volatile uint32_t pulseTimes[16];
volatile uint8_t  pulseIdx = 0;
volatile uint32_t lastFlowUs = 0;

volatile int      powerPct = 100;
volatile uint32_t zcCount = 0, lastZcUs = 0;
volatile bool     firstHalf = false;
volatile int      accum = 0;

void IRAM_ATTR onFlow() {
  uint32_t t = micros();
  if (t - lastFlowUs < 3000) return;
  portENTER_CRITICAL_ISR(&flowMux);
  lastFlowUs = t;
  pulseTimes[pulseIdx & 15] = t;
  pulseIdx++;
  flowPulses++;
  portEXIT_CRITICAL_ISR(&flowMux);
}

void IRAM_ATTR onZeroCross() {
  uint32_t now = micros();
  if (now - lastZcUs < 4000) return;
  lastZcUs = now;
  zcCount++;
  firstHalf = !firstHalf;
  if (firstHalf) {
    accum += powerPct;
    bool on = false;
    if (accum >= 100) { accum -= 100; on = true; }
    digitalWrite(PIN_PSM, on ? HIGH : LOW);
  }
}

// ---------- Scale task (core 0) ----------
void scaleTask(void*) {
  NimBLEDevice::init("");
  for (;;) {
    if (scale.manage(true, true, LUNAR_MAC))
      Serial.printf(">> scale connected: %s\n", scale.connected_name.c_str());
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------- Flow from pulse timing ----------
float measureFlow() {
  uint32_t times[16], count; uint8_t idx;
  portENTER_CRITICAL(&flowMux);
  for (int i = 0; i < 16; i++) times[i] = pulseTimes[i];
  idx = pulseIdx; count = flowPulses;
  portEXIT_CRITICAL(&flowMux);

  uint32_t now = micros();
  if (count < 2) return 0;
  uint32_t newest = times[(uint8_t)(idx - 1) & 15];
  if (now - newest > 1500000UL) return 0;

  int n = 0; uint32_t oldest = newest;
  for (int k = 1; k < 16 && k < (int)count; k++) {
    uint32_t ts = times[(uint8_t)(idx - 1 - k) & 15];
    if (now - ts > 1500000UL) break;
    oldest = ts; n = k;
    if (n >= 2 && now - ts > 600000UL) break;
  }
  if (n == 0 || newest == oldest) return 0;

  float pps = n * 1e6f / (float)(newest - oldest);
  float since = (float)(now - newest);
  if (since > 1e6f / pps) pps = 1e6f / since;
  return pps / PULSES_PER_LITER * 1000.0f;
}

// ---------- Pressure (continuous, non-blocking) ----------
void startPressureContinuous() {
  ads.startADCReading(ADS1X15_REG_CONFIG_MUX_SINGLE_0, true);
  adsCont = true;
  pSkipUntilUs = micros() + 3000;
  pSum = 0; pN = 0;
}

void samplePressure() {
  static uint32_t last = 0;
  uint32_t now = micros();
  if (!adsCont || now - last < 2000 || (int32_t)(now - pSkipUntilUs) < 0) return;
  last = now;
  int16_t raw = ads.getLastConversionResults();
  pSum += ads.computeVolts(raw);
  pN++;
  if (raw == 0) pZeroN++;
  if (raw != pLastRaw) { pLastRaw = raw; pLastChangeMs = millis(); }
}

// Re-initialise the I2C bus and the ADS1115 (at most once a second)
void recoverADS() {
  static uint32_t lastTry = 0;
  uint32_t nowMs = millis();
  if (nowMs - lastTry < 1000) return;
  lastTry = nowMs;
  pressureRecoveries++;
  if (pressureRecoveries <= 20 || pressureRecoveries % 60 == 0)
    Serial.printf(">> pressure sensor not responding - re-initialising ADS1115 (#%u)\n", pressureRecoveries);
  adsCont = false;
  Wire.end();
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  Wire.setTimeOut(20);
  adsOk = ads.begin(0x48);
  if (adsOk) {
    ads.setGain(GAIN_ONE);
    ads.setDataRate(RATE_ADS1115_860SPS);
    startPressureContinuous();
    pLastChangeMs = nowMs;
  }
}

// every 100 ms: average the samples, and check the reading is alive.
// Dead = every sample exactly 0, far below 0 bar, frozen for 5 s, or no samples for 0.5 s.
void updatePressure() {
  uint32_t nowMs = millis();
  bool bad = false;
  if (!adsOk) bad = true;
  else if (pN == 0) bad = (nowMs - pLastGoodMs > 500);
  else {
    float bar = ((pSum / pN) * DIVIDER - V_ZERO) / V_PER_BAR;
    if (pZeroN == pN || bar < -0.8 || nowMs - pLastChangeMs > 5000) bad = true;
    else {
      pressureBar = bar;
      pLastGoodMs = nowMs;
      if (pressureFault) { pressureFault = false; Serial.println(">> pressure sensor OK again"); }
    }
  }
  pSum = 0; pN = 0; pZeroN = 0;
  if (bad && nowMs - pLastGoodMs > 300) recoverADS();
  if (bad && nowMs - pLastGoodMs > 1500) { pressureFault = true; pressureBar = NAN; }
}

// ---------- Temperature (S3 ADC, non-blocking) ----------
// The Bambino board pulses the thermistor's supply, so we sample fast for 0.5 s
// and average only the "on" samples (upper half of the range).
const int NTC_N = 500;
uint16_t ntcBuf[NTC_N];
int      ntcCount = 0;

float ntcToC(float v) {
  if (v < 0.02 || v > NTC_VSUP - 0.02) return NAN;
  float r = NTC_RFIXED * (NTC_VSUP / v - 1.0);
  float invT = 1.0 / (NTC_T0 + 273.15) + log(r / NTC_R0) / NTC_BETA;
  return 1.0 / invT - 273.15;
}

void sampleTemp() {                    // call every loop: ~1 sample per ms
  static uint32_t lastUs = 0, windowStart = 0;
  uint32_t nowUs = micros();
  if (nowUs - lastUs < 1000) return;
  lastUs = nowUs;
  if (ntcCount == 0) windowStart = millis();
  if (ntcCount < NTC_N) ntcBuf[ntcCount++] = analogReadMilliVolts(PIN_NTC);

  if (millis() - windowStart >= 500 || ntcCount >= NTC_N) {
    uint16_t vmin = 65535, vmax = 0;
    for (int i = 0; i < ntcCount; i++) {
      if (ntcBuf[i] < vmin) vmin = ntcBuf[i];
      if (ntcBuf[i] > vmax) vmax = ntcBuf[i];
    }
    uint16_t mid = (vmin + vmax) / 2;
    uint32_t sum = 0; int k = 0;
    for (int i = 0; i < ntcCount; i++)
      if (vmax - vmin < 50 || ntcBuf[i] >= mid) { sum += ntcBuf[i]; k++; }
    if (k > 0) tempC = ntcToC(sum / (float)k / 1000.0);
    ntcCount = 0;
  }
}

// ---------- Scale ----------
void updateScale() {
  if (scale.isConnected() && scale.msSinceWeight() < 2000) weightG = scale.getWeight();
  else weightG = NAN;
}

void updateCupFlow() {
  static float w[5]; static bool v[5]; static int i = 0;
  w[i % 5] = weightG; v[i % 5] = !isnan(weightG); i++;
  if (i < 5) return;
  int newest = (i - 1) % 5, oldest = i % 5;
  if (v[newest] && v[oldest]) {
    float g = w[newest] - w[oldest];
    cupFlow = isnan(cupFlow) ? g : cupFlow + 0.5 * (g - cupFlow);
  } else cupFlow = NAN;
}

// ---------- Profiles ----------
bool parseProfile(Profile& p, const String& s, float vmax) {
  float t[MAX_PTS], f[MAX_PTS]; int n = 0, start = 0;
  while (start < (int)s.length()) {
    int comma = s.indexOf(',', start); if (comma < 0) comma = s.length();
    String item = s.substring(start, comma); item.trim();
    int colon = item.indexOf(':');
    if (colon < 0 || n >= MAX_PTS) return false;
    t[n] = item.substring(0, colon).toFloat();
    f[n] = item.substring(colon + 1).toFloat();
    if (f[n] < 0 || f[n] > vmax) return false;
    if (n > 0 && t[n] <= t[n - 1]) return false;
    n++; start = comma + 1;
  }
  if (n == 0) return false;
  for (int i = 0; i < n; i++) { p.t[i] = t[i]; p.v[i] = f[i]; }
  p.n = n; p.s = s;
  return true;
}

float profileAt(const Profile& p, float t) {
  if (t <= p.t[0]) return p.v[0];
  for (int i = 1; i < p.n; i++)
    if (t <= p.t[i]) {
      float a = (t - p.t[i - 1]) / (p.t[i] - p.t[i - 1]);
      return p.v[i - 1] + a * (p.v[i] - p.v[i - 1]);
    }
  return p.v[p.n - 1];
}

// ---------- PI helpers ----------
float piStep(PIctl& c, float err, float dt) {
  c.integ = constrain(c.integ + c.ki * err * dt, (float)MIN_POWER, 100.0f);
  return c.integ + c.kp * err;
}
void piTrack(PIctl& c, float out, float err) {
  c.integ = constrain(out - c.kp * err, (float)MIN_POWER, 100.0f);
}

float runHybrid(PIctl& mainC, float errMain, PIctl& limC, bool limOn, float errLim, float dt) {
  float out = piStep(mainC, errMain, dt);
  limitActive = false;
  if (limOn) {
    float outL = piStep(limC, errLim, dt);
    if (outL < out) { piTrack(mainC, outL, errMain); out = outL; limitActive = true; }
    else            { piTrack(limC, out, errLim); }
  }
  return out;
}

// ---------- Shot state + controller ----------
float shotSeconds() { return (millis() - shotStartMs) / 1000.0; }
float controlStart() { return max(holdSec, CLASSIFY_AT); }

const char* typeName(int t) {
  switch (t) {
    case TYPE_ESPRESSO: return "espresso";
    case TYPE_HOTWATER: return "hot water";
    case TYPE_STEAM:    return "steam";
    case TYPE_FLUSH:    return "flush";
    default:            return "unknown";
  }
}

void startShot() {
  shotActive = true; handedOff = false; weightAlert = false;
  shotStartMs = millis() - 500;        // flow had already run 0.5 s before the start was confirmed
  belowMs = 0;
  piFlowSum = 0; piFlowN = 0;
  shotType = TYPE_UNKNOWN;
  puckConfirmed = false;
  peakFlowW = 0; peakPressW = 0;
  recN = 0;
  scale.requestTare();
  Serial.printf(">> flow start (idle temp %.0f C)\n", tempC);
}


void endShot() {
  lastShotSec = shotSeconds() - belowMs / 1000.0;
  shotActive = false; aboveTicks = 0; limitActive = false;
  Serial.printf(">> %s end: %.1f s, %.1f g\n", typeName(shotType), lastShotSec, weightG);
  if (shotType == TYPE_ESPRESSO) saveShot();
}

// 0 idle, 1 preinfusion/hold, 2 controlled, 3 hot water, 4 steam, 5 flush
int phase() {
  if (!shotActive) return 0;
  if (shotType == TYPE_HOTWATER) return 3;
  if (shotType == TYPE_STEAM) return 4;
  if (shotType == TYPE_FLUSH) return 5;
  if (shotType == TYPE_ESPRESSO && puckConfirmed) return 2;
  return 1;
}

// after preinfusion: wait (pump at 100%) for pressure to prove there's a puck
// One decision point: while the pump is at 100% after preinfusion, wait for proof
// of a puck. Anything that never shows one stays stock and just gets a label.
void checkPuck() {
  if (!shotActive || shotType != TYPE_UNKNOWN) return;
  float st = shotSeconds();
  if (st >= CLASSIFY_AT) {
    if (flowS > peakFlowW) peakFlowW = flowS;
    if (!isnan(pressureBar) && pressureBar > peakPressW) peakPressW = pressureBar;
  }
  if (st < controlStart()) return;
  if (!autoDetect || isnan(pressureBar)) {
    shotType = TYPE_ESPRESSO; puckConfirmed = true; return;
  }

  // a puck shows as firm pressure, or as the full-power surge followed by pressure.
  // steam never surges and stays at ~1.5-3 bar; a flush surges but builds no pressure.
  bool firm  = peakPressW >= FIRM_PRESSURE;
  bool surge = peakFlowW >= SURGE_FLOW && pressureBar >= PUCK_PRESSURE;
  if (firm || surge) {
    shotType = TYPE_ESPRESSO; puckConfirmed = true;
    snprintf(lastDecision, sizeof lastDecision, "shot at %.1f s (peak %.1f ml/s, %.1f bar)",
             st, peakFlowW, max(pressureBar, peakPressW));
    Serial.printf(">> puck confirmed: %s - control on\n", lastDecision);
  } else if (st >= controlStart() + PUCK_WAIT) {
    // no puck: all of these stay stock, the rest only picks the label
    float avg25 = piFlowN ? piFlowSum / piFlowN : 0;   // no preinfusion -> hot water
    bool steamy = peakFlowW < SURGE_FLOW && !isnan(tempC) && tempC > STEAM_TEMP;
    if (avg25 > HOTWATER_FLOW) shotType = TYPE_HOTWATER;
    else if (steamy)           shotType = TYPE_STEAM;
    else                       shotType = TYPE_FLUSH;
    snprintf(lastDecision, sizeof lastDecision, "%s (peak %.1f ml/s, %.1f bar, %.0f C)",
             typeName(shotType), peakFlowW, peakPressW, tempC);
    Serial.printf(">> %s - staying stock\n", lastDecision);
  }
}

void controlTick(float dt) {
  flowS += 0.4 * (measureFlow() - flowS);

  if (!shotActive) {
    if (flowS > SHOT_START_FLOW) { if (++aboveTicks >= 5) startShot(); }
    else aboveTicks = 0;
  } else {
    if (flowS < SHOT_END_FLOW) belowMs += (uint32_t)(dt * 1000); else belowMs = 0;
    // the board's preinfusion can pause the pump for a couple of seconds, so before
    // the type is decided the shot only ends after 8 s of no flow (2 s afterwards)
    uint32_t quietLimit = (shotType == TYPE_UNKNOWN) ? 8000 : 2000;
    if (belowMs >= quietLimit || shotSeconds() > MAX_SHOT_SEC) endShot();
  }

  // record the 2-5 s flow (only used to label hot water)
  if (shotActive && shotType == TYPE_UNKNOWN) {
    float st = shotSeconds();
    if (st >= PI_WIN_START && st < CLASSIFY_AT) { piFlowSum += flowS; piFlowN++; }
  }
  checkPuck();

  if (shotActive && shotType == TYPE_ESPRESSO && targetWeightG > 0 &&
      !isnan(weightG) && weightG >= targetWeightG)
    weightAlert = true;

  int p = 100;                      // default: stock pump behavior
  targetFlow = NAN; targetPress = NAN;
  if (phase() != 2) limitActive = false;

  if (phase() == 2) {
    if (!handedOff) { handedOff = true; pidF.integ = 100; pidP.integ = 100; }
    float t = shotSeconds() - holdSec;
    bool pOk = !isnan(pressureBar);

    if (mode == MODE_MANUAL) {
      p = manualPower;
    } else if (mode == MODE_FLOW) {
      targetFlow = profileAt(profF, t);
      float out = runHybrid(pidF, targetFlow - flowS,
                            pidP, pOk && pressureLimit > 0,
                            pOk ? pressureLimit - pressureBar : 0, dt);
      p = constrain((int)lroundf(out), MIN_POWER, 100);
    } else if (mode == MODE_PRESSURE && pOk) {
      targetPress = profileAt(profP, t);
      float out = runHybrid(pidP, targetPress - pressureBar,
                            pidF, flowLimit > 0, flowLimit - flowS, dt);
      p = constrain((int)lroundf(out), MIN_POWER, 100);
    }
  }
  powerPct = p;
}


// ---------- Display (ILI9341, 320x240 landscape) ----------
const int TFT_CS = 10, TFT_MOSI = 11, TFT_SCK = 12, TFT_DC = 13, TFT_RST = 14, TFT_LED = 21;
Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
const uint32_t TFT_SPI_HZ = 20000000;    // display bus speed: lower it (e.g. 8000000) if the screen glitches

void softenDisplayPins() {               // weakest drive (~5 mA): softer edges, less ringing
  const gpio_num_t p[] = {GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14};
  for (gpio_num_t g : p) gpio_set_drive_capability(g, GPIO_DRIVE_CAP_0);
}

uint16_t C_BG, C_TILE, C_GRID, C_TEXT, C_MUTED, C_FLOW, C_PRESS, C_WEIGHT, C_TF, C_TP,
         C_IDLE, C_PRE, C_SHOT, C_PASS, C_ALERT, C_LIMIT;

// graph area
const int GX = 22, GY = 32, GW = 274, GH = 132;      // plot box: x 22..296, y 32..164
const int TILE_Y = 180, TILE_H = 58;

const int HMAX = 480;                                 // 120 s at 4 points per second
Pt hist[HMAX];
int histN = 0;
float graphXmax = 45;
bool dispShot = false, everShot = false, blink = false;
bool screenAsleep = false;
int  screenSleepMin = 10;                // saved setting, 0 = never sleep
uint32_t lastActivityMs = 0;
const char* activityWhy = "startup";
const char* wakeWhy = "startup";
uint32_t wakeMs = 0;
void noteActivity(const char* why) { lastActivityMs = millis(); activityWhy = why; }
String ipText;
char lastHdr[3][24];
char lastTile[4][24];
char lastLabel[4][24];

int gxOf(float t) { return GX + (int)(constrain(t / graphXmax, 0.0f, 1.0f) * GW); }
int gyOf(float v, float m) { return GY + GH - (int)(constrain(v / m, 0.0f, 1.0f) * GH); }

void drawGraphFrame() {
  tft.fillRect(0, GY - 6, 320, GH + 20, C_BG);
  tft.setTextSize(1);
  for (int i = 0; i <= 4; i++) {
    int y = GY + GH * i / 4;
    tft.drawFastHLine(GX, y, GW, C_GRID);
    tft.setTextColor(C_FLOW);  tft.setCursor(2, y - 3);       tft.print(8 - i * 2);
    tft.setTextColor(C_PRESS); tft.setCursor(GX + GW + 4, y - 3); tft.print(12 - i * 3);
  }
  tft.setTextColor(C_MUTED);
  for (int s = 0; s <= (int)graphXmax; s += 15) {
    int x = gxOf(s);
    tft.drawFastVLine(x, GY + GH, 3, C_GRID);
    tft.setCursor(x - (s >= 10 ? 5 : 2), GY + GH + 5); tft.print(s);
  }
  if (dispShot || histN > 0) {                         // dotted line: end of preinfusion
    int x = gxOf(holdSec);
    for (int y = GY; y < GY + GH; y += 4) tft.drawPixel(x, y, C_MUTED);
  }
  if (!everShot) {                                     // first boot: show where the app is
    tft.setTextColor(C_TEXT); tft.setTextSize(2);
    tft.setCursor(GX + 20, GY + 40); tft.print("bambino.local");
    tft.setTextSize(1); tft.setTextColor(C_MUTED);
    tft.setCursor(GX + 20, GY + 66); tft.print(ipText);
  }
}

void plotSegment(const Pt& a, const Pt& b, int i) {
  int x0 = gxOf(a.t), x1 = gxOf(b.t);
  if (i % 2 == 0) {                                    // dashed targets
    if (!isnan(a.tf) && !isnan(b.tf)) tft.drawLine(x0, gyOf(a.tf, 8), x1, gyOf(b.tf, 8), C_TF);
    if (!isnan(a.tp) && !isnan(b.tp)) tft.drawLine(x0, gyOf(a.tp, 12), x1, gyOf(b.tp, 12), C_TP);
  }
  if (!isnan(a.w) && !isnan(b.w))
    tft.drawLine(x0, gyOf(a.w, 60), x1, gyOf(b.w, 60), C_WEIGHT);
  if (!isnan(a.p) && !isnan(b.p)) {
    int y0 = gyOf(a.p, 12), y1 = gyOf(b.p, 12);
    tft.drawLine(x0, y0, x1, y1, C_PRESS); tft.drawLine(x0, y0 - 1, x1, y1 - 1, C_PRESS);
  }
  int y0 = gyOf(a.f, 8), y1 = gyOf(b.f, 8);
  tft.drawLine(x0, y0, x1, y1, C_FLOW); tft.drawLine(x0, y0 - 1, x1, y1 - 1, C_FLOW);
}

void redrawGraph() {
  drawGraphFrame();
  for (int i = 1; i < histN; i++) plotSegment(hist[i - 1], hist[i], i);
}

void appendPoint(const Pt& p) {
  if (histN >= HMAX) return;
  hist[histN++] = p;
  if (p.t > graphXmax) {                               // shot ran long: widen the time axis
    graphXmax = (graphXmax < 60) ? 60 : (graphXmax < 90 ? 90 : 120);
    redrawGraph();
  } else if (histN >= 2) {
    plotSegment(hist[histN - 2], hist[histN - 1], histN - 1);
  }
}

// draw text only when it changed (keeps the SPI bus quiet)
bool changed(char* cache, const char* now) {
  if (strcmp(cache, now) == 0) return false;
  strncpy(cache, now, 23); cache[23] = 0;
  return true;
}

void drawHeader(int ph) {
  static const char* names[] = {"IDLE", "PREINFUSION", "SHOT", "HOT WATER", "STEAM", "FLUSH"};
  char badge[16];
  uint16_t col;
  if (weightAlert) { strcpy(badge, blink ? "STOP!" : " "); col = C_ALERT; }
  else {
    strcpy(badge, names[ph]);
    col = ph == 0 ? C_IDLE : ph == 1 ? C_PRE : ph == 2 ? C_SHOT : C_PASS;
  }
  char key[24]; snprintf(key, sizeof key, "%s%u", badge, col);
  if (changed(lastHdr[0], key)) {
    tft.fillRoundRect(2, 2, 150, 24, 6, col);
    tft.setTextSize(2); tft.setTextColor(C_TEXT);
    tft.setCursor(2 + (150 - (int)strlen(badge) * 12) / 2, 7); tft.print(badge);
  }
  char t[16];
  float secs = shotActive ? shotSeconds() : lastShotSec;
  snprintf(t, sizeof t, "%5.1fs", secs);
  if (changed(lastHdr[1], t)) {
    tft.setTextSize(2); tft.setTextColor(C_TEXT, C_BG);
    tft.setCursor(160, 7); tft.print(t);
  }
  if (isnan(tempC)) strcpy(t, "  --C"); else snprintf(t, sizeof t, "%4.0fC", tempC);
  if (changed(lastHdr[2], t)) {
    tft.setTextSize(2); tft.setTextColor(C_TEXT, C_BG);
    tft.setCursor(255, 7); tft.print(t);
  }
}

void drawTileFrames() {
  for (int i = 0; i < 4; i++) tft.fillRoundRect(i * 80 + 2, TILE_Y, 76, TILE_H, 6, C_TILE);
  memset(lastTile, 0, sizeof lastTile);
  memset(lastLabel, 0, sizeof lastLabel);
}

void drawTile(int i, const char* label, const char* value, uint16_t col) {
  int x = i * 80 + 2;
  if (changed(lastLabel[i], label)) {
    tft.setTextSize(1); tft.setTextColor(C_MUTED, C_TILE);
    tft.setCursor(x + 6, TILE_Y + 6); tft.print("            ");
    tft.setCursor(x + 6, TILE_Y + 6); tft.print(label);
  }
  char key[12]; snprintf(key, sizeof key, "%s%c", value, col == C_LIMIT ? 'L' : 'n');
  if (changed(lastTile[i], key)) {
    tft.setTextSize(3); tft.setTextColor(col, C_TILE);
    tft.setCursor(x + 3, TILE_Y + 26); tft.print(value);
  }
}

void drawTiles() {
  char v[12], l[20];
  // flow, with the target in the label while a flow profile runs
  snprintf(v, sizeof v, "%4.1f", flowS);
  if (!isnan(targetFlow)) snprintf(l, sizeof l, "FLOW tgt %.1f", targetFlow); else strcpy(l, "FLOW ml/s");
  drawTile(0, l, v, C_FLOW);
  // pressure, with the target in the label while a pressure profile runs
  if (isnan(pressureBar)) strcpy(v, "  - "); else snprintf(v, sizeof v, "%4.1f", max(pressureBar, 0.0f));
  if (!isnan(targetPress)) snprintf(l, sizeof l, "BAR tgt %.1f", targetPress); else strcpy(l, pressureFault ? "PRESS fault" : "PRESS bar");
  drawTile(1, l, v, C_PRESS);
  // weight
  if (isnan(weightG)) strcpy(v, "  - ");
  else if (weightG >= 99.95 || weightG <= -9.95) snprintf(v, sizeof v, "%4.0f", weightG);
  else snprintf(v, sizeof v, "%4.1f", weightG);
  drawTile(2, scale.isConnected() ? "WEIGHT g" : "SCALE off", v, C_WEIGHT);
  // pump power (orange while a limit is in charge)
  snprintf(v, sizeof v, "%3d%%", (int)powerPct);
  drawTile(3, limitActive ? "PUMP limit" : "PUMP", v, limitActive ? C_LIMIT : C_TEXT);
}

void displayInit() {
  pinMode(TFT_LED, OUTPUT);
  digitalWrite(TFT_LED, HIGH);                        // backlight on
  SPI.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin(TFT_SPI_HZ);
  softenDisplayPins();
  tft.setRotation(1);
  C_BG = ILI9341_BLACK;            C_TEXT = ILI9341_WHITE;
  C_TILE = tft.color565(28, 28, 28);    C_GRID = tft.color565(55, 55, 55);
  C_MUTED = tft.color565(150, 150, 150);
  C_FLOW = tft.color565(74, 163, 255);  C_PRESS = tft.color565(230, 126, 34);
  C_WEIGHT = tft.color565(176, 124, 255);
  C_TF = tft.color565(156, 201, 255);   C_TP = tft.color565(245, 182, 122);
  C_IDLE = tft.color565(60, 60, 60);    C_PRE = tft.color565(45, 108, 223);
  C_SHOT = tft.color565(192, 57, 43);   C_PASS = tft.color565(22, 160, 133);
  C_ALERT = tft.color565(230, 126, 34); C_LIMIT = tft.color565(245, 166, 35);
  tft.fillScreen(C_BG);
  tft.setTextColor(C_TEXT); tft.setTextSize(3);
  tft.setCursor(40, 90);  tft.print("Bambino Flow");
  tft.setTextSize(2); tft.setTextColor(C_MUTED);
  tft.setCursor(40, 130); tft.print("connecting Wi-Fi...");
}

void displayReady() {                                 // after Wi-Fi: draw the main screen
  tft.begin(TFT_SPI_HZ);                              // re-init: Wi-Fi/BLE start-up can disturb it
  softenDisplayPins();
  tft.setRotation(1);
  tft.fillScreen(C_BG);
  memset(lastHdr, 0, sizeof lastHdr);
  drawGraphFrame();
  drawTileFrames();
  noteActivity("startup");
}

void screenSleep() {
  tft.sendCommand(ILI9341_DISPOFF);
  tft.sendCommand(ILI9341_SLPIN);                     // display chip low-power mode
  digitalWrite(TFT_LED, LOW);                         // backlight off
  screenAsleep = true;
  Serial.println(">> screen asleep");
}

// Full hardware reset + init + redraw. Safe whatever state the display is in,
// e.g. after electrical noise from the pump reset it (white screen).
void displayReinit() {
  tft.begin(TFT_SPI_HZ);
  softenDisplayPins();
  tft.setRotation(1);
  tft.fillScreen(C_BG);
  memset(lastHdr, 0, sizeof lastHdr);
  redrawGraph();                                      // last shot comes back too
  drawTileFrames();
}

void screenWake() {
  displayReinit();                                    // don't trust its state after sleeping
  digitalWrite(TFT_LED, HIGH);
  screenAsleep = false;
  wakeWhy = activityWhy; wakeMs = millis();
  Serial.printf(">> screen awake (%s)\n", wakeWhy);
}

void displayUpdate() {                                // every 250 ms
  int ph = phase();
  uint32_t now = millis();
  blink = !blink;

  // activity: any flow / shot, or the thermojet heating up quickly (machine in use)
  if (ph > 0) noteActivity("flow");
  static float tRef = NAN; static uint32_t tRefMs = 0;
  if (now - tRefMs >= 30000) { tRef = tempC; tRefMs = now; }
  if (!isnan(tempC) && !isnan(tRef) && tempC - tRef >= 3.0) { noteActivity("temperature rise"); tRef = tempC; }

  uint32_t idleMs = millis() - lastActivityMs;          // fresh millis(): never 'negative'
  bool wantSleep = screenSleepMin > 0 && idleMs > (uint32_t)screenSleepMin * 60000UL;
  if (wantSleep && !screenAsleep) screenSleep();
  if (!wantSleep && screenAsleep) screenWake();
  if (screenAsleep) return;

  if (ph > 0 && !dispShot) {                          // new shot: clear the graph
    dispShot = true; everShot = true;
    histN = 0; graphXmax = 45;
    redrawGraph();
  }
  // 1 s after any pump event ends (shot, hot water, steam, flush), re-init the display:
  // the pump switching off can upset it, and the graph is final by then anyway
  static int prevPh = 0; static uint32_t reinitAt = 0;
  if (prevPh > 0 && ph == 0) reinitAt = now + 1000;
  prevPh = ph;
  if (reinitAt && (int32_t)(now - reinitAt) >= 0) { reinitAt = 0; displayReinit(); }
  if (ph == 0) dispShot = false;
  if (dispShot) {
    Pt p = {shotSeconds(), flowS, pressureBar, weightG, targetFlow, targetPress};
    appendPoint(p);
  }
  drawHeader(ph);
  drawTiles();
}


// ---------- Shot history (FAT partition in flash) ----------
// /shots/index.txt : one line per shot  id|epoch|label|dose|yield|secs|peakBar|hold
// /shots/<id>.csv  : t,flow,p,w,power,tf,tp
const int16_t NIL = -32768;
int16_t q16(float v, float scale) {
  if (isnan(v)) return NIL;
  return (int16_t)lroundf(constrain(v * scale, -32000.0f, 32000.0f));
}

void recordPoint() {                     // every 250 ms
  if (!shotActive || recN >= REC_MAX) return;
  RecPt r = { q16(shotSeconds(), 10), q16(flowS, 100), q16(pressureBar, 100), q16(weightG, 10),
              (int16_t)powerPct, q16(targetFlow, 100), q16(targetPress, 100) };
  rec[recN++] = r;
}

void putVal(File& f, int16_t v, float scale, int dec) {
  if (v != NIL) f.print(v / scale, dec);
}

String shotLabel() {
  switch (mode) {
    case MODE_FLOW:     return "Flow " + profF.s;
    case MODE_PRESSURE: return "Pressure " + profP.s;
    case MODE_MANUAL:   return "Manual " + String(manualPower) + "%";
    default:            return "Stock";
  }
}

void countHistory() {
  historyCount = 0;
  File f = FFat.open("/shots/index.txt", FILE_READ);
  if (!f) return;
  while (f.available()) { if (f.read() == '\n') historyCount++; }
  f.close();
}

// rewrite the index without some lines (oldest `dropOldest` lines, or the one with id `dropId`)
void rewriteIndex(int dropOldest, uint32_t dropId) {
  File in = FFat.open("/shots/index.txt", FILE_READ);
  if (!in) return;
  File out = FFat.open("/shots/index.new", FILE_WRITE);
  if (!out) { in.close(); return; }
  int line = 0;
  while (in.available()) {
    String l = in.readStringUntil('\n');
    if (l.length() == 0) continue;
    uint32_t id = (uint32_t)l.substring(0, l.indexOf('|')).toInt();
    bool drop = (line < dropOldest) || (dropId && id == dropId);
    line++;
    if (drop) { FFat.remove("/shots/" + String(id) + ".csv"); continue; }
    out.print(l); out.print('\n');
    esp_task_wdt_reset();
  }
  in.close(); out.close();
  FFat.remove("/shots/index.txt");
  FFat.rename("/shots/index.new", "/shots/index.txt");
  countHistory();
}

void saveShot() {
  if (!fsOk || recN < 8) return;
  uint32_t id = prefs.getUInt("shotid", 1);
  prefs.putUInt("shotid", id + 1);

  File f = FFat.open("/shots/" + String(id) + ".csv", FILE_WRITE);
  if (!f) { Serial.println("!! could not save shot"); return; }
  f.print("t,flow,p,w,power,tf,tp\n");
  float peakP = 0, yieldG = NAN;
  for (int i = 0; i < recN; i++) {
    const RecPt& r = rec[i];
    putVal(f, r.t, 10, 1);    f.print(',');
    putVal(f, r.f, 100, 2);   f.print(',');
    putVal(f, r.p, 100, 2);   f.print(',');
    putVal(f, r.w, 10, 1);    f.print(',');
    f.print(r.pw);            f.print(',');
    putVal(f, r.tf, 100, 2);  f.print(',');
    putVal(f, r.tp, 100, 2);  f.print('\n');
    if (r.p != NIL && r.p / 100.0f > peakP) peakP = r.p / 100.0f;
    if (r.w != NIL) yieldG = r.w / 10.0f;
  }
  f.close();

  time_t nowT = time(nullptr);
  long epoch = (nowT > 1700000000) ? (long)nowT : 0;   // 0 = clock not set yet
  File ix = FFat.open("/shots/index.txt", FILE_APPEND);
  if (ix) {
    ix.printf("%lu|%ld|%s|%.1f|%s|%.1f|%.1f|%.1f\n", (unsigned long)id, epoch, shotLabel().c_str(),
              doseG, isnan(yieldG) ? "" : String(yieldG, 1).c_str(), lastShotSec, peakP, holdSec);
    ix.close();
  }
  historyCount++;
  Serial.printf(">> shot #%lu saved (%d points, %d shots stored)\n", (unsigned long)id, recN, historyCount);
  if (historyCount > HISTORY_KEEP + 20) rewriteIndex(historyCount - HISTORY_KEEP, 0);
}

void historyInit() {
  fsOk = FFat.begin(true);               // formats the partition the very first time
  if (!fsOk) { Serial.println("!! FFat mount failed - check Partition Scheme (16M Flash, 3MB APP/9.9MB FATFS)"); return; }
  if (!FFat.exists("/shots")) FFat.mkdir("/shots");
  countHistory();
  Serial.printf(">> history: %d shots stored, %u KB free\n", historyCount,
                (unsigned)((FFat.totalBytes() - FFat.usedBytes()) / 1024));
}

void handleHistory() {
  File f = FFat.open("/shots/index.txt", FILE_READ);
  if (!fsOk || !f) { server.send(200, "text/plain", ""); return; }
  server.streamFile(f, "text/plain");
  f.close();
}

void handleShot() {
  String id = server.arg("id");
  File f = FFat.open("/shots/" + String(id.toInt()) + ".csv", FILE_READ);
  if (!fsOk || !f) { server.send(404, "text/plain", "not found"); return; }
  if (server.hasArg("dl"))
    server.sendHeader("Content-Disposition", "attachment; filename=shot_" + id + ".csv");
  server.streamFile(f, "text/csv");
  f.close();
}

void handleHistoryDelete() {
  uint32_t id = server.arg("id").toInt();
  if (!fsOk || id == 0) { server.send(400, "text/plain", "bad id"); return; }
  rewriteIndex(0, id);
  server.send(200, "text/plain", "ok");
}

// ---------- Web page ----------
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="apple-mobile-web-app-capable" content="yes">
<title>Bambino Flow</title>
<style>
body{margin:0;font-family:-apple-system,Helvetica,sans-serif;background:#111;color:#eee}
.wrap{max-width:520px;margin:auto;padding:12px}
.hdr{display:flex;justify-content:space-between;align-items:center}
.badge{padding:4px 12px;border-radius:12px;background:#333;font-weight:600}
.badge.p1{background:#2d6cdf}.badge.p2{background:#c0392b}.badge.p3,.badge.p4,.badge.p5{background:#16a085}
.badge.al{background:#e67e22;animation:bl .8s infinite}@keyframes bl{50%{opacity:.35}}
.tiles{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin:10px 0}
.tile{background:#1c1c1c;border-radius:10px;padding:8px}
.v{font-size:22px;font-weight:700}.l{font-size:11px;color:#999}
canvas{width:100%;height:250px;background:#1a1a1a;border-radius:10px;display:block}
.leg{font-size:12px;margin:6px 0}.leg span{margin-right:10px}
.card{background:#1c1c1c;border-radius:10px;padding:10px;margin-top:10px}
h3{margin:4px 0 0;font-size:15px}
label{font-size:13px;color:#aaa;display:block;margin-top:10px}
input,select,button{font-size:16px;border-radius:8px;border:1px solid #444;background:#222;color:#eee;padding:8px;box-sizing:border-box;width:100%}
input[type=checkbox]{width:auto;margin-right:8px;transform:scale(1.3)}
button{background:#2d6cdf;border:none;margin-top:12px;font-weight:600}
.presets button{background:#333;width:auto;margin:6px 6px 0 0;padding:6px 10px;font-size:14px}
.row{display:flex;gap:8px}.row>div{flex:1}
.hrow{padding:9px 4px;border-bottom:1px solid #2a2a2a;font-size:13px;color:#ddd;cursor:pointer}
.hrow.sel{background:#263a5a;border-radius:6px}
#cmp{display:none;font-size:12px;color:#f5b67a;margin:4px 0}
</style></head><body><div class="wrap">
<div class="hdr"><h2 style="margin:6px 0">Bambino Flow</h2><span id="st" class="badge">IDLE</span></div>
<div class="l" id="sc">Scale: searching...</div>
<div class="tiles">
<div class="tile"><div class="v" id="flow">-</div><div class="l">flow ml/s</div></div>
<div class="tile"><div class="v" id="pr">-</div><div class="l">pressure bar</div></div>
<div class="tile"><div class="v" id="pw">-</div><div class="l" id="pwl">pump %</div></div>
<div class="tile"><div class="v" id="tgt">-</div><div class="l" id="tgl">target</div></div>
<div class="tile"><div class="v" id="w">-</div><div class="l">weight g</div></div>
<div class="tile"><div class="v" id="gps">-</div><div class="l">cup g/s</div></div>
<div class="tile"><div class="v" id="tm">-</div><div class="l">shot time s</div></div>
<div class="tile"><div class="v" id="tp">-</div><div class="l">temp &deg;C</div></div>
<div class="tile"><div class="v" id="ra">-</div><div class="l">ratio 1:x</div></div>
</div>
<canvas id="c"></canvas>
<div id="cmp">Comparing with a saved shot (faded lines) &middot; <a href="#" style="color:#9cc9ff" onclick="comp=null;draw();this.parentNode.style.display='none';return false">clear</a></div>
<div class="leg"><span style="color:#4aa3ff">&#9644; flow</span><span style="color:#e67e22">&#9644; pressure</span><span style="color:#b07cff">&#9644; weight</span><span style="color:#3a9d5d">&#9644; pump</span><span style="color:#aaa">- - targets</span></div>
<div class="l">left: flow 0-8 ml/s &middot; right: pressure 0-12 bar &middot; weight 0-60 g &middot; dotted line: end of preinfusion</div>

<div class="card">
<label>Mode</label>
<select id="mode">
<option value="0">Stock (pump 100%)</option>
<option value="1">Manual power</option>
<option value="2">Flow profile + pressure limit</option>
<option value="3">Pressure profile + flow limit</option>
</select>
<label>Manual power: <b id="mpv"></b>%</label>
<input type="range" id="mp" min="10" max="100" step="5" oninput="$('mpv').textContent=this.value" onchange="save()">
</div>

<div class="card"><h3>Flow profile</h3>
<label>After preinfusion (seconds:ml/s, ...)</label>
<input type="text" id="pf" autocapitalize="off" autocorrect="off">
<div class="presets">
<button onclick="preset('f','0:1.5')">Flat 1.5</button>
<button onclick="preset('f','0:2.5,20:1.5')">Declining</button>
<button onclick="preset('f','0:1.5,6:2.5')">Ramp up</button>
</div>
<label>Pressure limit bar (0 = off)</label><input type="number" id="plim" step="0.5">
</div>

<div class="card"><h3>Pressure profile</h3>
<label>After preinfusion (seconds:bar, ...)</label>
<input type="text" id="pp" autocapitalize="off" autocorrect="off">
<div class="presets">
<button onclick="preset('p','0:9')">Classic 9</button>
<button onclick="preset('p','0:3,2:9,8:9,30:4')">Lever</button>
<button onclick="preset('p','0:6')">Gentle 6</button>
</div>
<label>Flow limit ml/s (0 = off)</label><input type="number" id="flim" step="0.1">
</div>

<div class="card"><h3>Tuning &amp; shot</h3>
<div class="row"><div><label>Flow Kp</label><input type="number" id="kpf" step="0.5"></div>
<div><label>Flow Ki</label><input type="number" id="kif" step="0.5"></div></div>
<div class="row"><div><label>Press Kp</label><input type="number" id="kpp" step="0.5"></div>
<div><label>Press Ki</label><input type="number" id="kip" step="0.5"></div></div>
<div class="row"><div><label>Preinf. hold s</label><input type="number" id="hold" step="0.5"></div>
<div><label>Dose g</label><input type="number" id="dose" step="0.1"></div>
<div><label>Target out g</label><input type="number" id="tw" step="1"></div></div>
<div class="row"><div><label>Screen sleep, min (0 = never)</label><input type="number" id="ss" step="1"></div><div></div></div>
<label><input type="checkbox" id="auto">Auto-detect hot water &amp; steam (pump stays 100%)</label>
<button onclick="save()">Save</button>
<button style="background:#333" onclick="fetch('/set?tare=1')">Tare scale</button>
<div id="msg" class="l" style="margin-top:6px"></div>
</div>
<div class="card"><h3>Shot history</h3>
<div id="hlist" class="l" style="margin-top:6px">loading...</div>
<button style="background:#333" id="hmore" onclick="hShow+=20;renderH()">Show more</button>
<div id="hview" style="display:none;margin-top:12px">
<div id="hinfo" class="l" style="margin-bottom:6px"></div>
<canvas id="hc"></canvas>
<div class="row"><div><button onclick="compareSel()">Compare live</button></div>
<div><button style="background:#333" onclick="location.href='/shot?dl=1&id='+sel.id">CSV</button></div>
<div><button style="background:#7a2d22" onclick="delSel()">Delete</button></div></div>
</div></div>
<div class="l" id="diag" style="margin:14px 2px 20px"></div>
<div>
</div></div>
<script>
const $=id=>document.getElementById(id);
const F=['mode','pf','pp','plim','flim','kpf','kif','kpp','kip','hold','dose','tw','ss'];
const NAMES=['IDLE','PREINFUSION','SHOT','HOT WATER','STEAM','FLUSH'];
let pts=[],shot=0,hold=6,comp=null,hist=[],hShow=20,sel=null,selPts=null;
function f(x,d){return x==null?'-':x.toFixed(d)}
function preset(k,v){if(k=='f'){$('pf').value=v;$('mode').value=2}else{$('pp').value=v;$('mode').value=3}
 $('msg').textContent='Tap Save to apply';}
async function load(){const d=await (await fetch('/config')).json();
 for(const k of F)$(k).value=d[k];$('mp').value=d.power;$('mpv').textContent=d.power;
 $('auto').checked=d.auto==1;}
async function save(){const o={power:$('mp').value,auto:$('auto').checked?1:0};
 for(const k of F)o[k]=$(k).value;
 const r=await fetch('/set?'+new URLSearchParams(o));
 $('msg').textContent=r.ok?'Saved':'Error: '+await r.text();}
async function poll(){
 try{const d=await (await fetch('/data')).json();
  if(d.phase&&!shot)pts=[];
  if(!d.phase&&shot)setTimeout(loadH,1500);
  shot=d.phase>0;hold=d.hold;if(shot)pts.push(d);
  const b=$('st');
  if(d.alert){b.textContent='STOP!';b.className='badge al';}
  else{b.textContent=NAMES[d.phase];b.className='badge p'+d.phase;}
  $('sc').textContent=d.scale?'Scale: connected':'Scale: searching...';
  $('flow').textContent=f(d.flow,1);$('pr').textContent=f(d.p,1);
  $('pw').textContent=d.power;$('pwl').textContent=d.lim?'pump % (limit)':'pump %';
  if(d.tp!=null){$('tgt').textContent=f(d.tp,1);$('tgl').textContent='target bar';}
  else{$('tgt').textContent=f(d.tf,1);$('tgl').textContent='target ml/s';}
  $('w').textContent=f(d.w,1);$('gps').textContent=f(d.gps,1);
  $('tm').textContent=f(d.t,1);$('tp').textContent=f(d.temp,0);$('ra').textContent=f(d.ratio,1);
  const dur=s=>s<3600?Math.floor(s/60)+'m':Math.floor(s/3600)+'h '+Math.floor(s%3600/60)+'m';
  $('diag').textContent='Up '+dur(d.up)+' \u00b7 last restart: '+d.rr+' \u00b7 screen last woke: '+d.wk+
   ' ('+dur(d.wkago)+' ago) \u00b7 pressure recoveries: '+d.prec+(d.pfault?' \u00b7 PRESSURE SENSOR FAULT':'')+
   ' \u00b7 last decision: '+d.dec+' \u00b7 shots stored: '+(d.fs?d.hc:'storage unavailable');
  draw();}catch(e){}
 setTimeout(poll,250);}
function drawG(c,P,C,hd){
 const dpr=window.devicePixelRatio||1,W=c.clientWidth,H=c.clientHeight;
 c.width=W*dpr;c.height=H*dpr;const g=c.getContext('2d');g.scale(dpr,dpr);
 const L=24,R=26,T=8,B=18,w=W-L-R,h=H-T-B;
 const lt=a=>a&&a.length?a[a.length-1].t:0;
 const xm=Math.max(30,Math.ceil((Math.max(lt(P),lt(C))+1)/10)*10);
 const X=t=>L+t/xm*w,Y=(v,m)=>T+h-Math.min(Math.max(v/m,0),1)*h;
 g.font='10px sans-serif';g.lineWidth=1;
 for(let i=0;i<=4;i++){const y=T+h*i/4;g.strokeStyle='#333';g.beginPath();g.moveTo(L,y);g.lineTo(L+w,y);g.stroke();
  g.fillStyle='#4aa3ff';g.fillText(8-i*2,6,y+3);g.fillStyle='#e67e22';g.fillText(12-i*3,L+w+5,y+3);}
 g.fillStyle='#888';for(let s=0;s<=xm;s+=10)g.fillText(s,X(s)-4,H-5);
 if((P&&P.length)||(C&&C.length)){g.strokeStyle='#666';g.setLineDash([2,3]);g.beginPath();g.moveTo(X(hd),T);g.lineTo(X(hd),T+h);g.stroke();g.setLineDash([]);}
 function line(A,k,m,col,dash,wd){g.strokeStyle=col;g.lineWidth=wd;g.setLineDash(dash||[]);g.beginPath();let on=0;
  for(const p of A){const v=p[k];if(v==null){on=0;continue;}const x=X(p.t),y=Y(v,m);
   if(!on){g.moveTo(x,y);on=1}else g.lineTo(x,y);}g.stroke();g.setLineDash([]);}
 function set(A,wd){line(A,'power',100,'#3a9d5d',null,wd);line(A,'tf',8,'#9cc9ff',[5,4],wd);line(A,'tp',12,'#f5b67a',[5,4],wd);
  line(A,'w',60,'#b07cff',null,wd);line(A,'p',12,'#e67e22',null,wd);line(A,'flow',8,'#4aa3ff',null,wd);}
 if(C&&C.length){g.globalAlpha=0.3;set(C,2);g.globalAlpha=1;}
 if(P&&P.length)set(P,2);}
function draw(){drawG($('c'),pts,comp,hold);}
async function loadH(){try{const t=await (await fetch('/history')).text();
 hist=t.trim().split('\n').filter(l=>l.indexOf('|')>0).map(l=>{const a=l.split('|');
  return{id:+a[0],ep:+a[1],label:a[2],dose:+a[3],yld:a[4]===''?null:+a[4],secs:+a[5],pk:+a[6],hold:+a[7]};}).reverse();
 renderH();}catch(e){$('hlist').textContent='History unavailable';}}
function when(h){if(!h.ep)return 'Shot #'+h.id;const d=new Date(h.ep*1000);
 return d.toLocaleDateString([],{month:'short',day:'numeric'})+' '+d.toLocaleTimeString([],{hour:'numeric',minute:'2-digit'});}
function summary(h){const y=h.yld!=null?h.yld.toFixed(1)+' g':'-';
 const r=(h.yld!=null&&h.dose>0)?' (1:'+(h.yld/h.dose).toFixed(1)+')':'';
 return when(h)+' · '+h.label+' · '+h.dose.toFixed(1)+' → '+y+r+' · '+h.secs.toFixed(1)+' s · '+h.pk.toFixed(1)+' bar';}
function renderH(){const L=$('hlist');L.innerHTML='';
 if(!hist.length){L.textContent='No shots saved yet';$('hmore').style.display='none';return;}
 hist.slice(0,hShow).forEach(h=>{const r=document.createElement('div');
  r.className='hrow'+(sel&&sel.id==h.id?' sel':'');r.textContent=summary(h);r.onclick=()=>openH(h);L.appendChild(r);});
 $('hmore').style.display=hist.length>hShow?'block':'none';}
function parseCSV(t){const L=t.trim().split('\n');const k=L[0].split(',');
 return L.slice(1).map(l=>{const v=l.split(','),o={};k.forEach((n,i)=>o[n]=(v[i]===''||v[i]==null)?null:+v[i]);return o;});}
async function openH(h){sel=h;renderH();const t=await (await fetch('/shot?id='+h.id)).text();
 selPts=parseCSV(t);$('hview').style.display='block';$('hinfo').textContent=summary(h);drawG($('hc'),selPts,null,h.hold);}
function compareSel(){if(!selPts)return;comp=selPts;$('cmp').style.display='block';draw();window.scrollTo({top:0,behavior:'smooth'});}
async function delSel(){if(!sel||!confirm('Delete this shot?'))return;
 await fetch('/hdel?id='+sel.id);sel=null;selPts=null;$('hview').style.display='none';loadH();}
load();poll();loadH();
</script></body></html>
)rawliteral";

String resetReason = "unknown";
String resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software (update or restart)";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog (loop got stuck)";
    case ESP_RST_BROWNOUT: return "brownout (power dip)";
    case ESP_RST_EXT:      return "reset pin";
    default:               return "other";
  }
}

String num(float v, int dec) { return isnan(v) ? String("null") : String(v, dec); }

void handleRoot() { noteActivity("app opened"); server.send_P(200, "text/html", PAGE); }

void handleData() {
  float ratio = (doseG > 0 && !isnan(weightG)) ? weightG / doseG : NAN;
  String j = "{\"phase\":"; j += phase();
  j += ",\"t\":";      j += num(shotActive ? shotSeconds() : lastShotSec, 2);
  j += ",\"flow\":";   j += num(flowS, 2);
  j += ",\"p\":";      j += num(pressureBar, 2);
  j += ",\"tf\":";     j += num(targetFlow, 2);
  j += ",\"tp\":";     j += num(targetPress, 2);
  j += ",\"power\":";  j += (int)powerPct;
  j += ",\"lim\":";    j += limitActive ? 1 : 0;
  j += ",\"w\":";      j += num(weightG, 1);
  j += ",\"gps\":";    j += num(cupFlow, 2);
  j += ",\"ratio\":";  j += num(ratio, 2);
  j += ",\"temp\":";   j += num(tempC, 1);
  j += ",\"scale\":";  j += scale.isConnected() ? 1 : 0;
  j += ",\"alert\":";  j += weightAlert ? 1 : 0;
  j += ",\"hold\":";   j += num(holdSec, 1);
  j += ",\"up\":";     j += millis() / 1000;
  j += ",\"rr\":\"";  j += resetReason; j += "\"";
  j += ",\"wk\":\"";  j += wakeWhy; j += "\"";
  j += ",\"wkago\":";  j += (millis() - wakeMs) / 1000;
  j += ",\"prec\":";   j += pressureRecoveries;
  j += ",\"pfault\":"; j += pressureFault ? 1 : 0;
  j += ",\"dec\":\"";  j += lastDecision; j += "\"";
  j += ",\"fs\":";     j += fsOk ? 1 : 0;
  j += ",\"hc\":";     j += historyCount;
  j += "}";
  server.send(200, "application/json", j);
}

void handleConfig() {
  String j = "{\"mode\":"; j += mode;
  j += ",\"power\":"; j += manualPower;
  j += ",\"pf\":\"";  j += profF.s; j += "\"";
  j += ",\"pp\":\"";  j += profP.s; j += "\"";
  j += ",\"plim\":";  j += String(pressureLimit, 1);
  j += ",\"flim\":";  j += String(flowLimit, 1);
  j += ",\"kpf\":";   j += String(pidF.kp, 2);
  j += ",\"kif\":";   j += String(pidF.ki, 2);
  j += ",\"kpp\":";   j += String(pidP.kp, 2);
  j += ",\"kip\":";   j += String(pidP.ki, 2);
  j += ",\"hold\":";  j += String(holdSec, 1);
  j += ",\"dose\":";  j += String(doseG, 1);
  j += ",\"tw\":";    j += String(targetWeightG, 0);
  j += ",\"auto\":";  j += autoDetect ? 1 : 0;
  j += ",\"ss\":";    j += screenSleepMin;
  j += "}";
  server.send(200, "application/json", j);
}

float argF(const char* k, float lo, float hi) { return constrain(server.arg(k).toFloat(), lo, hi); }

void handleSet() {
  if (server.hasArg("tare")) { scale.requestTare(); server.send(200, "text/plain", "ok"); return; }

  if (server.hasArg("pf")) {
    Profile tmp;
    if (!parseProfile(tmp, server.arg("pf"), 8)) {
      server.send(400, "text/plain", "bad flow profile - e.g. 0:2.5,20:1.5 (max 8 ml/s)"); return;
    }
    profF = tmp; prefs.putString("pf", profF.s);
  }
  if (server.hasArg("pp")) {
    Profile tmp;
    if (!parseProfile(tmp, server.arg("pp"), 12)) {
      server.send(400, "text/plain", "bad pressure profile - e.g. 0:3,2:9,8:9,30:4 (max 12 bar)"); return;
    }
    profP = tmp; prefs.putString("pp", profP.s);
  }
  if (server.hasArg("mode"))  { mode = constrain(server.arg("mode").toInt(), 0, 3); prefs.putInt("mode", mode); }
  if (server.hasArg("power")) { manualPower = constrain(server.arg("power").toInt(), MIN_POWER, 100); prefs.putInt("mpow", manualPower); }
  if (server.hasArg("plim"))  { pressureLimit = argF("plim", 0, 12);  prefs.putFloat("plim", pressureLimit); }
  if (server.hasArg("flim"))  { flowLimit = argF("flim", 0, 8);       prefs.putFloat("flim", flowLimit); }
  if (server.hasArg("kpf"))   { pidF.kp = argF("kpf", 0, 100);        prefs.putFloat("kpf", pidF.kp); }
  if (server.hasArg("kif"))   { pidF.ki = argF("kif", 0, 100);        prefs.putFloat("kif", pidF.ki); }
  if (server.hasArg("kpp"))   { pidP.kp = argF("kpp", 0, 100);        prefs.putFloat("kpp", pidP.kp); }
  if (server.hasArg("kip"))   { pidP.ki = argF("kip", 0, 100);        prefs.putFloat("kip", pidP.ki); }
  if (server.hasArg("hold"))  { holdSec = argF("hold", 0, 20);        prefs.putFloat("hold", holdSec); }
  if (server.hasArg("dose"))  { doseG = argF("dose", 0, 30);          prefs.putFloat("dose", doseG); }
  if (server.hasArg("tw"))    { targetWeightG = argF("tw", 0, 100);   prefs.putFloat("tw", targetWeightG); }
  if (server.hasArg("auto"))  { autoDetect = server.arg("auto").toInt() != 0; prefs.putBool("auto", autoDetect); }
  if (server.hasArg("ss"))    { screenSleepMin = constrain(server.arg("ss").toInt(), 0, 240); prefs.putInt("ss", screenSleepMin); }
  noteActivity("settings saved");
  server.send(200, "text/plain", "ok");
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);
  delay(500);
  resetReason = resetReasonText();
  Serial.printf(">> last restart: %s\n", resetReason.c_str());
  displayInit();
  historyInit();

  pinMode(PIN_PSM, OUTPUT);
  digitalWrite(PIN_PSM, HIGH);
  pinMode(PIN_ZC, INPUT);
  pinMode(PIN_FLOW, INPUT_PULLUP);
  analogReadResolution(12);            // default attenuation: ~0-3.1 V range
  attachInterrupt(digitalPinToInterrupt(PIN_FLOW), onFlow, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_ZC), onZeroCross, RISING);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  Wire.setTimeOut(20);                 // I2C can't hang the loop
  adsOk = ads.begin(0x48);
  if (adsOk) {
    ads.setGain(GAIN_ONE);
    ads.setDataRate(RATE_ADS1115_860SPS);
    startPressureContinuous();
  } else Serial.println("!! ADS1115 not found");

  prefs.begin("bambino", false);
  mode          = prefs.getInt("mode", MODE_STOCK);
  manualPower   = prefs.getInt("mpow", 100);
  pidF.kp       = prefs.getFloat("kpf", prefs.getFloat("kp", 8.0));
  pidF.ki       = prefs.getFloat("kif", prefs.getFloat("ki", 12.0));
  pidP.kp       = prefs.getFloat("kpp", 5.0);
  pidP.ki       = prefs.getFloat("kip", 8.0);
  pressureLimit = prefs.getFloat("plim", 9.0);
  flowLimit     = prefs.getFloat("flim", 3.0);
  holdSec       = prefs.getFloat("hold", 6.0);
  doseG         = prefs.getFloat("dose", 18.0);
  targetWeightG = prefs.getFloat("tw", 0);
  autoDetect    = prefs.getBool("auto", true);
  screenSleepMin = prefs.getInt("ss", 10);
  if (!parseProfile(profF, prefs.getString("pf", prefs.getString("prof", "0:1.5")), 8)) parseProfile(profF, "0:1.5", 8);
  if (!parseProfile(profP, prefs.getString("pp", "0:3,2:9,8:9,30:4"), 12)) parseProfile(profP, "0:9", 12);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to Wi-Fi");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) { delay(250); Serial.print("."); }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\nConnected. Open http://bambino.local or http://%s\n", WiFi.localIP().toString().c_str());
    ipText = "or http://" + WiFi.localIP().toString();
    configTzTime("PST8PDT,M3.2.0,M11.1.0", "pool.ntp.org", "time.google.com");   // shot dates
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    Serial.printf("\nWi-Fi failed. Join '%s' (password %s) and open http://192.168.4.1\n", AP_SSID, AP_PASS);
    ipText = String("join ") + AP_SSID + ", then http://192.168.4.1";
  }

  ArduinoOTA.setHostname("bambino");
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.onStart([]() {
    powerPct = 100;
    digitalWrite(PIN_PSM, HIGH);
    Serial.println(">> OTA update starting");
  });
  ArduinoOTA.onProgress([](unsigned int, unsigned int) { esp_task_wdt_reset(); });
  ArduinoOTA.onEnd([]() { Serial.println(">> OTA done, rebooting"); });
  ArduinoOTA.onError([](ota_error_t e) { Serial.printf(">> OTA error %u\n", e); });
  ArduinoOTA.begin();
  MDNS.addService("http", "tcp", 80);

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/config", handleConfig);
  server.on("/set", handleSet);
  server.on("/history", handleHistory);
  server.on("/shot", handleShot);
  server.on("/hdel", handleHistoryDelete);
  server.begin();

  xTaskCreatePinnedToCore(scaleTask, "scale", 8192, nullptr, 1, nullptr, 0);
  displayReady();
  pLastGoodMs = pLastChangeMs = millis();

  // watchdog: restart automatically if the loop stops running for 5 s
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t wdt = { .timeout_ms = 5000, .idle_core_mask = 0, .trigger_panic = true };
  esp_task_wdt_reconfigure(&wdt);
#else
  esp_task_wdt_init(5, true);
#endif
  esp_task_wdt_add(NULL);
}

// ---------- Loop ----------
void loop() {
  esp_task_wdt_reset();
  ArduinoOTA.handle();
  server.handleClient();
  updateScale();
  if (adsOk) samplePressure();
  sampleTemp();

  static uint32_t lastCtrl = 0, lastPrint = 0, lastCup = 0, lastDisp = 0;
  uint32_t now = millis();

  if (now - lastCtrl >= 100) {
    float dt = (now - lastCtrl) / 1000.0;
    lastCtrl = now;
    updatePressure();
    controlTick(dt);
  }
  if (now - lastCup >= 250) { lastCup = now; updateCupFlow(); recordPoint(); }
  if (now - lastDisp >= 250) { lastDisp = now; displayUpdate(); }

  if (now - lastPrint >= 500) {
    lastPrint = now;
    Serial.printf("ph %d %s mode %d | pwr %3d%%%s | flow %4.2f/%4.2f | P %5.2f/%5.2f | W %5.1f | T %5.1f\n",
                  phase(), typeName(shotType), mode, (int)powerPct, limitActive ? " LIM" : "",
                  flowS, targetFlow, pressureBar, targetPress, weightG, tempC);
  }
}
