/**
 * 燈條刻度尺韌體 —— 一輪掃完六支 GPIO，同時量出「哪條燈帶接在哪支腳」
 * 與「每條燈帶實際有幾顆」。
 *
 * 為什麼不直接用 led-droop-test：那支一次只推一支 GPIO（-DTEST_GPIO），
 * 要量四條燈帶得燒四次，而且必須先知道每條接在哪支腳。實際情況是腳位
 * 本身就是未知數（led_gpio_identify.cpp 的檔頭記錄過「帽子不在 GPIO 4」
 * 這個前科），所以先識別腳位、再量長度，兩件事要一起做。
 *
 * 每支 GPIO 兩個階段：
 *
 *   階段 1「刻度」 每 10 顆點 1 顆，顏色標示位數 —— 電流極小（1/10 的燈）
 *       index 0, 100, 200…  藍   （百位）
 *       index 50, 150, 250… 紅   （五十）
 *       其餘 10 的倍數        白   （十位）
 *     數法：最後一個藍點 ×100 ＋ 之後的紅/白點 ×10 ＋ 零頭
 *
 *   階段 2「全亮」 整條點綠色低亮度，看清楚最後一顆停在哪裡，
 *     對照階段 1 的刻度就能讀出精確顆數。
 *
 * 判讀：
 *   - 某支 GPIO 兩個階段都全黑  → 沒有燈帶接在這支腳
 *   - 階段 1 的刻度點到某處就停 → 那裡就是燈帶實體的盡頭（或訊號到不了）
 *   - 階段 1 刻度點到底、階段 2 卻只亮前半 → 不是長度問題，是供電壓降
 *     （階段 1 電流只有階段 2 的 1/10，這就是兩個階段拆開的用意）
 *
 * 量到的數字怎麼填回 Studio「LED 輸出與並聯配置」頁：
 *   ring（帽子／鞋子）  → 帽子燈數 = 量到的顆數
 *   branched_limb（四肢）→ 沿資料鏈分三段量：
 *       肩膀／大腿到分岔點 = 去程        每根手指／腳趾燈數 = 單一根的顆數
 *       回到肩膀／大腿燈數 = 回程
 *
 * 燒錄：./scripts/fw.sh upload led-ruler
 * 觀察：./scripts/fw.sh monitor
 * 測完燒回主韌體（注意要在主 checkout 執行，不是 worktree）：
 *   cd /Users/soccerchou/Desktop/projects/led
 *   ./scripts/fw.sh upload esp32-s3-devkitc-1-n16r8
 *
 * 燒這支不會動到 LittleFS，板子上那份 430 筆事件的 config 會留著。
 */
#include <Arduino.h>
#include <FastLED.h>

// 單一通道最多量到幾顆。Studio 的欄位上限是 300+60+300=660，但實際穿戴
// 不會這麼長；400 已有餘裕，而且 6 支 × 400 × 3 bytes = 7.2KB 的 RAM 可接受。
// 六個 buffer 會一起進 FastLED 的功率估算，所以這個值不只是「量到幾顆」，
// 也決定畫面會被壓多暗。400 時六支共 2400 顆，估算遠超 2400mA 預算，
// FastLED 把亮度壓到剩下約 1/4 —— 暗到在亮處幾乎看不出來。
// 200 時六支共 1200 顆，兩個階段都落在預算內、完全不壓亮度，
// 而且總數接近主韌體已知可正常運作的 885 顆。
#ifndef RULER_COUNT
#define RULER_COUNT 200
#endif
// 階段 1 只點 1/10 的燈，可以稍亮一點方便在亮處辨識。
#ifndef RULER_MARK_BRIGHTNESS
#define RULER_MARK_BRIGHTNESS 90
#endif
// 階段 2 整條全亮，壓低亮度控制電流。
#ifndef RULER_SOLID_BRIGHTNESS
#define RULER_SOLID_BRIGHTNESS 36
#endif
#ifndef RULER_MARK_MS
#define RULER_MARK_MS 5000
#endif
#ifndef RULER_SOLID_MS
#define RULER_SOLID_MS 4000
#endif
// 與主韌體同值：這支會整條全亮，沒有上限就可能重現 brownout。
#ifndef RULER_MAX_MILLIAMPS
#define RULER_MAX_MILLIAMPS 2400
#endif

static CRGB buf4[RULER_COUNT];
static CRGB buf5[RULER_COUNT];
static CRGB buf6[RULER_COUNT];
static CRGB buf7[RULER_COUNT];
static CRGB buf15[RULER_COUNT];
static CRGB buf16[RULER_COUNT];

struct Channel {
  uint8_t gpio;
  CRGB *buf;
  const char *config_role;
};

// 順序與 config 的 output 順序一致，對照 serial 輸出比較直覺。
static Channel channels[] = {
    {4, buf4, "hat 帽子"},
    {5, buf5, "right_arm 右手"},
    {6, buf6, "right_leg 右腳"},
    {7, buf7, "left_leg 左腳"},
    {15, buf15, "left_arm 左手"},
    {16, buf16, "shoes 鞋子"},
};
static const uint8_t CHANNEL_COUNT = sizeof(channels) / sizeof(channels[0]);

