// Display wiring check: raises one display pin to 3.3 V at a time, 3 s each.
// Measure at the DISPLAY's header pins: the named pin should read 3.3 V, all others 0 V.
// Serial Monitor: 115200. The pump gate (GPIO 6) is held open so the machine runs stock.
const int  pins[]  = {10, 11, 12, 13, 14, 21};
const char* names[] = {"CS (GPIO 10)", "SDI/MOSI (GPIO 11)", "SCK (GPIO 12)",
                       "DC (GPIO 13)", "RESET (GPIO 14)", "LED (GPIO 21)"};
const int N = 6;

void setup() {
  Serial.begin(115200);
  pinMode(6, OUTPUT); digitalWrite(6, HIGH);
  for (int i = 0; i < N; i++) { pinMode(pins[i], OUTPUT); digitalWrite(pins[i], LOW); }
  delay(500);
  Serial.println("Pin toggle test: one pin HIGH (3.3 V) at a time, 3 s each");
}

void loop() {
  for (int i = 0; i < N; i++) {
    for (int j = 0; j < N; j++) digitalWrite(pins[j], LOW);
    digitalWrite(pins[i], HIGH);
    Serial.printf("HIGH now: %-20s  (all other display pins should be 0 V)\n", names[i]);
    delay(3000);
  }
}
