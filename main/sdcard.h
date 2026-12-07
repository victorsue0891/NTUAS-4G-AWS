#pragma once

#include <stdbool.h>
#include <stdint.h>

// ==================== SD 卡管理 ====================

// 初始化 SD 卡 (SDMMC 1-bit)
bool sdcard_init(void);

// 檢查 SD 卡剩餘空間，低於門檻時自動清理舊日誌
void sdcard_check_space(void);

// 將資料行寫入日期日誌 (YYYYMMDD.log)
void sdcard_log_data(const char *log_line, const char *date_str);

// 記錄系統健康資訊
void sdcard_log_health(const char *level, const char *message, uint32_t value);

// 保存失敗的上傳資料到佇列
void sdcard_save_failed(const char *json_str);

// 取得失敗佇列大小
int sdcard_get_failed_count(void);

// 開始重傳流程（開啟佇列檔案）
bool sdcard_retry_begin(void);

// 標記一筆重傳結果
void sdcard_retry_mark(const char *json_str, bool success);

// 結束重傳流程（替換佇列檔案）
int sdcard_retry_end(void);

// 記錄重啟原因到 SD 卡
void sdcard_log_reset_reason(const char *reason, const char *timestamp);

// 嘗試卸載並重新掛載 SD 卡
bool sdcard_remount(void);
