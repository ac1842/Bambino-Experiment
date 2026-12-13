// ILI9341 health check: reads the controller's status registers, then cycles colours.
// Temporarily wire the display's SDO (MISO) pin to GPIO 16 (power off while wiring).
// Healthy is roughly: 0x94, 0x48, 0x05, 0x00 or 0x80, 0xC0 and the colours change.
// All 0x00 / 0xFF with correct wiring = dead controller or damaged flex cable.
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>

#define TFT_CS   10
#define TFT_MOSI 11
#define TFT_SCK  12
#define TFT_DC   13
#define TFT_RST  14
#define TFT_MISO 16
#define TFT_LED  21

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCK, TFT_RST, TFT_MISO);   // software SPI

void setup() {
  Serial.begin(115200);
  pinMode(6, OUTPUT); digitalWrite(6, HIGH);          // pump gate open: machine runs stock
  pinMode(TFT_LED, OUTPUT); digitalWrite(TFT_LED, HIGH);
  delay(500);
  tft.begin();
  Serial.printf("Power mode:      0x%02X\n", tft.readcommand8(ILI9341_RDMODE));
  Serial.printf("MADCTL:          0x%02X\n", tft.readcommand8(ILI9341_RDMADCTL));
  Serial.printf("Pixel format:    0x%02X\n", tft.readcommand8(ILI9341_RDPIXFMT));
  Serial.printf("Image format:    0x%02X\n", tft.readcommand8(ILI9341_RDIMGFMT));
  Serial.printf("Self diagnostic: 0x%02X\n", tft.readcommand8(ILI9341_RDSELFDIAG));
}

void loop() {
  const uint16_t cols[] = {ILI9341_RED, ILI9341_GREEN, ILI9341_BLUE, ILI9341_BLACK};
  const char* names[] = {"red", "green", "blue", "black"};
  for (int i = 0; i < 4; i++) {
    Serial.printf("Filling %s\n", names[i]);
    tft.fillScreen(cols[i]);
    delay(1500);
  }
}
