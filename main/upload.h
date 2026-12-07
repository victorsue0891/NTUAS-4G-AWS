#pragma once

#include "common.h"
#include <stdbool.h>

// ==================== HTTP 上傳 ====================

// 透過 SIM7670G AT 指令上傳 JSON 資料到伺服器
bool upload_data(const sensor_data_t *data);

// 帶重試的上傳（失敗時自動重試並存入佇列）
bool upload_data_with_retry(const sensor_data_t *data);

// 重傳失敗佇列中的資料
void upload_retry_failed(void);
