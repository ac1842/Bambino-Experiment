// Bambino controller bench test - ESP32-S3
// Board: ESP32S3 Dev Module | USB CDC On Boot: Disabled (UART port)
// Flash Size: 16MB | PSRAM: OPI PSRAM | Partition: 16M Flash (3MB APP/9.9MB FATFS)
// Serial Monitor: 115200 baud, line ending "Newline"
// Type 10-100 = pump power %, 0 = gate off, r = reset volume

#include <Wire.h>
#include <Adafruit_ADS1X15.h>

// ---- Pins ----
const int PIN_SDA  = 8;
const int PIN_SCL  = 9;
const int PIN_FLOW = 4;
const int PIN_ZC   = 5;
const int PIN_PSM  = 6;
const int PIN_NTC  = 7;           // thermistor via 10k

// ---- Calibration ----
const float PULSES_PER_LITER = 2650.0;
const float V_ZERO     = 0.483;   // sensor volts at 0 bar (measure yours)
const float DIVIDER    = 1.5;     // 10k / 20k divider
const float V_PER_BAR  = 0.25;
const float NTC_VSUP   = 3.30;
const float NTC_RFIXED = 22000.0;
const float NTC_R0     = 53650.0;
const float NTC_T0     = 22.2;    // degC
const float NTC_BETA   = 3950.0;
const int   MIN_POWER  = 10;

Adafruit_ADS1115 ads;
bool adsOk = false;

volatile uint32_t flowPulses = 0;
volatile int      powerPct   = 100;
volatile uint32_t zcCount    = 0;
volatile uint32_t lastZcUs   = 0;
volatile bool     firstHalf  = false;
volatile int      accum      = 0;

void IRAM_ATTR onFlow() { flowPulses++; }

void IRAM_ATTR onZeroCross() {
  uint32_t now = micros();
  if (now - lastZcUs < 4000) return;   // ignore double triggers
  lastZcUs = now;
  zcCount++;
  firstHalf = !firstHalf;
  if (firstHalf) {                      // decide once per full mains cycle
    accum += powerPct;
    bool on = false;
    if (accum >= 100) { accum -= 100; on = true; }
    digitalWrite(PIN_PSM, on ? HIGH : LOW);
  }
}

// Pressure: average A0 over 50 ms (smooths the vibe pump's pulses)
float readA0Volts() {
  uint32_t start = millis();
  float sum = 0; int n = 0;
  while (millis() - start < 50) {
    sum += ads.computeVolts(ads.readADC_SingleEnded(0));
    n++;
  }
  return n ? sum / n : 0;
}

// Temperature: the Bambino pulses the thermistor supply, so sample for
// 250 ms and average only the "on" samples (upper half of the range)
float readTempC() {
  const int N = 250;
  static uint16_t s[N];
  int n = 0;
  uint32_t start = millis();
  uint16_t vmin = 65535, vmax = 0;
  while (millis() - start < 250 && n < N) {
    uint16_t v = analogReadMilliVolts(PIN_NTC);
    s[n++] = v;
    if (v < vmin) vmin = v;
    if (v > vmax) vmax = v;
    delayMicroseconds(800);
  }
  uint16_t mid = (vmin + vmax) / 2;
  uint32_t sum = 0; int k = 0;
  for (int i = 0; i < n; i++)
    if (vmax - vmin < 50 || s[i] >= mid) { sum += s[i]; k++; }
  float v = k ? sum / (float)k / 1000.0 : 0;
  if (v < 0.02 || v > NTC_VSUP - 0.02) return NAN;   // no excitation / open
  float rNtc = NTC_RFIXED * (NTC_VSUP / v - 1.0);
  float invT = 1.0 / (NTC_T0 + 273.15) + log(rNtc / NTC_R0) / NTC_BETA;
  return 1.0 / invT - 273.15;
}

void handleSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;
  if (line == "r") {
    noInterrupts(); flowPulses = 0; interrupts();
    Serial.println(">> volume reset");
    return;
  }
  int p = line.toInt();
  if (p <= 0) {
    p = 0;
    Serial.println(">> power 0: pump blocked (Bambino may show an error)");
  } else {
    p = constrain(p, MIN_POWER, 100);
    Serial.printf(">> power %d%%\n", p);
  }
  powerPct = p;
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(PIN_PSM, OUTPUT);
  digitalWrite(PIN_PSM, HIGH);          // stock behavior until told otherwise
  pinMode(PIN_ZC, INPUT);
  pinMode(PIN_FLOW, INPUT_PULLUP);
  analogReadResolution(12);

  attachInterrupt(digitalPinToInterrupt(PIN_FLOW), onFlow, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_ZC), onZeroCross, RISING);

  Wire.begin(PIN_SDA, PIN_SCL);
  adsOk = ads.begin(0x48);
  if (adsOk) {
    ads.setGain(GAIN_ONE);                     // +/-4.096 V range
    ads.setDataRate(RATE_ADS1115_860SPS);
    Serial.println("ADS1115 found at 0x48");
  } else {
    Serial.println("!! ADS1115 NOT found - check SDA 8, SCL 9, VDD, GND, ADDR");
  }
  Serial.println("Type 10-100 for pump power, 0 = off, r = reset volume");
}

void loop() {
  handleSerial();

  static uint32_t lastPrint = 0, lastTemp = 0;
  static uint32_t lastPulses = 0, lastZc = 0;
  static float tempC = NAN;

  uint32_t now = millis();

  if (now - lastTemp >= 2000) {
    lastTemp = now;
    tempC = readTempC();
  }

  if (now - lastPrint >= 500) {
    float dt = (now - lastPrint) / 1000.0;
    lastPrint = now;

    noInterrupts();
    uint32_t pulses = flowPulses;
    uint32_t zc = zcCount;
    interrupts();

    float flowMlS = (pulses - lastPulses) / PULSES_PER_LITER * 1000.0 / dt;
    float volMl   = pulses / PULSES_PER_LITER * 1000.0;
    float zcRate  = (zc - lastZc) / dt;
    lastPulses = pulses;
    lastZc = zc;

    float a0 = NAN, bar = NAN;
    if (adsOk) {
      a0  = readA0Volts();
      bar = (a0 * DIVIDER - V_ZERO) / V_PER_BAR;
    }

    Serial.printf("pwr %3d%% | ZC %3.0f/s | flow %4.1f ml/s | vol %5.1f ml | "
                  "P %5.2f bar (A0 %.3f V) | T %5.1f C\n",
                  (int)powerPct, zcRate, flowMlS, volMl, bar, a0, tempC);
  }
}
