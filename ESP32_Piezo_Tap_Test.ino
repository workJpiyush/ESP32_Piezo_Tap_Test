#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include "driver/rtc_io.h"

namespace {

constexpr int OLED_SDA_PIN = 21;
constexpr int OLED_SCL_PIN = 22;
constexpr uint8_t OLED_I2C_ADDR = 0x3C;

constexpr int TOUCH_DO_PIN = 27;
constexpr int PIEZO_PIN = 25;  // ADC2_CH8 / A18

constexpr unsigned long TOUCH_DEBOUNCE_MS = 35;
constexpr unsigned long HOLD_TOGGLE_MS = 650;
constexpr unsigned long FRAME_INTERVAL_MS = 33;  // ~30 FPS oscilloscope trace
constexpr unsigned long PAT_COOLDOWN_MS = 180;
constexpr unsigned long PAT_BANNER_MS = 450;

constexpr int32_t SENS_THRESHOLDS_MV[] = {45, 95, 180};
constexpr const char* SENS_LABELS[] = {"HI", "MED", "LO"};
constexpr size_t SENS_COUNT = sizeof(SENS_THRESHOLDS_MV) / sizeof(SENS_THRESHOLDS_MV[0]);

U8G2_SH1106_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);

size_t sensIdx = 1;  // Start at MED (95 mV delta)
bool beepReply = true;

float baselineMv = 0.0f;
int32_t windowPeakDeltaMv = 0;
int32_t lastPatMv = 0;
uint32_t patCount = 0;
unsigned long lastPatMs = 0;
unsigned long cooldownUntilMs = 0;

// Scrolling waveform buffer (124 px wide)
constexpr int WAVE_W = 124;
uint8_t waveHeights[WAVE_W] = {};
int waveHead = 0;

int lastRawTouch = LOW;
int stableTouch = LOW;
unsigned long lastTouchChangeMs = 0;
unsigned long touchDownMs = 0;
bool holdHandled = false;
unsigned long lastFrameMs = 0;

void initPiezoAdcMode() {
  // Attach ADC2 oneshot first, then enable internal ~45k RTC pull-down to bleed charge safely
  analogSetPinAttenuation(PIEZO_PIN, ADC_11db);
  (void)analogReadMilliVolts(PIEZO_PIN);
  rtc_gpio_pullup_dis(GPIO_NUM_25);
  rtc_gpio_pulldown_en(GPIO_NUM_25);
}

void playChirp(uint16_t freq, uint16_t durMs) {
  rtc_gpio_pulldown_dis(GPIO_NUM_25);
  ledcAttach(PIEZO_PIN, freq, 10);
  ledcWriteTone(PIEZO_PIN, freq);
  delay(durMs);
  ledcWriteTone(PIEZO_PIN, 0);
  ledcDetach(PIEZO_PIN);

  // Briefly discharge piezo element, then return to ADC sense mode
  pinMode(PIEZO_PIN, OUTPUT);
  digitalWrite(PIEZO_PIN, LOW);
  delay(4);
  initPiezoAdcMode();
}

void calibrateBaseline() {
  int64_t sum = 0;
  constexpr int N = 40;
  for (int i = 0; i < N; i++) {
    sum += analogReadMilliVolts(PIEZO_PIN);
    delay(2);
  }
  baselineMv = static_cast<float>(sum) / N;
}

void pollTouch(unsigned long nowMs) {
  int raw = digitalRead(TOUCH_DO_PIN);
  if (raw != lastRawTouch) {
    lastRawTouch = raw;
    lastTouchChangeMs = nowMs;
  }

  if ((nowMs - lastTouchChangeMs) >= TOUCH_DEBOUNCE_MS && raw != stableTouch) {
    stableTouch = raw;
    if (stableTouch == HIGH) {
      touchDownMs = nowMs;
      holdHandled = false;
    } else if (!holdHandled) {
      sensIdx = (sensIdx + 1) % SENS_COUNT;
      Serial.print(F("[SENS] Sensitivity="));
      Serial.print(SENS_LABELS[sensIdx]);
      Serial.print(F(" (threshold="));
      Serial.print(SENS_THRESHOLDS_MV[sensIdx]);
      Serial.println(F(" mV)"));
    }
  }

  if (stableTouch == HIGH && !holdHandled && (nowMs - touchDownMs) >= HOLD_TOGGLE_MS) {
    holdHandled = true;
    beepReply = !beepReply;
    Serial.print(F("[BEEP] Reply="));
    Serial.println(beepReply ? F("ON") : F("OFF"));
    if (beepReply) {
      playChirp(2800, 45);
      calibrateBaseline();
      cooldownUntilMs = millis() + PAT_COOLDOWN_MS;
    }
  }
}

