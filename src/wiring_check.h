#pragma once

/**
 * 接線檢查按鈕（Wiring Check）。
 *
 * 用途：按住按鈕時，把「每一個 output（部位）」整條點亮成單一顏色 ——
 *   Wi-Fi 已連線 → 綠色
 *   Wi-Fi 未連線 → 紅色
 * 放開按鈕就回到原本依 Wi-Fi timecode 播放 timeline 的行為。
 *
 * 為什麼要這個功能：穿上整套服裝之後，最常遇到的兩種現場問題是
 * 「某一條燈帶沒亮」與「這塊板子到底有沒有連上現場 AP」。前者要拆開看接頭，
 * 後者要接電腦看 serial。有了這顆按鈕，兩件事一眼就能判斷：
 * 按下去，哪一段沒亮就是哪一段的資料線／電源有問題；顏色是紅的就是沒連上網。
 *
 * 設計重點：這個模式只接管「畫面」，不碰時鐘，也不停收 UDP timecode。
 * 所以按住期間演出時間繼續走，放開的瞬間會直接接回當下應該顯示的畫面，
 * 不會從頭開始、也不會卡住。（對比 local_trigger 的本機備援模式：
 * 那個會接管時鐘並忽略網路 timecode，是完全不同的用途。）
 *
 * 接線：GPIO ── 按鈕 ── GND，使用 INPUT_PULLUP，不需要外接電阻。
 * 導通（按下／切到 ON）時腳位為 LOW。沿用 LocalTrigger 做 debounce。
 */

#include <stdint.h>
#include "led_driver.h"
#include "types.h"

/**
 * 接線檢查按鈕的腳位。
 *
 * 預設 GPIO 9：ESP32-S3-DevKitC-1 上它沒有被任何東西佔用 ——
 * 避開了 LED 資料線（4/5/6/7/15）、本機備援開關（10）、原生 USB（19/20）、
 * UART（43/44）、strapping（0/3/45/46）與 N16R8 的 OPI flash/PSRAM（35-37）。
 * 也不是 strapping pin，所以開機時就算按著（被拉到 LOW）也不會改變啟動模式。
 */
#ifndef WIRING_CHECK_GPIO
#if CONFIG_IDF_TARGET_ESP32
// 傳統 ESP32 的 GPIO 6-11 接在內建 flash 上，拉低會直接開不了機，
// 所以不能沿用 S3 的 9。19 可用、有內部上拉，且預設 config 不會用到它。
// （注意：LOCAL_TRIGGER_GPIO 預設的 10 在傳統 ESP32 上同樣是 flash 腳位，
//   這塊板型若要用本機備援開關必須自行用 -DLOCAL_TRIGGER_GPIO=N 覆寫。）
#define WIRING_CHECK_GPIO 19
#else
#define WIRING_CHECK_GPIO 9
#endif
#endif

/**
 * 檢查畫面的顏色強度（0-255），會再乘上 config 的 max_brightness。
 *
 * 為什麼不是 255：這個模式會讓「所有部位同時全亮」，是整個韌體電流最大的畫面。
 * 580 顆單色 @255、亮度 0.25 約需 2.9A，已經超過 -DLED_MAX_MILLIAMPS=2400，
 * FastLED 會自動壓低亮度 —— 結果是「看起來比較暗」而不是「看起來沒亮」，
 * 反而害檢查者誤判某段燈有問題。160 讓 580 顆約落在 1.8A，在預算之內，
 * 亮度穩定可預期。燈數更多或電源更大時可用 -DWIRING_CHECK_LEVEL=<0-255> 調整。
 */
#ifndef WIRING_CHECK_LEVEL
#define WIRING_CHECK_LEVEL 160
#endif

/** 把所有 output 整條塗成綠（已連線）或紅（未連線）並送出。 */
inline void renderWiringCheck(LedDriver &leds, bool wifi_connected) {
  const uint8_t level = static_cast<uint8_t>(WIRING_CHECK_LEVEL);
  const RgbColor color =
      wifi_connected ? RgbColor{0, level, 0} : RgbColor{level, 0, 0};
  leds.fillAllOutputs(color);
  leds.show();
}
