// ==================== sdcard.c ====================
// SD 卡管理 (SDMMC 1-bit 模式)
// Waveshare 板載 TF 卡槽: CLK=GPIO5, CMD=GPIO4, DATA=GPIO6, CD=GPIO46

#include "sdcard.h"
#include "board_pins.h"
#include "rtc_ds3231.h"
#include "common.h"

#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <ctype.h>

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "ff.h"

static const char *TAG = "SDCARD";

static sdmmc_card_t *s_card = NULL;
static uint32_t s_health_log_size = 0;

// 失敗佇列快取計數
static int s_failed_count = 0;

// SD 寫入失敗計數（用於自動重掛載）
static int s_write_fail_count = 0;
#define SD_REMOUNT_THRESHOLD 5

static void sdcard_fsync_close(FILE *f)
{
    fsync(fileno(f));
    fclose(f);
}

// 重傳用臨時檔案控制代碼
static FILE *s_retry_write_fp = NULL;
static int s_retry_success = 0;
static int s_retry_fail = 0;

bool sdcard_init(void)
{
    ESP_LOGI(TAG, "Initializing SD card (SDMMC 1-bit)...");

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 1;  // 1-bit 模式
    slot_config.clk = SD_CLK_PIN;
    slot_config.cmd = SD_CMD_PIN;
    slot_config.d0  = SD_DATA_PIN;
    slot_config.cd  = SD_CD_PIN;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files              = 5,
        .allocation_unit_size   = 16 * 1024,
    };

    esp_err_t ret = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_config,
                                             &mount_config, &s_card);
    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "SD mount failed (check FAT32 format)");
        } else {
            ESP_LOGE(TAG, "SD init failed: %s", esp_err_to_name(ret));
        }
        return false;
    }

    sdmmc_card_print_info(stdout, s_card);

    // 初始化健康日誌大小計數
    struct stat st;
    if (stat(SD_MOUNT_POINT "/system_health.log", &st) == 0) {
        s_health_log_size = (uint32_t)st.st_size;
        ESP_LOGI(TAG, "system_health.log size: %lu bytes", s_health_log_size);
    }

    // 初始化失敗佇列計數
    s_failed_count = sdcard_get_failed_count();
    if (s_failed_count > 0) {
        ESP_LOGI(TAG, "Found %d entries in failed queue", s_failed_count);
    }

    sdcard_check_space();
    ESP_LOGI(TAG, "SD card initialized");
    return true;
}

void sdcard_check_space(void)
{
    FATFS *fs;
    DWORD fre_clust;
    FRESULT res = f_getfree("0:", &fre_clust, &fs);
    if (res != FR_OK) return;

    uint64_t free_mb = ((uint64_t)fre_clust * fs->csize * 512) / (1024 * 1024);
    uint64_t total_mb = ((uint64_t)(fs->n_fatent - 2) * fs->csize * 512) / (1024 * 1024);

    if (free_mb < SD_MIN_FREE_SPACE_MB) {
        ESP_LOGW(TAG, "SD space low! %llu MB free / %llu MB total", free_mb, total_mb);
        sdcard_log_health("WARN", "SD_SPACE_LOW_MB", (uint32_t)free_mb);

        // 刪除最舊日誌 (最多 5 個)
        for (int i = 0; i < 5; i++) {
            DIR *dir = opendir(SD_MOUNT_POINT);
            if (!dir) break;

            char oldest[32] = "";
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                const char *name = entry->d_name;
                int nlen = strlen(name);
                if (nlen == 12 && isdigit((unsigned char)name[0]) && strcmp(name + 8, ".log") == 0) {
                    if (oldest[0] == '\0' || strcmp(name, oldest) < 0) {
                        strncpy(oldest, name, sizeof(oldest) - 1);
                    }
                }
            }
            closedir(dir);

            if (oldest[0] == '\0') break;

            char path[64];
            snprintf(path, sizeof(path), "%s/%s", SD_MOUNT_POINT, oldest);
            ESP_LOGI(TAG, "Deleting old log: %s", path);
            remove(path);

            res = f_getfree("0:", &fre_clust, &fs);
            if (res == FR_OK) {
                free_mb = ((uint64_t)fre_clust * fs->csize * 512) / (1024 * 1024);
                if (free_mb >= SD_MIN_FREE_SPACE_MB) break;
            }
        }
    }
}

void sdcard_log_data(const char *log_line, const char *date_str)
{
    char path[64];
    snprintf(path, sizeof(path), "%s/%s.log", SD_MOUNT_POINT, date_str);

    FILE *f = fopen(path, "a");
    if (!f) {
        s_write_fail_count++;
        if (s_write_fail_count >= SD_REMOUNT_THRESHOLD) {
            g_sd_initialized = sdcard_remount();
            s_write_fail_count = 0;
        }
        ESP_LOGE(TAG, "Failed to open %s", path);
        return;
    }
    s_write_fail_count = 0;
    fprintf(f, "%s\n", log_line);
    sdcard_fsync_close(f);
}

