#pragma once

#include <LovyanGFX.hpp>
#include <esp_arduino_version.h>
#include <esp_system.h>

#include "native/board/Display_ST7701.h"

#if !CONFIG_LCD_RGB_ISR_IRAM_SAFE || !CONFIG_GDMA_CTRL_FUNC_IN_IRAM || !CONFIG_GDMA_ISR_IRAM_SAFE || !CONFIG_SPIRAM_XIP_FROM_PSRAM || !CONFIG_ESP32S3_DATA_CACHE_LINE_64B
#error SARI native LCD requires the tested SDK interrupt/cache settings
#endif
#if !ARDUINO_USB_MODE || !ARDUINO_USB_CDC_ON_BOOT
#error SARI expects nonblocking HWCDC diagnostics
#endif

// Software drawing only: this class never creates a LovyanGFX hardware bus.
class LGFX : public LGFX_Sprite {
  void* buffers_[3] = {};
  unsigned next_ = 1;

 public:
  void init() {
    Serial.println("[native] stage=expander");
    if (!Wire.begin(15, 7)) abort();
    // Latch buzzer low before enabling output direction.
    Wire.beginTransmission(0x20);
    Wire.write(1);
    Wire.write(0x7f);
    if (Wire.endTransmission() != 0) abort();
    Wire.beginTransmission(0x20);
    Wire.write(3);
    Wire.write(0);
    if (Wire.endTransmission() != 0) abort();

    Serial.println("[native] stage=panel");
    LCD_Init();
    LCD_getFrameBuffers(&buffers_[0], &buffers_[1], &buffers_[2]);
    for (auto p : buffers_) {
      if (!p) abort();
    }

    Serial.println("[native] stage=software-canvas");
    setColorDepth(16);
    setPsram(true);
    if (!createSprite(480, 480)) abort();
    fillScreen(TFT_BLACK);

    Backlight_Init();
    Serial.println("[native] stage=ready");
  }

  void setBrightness(uint8_t value) { Set_Backlight((value * 100u + 127u) / 255u); }

  struct PresentTiming {
    uint32_t copyUs = 0;
    uint32_t waitUs = 0;
    uint32_t submittedUs = 0;
  };

  void present(PresentTiming* timing = nullptr) {
    const uint32_t copyStarted = micros();
    auto src = static_cast<const uint16_t*>(getBuffer());
    auto dst = static_cast<uint16_t*>(buffers_[next_]);
    // LGFX 16-bit sprite storage is byte-swapped RGB565.
    for (unsigned i = 0; i < 480u * 480u; ++i) {
      dst[i] = __builtin_bswap16(src[i]);
    }
    const uint32_t copiedAt = micros();
    LCD_showFrameBuffer(dst);
    const uint32_t submittedAt = micros();
    LCD_waitForSpareFrameBuffer();
    const uint32_t waitedAt = micros();
    next_ = (next_ + 1) % 3;
    if (timing) {
      timing->copyUs = copiedAt - copyStarted;
      timing->waitUs = waitedAt - submittedAt;
      timing->submittedUs = submittedAt;
    }
  }

  void colorTest() {
    Serial.println("[native] stage=color-test red/green/blue/white top-left clockwise");
    fillRect(0, 0, 240, 240, TFT_RED);
    fillRect(240, 0, 240, 240, TFT_GREEN);
    fillRect(240, 240, 240, 240, TFT_BLUE);
    fillRect(0, 240, 240, 240, TFT_WHITE);
    const auto raw = static_cast<const uint16_t*>(getBuffer());
    if (__builtin_bswap16(raw[0]) != 0xf800 || __builtin_bswap16(raw[240]) != 0x07e0 ||
        __builtin_bswap16(raw[240 * 480 + 240]) != 0x001f || __builtin_bswap16(raw[240 * 480]) != 0xffff) {
      abort();
    }
    Serial.println("[native] RGB565 storage conversion verified");
    setTextColor(TFT_BLACK);
    setTextSize(3);
    drawString("TOP LEFT", 40, 80);
    present();
    delay(3000);
    setBrightness(80);
    delay(1000);
    setBrightness(200);
    fillScreen(TFT_BLACK);
  }
};