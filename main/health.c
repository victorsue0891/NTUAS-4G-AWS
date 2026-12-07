// ==================== health.c ====================
// 系統健康監控與診斷

#include "health.h"
#include "common.h"
#include "sdcard.h"
#include "rtc_ds3231.h"
#include "modem.h"

#include <string.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_task_wdt.h"
#include "spi_flash_mmap.h"
#include "esp_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "HEALTH";

static uint32_t s_last_memory_check = 0;
static uint32_t s_last_health_check = 0;

void health_print_system_info(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    ESP_LOGI(TAG, "=== System Information ===");
    ESP_LOGI(TAG, "Firmware: %s", FIRMWARE_VERSION);
    ESP_LOGI(TAG, "Chip: ESP32-S3 Rev %d (%d cores)", chip_info.revision, chip_info.cores);
    ESP_LOGI(TAG, "SDK: %s", esp_get_idf_version());

    uint32_t flash_size;
    if (esp_flash_get_size(NULL, &flash_size) == ESP_OK) {
        ESP_LOGI(TAG, "Flash: %lu MB", flash_size / (1024 * 1024));
    }
    ESP_LOGI(TAG, "Free heap: %lu bytes", (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG, "Min free heap: %lu bytes", (unsigned long)esp_get_minimum_free_heap_size());
    ESP_LOGI(TAG, "==========================");
}

void health_check_reset_reason(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    const char *reason_str;

    switch (reason) {
        case ESP_RST_POWERON:  reason_str = "POWER_ON"; break;
        case ESP_RST_SW:       reason_str = "SOFTWARE"; break;
        case ESP_RST_PANIC:    reason_str = "PANIC"; break;
        case ESP_RST_INT_WDT:  reason_str = "WDT_INT"; break;
        case ESP_RST_TASK_WDT: reason_str = "WDT_TASK"; break;
        case ESP_RST_WDT:      reason_str = "WDT_OTHER"; break;
        case ESP_RST_BROWNOUT: reason_str = "BROWNOUT"; break;
        default:               reason_str = "UNKNOWN"; break;
    }

    ESP_LOGI(TAG, "Last reset reason: %s", reason_str);

    if (g_sd_initialized) {
        char ts[32];
        rtc_get_timestamp_str(ts, sizeof(ts));
        sdcard_log_reset_reason(reason_str, ts);
    }
}

void health_monitor_memory(void)
{
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if (now - s_last_memory_check < MEMORY_CHECK_INTERVAL_MS) return;

    size_t free_heap = esp_get_free_heap_size();
    size_t min_heap = esp_get_minimum_free_heap_size();

    ESP_LOGI(TAG, "Memory: %u free, %u min",
             (unsigned)free_heap, (unsigned)min_heap);

    if (g_health.min_free_heap == 0 || min_heap < g_health.min_free_heap) {
        g_health.min_free_heap = min_heap;
    }

    if (g_sd_initialized) {
        sdcard_log_health("MEMORY", "CHECK", (uint32_t)free_heap);
    }

    if (free_heap < MEMORY_WARNING_THRESHOLD) {
        ESP_LOGW(TAG, "Low memory: %u bytes", (unsigned)free_heap);
        if (g_sd_initialized) {
            sdcard_log_health("WARNING", "LOW_MEMORY", (uint32_t)free_heap);
        }

        if (free_heap < MEMORY_CRITICAL_THRESHOLD) {
            ESP_LOGE(TAG, "CRITICAL: Very low memory, restarting...");
            if (g_sd_initialized) {
                sdcard_log_health("CRITICAL", "RESTART_LOW_MEMORY", (uint32_t)free_heap);
            }
            vTaskDelay(pdMS_TO_TICKS(5000));
            esp_restart();
        }
    }

    s_last_memory_check = now;
}

void health_perform_check(void)
{
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if (now - s_last_health_check < HEALTH_CHECK_INTERVAL_MS) return;

    ESP_LOGI(TAG, "=== System Health Check ===");
    ESP_LOGI(TAG, "Uptime: %lu sec (%.1f hrs)",
             now / 1000, now / 3600000.0f);

    // RTC
    if (!g_rtc_initialized) {
        ESP_LOGW(TAG, "RTC: FAILED");
    } else {
        int y, mo, d, h, mi, s;
        if (rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) {
            ESP_LOGI(TAG, "RTC: %04d-%02d-%02d %02d:%02d:%02d", y, mo, d, h, mi, s);
        }
    }

    // SD
    if (!g_sd_initialized) {
        ESP_LOGW(TAG, "SD Card: FAILED");
    } else {
        ESP_LOGI(TAG, "SD Card: OK");
    }

    // 網路
    if (!g_network_ready) {
        g_network_ready = modem_check_network();
        if (!g_network_ready) {
            ESP_LOGW(TAG, "Network: FAILED");
            g_health.network_errors++;
        } else {
            ESP_LOGI(TAG, "Network: RECOVERED");
        }
    } else {
        ESP_LOGI(TAG, "Network: OK");
    }

    // 上傳統計
    uint32_t success = g_health.upload_attempts - g_health.failed_uploads;
    float rate = g_health.upload_attempts > 0
                 ? (success * 100.0f / g_health.upload_attempts) : 0;
    ESP_LOGI(TAG, "Uploads: %lu OK, %lu failed (%.1f%%)",
             (unsigned long)success, (unsigned long)g_health.failed_uploads, rate);
    ESP_LOGI(TAG, "Network errors: %lu", (unsigned long)g_health.network_errors);
    ESP_LOGI(TAG, "=== Health Check Complete ===");

    s_last_health_check = now;
}
