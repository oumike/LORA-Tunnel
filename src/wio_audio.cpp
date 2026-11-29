#if defined(LORA_TUNNEL_WIO_L2_PRO)
#include "wio_audio.h"
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

namespace wio_audio {
namespace {
constexpr uint32_t SampleRate = 16000;
constexpr uint32_t StopTask = UINT32_MAX;
I2SClass i2s;
TaskHandle_t worker = nullptr;
SemaphoreHandle_t stopped = nullptr;
StaticSemaphore_t stopStorage;
bool (*speakerPower)(bool) = nullptr;

bool codec(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(0x18);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool initCodec() {
  // ES8311 slave I2S, 16-bit stereo frames, MCLK = 256 * 16 kHz.
  if (!codec(0, 0x1f))
    return false;
  delay(20);
  const uint8_t settings[][2] = {{0, 0},       {0, 0x80},    {0x01, 0x3f}, {0x02, 0}, {0x03, 0x10},
                                 {0x04, 0x10}, {0x05, 0},    {0x06, 3},    {0x07, 0}, {0x08, 0xff},
                                 {0x09, 0x0c}, {0x0a, 0x0c}, {0x0d, 1},    {0x12, 0}, {0x13, 0x10},
                                 {0x37, 8},    {0x32, 0xbf}};
  for (const auto &setting : settings)
    if (!codec(setting[0], setting[1]))
      return false;
  return true;
}

void play(void *) {
  uint32_t remaining = 0, phase = 0, step = 0, command = 0;
  bool powered = false;
  int16_t samples[128]; // stereo, four milliseconds per block
  for (;;) {
    const TickType_t timeout = remaining ? 0 : (powered ? pdMS_TO_TICKS(120) : portMAX_DELAY);
    if (xTaskNotifyWait(0, UINT32_MAX, &command, timeout) == pdTRUE) {
      if (command == StopTask)
        break;
      const uint32_t hz = command >> 16;
      remaining = hz ? (command & 0xffff) * SampleRate / 1000 : 0;
      step = uint32_t((uint64_t(hz) << 32) / SampleRate);
      phase = 0;
      if (remaining && !powered) {
        powered = speakerPower(true);
        delay(5);
      }
    }
    if (!remaining) {
      if (powered) {
        speakerPower(false);
        powered = false;
      }
      continue;
    }
    const size_t frames = std::min<size_t>(remaining, 64);
    for (size_t i = 0; i < frames; ++i) {
      const int16_t value = (phase & 0x80000000U) ? 2400 : -2400;
      samples[2 * i] = value;
      samples[2 * i + 1] = value;
      phase += step;
    }
    if (i2s.write(reinterpret_cast<const uint8_t *>(samples), frames * 4) != frames * 4)
      remaining = 0;
    else
      remaining -= frames;
  }
  speakerPower(false);
  xSemaphoreGive(stopped);
  vTaskDelete(nullptr);
}
} // namespace

bool begin(bool (*power)(bool)) {
  speakerPower = power;
  i2s.setPins(11, 12, 16, -1, 10);
  if (!i2s.begin(I2S_MODE_STD, SampleRate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
    return false;
  stopped = xSemaphoreCreateBinaryStatic(&stopStorage);
  if (!initCodec() || xTaskCreate(play, "wio-speaker", 3072, nullptr, 1, &worker) != pdPASS) {
    i2s.end();
    worker = nullptr;
    return false;
  }
  return true;
}
bool ready() { return worker != nullptr; }
void tone(uint16_t hz, uint16_t durationMs) {
  if (worker)
    xTaskNotify(worker, (uint32_t(hz) << 16) | durationMs, eSetValueWithOverwrite);
}
void end() {
  if (!worker)
    return;
  xTaskNotify(worker, StopTask, eSetValueWithOverwrite);
  xSemaphoreTake(stopped, portMAX_DELAY);
  worker = nullptr;
  codec(0x12, 0x02);
  i2s.end();
}
} // namespace wio_audio
#endif
