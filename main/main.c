// ==================== main.c ====================
// ESP32-S3 自動氣象站 (Waveshare ESP32-S3-SIM7670G-4G)
// Code base: ESP-IDF
// 感測器: Gill GMX551 Non-GPS
// 通訊: SIM7670G 4G (UART AT 指令)
// 儲存: TF Card (SDMMC) + DS3231 RTC (I2C)
// 供電: 外部 5V + 18650 電池備援

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"

#include "common.h"
#include "board_pins.h"
#include "config.h"
#include "modem.h"
#include "weather.h"
#include "sdcard.h"
#include "rtc_ds3231.h"
#include "upload.h"
#include "health.h"
#include "led.h"

static const char *TAG = "MAIN";

// ==================== 全域變數 ====================
sensor_data_t   g_sensor_data = {0};
system_health_t g_health      = {0};
bool g_rtc_initialized = false;
bool g_network_ready   = false;
bool g_sd_initialized  = false;

// 計時器
static uint32_t s_last_upload       = 0;
static uint32_t s_last_module_check = 0;
static uint32_t s_last_rtc_retry    = 0;
static uint32_t s_last_sd_check     = 0;
static uint32_t s_last_retry_queue  = 0;
static uint32_t s_last_net_retry    = 0;

// 4G 模組健康
static int s_module_failures       = 0;
static uint32_t s_last_module_reset = 0;

// 感測器離線追蹤
static int s_sensor_offline_count   = 0;

// 上傳狀態追蹤
static uint32_t s_last_upload_ok    = 0;
static bool     s_has_fresh_data    = false;

// NTP 同步追蹤
static int s_last_sync_day = -1;

// ==================== NTP 同步與 RTC 更新 ====================
static bool sync_ntp_to_rtc(void)
{
    int y, mo, d, h, mi, s;
    if (modem_sync_ntp(&y, &mo, &d, &h, &mi, &s)) {
        if (g_rtc_initialized) {
            rtc_ds3231_set(y, mo, d, h, mi, s);
        }
        s_last_sync_day = d;
        return true;
    }
    return false;
}

