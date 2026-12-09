#include "renderer.h"

#include "Display_ST7789.h"
#include "tape_masks.h"

#include <stdint.h>
#include <stdlib.h>

namespace {
constexpr int32_t kDisplayWidth = 172;
constexpr int32_t kDisplayHeight = 320;
constexpr int32_t kDisplayCenterY = kDisplayHeight / 2;
constexpr int32_t kTapeBandX = 56;
constexpr int32_t kTapeBandWidth = 84;
constexpr int32_t kTapeWidth = kTapeBandWidth;
constexpr int32_t kCompassCycleHeight = 1120;
static_assert(kTapeWidth == TAPE_MASK_WIDTH && kCompassCycleHeight <= TAPE_LABEL_MASK_HEIGHT,
              "The label mask must cover one compass cycle");
constexpr int32_t kNorthY = 561;
constexpr int32_t kFlushRows = 16;
constexpr uint16_t kBackgroundColor = 0x1082;
constexpr uint16_t kLubberLineColor = 0xdedb;
constexpr int32_t kLubberLineHalfThickness = 1;
constexpr int32_t kLubberLineRows = kLubberLineHalfThickness * 2 + 1;
constexpr int32_t kTrapezoidTopInsetPx = 8;
constexpr int32_t kPerspectiveTopPullPx = 12;
constexpr int32_t kTickStartX = 13;
constexpr int32_t kTickFiveDegreeEndX = 22;
constexpr int32_t kTickEndX = 28;
constexpr int32_t kSubpixelBits = 8;
constexpr int32_t kPixel = 1 << kSubpixelBits;
constexpr int32_t kTickCount = 72;
constexpr int32_t kCycle = kCompassCycleHeight * kPixel;
constexpr int32_t kTickThinHalfWidth = 3 * kPixel / 2;
constexpr int32_t kTickThickHalfWidth = 13 * kPixel / 6;

uint16_t frameBuffer[kTapeBandWidth * kDisplayHeight];
uint16_t clearBuffer[kDisplayWidth * kFlushRows];
uint16_t lubberLineBuffer[kDisplayWidth * kLubberLineRows];

int32_t centerYForHeadingCentiDegrees(uint32_t headingCentiDegrees) {
  const uint32_t normalized = headingCentiDegrees % 36000;
  const uint32_t distanceFromNorth = (36000 - normalized) % 36000;
  const int32_t offset = (distanceFromNorth * static_cast<uint64_t>(kCycle) + 18000) / 36000;
  return kNorthY * kPixel + offset;
}

uint8_t labelAlpha4(int32_t x, int32_t y) {
  if (x < 0 || x >= kTapeWidth) {
    return 0;
  }

  const int32_t index = y * kTapeWidth + x;
  const uint8_t packed = standbyCompassLabelMask4[index / 2];
  return (index & 1) ? (packed & 0x0f) : (packed >> 4);
}

int32_t labelCoverage(int32_t sourceX, int32_t sourceY) {
  // Interpolate the mask in tape space. The next row after the seam is row zero.
  const int32_t x = sourceX >> kSubpixelBits;
  const int32_t y = sourceY >> kSubpixelBits;
  const int32_t nextY = (y + 1 == kCompassCycleHeight) ? 0 : y + 1;
  const int32_t fx = sourceX & (kPixel - 1);
  const int32_t fy = sourceY & (kPixel - 1);
  const int32_t upper = labelAlpha4(x, y) * (kPixel - fx) + labelAlpha4(x + 1, y) * fx;
  const int32_t lower = labelAlpha4(x, nextY) * (kPixel - fx) + labelAlpha4(x + 1, nextY) * fx;
  return (upper * (kPixel - fy) + lower * fy + 15 * kPixel / 2) / (15 * kPixel);
}

int32_t pixelCoverage(int32_t distanceToEdge) {
  const int32_t coverage = distanceToEdge + kPixel / 2;
  if (coverage <= 0) {
    return 0;
  }
  return coverage >= kPixel ? kPixel : coverage;
}

int32_t tickCoverage(int32_t sourceX, int32_t sourceY) {
  if (sourceX <= (kTickStartX - 1) * kPixel || sourceX >= (kTickEndX + 1) * kPixel) {
    return 0;
  }

  // Keep tick centers evenly spaced, including the tick across the north seam.
  const int32_t position = sourceY + (kCompassCycleHeight - kNorthY) * kPixel;
  const int32_t tickPosition = position * kTickCount;
  const int32_t tickIndex = (tickPosition + kCycle / 2) / kCycle;
  const int32_t distance = abs(tickPosition - tickIndex * kCycle) / kTickCount;
  const int32_t halfWidth = (tickIndex % 6 == 0) ? kTickThickHalfWidth : kTickThinHalfWidth;
  const int32_t vertical = pixelCoverage(halfWidth - distance);
  const int32_t tickEndX = (tickIndex % 2 == 0) ? kTickEndX : kTickFiveDegreeEndX;
  const int32_t fromStart = sourceX - (kTickStartX * kPixel - kPixel / 2);
  const int32_t fromEnd = tickEndX * kPixel + kPixel / 2 - sourceX;
  const int32_t horizontal = pixelCoverage(fromStart < fromEnd ? fromStart : fromEnd);
  return (vertical * horizontal + kPixel / 2) >> kSubpixelBits;
}

uint16_t markColor(int32_t coverage) {
  constexpr int32_t bgR = (kBackgroundColor >> 11) & 0x1f;
  constexpr int32_t bgG = (kBackgroundColor >> 5) & 0x3f;
  constexpr int32_t bgB = kBackgroundColor & 0x1f;
  const uint16_t r = bgR + (((31 - bgR) * coverage + kPixel / 2) >> kSubpixelBits);
  const uint16_t g = bgG + (((63 - bgG) * coverage + kPixel / 2) >> kSubpixelBits);
  const uint16_t b = bgB + (((31 - bgB) * coverage + kPixel / 2) >> kSubpixelBits);
  return (r << 11) | (g << 5) | b;
}

void drawTapeCrop(int32_t topY) {
  for (int32_t y = 0; y < kDisplayHeight; y++) {
    uint16_t *target = &frameBuffer[y * kTapeBandWidth];
    const int32_t centerDistance = kDisplayCenterY - y;
    const int32_t inset = kTrapezoidTopInsetPx * kPixel * centerDistance * centerDistance /
                         (kDisplayCenterY * kDisplayCenterY);
    const int32_t projectedWidth = kTapeBandWidth * kPixel - inset;
    const int32_t sourceStep = kTapeWidth * kPixel * kPixel * kPixel / projectedWidth;
    const int32_t perspectivePull = centerDistance * kPerspectiveTopPullPx * kPixel / kDisplayCenterY;
    const int32_t startX = (inset + kPixel - 1) >> kSubpixelBits;
    const int32_t tapeY = topY + y * kPixel;

    for (int32_t x = 0; x < startX; x++) {
      target[x] = kBackgroundColor;
    }

    // Keep extra precision in the horizontal step so rounding does not accumulate.
    int32_t sourcePosition = (startX * kPixel - inset) * sourceStep / kPixel;
    for (int32_t x = startX; x < kTapeBandWidth; x++, sourcePosition += sourceStep) {
      const int32_t sourceX = sourcePosition >> kSubpixelBits;
      int32_t sourceY = tapeY + perspectivePull * ((kTapeWidth - 1) * kPixel - sourceX) /
                                   ((kTapeWidth - 1) * kPixel);
      // The visible crop spans less than one cycle on either side of the seam.
      if (sourceY >= kCycle) {
        sourceY -= kCycle;
      }

      const int32_t label = labelCoverage(sourceX, sourceY);
      const int32_t tick = tickCoverage(sourceX, sourceY);
      target[x] = markColor(label > tick ? label : tick);
    }
  }
}

void initLubberLineBuffer() {
  for (uint16_t &pixel : lubberLineBuffer) {
    pixel = kLubberLineColor;
  }
}

void drawLubberLineOnTape() {
  for (int32_t y = kDisplayCenterY - kLubberLineHalfThickness;
       y <= kDisplayCenterY + kLubberLineHalfThickness;
       y++) {
    uint16_t *target = &frameBuffer[y * kTapeBandWidth];
    for (int32_t x = 0; x < kTapeBandWidth; x++) {
      target[x] = kLubberLineColor;
    }
  }
}

void clearScreen() {
  for (uint16_t &pixel : clearBuffer) {
    pixel = kBackgroundColor;
  }

  for (int32_t y = 0; y < kDisplayHeight; y += kFlushRows) {
    const int32_t rows = ((y + kFlushRows) <= kDisplayHeight) ? kFlushRows : (kDisplayHeight - y);
    LCD_addWindow(0,
                  y,
                  kDisplayWidth - 1,
                  y + rows - 1,
                  clearBuffer);
  }
}

void flushFrameBuffer() {
  for (int32_t y = 0; y < kDisplayHeight; y += kFlushRows) {
    const int32_t rows = ((y + kFlushRows) <= kDisplayHeight) ? kFlushRows : (kDisplayHeight - y);
    LCD_addWindow(kTapeBandX,
                  y,
                  kTapeBandX + kTapeBandWidth - 1,
                  y + rows - 1,
                  &frameBuffer[y * kTapeBandWidth]);
  }
}

void flushLubberLine() {
  if (kTapeBandX > 0) {
    LCD_addWindow(0,
                  kDisplayCenterY - kLubberLineHalfThickness,
                  kTapeBandX - 1,
                  kDisplayCenterY + kLubberLineHalfThickness,
                  lubberLineBuffer);
  }

  const int32_t rightX = kTapeBandX + kTapeBandWidth;
  if (rightX < kDisplayWidth) {
    LCD_addWindow(rightX,
                  kDisplayCenterY - kLubberLineHalfThickness,
                  kDisplayWidth - 1,
                  kDisplayCenterY + kLubberLineHalfThickness,
                  lubberLineBuffer);
  }
}
}

void Renderer_Init(void) {
  initLubberLineBuffer();
  clearScreen();
  Renderer_UpdateHeading(0);
  flushLubberLine();
}

void Renderer_UpdateHeading(uint16_t heading) {
  Renderer_UpdateHeadingCentiDegrees((uint32_t)(heading % 360) * 100);
}

void Renderer_UpdateHeadingRaw(uint16_t headingRaw) {
  Renderer_UpdateHeadingCentiDegrees((uint32_t)headingRaw * 36000UL / 65536UL);
}

void Renderer_UpdateHeadingCentiDegrees(uint32_t headingCentiDegrees) {
  const int32_t topY = centerYForHeadingCentiDegrees(headingCentiDegrees) - kDisplayCenterY * kPixel;
  drawTapeCrop(topY);
  drawLubberLineOnTape();
  flushFrameBuffer();
}
