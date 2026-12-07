#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// ==================== 韌體版本 ====================
#define FIRMWARE_VERSION "v3.1.0"

// ==================== 時間間隔常數 ====================
#define UPLOAD_INTERVAL_MS       60000    // 60 秒上傳一次
#define MODULE_CHECK_INTERVAL_MS 120000   // 2 分鐘檢查 4G 模組
#define MODULE_RESET_COOLDOWN_MS 300000   // 重置冷卻 5 分鐘
#define HEALTH_CHECK_INTERVAL_MS 600000   // 10 分鐘健康檢查
#define MEMORY_CHECK_INTERVAL_MS 1800000  // 30 分鐘記憶體監控
#define RETRY_QUEUE_INTERVAL_MS  300000   // 5 分鐘重傳佇列
#define SD_CHECK_INTERVAL_MS     3600000  // 1 小時檢查 SD 卡
#define RTC_RETRY_INTERVAL_MS    60000    // RTC 重試間隔

// ==================== 上傳重試設定 ====================
#define MAX_UPLOAD_RETRIES       3
#define RETRY_DELAY_MS           5000

// ==================== 資料欄位常數 ====================
#define MAX_FIELDS               15
#define FIELD_SIZE               16

// ==================== SD 卡設定 ====================
#define SD_MIN_FREE_SPACE_MB     10
#define SD_MOUNT_POINT           "/sdcard"

// ==================== 失敗佇列設定 ====================
#define FAILED_QUEUE_FILE        "/sdcard/failed_queue.txt"
#define TEMP_QUEUE_FILE          "/sdcard/failed_temp.txt"
#define MAX_QUEUE_SIZE           100

// ==================== 記憶體門檻 ====================
#define MEMORY_WARNING_THRESHOLD  20000   // 20KB
#define MEMORY_CRITICAL_THRESHOLD 15000   // 15KB

// ==================== 資料驗證範圍 ====================
#define WIND_SPEED_MAX           50.0f    // m/s
#define WIND_DIR_MAX             360.0f   // degrees
#define TEMP_MIN                 -40.0f   // °C
#define TEMP_MAX                 60.0f    // °C
#define HUMIDITY_MIN             0.0f     // %
#define HUMIDITY_MAX             100.0f   // %
#define PRESSURE_MIN             850.0f   // hPa
#define PRESSURE_MAX             1100.0f  // hPa
#define SOLAR_MAX                1500.0f  // W/m²

// ==================== 4G 模組健康監控 ====================
#define MAX_MODULE_FAILURES      3

// ==================== 健康日誌輪轉 ====================
#define HEALTH_LOG_MAX_BYTES     (1024UL * 1024UL)  // 1 MB

// ==================== NTP 設定 ====================
#define NTP_SERVER_COUNT         3

// ==================== Uptime 保護 ====================
#define MAX_UPTIME_MS            (48UL * 3600UL * 1000UL)  // 48 小時強制重啟

// ==================== 感測器資料結構 ====================
typedef struct {
    char timestamp[15];       // YYYYMMDDHHMMSS
    char id[8];               // 站點 ID
    char WD[FIELD_SIZE];      // 風向
    char WS[FIELD_SIZE];      // 風速
    char CDIR[FIELD_SIZE];    // 修正風向
    char PRESS[FIELD_SIZE];   // 氣壓
    char RH[FIELD_SIZE];      // 相對濕度
    char TEMP[FIELD_SIZE];    // 溫度
    char DEWPOINT[FIELD_SIZE]; // 露點
    char PRECIPt[FIELD_SIZE]; // 總降雨量
    char PRECIPi[FIELD_SIZE]; // 瞬間降雨量
    char SOLAR[FIELD_SIZE];   // 太陽輻射
} sensor_data_t;

// ==================== 系統健康結構 ====================
typedef struct {
    uint32_t upload_attempts;
    uint32_t failed_uploads;
    uint32_t network_errors;
    size_t   min_free_heap;
} system_health_t;

// ==================== 全域狀態 (extern) ====================
extern sensor_data_t g_sensor_data;
extern system_health_t g_health;
extern bool g_rtc_initialized;
extern bool g_network_ready;
extern bool g_sd_initialized;
