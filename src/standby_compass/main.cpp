#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <lvgl.h>
#include "LVGL_Driver.h"
#include "message.h"
#include "motion_demo.h"
#include "renderer.h"

static volatile uint16_t brightness = 0;
static volatile uint16_t headingRaw = 0; // 0-65535
static volatile bool dirty = true;
static volatile bool brightnessDirty = true;
static uint32_t lastFrameUs = 0;
static const uint32_t FRAME_INTERVAL_US = 33333;  // ~30 FPS
static const uint32_t kSweepPeriodUs = 12000000;  // 30 degrees/second
static const uint8_t kBootButton = 0;
enum class Mode { Simulator, Motion, Sweep };
static Mode mode = Mode::Simulator;
static uint32_t sweepElapsedUs = 0;
static const uint8_t kMinimumBacklight = 10;
static const uint8_t kMaximumBacklight = 80;

static void setCompassBrightness(uint16_t value) {
  static uint8_t oldValue = 0xff;
  const uint8_t newValue = (uint8_t)map(value, 0, 65535, kMinimumBacklight, kMaximumBacklight);
  if (oldValue != newValue) {
    oldValue = newValue;
    Set_Backlight(newValue);
  }
}

static void initEspNowClient() {
  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(ESP_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_max_tx_power(ESP_MAX_TX_POWER);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    return;
  }

  esp_now_register_recv_cb([](const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (len < (int)sizeof(MessageHeader)) {
      return;
    }

    const MessageHeader* hdr = reinterpret_cast<const MessageHeader*>(data);
    IntegerMessage message{};
    switch (hdr->category) {
    case MessageCategory::Integer:
      if (len != (int)sizeof(IntegerMessage)) {
        return;
      }
      message = *reinterpret_cast<const IntegerMessage *>(data);
      if (message.name == ValueName::MagneticHeading) {
        headingRaw = message.value;
        dirty = true;
      } else if (message.name == ValueName::InstrumentLighting) {
        brightness = message.value;
        brightnessDirty = true;
      }
      break;
    default:
      return;
    }
  });
}

static void updateModeButton(uint32_t nowUs) {
  static bool lastPressed = false;
  static bool stablePressed = false;
  static uint32_t lastChangeUs = 0;
  const bool pressed = digitalRead(kBootButton) == LOW;
  if (pressed != lastPressed) {
    lastPressed = pressed;
    lastChangeUs = nowUs;
  }
  if (pressed == stablePressed || nowUs - lastChangeUs < 25000) {
    return;
  }
  stablePressed = pressed;
  if (!pressed) {
    return;
  }

  lastFrameUs = nowUs;
  switch (mode) {
  case Mode::Simulator:
    if (MotionDemo::begin()) {
      mode = Mode::Motion;
      Renderer_UpdateHeading(0);
      Serial.println("Motion demo: hold the board still to zero the gyro");
      break;
    }
    Serial.println("QMI8658 unavailable. Starting sweep demo.");
    [[fallthrough]];
  case Mode::Motion:
    if (mode == Mode::Motion) {
      MotionDemo::end();
    }
    mode = Mode::Sweep;
    sweepElapsedUs = 0;
    Serial.println("Sweep demo");
    break;
  case Mode::Sweep:
    mode = Mode::Simulator;
    dirty = true;
    Serial.println("Simulator heading");
    break;
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(kBootButton, INPUT_PULLUP);
  MotionDemo::clearStatusLed();

  delay(1000);
  LCD_Backlight = kMinimumBacklight;
  LCD_Init();
  setCompassBrightness(brightness);
  Renderer_Init();
  lastFrameUs = micros();

  initEspNowClient();
}

void loop() {
  updateModeButton(micros());
  const uint32_t now = micros();
  const uint32_t elapsedUs = now - lastFrameUs;

  if (brightnessDirty) {
    noInterrupts();
    const uint16_t b = brightness;
    brightnessDirty = false;
    interrupts();

    setCompassBrightness(b);
  }

  if (elapsedUs < FRAME_INTERVAL_US || (mode == Mode::Simulator && !dirty)) {
    return;
  }
  lastFrameUs = now;

  switch (mode) {
  case Mode::Motion: {
    uint32_t headingCentiDegrees;
    if (MotionDemo::update(now, headingCentiDegrees)) {
      Renderer_UpdateHeadingCentiDegrees(headingCentiDegrees);
    }
    break;
  }
  case Mode::Sweep:
    sweepElapsedUs = (sweepElapsedUs + elapsedUs) % kSweepPeriodUs;
    Renderer_UpdateHeadingCentiDegrees(sweepElapsedUs * 3 / 1000);
    break;
  case Mode::Simulator: {
    noInterrupts();
    const uint16_t h = headingRaw;
    dirty = false;
    interrupts();

    Renderer_UpdateHeadingRaw(h);
    break;
  }
  }
}