void samplePiezo(unsigned long nowMs) {
  if (nowMs < cooldownUntilMs) {
    return;
  }

  // Take a short burst of samples to catch quick finger-pat voltage spikes
  int32_t maxDelta = 0;
  for (int i = 0; i < 6; i++) {
    int32_t mv = analogReadMilliVolts(PIEZO_PIN);
    int32_t delta = mv - static_cast<int32_t>(baselineMv);
    if (delta < 0) delta = -delta;
    if (delta > maxDelta) maxDelta = delta;

    // Gentle baseline adaptation when signal is quiet
    if (delta < 25) {
      baselineMv = baselineMv * 0.96f + mv * 0.04f;
    }
  }

  if (maxDelta > windowPeakDeltaMv) {
    windowPeakDeltaMv = maxDelta;
  }

  if (maxDelta >= SENS_THRESHOLDS_MV[sensIdx]) {
    patCount++;
    lastPatMv = maxDelta;
    lastPatMs = nowMs;

    Serial.print(F("[PAT #"));
    Serial.print(patCount);
    Serial.print(F("] delta="));
    Serial.print(maxDelta);
    Serial.print(F(" mV (base="));
    Serial.print(static_cast<int>(baselineMv));
    Serial.println(F(" mV)"));

    if (beepReply) {
      uint16_t chirpFreq = static_cast<uint16_t>(constrain(2400 + maxDelta * 2, 2400, 3800));
      playChirp(chirpFreq, 55);
      calibrateBaseline();
      cooldownUntilMs = millis() + PAT_COOLDOWN_MS;
    } else {
      cooldownUntilMs = nowMs + PAT_COOLDOWN_MS;
    }
  }
}

void renderOLED(unsigned long nowMs) {
  // Push latest frame peak onto scrolling oscilloscope buffer
  int32_t clamped = constrain(windowPeakDeltaMv, 0, 800);
  uint8_t barH = static_cast<uint8_t>((clamped * 28) / 800);
  waveHeights[waveHead] = barH;
  waveHead = (waveHead + 1) % WAVE_W;
  windowPeakDeltaMv = 0;

  display.clearBuffer();
  display.setDrawColor(1);

  // Header
  display.setFont(u8g2_font_5x7_tf);
  display.setCursor(1, 8);
  display.print(F("PAT TEST"));
  display.setCursor(54, 8);
  display.print(F("S:"));
  display.print(SENS_LABELS[sensIdx]);
  display.setCursor(88, 8);
  display.print(beepReply ? F("BP:ON") : F("BP:OFF"));
  display.drawHLine(0, 10, 128);

  // Oscilloscope box (y = 12..43)
  display.drawFrame(1, 12, 126, 32);
  for (int i = 0; i < WAVE_W; i++) {
    int idx = (waveHead + i) % WAVE_W;
    uint8_t h = waveHeights[idx];
    if (h > 0) {
      display.drawVLine(2 + i, 42 - h, h);
    }
  }

  // Flash "PAT!" indicator inside box when triggered
  if (patCount > 0 && (nowMs - lastPatMs) < PAT_BANNER_MS) {
    display.setDrawColor(0);
    display.drawBox(4, 14, 34, 10);
    display.setDrawColor(1);
    display.drawFrame(4, 14, 34, 10);
    display.setCursor(8, 22);
    display.print(F("PAT!"));
  }

  // Stats + Controls
  display.setCursor(2, 53);
  display.print(F("PATS:"));
  display.print(patCount);
  display.setCursor(56, 53);
  display.print(F("PK:"));
  display.print(lastPatMv);
  display.print(F("mV"));

  display.setCursor(2, 63);
  display.print(F("G27 TAP:SENS  HOLD:BP"));

  display.sendBuffer();
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(350);

  pinMode(TOUCH_DO_PIN, INPUT);

  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  display.setI2CAddress(OLED_I2C_ADDR << 1);
  display.setBusClock(400000);
  display.begin();

  initPiezoAdcMode();
  delay(30);
  calibrateBaseline();

  Serial.println();
  Serial.println(F("================================================="));
  Serial.println(F(" ESP32 Piezo Gentle Pat/Tap Sensor Test (GPIO 25)"));
  Serial.println(F("================================================="));
  Serial.print(F("[INIT] Piezo ADC2: GPIO 25 (internal pulldown), base="));
  Serial.print(static_cast<int>(baselineMv));
  Serial.println(F(" mV"));
  Serial.println(F("[INIT] Gently tap/pat piezo element (avoid hard hits!)"));
  Serial.println(F("[INIT] Touch (GPIO 27): Tap=Sensitivity (HI/MED/LO), Hold=Beep ON/OFF"));
}

void loop() {
  unsigned long nowMs = millis();
  pollTouch(nowMs);
  samplePiezo(nowMs);

  if ((nowMs - lastFrameMs) >= FRAME_INTERVAL_MS) {
    lastFrameMs = nowMs;
    renderOLED(nowMs);
  }
}
