#include <Arduino.h>
#include <WiFi.h>
#include <algorithm>
#include <esp_arduino_version.h>
#include <esp_now.h>
#include <esp_system.h>
#include <esp_wifi.h>

#include "message.h"
#include "renderer.h"

static portMUX_TYPE msgMux = portMUX_INITIALIZER_UNLOCKED;
static SaiMessage lastMessage{};
static uint16_t brightness = 0;
static volatile bool hasNewMessage = false;
static volatile uint32_t lastSaiPacketMs = 0;
static volatile uint32_t saiPacketCount = 0;

static uint32_t totalDrawUs = 0;
static uint32_t totalPresentUs = 0;
static uint32_t framesRendered = 0;

struct PerformanceCapture {
  static constexpr uint32_t kDurationMs = 36000;
  static constexpr unsigned kCapacity = 1200;

  bool requested = false;
  bool active = false;
  uint32_t startedMs = 0;
  unsigned count = 0;
  uint32_t firstSubmitUs = 0;
  uint32_t lastSubmitUs = 0;
  uint32_t draw[kCapacity];
  uint32_t copy[kCapacity];
  uint32_t wait[kCapacity];
  uint32_t submitInterval[kCapacity - 1];

  void record(const RenderTiming& drawTiming, const PresentTiming& present) {
    if (count == 0) {
      firstSubmitUs = present.submittedUs;
    } else {
      submitInterval[count - 1] = present.submittedUs - lastSubmitUs;
    }
    lastSubmitUs = present.submittedUs;
    draw[count] = drawTiming.drawUs;
    copy[count] = present.copyUs;
    wait[count] = present.waitUs;
    ++count;
  }

  struct Summary {
    uint32_t median;
    uint32_t p95;
    uint32_t worst;
  };

  static Summary summarize(uint32_t* samples, unsigned size) {
    std::sort(samples, samples + size);
    const uint32_t lower = samples[(size - 1) / 2];
    const uint32_t upper = samples[size / 2];
    return {lower + (upper - lower) / 2, samples[(95 * size + 99) / 100 - 1], samples[size - 1]};
  }

  void report(bool complete) {
    active = false;
    if (!complete || count < 2) {
      Serial.println("[sari] capture incomplete");
      return;
    }
    const uint32_t spanUs = lastSubmitUs - firstSubmitUs;
    const auto d = summarize(draw, count);
    const auto c = summarize(copy, count);
    const auto w = summarize(wait, count);
    const auto s = summarize(submitInterval, count - 1);
    Serial.printf(
        "[sari] submitted=%u span_us=%lu fps=%.2f us(p50/p95/max) draw=%lu/%lu/%lu copy=%lu/%lu/%lu wait=%lu/%lu/%lu submit_delta=%lu/%lu/%lu\n",
        count, static_cast<unsigned long>(spanUs), (count - 1) * 1000000.0 / spanUs, d.median, d.p95, d.worst,
        c.median, c.p95, c.worst, w.median, w.p95, w.worst, s.median, s.p95, s.worst);
  }
};

static PerformanceCapture performanceCapture;

static SaiMessage syntheticMessage(uint32_t sweepMs) {
  SaiMessage m{};
  auto tri = [](uint32_t ms, uint32_t period, uint16_t minV, uint16_t maxV) {
    const float phase = (ms % period) / static_cast<float>(period);
    const float t = phase < 0.5f ? phase * 2.0f : (1.0f - phase) * 2.0f;
    return static_cast<uint16_t>(minV + t * (maxV - minV));
  };
  m.bank = tri(sweepMs, 12000, 0, 65534);
  m.pitch = tri(sweepMs, 9000, 0, 65535);
  m.manPitchAdj = tri(sweepMs, 9500, 0, 65535);
  m.pointerHor = tri(sweepMs, 7000, 0, 65535);
  m.pointerVer = tri(sweepMs, 8000, 0, 65535);
  m.slipBall = tri(sweepMs, 6000, 0, 65535);
  m.rateOfTurn = tri(sweepMs, 6500, 0, 65535);
  m.attWarningFlag = ((sweepMs / 10000) % 2) ? 1 : 0;
  return m;
}

static void initEspNowClient() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  ESP_ERROR_CHECK(esp_wifi_set_channel(ESP_CHANNEL, WIFI_SECOND_CHAN_NONE));
  esp_wifi_set_max_tx_power(ESP_MAX_TX_POWER);

  ESP_ERROR_CHECK(esp_now_init());

  esp_now_register_recv_cb([](const esp_now_recv_info_t*, const uint8_t* data, int len) {
    if (len < (int)sizeof(MessageHeader)) {
      return;
    }

    const MessageHeader* hdr = reinterpret_cast<const MessageHeader*>(data);
    if (hdr->category == MessageCategory::SAI && len >= (int)sizeof(SaiMessage)) {
      portENTER_CRITICAL_ISR(&msgMux);
      lastMessage = *reinterpret_cast<const SaiMessage*>(data);
      portEXIT_CRITICAL_ISR(&msgMux);
      lastSaiPacketMs = millis();
      ++saiPacketCount;
      hasNewMessage = true;
    }
    if (hdr->category == MessageCategory::Integer && len >= (int)sizeof(IntegerMessage)) {
      IntegerMessage message = *reinterpret_cast<const IntegerMessage*>(data);
      if (message.name == ValueName::InstrumentLighting) {
        brightness = message.value;
        hasNewMessage = true;
      }
    }
  });
}

