# ESP32 Piezo Tap Sensor & Live Oscilloscope

Turns a cheap passive piezo disc into a sensitive tap/knock detector—with a live 30 FPS scrolling oscilloscope waveform right on the `1.3"` `SH1106` OLED! It even uses the same piezo as a tiny speaker to chirp back when you tap it (by temporarily switching the pin from ADC input to PWM output and back).

## How It Works
- Reads `GPIO 25` (`ADC2_CH8`) with an internal RTC pull-down enabled (`rtc_gpio_pulldown_en`) to bleed off floating piezo charge safely.
- Tracks a rolling baseline in millivolts and detects voltage spikes above the selected sensitivity threshold (`HI`: `45 mV`, `MED`: `95 mV`, `LO`: `180 mV`).
- Renders a 124-pixel scrolling waveform on the OLED and counts taps/pats.
- Optional **Beep Reply** mode chirps back through the piezo right after a tap is detected.

## Wiring

| Component | Pin | ESP32 Pin |
| :--- | :--- | :--- |
| **OLED** | `VCC` | `3.3V` |
| **OLED** | `GND` | `GND` |
| **OLED** | `SDA` | `GPIO 21` |
| **OLED** | `SCL` | `GPIO 22` |
| **Touch Sensor** | `VCC` | `3.3V` |
| **Touch Sensor** | `GND` | `GND` |
| **Touch Sensor** | `DO` | `GPIO 27` |
| **Piezo Element** | `+` / Signal | `GPIO 25` |
| **Piezo Element** | `-` | `GND` |

## Library Dependencies
- `U8g2` (by olikraus)

## Build & Upload

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 .
arduino-cli upload -p /dev/ttyUSB0 --fqbn esp32:esp32:esp32 .
```

## Controls
- **Tap (`GPIO 27`):** Cycle sensitivity (`HI` / `MED` / `LO`).
- **Hold (~0.65s):** Toggle Beep Reply on/off.
