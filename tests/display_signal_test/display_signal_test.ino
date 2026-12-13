// Display signal-quality test (hardware SPI, softened pin edges).
// Phase A: Wi-Fi off at 40/20/10/4 MHz.  Phase B: the same with Wi-Fi on.
// Each step draws for 8 s. The background flips black/navy on purpose; a brief white
// screen at each step change is the display being reset. Anything else is a glitch.
#include <SPI.h>
#include <WiFi.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "driver/gpio.h"

const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

const int TFT_CS = 10, TFT_MOSI = 11, TFT_SCK = 12, TFT_DC = 13, TFT_RST = 14, TFT_LED = 21;
Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
const uint32_t speeds[] = {40000000, 20000000, 10000000, 4000000};

void softenPins() {                       // weakest drive: softer edges, less ringing
  const gpio_num_t p[] = {GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14};
  for (gpio_num_t g : p) gpio_set_drive_capability(g, GPIO_DRIVE_CAP_0);
}

void pattern(uint32_t hz, const char* radio) {
  tft.begin(hz);
  softenPins();
  tft.setRotation(1);
  unsigned mhz = hz / 1000000;
  Serial.printf("Now: %u MHz, %s\n", mhz, radio);
  uint32_t start = millis();
  int frame = 0;
  while (millis() - start < 8000) {
    tft.fillScreen((frame % 2) ? ILI9341_NAVY : ILI9341_BLACK);
    for (int x = 0; x < 320; x += 20) tft.drawLine(x, 0, 319 - x, 239, ILI9341_YELLOW);
    tft.fillRect(10, 10, 300, 50, ILI9341_DARKGREY);
    tft.setTextColor(ILI9341_WHITE);
    tft.setTextSize(3); tft.setCursor(20, 24);
    tft.printf("%u MHz %s", mhz, radio);
    tft.setTextSize(2); tft.setCursor(20, 205);
    tft.printf("frame %d", frame++);
    delay(300);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(6, OUTPUT); digitalWrite(6, HIGH);          // pump gate open: machine runs stock
  pinMode(TFT_LED, OUTPUT); digitalWrite(TFT_LED, HIGH);
  SPI.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  delay(500);
  Serial.println("=== Phase A: Wi-Fi OFF ===");
  for (uint32_t hz : speeds) pattern(hz, "no WiFi");
  Serial.println("=== Phase B: Wi-Fi ON ===");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) delay(250);
  for (uint32_t hz : speeds) pattern(hz, "WiFi ON");
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_GREEN); tft.setTextSize(3);
  tft.setCursor(60, 110); tft.print("TEST DONE");
}

void loop() {}
