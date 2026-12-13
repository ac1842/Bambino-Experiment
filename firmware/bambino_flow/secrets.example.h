// Copy this file to secrets.h (same folder) and fill in your own values.
// secrets.h is listed in .gitignore, so your passwords never end up on GitHub.
#pragma once

const char* WIFI_SSID = "YOUR_WIFI_NAME";      // 2.4 GHz network (the ESP32 can't use 5 GHz)
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
const char* OTA_PASS  = "bambino";             // password for uploading firmware over Wi-Fi

// Bluetooth scale: "" connects to the first supported scale it finds,
// or set your scale's address, e.g. "60:8a:10:xx:xx:xx"
const char* LUNAR_MAC = "";
