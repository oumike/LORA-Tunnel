#if defined(LORA_TUNNEL_WIO_L2_PRO)
#include "wio_audio.h"
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <algorithm>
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
                                 {0x09, 0x0c}, {0x0a, 0x0c}, {0x0d, 1},    {0x0e, 2}, {0x12, 0}, {0x13, 0x10},
                                 {0x1c, 0x6a}, {0x37, 8}, {0x32, 0xd8}};
  for (const auto &setting : settings)
    if (!codec(setting[0], setting[1]))
      return false;
  return true;
}

void play(void *) {
  // Keep sending silence as queued samples leave DMA. Cutting the amp on a
  // note-off command can mute the entire note before it reaches the ES8311.
  constexpr size_t BlockFrames=64;
  constexpr uint32_t TailFrames=SampleRate*150/1000;
  uint32_t remaining=0, tail=0, phase=0, step=0, played=0, command=0;
  bool powered=false;
  int16_t samples[BlockFrames*2]{};
  for (;;) {
    if (xTaskNotifyWait(0, UINT32_MAX, &command, powered ? 0 : portMAX_DELAY) == pdTRUE) {
      if (command == StopTask) break;
      const uint32_t hz=command >> 16;
      remaining=hz ? (command & 0xffff)*SampleRate/1000 : 0;
      if (remaining) {
        step=uint32_t((uint64_t(hz)<<32)/SampleRate);
        phase=played=0;
        tail=TailFrames;
        if (!powered) {
          memset(samples,0,sizeof(samples));
          i2s.write(reinterpret_cast<const uint8_t*>(samples),sizeof(samples));
          powered=speakerPower(true);
          if (!powered) continue;
          delay(5);
        }
      }
    }
    if (!powered) continue;
    for (size_t i=0;i<BlockFrames;++i) {
      int16_t value=0;
      if (remaining) {
        const uint32_t ramp=std::min<uint32_t>(32,std::min(played,remaining));
        const int amplitude=int(ramp)*320;
        value=(phase & 0x80000000U) ? amplitude : -amplitude;
        phase+=step;
        ++played;
        --remaining;
      } else if (tail) {
        --tail;
      }
      samples[2*i]=samples[2*i+1]=value;
    }
    const auto written=i2s.write(reinterpret_cast<const uint8_t*>(samples),sizeof(samples));
    if (written!=sizeof(samples) || (!remaining && !tail)) {
      speakerPower(false);
      powered=false;
    }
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