static void clearAll() {
  for (uint8_t i = 0; i < CHANNEL_COUNT; ++i) {
    fill_solid(channels[i].buf, RULER_COUNT, CRGB::Black);
  }
}

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  const uint32_t wait_start = millis();
  while (!Serial && (millis() - wait_start) < 2000) {
    delay(10);
  }
  delay(200);

  Serial.println();
  Serial.println("=== 燈條刻度尺韌體 ===");
  Serial.printf("[ruler] 每支 GPIO 量到 %d 顆；刻度 %ds + 全亮 %ds\n", RULER_COUNT,
                RULER_MARK_MS / 1000, RULER_SOLID_MS / 1000);
  Serial.println("[ruler] 刻度顏色： 藍=100 的倍數  紅=50 的倍數  白=10 的倍數");
  Serial.println("[ruler] 數法：最後一個藍點 x100 + 之後的紅/白點 x10 + 零頭");
  Serial.println("[ruler] 某支腳全程全黑 = 沒有燈帶接在那支腳");

  FastLED.addLeds<WS2812B, 4, GRB>(buf4, RULER_COUNT).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 5, GRB>(buf5, RULER_COUNT).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 6, GRB>(buf6, RULER_COUNT).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 7, GRB>(buf7, RULER_COUNT).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 15, GRB>(buf15, RULER_COUNT).setCorrection(TypicalLEDStrip);
  FastLED.addLeds<WS2812B, 16, GRB>(buf16, RULER_COUNT).setCorrection(TypicalLEDStrip);

  FastLED.setMaxPowerInVoltsAndMilliamps(5, RULER_MAX_MILLIAMPS);
  FastLED.clear(true);
}

// 把刻度畫面填進一個 channel 的 buffer。
static void fillMarks(CRGB *buf) {
  for (uint16_t px = 0; px < RULER_COUNT; ++px) {
    if (px % 100 == 0) {
      buf[px] = CRGB(0, 0, 255);
    } else if (px % 50 == 0) {
      buf[px] = CRGB(255, 0, 0);
    } else if (px % 10 == 0) {
      buf[px] = CRGB(255, 255, 255);
    }
  }
}

#ifdef RULER_ALL_AT_ONCE
/**
 * 六支腳同時推同一個畫面，不輪播。
 *
 * 為什麼需要這個模式：輪播版一支腳只亮 9 秒、一輪 56 秒，使用者把一條燈帶
 * 在腳位之間換插時，極容易整段錯過而誤判成「這支腳是壞的」。同時推就沒有
 * 時序問題 —— 插到哪支腳都立刻看得到。
 *
 * 代價是分不出「現在亮的是哪支腳」，但換插測試本來就知道自己插在哪，
 * 這個資訊不需要韌體提供。
 *
 * 電流：階段 1 只點 1/10 的燈；階段 2 六個 buffer 全亮會讓 FastLED 的
 * 功率估算遠超實際（實體只有四條燈帶），於是它會把亮度壓低 —— 畫面會偏暗
 * 但看得見，而且絕不會把電源拉垮。寧可暗也不要 brownout。
 */
void loop() {
  Serial.println();
  Serial.println(">>> 六支腳同時推（GPIO 4/5/6/7/15/16）");
  Serial.println("    階段 1 刻度：藍=100 紅=50 白=10。數最後一個點在哪裡。");
  clearAll();
  for (uint8_t i = 0; i < CHANNEL_COUNT; ++i) fillMarks(channels[i].buf);
  FastLED.setBrightness(RULER_MARK_BRIGHTNESS);
  FastLED.show();
  delay(RULER_MARK_MS);

  Serial.println("    階段 2 全亮（綠）：最後一顆的位置就是實體盡頭。");
  clearAll();
  for (uint8_t i = 0; i < CHANNEL_COUNT; ++i) {
    fill_solid(channels[i].buf, RULER_COUNT, CRGB(0, 255, 0));
  }
  FastLED.setBrightness(RULER_SOLID_BRIGHTNESS);
  FastLED.show();
  delay(RULER_SOLID_MS);
}
#else
void loop() {
  for (uint8_t i = 0; i < CHANNEL_COUNT; ++i) {
    const Channel &ch = channels[i];

    Serial.println();
    Serial.printf(">>> GPIO %-2u  （config 裡是 %s）\n", ch.gpio, ch.config_role);

    // 階段 1：刻度
    Serial.println("    階段 1 刻度：藍=100 紅=50 白=10。數最後一個點在哪裡。");
    clearAll();
    fillMarks(ch.buf);
    FastLED.setBrightness(RULER_MARK_BRIGHTNESS);
    FastLED.show();
    delay(RULER_MARK_MS);

    // 階段 2：全亮，看最後一顆停在哪
    Serial.println("    階段 2 全亮（綠）：最後一顆的位置就是實體盡頭。");
    clearAll();
    fill_solid(ch.buf, RULER_COUNT, CRGB(0, 255, 0));
    FastLED.setBrightness(RULER_SOLID_BRIGHTNESS);
    FastLED.show();
    delay(RULER_SOLID_MS);

    clearAll();
    FastLED.show();
    delay(300);
  }

  Serial.println();
  Serial.println("[ruler] 一輪結束，全暗 2 秒後重來");
  delay(2000);
}
#endif
