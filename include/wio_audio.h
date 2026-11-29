#pragma once
#include <stdint.h>

namespace wio_audio {
bool begin(bool (*speakerPower)(bool));
bool ready();
void tone(uint16_t hz, uint16_t durationMs);
void end();
} // namespace wio_audio