static void reportDiagnostics() {
  const uint32_t now = millis();
  const uint32_t saiAge = lastSaiPacketMs == 0 ? UINT32_MAX : now - lastSaiPacketMs;
  const float fps = framesRendered == 0 ? 0.0f : (framesRendered * 1000.0f) / 10000.0f;
  const uint32_t avgDraw = framesRendered == 0 ? 0 : totalDrawUs / framesRendered;
  const uint32_t avgPresent = framesRendered == 0 ? 0 : totalPresentUs / framesRendered;
  Serial.printf("[sari] uptime=%lus fps=%.2f avg_us(draw=%lu present=%lu copy+wait) heap=%u psram=%u sai_pkts=%lu sai_age_ms=%lu\n",
                static_cast<unsigned long>(now / 1000), fps, static_cast<unsigned long>(avgDraw),
                static_cast<unsigned long>(avgPresent), ESP.getFreeHeap(), ESP.getFreePsram(),
                static_cast<unsigned long>(saiPacketCount),
                saiAge == UINT32_MAX ? 0UL : static_cast<unsigned long>(saiAge));
  framesRendered = 0;
  totalDrawUs = 0;
  totalPresentUs = 0;
}

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  Serial.printf("[sari] reset=%d core=%s idf=%s\n", esp_reset_reason(), ESP_ARDUINO_VERSION_STR,
                esp_get_idf_version());

  initRenderer();
  RenderTiming drawTiming;
  PresentTiming presentTiming;
  render(lastMessage, &drawTiming);
  present(&presentTiming);

  initEspNowClient();
}

void loop() {
  const uint32_t now = millis();

  while (Serial.available() > 0) {
    const char command = Serial.read();
    if (command == 'r') ESP.restart();
    if (command == 'c') {
      runColorTest();
      invalidateFullRedraw();
    }
    if (command == 'l') setDisplayBrightnessRaw(40);
    if (command == 'h') setDisplayBrightnessRaw(255);
    if (command == 'p' && !performanceCapture.active) {
      performanceCapture.requested = true;
    }
  }

  static uint32_t lastUpdatedAt = 0;
  static uint32_t lastDiagAt = 0;

  if (performanceCapture.requested) {
    performanceCapture.requested = false;
    performanceCapture.active = true;
    performanceCapture.startedMs = now;
    performanceCapture.count = 0;
    framesRendered = 0;
    totalDrawUs = 0;
    totalPresentUs = 0;
    lastDiagAt = now;
  }

  if (performanceCapture.active) {
    const uint32_t sweepMs = now - performanceCapture.startedMs;
    const bool complete = sweepMs >= PerformanceCapture::kDurationMs;
    if (complete || performanceCapture.count == PerformanceCapture::kCapacity) {
      performanceCapture.report(complete);
      framesRendered = 0;
      totalDrawUs = 0;
      totalPresentUs = 0;
      lastDiagAt = now;
      return;
    }
    if (now - lastUpdatedAt >= 16) {
      lastUpdatedAt = now;
      RenderTiming drawTiming;
      PresentTiming presentTiming;
      render(syntheticMessage(sweepMs), &drawTiming);
      present(&presentTiming);
      performanceCapture.record(drawTiming, presentTiming);
      ++framesRendered;
      totalDrawUs += drawTiming.drawUs;
      totalPresentUs += presentTiming.copyUs + presentTiming.waitUs;
    }
    return;
  }

  if (now - lastUpdatedAt > 40 && hasNewMessage) {
    SaiMessage message;
    uint16_t requestedBrightness;
    portENTER_CRITICAL(&msgMux);
    message = lastMessage;
    requestedBrightness = brightness;
    portEXIT_CRITICAL(&msgMux);
    hasNewMessage = false;
    lastUpdatedAt = now;
    setBrightness(requestedBrightness);
    RenderTiming drawTiming;
    PresentTiming presentTiming;
    render(message, &drawTiming);
    present(&presentTiming);
    ++framesRendered;
    totalDrawUs += drawTiming.drawUs;
    totalPresentUs += presentTiming.copyUs + presentTiming.waitUs;
  }

  if (now - lastDiagAt >= 10000) {
    lastDiagAt = now;
    reportDiagnostics();
  }
}
