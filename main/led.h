#pragma once

// ==================== WS2812B 狀態指示燈 ====================
// 優先順序（高→低）：
//   紅色常亮   — 硬體錯誤 (RTC/SD/4G)
//   黃色閃爍   — 感測器離線 (GMX551 >3 分鐘無資料)
//   橙色閃爍   — 上傳失敗 (>3 分鐘未成功)
//   綠色常亮   — 一切正常

typedef enum {
    LED_STATE_OK,              // 綠色常亮
    LED_STATE_SENSOR_OFFLINE,  // 黃色閃爍
    LED_STATE_UPLOAD_FAIL,     // 橙色閃爍
    LED_STATE_HW_ERROR,        // 紅色常亮
} led_state_t;

// 初始化 WS2812B (RMT TX)
void led_init(void);

// 設定目前狀態（由主迴圈判斷後呼叫）
void led_set_state(led_state_t state);

// 週期性更新（處理閃爍，需在主迴圈每 100ms 呼叫）
void led_update(void);