// ==================== 午夜 NTP 同步 ====================
static void check_midnight_sync(void)
{
    if (!g_rtc_initialized || !g_network_ready) return;

    int y, mo, d, h, mi, s;
    if (!rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) return;

    // 新的一天且在 00:00~00:04 之間：同步 NTP 後自動重啟
    if (d != s_last_sync_day && h == 0 && mi < 5) {
        ESP_LOGI(TAG, "Midnight NTP sync...");
        sync_ntp_to_rtc();

        ESP_LOGW(TAG, "Daily scheduled reboot...");
        if (g_sd_initialized) {
            sdcard_log_health("REBOOT", "DAILY_SCHEDULED", 0);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    }

    // 窗口結束後更新 day（若錯過 00:00~00:04 窗口則不重啟）
    if (d != s_last_sync_day && (h > 0 || mi >= 5)) {
        s_last_sync_day = d;
    }
}

// ==================== app_main ====================
void app_main(void)
{
    ESP_LOGI(TAG, "\n\n=== ESP32-S3 Weather Station Logger ===");
    ESP_LOGI(TAG, "Board: Waveshare ESP32-S3-SIM7670G-4G");

    // 系統資訊
    health_print_system_info();

    // 啟用看門狗 (120 秒)
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms    = 120000,
        .idle_core_mask = 0x01,  // Core 0
        .trigger_panic  = true,
    };
    esp_task_wdt_reconfigure(&wdt_cfg);
    esp_task_wdt_add(NULL);
    ESP_LOGI(TAG, "Watchdog enabled (120s)");

    // 初始化感測器資料
    strncpy(g_sensor_data.id, NTUASAWS_ID, sizeof(g_sensor_data.id) - 1);

    // 初始化各子系統
    // 1. RTC (I2C)
    g_rtc_initialized = rtc_ds3231_init();

    // 2. SD 卡 (SDMMC)
    g_sd_initialized = sdcard_init();

    // 3. 檢查重啟原因
    health_check_reset_reason();

    // 4. LED 指示燈
    led_init();

    // 5. 氣象站 UART
    weather_init();

    // 6. 4G 模組
    modem_init();

    // 7. 等待網路就緒 (最多 2 分鐘)
    ESP_LOGI(TAG, "Waiting for network...");
    for (int i = 0; i < 24 && !g_network_ready; i++) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(5000));
        g_network_ready = modem_check_network();
        ESP_LOGI(TAG, "Network check %d/24... %s", i + 1, g_network_ready ? "OK" : "...");
    }

    if (g_network_ready) {
        ESP_LOGI(TAG, "Network ready!");
    } else {
        ESP_LOGW(TAG, "Network not ready, will retry in loop");
    }

    // 7. NTP 同步
    if (sync_ntp_to_rtc()) {
        ESP_LOGI(TAG, "NTP time synchronized!");
    } else {
        ESP_LOGW(TAG, "NTP sync failed, using RTC time");
    }

    ESP_LOGI(TAG, "=== System initialized ===\n");

    // ==================== 主迴圈 ====================
    while (1) {
        esp_task_wdt_reset();
        uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

        // 記憶體監控
        health_monitor_memory();

        // 健康檢查
        health_perform_check();

        // 4G 模組健康檢查
        if (now - s_last_module_check >= MODULE_CHECK_INTERVAL_MS) {
            if (!modem_check_health()) {
                s_module_failures++;
                ESP_LOGW(TAG, "Module health failed (%d/%d)",
                         s_module_failures, MAX_MODULE_FAILURES);

                if (s_module_failures >= MAX_MODULE_FAILURES &&
                    (now - s_last_module_reset) >= MODULE_RESET_COOLDOWN_MS) {
                    ESP_LOGE(TAG, "CRITICAL: Module hung, resetting...");
                    if (g_sd_initialized) {
                        sdcard_log_health("CRITICAL", "MODULE_HUNG_RESET", s_module_failures);
                    }
                    modem_full_reset();
                    s_last_module_reset = now;
                    s_module_failures = 0;
                    g_network_ready = false;
                }
            } else {
                if (s_module_failures > 0) {
                    ESP_LOGI(TAG, "Module recovered");
                }
                s_module_failures = 0;
            }
            s_last_module_check = now;
        }

        // RTC 重試
        if (!g_rtc_initialized && (now - s_last_rtc_retry >= RTC_RETRY_INTERVAL_MS)) {
            ESP_LOGI(TAG, "Retrying RTC...");
            g_rtc_initialized = rtc_ds3231_init();
            s_last_rtc_retry = now;
        }

        // SD 卡空間檢查
        if (g_sd_initialized && (now - s_last_sd_check >= SD_CHECK_INTERVAL_MS)) {
            sdcard_check_space();
            s_last_sd_check = now;
        }

        // 重傳失敗佇列
        if (g_sd_initialized && g_network_ready &&
            (now - s_last_retry_queue >= RETRY_QUEUE_INTERVAL_MS)) {
            upload_retry_failed();
            s_last_retry_queue = now;
        }

        // Uptime 保護：超過上限強制重啟
        if (now > MAX_UPTIME_MS) {
            ESP_LOGW(TAG, "Max uptime reached, forced reboot");
            if (g_sd_initialized) {
                sdcard_log_health("REBOOT", "MAX_UPTIME", now / 1000);
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_restart();
        }

        // 午夜 NTP 同步
        check_midnight_sync();

        // 網路重試 (非阻塞)
        if (!g_network_ready) {
            if (now - s_last_net_retry >= 5000) {
                g_network_ready = modem_check_network();
                s_last_net_retry = now;
            }
            led_set_state(LED_STATE_UPLOAD_FAIL);
            led_update();
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        // 讀取氣象資料
        if (weather_read(&g_sensor_data)) {
            s_sensor_offline_count = 0;
            s_has_fresh_data = true;
        } else {
            s_sensor_offline_count++;
            if (s_sensor_offline_count == 10) {
                ESP_LOGW(TAG, "Sensor offline for %d cycles", s_sensor_offline_count);
                if (g_sd_initialized) {
                    sdcard_log_health("WARNING", "SENSOR_OFFLINE", s_sensor_offline_count);
                }
            }
        }

        // 定時上傳 (需有新鮮資料且有效時間戳)
        if (now - s_last_upload >= UPLOAD_INTERVAL_MS) {
            if (s_has_fresh_data && g_sensor_data.timestamp[0] != '\0' &&
                (g_sensor_data.timestamp[0] != '0' || g_sensor_data.timestamp[1] != '0')) {
                if (upload_data_with_retry(&g_sensor_data)) {
                    s_last_upload_ok = now;
                    s_module_failures = 0;
                }
            } else {
                ESP_LOGW(TAG, "Skipping upload: %s",
                         !s_has_fresh_data ? "no fresh data" : "no valid timestamp");
            }
            s_has_fresh_data = false;
            s_last_upload = now;
        }

        // LED 狀態指示燈更新
        led_state_t led = LED_STATE_OK;
        if (!g_rtc_initialized || !g_sd_initialized || s_module_failures >= MAX_MODULE_FAILURES) {
            led = LED_STATE_HW_ERROR;
        } else if (s_sensor_offline_count >= 1800) {
            led = LED_STATE_SENSOR_OFFLINE;
        } else if (now - s_last_upload_ok >= 180000 && s_last_upload_ok > 0) {
            led = LED_STATE_UPLOAD_FAIL;
        }
        led_set_state(led);
        led_update();

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
