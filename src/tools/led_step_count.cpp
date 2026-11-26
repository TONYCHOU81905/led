/**
 * 逐格點燈計數韌體 —— 用 serial log 直接讀出燈帶有幾顆。
 *
 * 行為：六支 GPIO 同時推同一個畫面，每 3 秒把一個「5 顆寬」的亮塊往前推一格，
 * 並在 serial 印出目前的索引範圍與累計顆數：
 *
 *     >>> LED   0 -   4   （第  1 格，累計 5 顆）
 *     >>> LED   5 -   9   （第  2 格，累計 10 顆）
 *     >>> LED  10 -  14   （第  3 格，累計 15 顆）
 *
 * 怎麼用：盯著燈帶，亮塊會一格一格往遠端爬。**亮塊消失的前一行 log，
 * 它的「累計顆數」就是這條燈帶的實體長度。**
 *
 * 為什麼比刻度尺好用：刻度尺要你自己數點、而且數錯沒人知道；這支把
 * 「看到的位置」和「確切的數字」綁在同一個時間點上，照抄 log 就好。
 *
 * 六支腳同時推，所以插在哪支腳都看得到，不必先知道腳位、也沒有輪播
 * 時序要抓。代價是分不出現在亮的是哪支腳，但換插測試本來就知道。
 *
 * 亮度：全開 255。同時只有 6 × 5 = 30 顆亮著（白色約 60mA/顆，上限約 1.8A），
 * 所以「最強亮度」在這個模式下是安全的 —— 真正危險的是整條全亮，這支不做。
 * 仍然保留 FastLED 的 2400mA 上限當安全網：它會把 1800 顆的待機電流算進去，
 * 實測會把亮度收到約 209/255（82%），依然非常亮，而萬一程式出錯點亮整條時
 * 也不會把電源拉垮。
 *
 * 燒錄：./scripts/fw.sh upload led-step-count
 * 看 log：./scripts/fw.sh monitor      （serial 走 UART0，插 UART 孔那條線）
 * 量完燒回主韌體（要在主 checkout 執行）：
 *   cd /Users/soccerchou/Desktop/projects/led
 *   ./scripts/fw.sh upload esp32-s3-devkitc-1-n16r8
 *
 * 燒這支不會動到 LittleFS，板子上那份 430 筆事件的 config 會留著。
 */
#include <Arduino.h>
#include <FastLED.h>

#ifndef STEP_MAX_LEDS
#define STEP_MAX_LEDS 300
#endif
#ifndef STEP_WIDTH
#define STEP_WIDTH 5
#endif
#ifndef STEP_PERIOD_MS
#define STEP_PERIOD_MS 3000
#endif
#ifndef STEP_BRIGHTNESS
#define STEP_BRIGHTNESS 255
#endif
// 每條燈帶最前面恆亮的紅色錨點顆數（見 loop() 裡的說明）。
#ifndef ANCHOR_LEDS
#define ANCHOR_LEDS 3
#endif
#ifndef STEP_MAX_MILLIAMPS
#define STEP_MAX_MILLIAMPS 2400
#endif

static CRGB buf4[STEP_MAX_LEDS];
static CRGB buf5[STEP_MAX_LEDS];
static CRGB buf6[STEP_MAX_LEDS];
static CRGB buf7[STEP_MAX_LEDS];
static CRGB buf15[STEP_MAX_LEDS];
static CRGB buf16[STEP_MAX_LEDS];

/**
 * STEP_ONLY_GPIO4：只推 GPIO 4 一支腳。
 *
 * 為什麼需要：FastLED 的功率估算會把「所有已註冊 buffer」的待機電流算進去，
 * 跟實際接了幾條燈帶無關。六支 × 300 顆 = 1800 顆時，光是待機項就有
 * 1800 × 5mW = 9,000mW，吃掉 2400mA（12,000mW）預算的四分之三 ——
 * 於是即使實際只點亮 48 顆，亮度仍被壓到約 184/255。
 *
 * 只註冊 GPIO 4 時總量剩 300 顆，整幀估算約 2,784mW、遠低於預算，
 * 亮度維持在滿格 255。同時點亮的也只有 8 顆（3 紅錨點 + 5 白亮塊），
 * 約 0.4A，所以「最亮」在這個模式下依然安全。
 */
