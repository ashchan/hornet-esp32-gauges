#pragma once

#include <stdint.h>

namespace MotionDemo {
void clearStatusLed();
bool begin();
void end();
bool update(uint32_t nowUs, uint32_t &headingCentiDegrees);
}
