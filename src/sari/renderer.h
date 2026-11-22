#pragma once

#include <stdint.h>
#include "message.h"

#define DEFAULT_BRIGHTNESS 40

struct RenderTiming {
  uint32_t drawUs = 0;
};

struct PresentTiming {
  uint32_t copyUs = 0;
  uint32_t waitUs = 0;
  uint32_t submittedUs = 0;
};

void initRenderer();
void render(SaiMessage message, RenderTiming* timing = nullptr);
void present(PresentTiming* timing = nullptr);
void runColorTest();
void setDisplayBrightnessRaw(uint8_t value);
void setBrightness(uint16_t value = DEFAULT_BRIGHTNESS);
void invalidateFullRedraw();