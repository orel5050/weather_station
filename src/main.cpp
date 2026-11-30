/*
 * Weather Station - ESP32 + OLED 0.96" (SSD1306) + push button
 * ------------------------------------------------------------
 * - Connects to WiFi
 * - Reads current weather from Open-Meteo (free, no API key)
 * - Shows city, temperature, description, humidity, wind
 * - Draws a small icon according to the weather
 * - Button press -> next city / country
 * - Auto refresh every 10 minutes
 *
 * Wiring (only the side with GPIO21/GPIO22 goes into the breadboard):
 *   OLED VCC -> 3V3
 *   OLED GND -> GND
 *   OLED SDA -> GPIO21
 *   OLED SCL -> GPIO22
 *   Button   -> GPIO18  and  GND   (internal pull-up, no resistor needed)
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// WIFI_SSID / WIFI_PASS live in src/secrets.h (copy secrets.h.example)
#include "secrets.h"

#define SDA_PIN     21
#define SCL_PIN     22
#define BUTTON_PIN  18
#define OLED_ADDR   0x3C      // board says 0x78 = 0x3C in 7-bit
#define SCREEN_W    128
#define SCREEN_H    64

const unsigned long REFRESH_MS  = 10UL * 60UL * 1000UL;  // 10 minutes
const unsigned long DEBOUNCE_MS = 50;

Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

// ---------- Cities ----------
struct City {
  const char* name;
  const char* country;
  float lat;
  float lon;
};

const City cities[] = {
  {"Haifa",       "Israel",    32.794f,   34.989f},
  {"Tel Aviv",    "Israel",    32.085f,   34.782f},
  {"Jerusalem",   "Israel",    31.769f,   35.216f},
  {"Eilat",       "Israel",    29.558f,   34.952f},
  {"London",      "UK",        51.507f,   -0.128f},
  {"Paris",       "France",    48.857f,    2.352f},
  {"New York",    "USA",       40.713f,  -74.006f},
  {"Tokyo",       "Japan",     35.690f,  139.692f},
  {"Reykjavik",   "Iceland",   64.147f,  -21.942f},
  {"Dubai",       "UAE",       25.205f,   55.271f},
  {"Sydney",      "Australia",-33.869f,  151.209f},
};
const int CITY_COUNT = sizeof(cities) / sizeof(cities[0]);
int cityIndex = 0;

// ---------- Weather data ----------
struct Weather {
  float temp;
  int   humidity;
  float wind;
  int   code;
  bool  isDay;
  bool  valid;
};
Weather current = {0, 0, 0, 0, true, false};

enum Icon { ICON_CLEAR, ICON_PARTLY, ICON_CLOUDY, ICON_FOG,
            ICON_DRIZZLE, ICON_RAIN, ICON_SNOW, ICON_THUNDER };

// WMO weather code -> icon
Icon iconFromCode(int c) {
  if (c == 0) return ICON_CLEAR;
  if (c == 1 || c == 2) return ICON_PARTLY;
  if (c == 3) return ICON_CLOUDY;
  if (c == 45 || c == 48) return ICON_FOG;
  if (c >= 51 && c <= 57) return ICON_DRIZZLE;
  if ((c >= 61 && c <= 67) || (c >= 80 && c <= 82)) return ICON_RAIN;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return ICON_SNOW;
  if (c >= 95) return ICON_THUNDER;
  return ICON_CLOUDY;
}

const char* textFromIcon(Icon i, bool isDay) {
  switch (i) {
    case ICON_CLEAR:   return isDay ? "Sunny" : "Clear";
    case ICON_PARTLY:  return "Partly cloudy";
    case ICON_CLOUDY:  return "Cloudy";
    case ICON_FOG:     return "Fog";
    case ICON_DRIZZLE: return "Drizzle";
    case ICON_RAIN:    return "Rain";
    case ICON_SNOW:    return "Snow";
    case ICON_THUNDER: return "Thunderstorm";
  }
  return "?";
}

// ---------- Drawing helpers ----------
void drawSun(int cx, int cy, int r) {
  display.fillCircle(cx, cy, r, SSD1306_WHITE);
  for (int a = 0; a < 360; a += 45) {
    float rad = a * DEG_TO_RAD;
    int x1 = cx + cos(rad) * (r + 3);
    int y1 = cy + sin(rad) * (r + 3);
    int x2 = cx + cos(rad) * (r + 7);
    int y2 = cy + sin(rad) * (r + 7);
    display.drawLine(x1, y1, x2, y2, SSD1306_WHITE);
  }
}

void drawMoon(int cx, int cy) {
  display.fillCircle(cx, cy, 10, SSD1306_WHITE);
  display.fillCircle(cx + 5, cy - 4, 9, SSD1306_BLACK);
}

// grow > 0 draws a bigger shape (used in black as an outline/mask)
void drawCloud(int cx, int cy, uint16_t color, int grow = 0) {
  display.fillCircle(cx - 8, cy + 1, 6 + grow, color);
  display.fillCircle(cx + 1, cy - 4, 8 + grow, color);
  display.fillCircle(cx + 10, cy + 1, 6 + grow, color);
  display.fillRoundRect(cx - 14 - grow, cy, 30 + 2 * grow, 9 + grow, 4, color);
}

void drawIcon(Icon icon, bool isDay, int cx, int cy) {
  switch (icon) {
    case ICON_CLEAR:
      if (isDay) drawSun(cx, cy, 8); else drawMoon(cx, cy);
      break;

    case ICON_PARTLY:
      if (isDay) drawSun(cx - 6, cy - 7, 6); else drawMoon(cx - 5, cy - 7);
      drawCloud(cx + 2, cy + 4, SSD1306_BLACK, 2);   // mask
      drawCloud(cx + 2, cy + 4, SSD1306_WHITE);
      break;

    case ICON_CLOUDY:
      drawCloud(cx - 4, cy - 4, SSD1306_WHITE);
      drawCloud(cx + 4, cy + 5, SSD1306_BLACK, 2);
      drawCloud(cx + 4, cy + 5, SSD1306_WHITE);
      break;

    case ICON_FOG:
      drawCloud(cx, cy - 6, SSD1306_WHITE);
      for (int i = 0; i < 3; i++)
        display.drawFastHLine(cx - 14 + (i % 2) * 4, cy + 8 + i * 4, 26, SSD1306_WHITE);
      break;

    case ICON_DRIZZLE:
      drawCloud(cx, cy - 6, SSD1306_WHITE);
      for (int i = 0; i < 3; i++)
        display.drawPixel(cx - 8 + i * 8, cy + 10 + (i % 2) * 3, SSD1306_WHITE),
        display.drawPixel(cx - 8 + i * 8, cy + 11 + (i % 2) * 3, SSD1306_WHITE);
      break;

    case ICON_RAIN:
      drawCloud(cx, cy - 6, SSD1306_WHITE);
      for (int i = 0; i < 4; i++) {
        int x = cx - 10 + i * 7;
        display.drawLine(x, cy + 8, x - 3, cy + 15, SSD1306_WHITE);
      }
      break;

    case ICON_SNOW:
      drawCloud(cx, cy - 6, SSD1306_WHITE);
      for (int i = 0; i < 3; i++) {
        int x = cx - 9 + i * 9;
        int y = cy + 12 + (i % 2) * 3;
        display.drawLine(x - 2, y, x + 2, y, SSD1306_WHITE);
        display.drawLine(x, y - 2, x, y + 2, SSD1306_WHITE);
        display.drawPixel(x - 1, y - 1, SSD1306_WHITE);
        display.drawPixel(x + 1, y + 1, SSD1306_WHITE);
        display.drawPixel(x + 1, y - 1, SSD1306_WHITE);
        display.drawPixel(x - 1, y + 1, SSD1306_WHITE);
      }
      break;

    case ICON_THUNDER:
      drawCloud(cx, cy - 7, SSD1306_WHITE);
      // lightning bolt
      display.fillTriangle(cx + 1, cy + 3, cx - 5, cy + 11, cx + 1, cy + 11, SSD1306_WHITE);
      display.fillTriangle(cx - 1, cy + 9, cx + 5, cy + 9, cx - 3, cy + 18, SSD1306_WHITE);
      break;
  }
}

// ---------- Screens ----------
void showMessage(const char* line1, const char* line2 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 20);
  display.println(line1);
  display.setCursor(0, 34);
  display.println(line2);
  display.display();
}

void showWeather() {
  const City& c = cities[cityIndex];
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  // Header: city + country
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(c.name);
  display.print(", ");
  display.print(c.country);
  display.drawFastHLine(0, 10, SCREEN_W, SSD1306_WHITE);

  if (!current.valid) {
    display.setCursor(0, 28);
    display.print("No data :(");
    display.setCursor(0, 40);
    display.print("Press to retry");
    display.display();
    return;
  }

  Icon icon = iconFromCode(current.code);
  drawIcon(icon, current.isDay, 20, 36);

  // Temperature (big)
  display.setTextSize(2);
  display.setCursor(46, 16);
  display.print(current.temp, 1);
  display.setTextSize(1);
  display.print((char)247);   // degree symbol in the default font
  display.print("C");

  // Description
  display.setCursor(46, 36);
  display.print(textFromIcon(icon, current.isDay));

  // Humidity + wind
  display.setCursor(46, 46);
  display.print("Hum ");
  display.print(current.humidity);
  display.print("%");
  display.setCursor(46, 56);
  display.print("Wind ");
  display.print((int)round(current.wind));
  display.print("km/h");

  // Page indicator (bottom-left, under the icon)
  display.setCursor(0, 57);
  display.print(cityIndex + 1);
  display.print("/");
  display.print(CITY_COUNT);

  display.display();
}

// ---------- Network ----------
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  showMessage("Connecting WiFi...", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi OK, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    int status = WiFi.status();
    int networkCount = WiFi.scanNetworks();
    bool targetFound = false;
    int targetRssi = 0;
    for (int i = 0; i < networkCount; i++) {
      if (WiFi.SSID(i) == WIFI_SSID) {
        targetFound = true;
        targetRssi = WiFi.RSSI(i);
        break;
      }
    }
    Serial.printf("WiFi FAILED (status %d); configured SSID %s, RSSI %d dBm\n",
                  status, targetFound ? "found" : "not found", targetRssi);
    showMessage("WiFi failed!", "Check SSID/password");
    delay(2000);
  }
}

bool fetchWeather(const City& c, Weather& w) {
  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(c.lat, 3) +
               "&longitude=" + String(c.lon, 3) +
               "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,is_day";

  WiFiClientSecure client;
  client.setInsecure();          // skip certificate check (fine for a class project)
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, url)) return false;

  int status = http.GET();
  Serial.printf("GET %s -> %d\n", c.name, status);
  if (status != HTTP_CODE_OK) {
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, body)) {
    Serial.println("JSON parse error");
    return false;
  }
  JsonObject cur = doc["current"];
  w.temp     = cur["temperature_2m"]       | 0.0f;
  w.humidity = cur["relative_humidity_2m"] | 0;
  w.wind     = cur["wind_speed_10m"]       | 0.0f;
  w.code     = cur["weather_code"]         | 0;
  w.isDay    = (cur["is_day"] | 1) == 1;
  w.valid    = true;
  Serial.printf("%s: %.1fC, code %d, hum %d%%, wind %.1f\n",
                c.name, w.temp, w.code, w.humidity, w.wind);
  return true;
}

void updateAndShow() {
  showMessage("Loading...", cities[cityIndex].name);
  Weather w = {0, 0, 0, 0, true, false};
  if (fetchWeather(cities[cityIndex], w)) current = w;
  else current.valid = false;
  showWeather();
}

// ---------- Button ----------
bool buttonPressed() {
  static int lastReading = HIGH;
  static int stableState = HIGH;
  static unsigned long lastChange = 0;

  int reading = digitalRead(BUTTON_PIN);
  if (reading != lastReading) {
    lastChange = millis();
    lastReading = reading;
  }
  if (millis() - lastChange > DEBOUNCE_MS && reading != stableState) {
    stableState = reading;
    if (stableState == LOW) return true;   // pressed (pull-up -> LOW)
  }
  return false;
}

// ---------- Main ----------
unsigned long lastUpdate = 0;

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Wire.begin(SDA_PIN, SCL_PIN);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found! Check wiring / address (0x3C or 0x3D)");
    while (true) delay(1000);
  }
  display.clearDisplay();
  display.display();

  connectWiFi();
  updateAndShow();
  lastUpdate = millis();
}

void loop() {
  if (buttonPressed()) {
    cityIndex = (cityIndex + 1) % CITY_COUNT;
    updateAndShow();
    lastUpdate = millis();
  }

  if (millis() - lastUpdate > REFRESH_MS) {
    updateAndShow();
    lastUpdate = millis();
  }
}
