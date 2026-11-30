# ESP32 Weather Station

ESP32 + SSD1306 0.96" OLED + push button. Shows current weather (Open-Meteo, no API key) with a drawn icon; the button cycles through cities; refreshes every 10 minutes.

## Wiring
| OLED | ESP32 |
|------|-------|
| GND  | GND   |
| VCC  | 3V3   |
| SDA  | GPIO21 |
| SCL  | GPIO22 |

Button: one leg to GPIO18, the other to GND.

## Build
1. Copy `src/secrets.h.example` to `src/secrets.h` and set your 2.4GHz WiFi.
2. `pio run -t upload`, then `pio device monitor -b 115200`.