void sdcard_log_health(const char *level, const char *message, uint32_t value)
{
    // 日誌輪轉
    if (s_health_log_size >= HEALTH_LOG_MAX_BYTES) {
        remove(SD_MOUNT_POINT "/system_health.bak");
        rename(SD_MOUNT_POINT "/system_health.log",
               SD_MOUNT_POINT "/system_health.bak");
        s_health_log_size = 0;
        ESP_LOGI(TAG, "Health log rotated");
    }

    FILE *f = fopen(SD_MOUNT_POINT "/system_health.log", "a");
    if (!f) return;

    char ts[32];
    rtc_get_timestamp_str(ts, sizeof(ts));
    int written = fprintf(f, "%s|%s|%s|%lu\n", ts, level, message, (unsigned long)value);
    sdcard_fsync_close(f);

    if (written > 0) s_health_log_size += written;
}

void sdcard_save_failed(const char *json_str)
{
    // 佇列滿時 FIFO 移除最舊一筆
    if (s_failed_count >= MAX_QUEUE_SIZE) {
        ESP_LOGW(TAG, "Queue full (%d/%d), dropping oldest", s_failed_count, MAX_QUEUE_SIZE);
        sdcard_log_health("WARN", "QUEUE_FULL_DROP", s_failed_count);

        FILE *rf = fopen(FAILED_QUEUE_FILE, "r");
        if (rf) {
            char skip[512];
            fgets(skip, sizeof(skip), rf);  // 跳過第一行

            FILE *wf = fopen(TEMP_QUEUE_FILE, "w");
            if (wf) {
                char buf[512];
                while (fgets(buf, sizeof(buf), rf)) {
                    fputs(buf, wf);
                }
                sdcard_fsync_close(wf);
                fclose(rf);
                rename(FAILED_QUEUE_FILE, FAILED_QUEUE_FILE ".bak");
                rename(TEMP_QUEUE_FILE, FAILED_QUEUE_FILE);
                remove(FAILED_QUEUE_FILE ".bak");
                s_failed_count--;
            } else {
                fclose(rf);
            }
        }
    }

    FILE *f = fopen(FAILED_QUEUE_FILE, "a");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open failed queue");
        return;
    }
    fprintf(f, "%s\n", json_str);
    sdcard_fsync_close(f);
    s_failed_count++;
    ESP_LOGI(TAG, "Saved to failed queue (size: %d)", s_failed_count);
}

int sdcard_get_failed_count(void)
{
    FILE *f = fopen(FAILED_QUEUE_FILE, "r");
    if (!f) return 0;

    int count = 0;
    char buf[512];
    while (fgets(buf, sizeof(buf), f)) {
        // 去除空行
        char *p = buf;
        while (*p == ' ' || *p == '\r' || *p == '\n') p++;
        if (*p != '\0') count++;
    }
    fclose(f);
    return count;
}

bool sdcard_retry_begin(void)
{
    remove(TEMP_QUEUE_FILE);
    s_retry_write_fp = fopen(TEMP_QUEUE_FILE, "w");
    if (!s_retry_write_fp) return false;
    s_retry_success = 0;
    s_retry_fail = 0;
    return true;
}

void sdcard_retry_mark(const char *json_str, bool success)
{
    if (success) {
        s_retry_success++;
    } else {
        if (s_retry_write_fp) {
            fprintf(s_retry_write_fp, "%s\n", json_str);
        }
        s_retry_fail++;
    }
}

int sdcard_retry_end(void)
{
    if (s_retry_write_fp) {
        sdcard_fsync_close(s_retry_write_fp);
        s_retry_write_fp = NULL;
    }

    if (s_retry_fail > 0) {
        rename(FAILED_QUEUE_FILE, FAILED_QUEUE_FILE ".bak");
        rename(TEMP_QUEUE_FILE, FAILED_QUEUE_FILE);
        remove(FAILED_QUEUE_FILE ".bak");
        s_failed_count = s_retry_fail;
    } else {
        remove(FAILED_QUEUE_FILE);
        remove(TEMP_QUEUE_FILE);
        s_failed_count = 0;
    }

    ESP_LOGI(TAG, "Retry done: %d OK, %d failed, %d remaining",
             s_retry_success, s_retry_fail, s_failed_count);
    return s_retry_success;
}

void sdcard_log_reset_reason(const char *reason, const char *timestamp)
{
    FILE *f = fopen(SD_MOUNT_POINT "/reset_log.txt", "a");
    if (!f) return;
    fprintf(f, "%s,%s\n", timestamp, reason);
    sdcard_fsync_close(f);
}

bool sdcard_remount(void)
{
    ESP_LOGW(TAG, "Attempting SD remount...");
    esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
    s_card = NULL;
    vTaskDelay(pdMS_TO_TICKS(1000));
    return sdcard_init();
}