static CRGB *const buffers[] = {
#ifdef STEP_ONLY_GPIO4
    buf4
#else
    buf4, buf5, buf6, buf7, buf15, buf16
#endif
};
static const uint8_t BUFFER_COUNT = sizeof(buffers) / sizeof(buffers[0]);

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  const uint32_t wait_start = millis();
  while (!Serial && (millis() - wait_start) < 2000) {
    delay(10);
  }
  delay(200);

  Serial.println();
  Serial.println("=== 逐格點燈計數韌體 ===");
#ifdef STEP_ONLY_GPIO4
  Serial.printf("[step] 單腳模式：只推 GPIO 4，每 %d 秒往前推 %d 顆，最多量到 %d 顆\n",
                STEP_PERIOD_MS / 1000, STEP_WIDTH, STEP_MAX_LEDS);
  Serial.printf("[step] 亮度 %d/255（滿格）—— 只註冊 1 條 %d 顆，整幀功率估算遠低於 %dmA 預算，不會被壓暗\n",
                STEP_BRIGHTNESS, STEP_MAX_LEDS, STEP_MAX_MILLIAMPS);
#else
  Serial.printf("[step] 六支腳同時推（GPIO 4/5/6/7/15/16），每 %d 秒往前推 %d 顆，最多量到 %d 顆\n",
                STEP_PERIOD_MS / 1000, STEP_WIDTH, STEP_MAX_LEDS);
#endif
  Serial.println("[step] 盯著燈帶：白色亮塊消失的「前一行」log，累計顆數就是這條燈帶的長度。");
  Serial.printf("[step] 每條燈帶最前面 %d 顆恆亮紅色（錨點）：\n", ANCHOR_LEDS);
  Serial.println("[step]   看得到紅點 = 供電 / 資料 / 韌體三者都正常");
  Serial.println("[step]   連紅點都沒有 = 問題在燈帶供電或接線，不必等整輪跑完");

  FastLED.addLeds<WS2812B, 4, GRB>(buf4, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
#ifndef STEP_ONLY_GPIO4
  FastLED.addLeds<WS2812B, 5, GRB>(buf5, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 6, GRB>(buf6, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 7, GRB>(buf7, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 15, GRB>(buf15, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 16, GRB>(buf16, STEP_MAX_LEDS).setCorrection(TypicalLEDStrip);
#endif

  FastLED.setMaxPowerInVoltsAndMilliamps(5, STEP_MAX_MILLIAMPS);
  FastLED.setBrightness(STEP_BRIGHTNESS);
  FastLED.clear(true);
}

void loop() {
  uint16_t step_index = 0;

  for (uint16_t start = 0; start < STEP_MAX_LEDS; start += STEP_WIDTH) {
    uint16_t end = start + STEP_WIDTH - 1;
    if (end >= STEP_MAX_LEDS) end = STEP_MAX_LEDS - 1;
    ++step_index;

    for (uint8_t b = 0; b < BUFFER_COUNT; ++b) {
      fill_solid(buffers[b], STEP_MAX_LEDS, CRGB::Black);
      // 錨點：每條燈帶的最前面 3 顆恆亮紅色。
      //
      // 為什麼需要：白色亮塊爬到燈帶盡頭之後就看不到任何東西了，這時
      // 「韌體還在跑但已經超出燈帶長度」和「韌體掛了／燈帶沒電」長得
      // 一模一樣。恆亮的紅色錨點把這兩件事分開 ——
      //   看得到紅點 = 供電、資料、韌體三者都正常
      //   連紅點都沒有 = 問題在燈帶供電或接線，不必再等整輪跑完
      for (uint16_t px = 0; px < ANCHOR_LEDS && px < STEP_MAX_LEDS; ++px) {
        buffers[b][px] = CRGB(255, 0, 0);
      }
      for (uint16_t px = start; px <= end; ++px) {
        buffers[b][px] = CRGB(255, 255, 255);
      }
    }
    FastLED.show();

    Serial.printf(">>> LED %3u - %3u   （第 %2u 格，累計 %3u 顆）\n", start, end,
                  step_index, end + 1);

    delay(STEP_PERIOD_MS);
  }

  for (uint8_t b = 0; b < BUFFER_COUNT; ++b) {
    fill_solid(buffers[b], STEP_MAX_LEDS, CRGB::Black);
  }
  FastLED.show();

  Serial.println();
  Serial.printf("[step] 一輪結束（量到 %d 顆），全暗 3 秒後從頭再來\n", STEP_MAX_LEDS);
  Serial.println();
  delay(3000);
}
