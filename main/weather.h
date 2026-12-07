#pragma once

// ==================== 氣象站 (Gill GMX551) 資料讀取 ====================

#include "common.h"

// 初始化氣象站 UART
void weather_init(void);

// 從 UART 讀取氣象資料（保留最新一筆），有新資料回傳 true
bool weather_read(sensor_data_t *data);

// 解析 GMX551 格式字串
bool weather_parse(const char *line, sensor_data_t *data);

// 驗證感測器數值範圍
bool weather_validate(const sensor_data_t *data);

// 清空 UART 接收緩衝區
void weather_flush_rx(void);
