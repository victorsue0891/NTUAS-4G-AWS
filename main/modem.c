// ==================== modem.c ====================
// SIM7670G 4G 模組控制 (UART AT 指令)
// Waveshare ESP32-S3-SIM7670G-4G 板載 SIM7670G
// AT 指令集參考: SIM76XX_Series_AT_Command_Manual_V1.01

#include "modem.h"
#include "board_pins.h"
#include "common.h"
#include "config.h"
#include "rtc_ds3231.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "MODEM";

#define MODEM_UART_BUF_SIZE  1024
#define AT_RESP_BUF_SIZE     512

// NTP 伺服器列表
static const char *ntp_servers[] = {
    "time.google.com",
    "pool.ntp.org",
    "time.windows.com"
};
static int current_ntp_server = 0;

// ==================== 初始化 ====================
void modem_init(void)
{
    ESP_LOGI(TAG, "Initializing SIM7670G UART...");

    uart_config_t uart_cfg = {
        .baud_rate  = SIM7670G_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (!uart_is_driver_installed(SIM7670G_UART_NUM)) {
        ESP_ERROR_CHECK(uart_driver_install(SIM7670G_UART_NUM, MODEM_UART_BUF_SIZE * 2,
                                            MODEM_UART_BUF_SIZE, 0, NULL, 0));
        ESP_ERROR_CHECK(uart_param_config(SIM7670G_UART_NUM, &uart_cfg));
        ESP_ERROR_CHECK(uart_set_pin(SIM7670G_UART_NUM, SIM7670G_TX_PIN, SIM7670G_RX_PIN,
                                      UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    }

    // 注意: 此開發板的 SIM7670G 電源由 DIP 開關控制，
    // 沒有 PWRKEY GPIO 可用，無法從軟體執行硬體開關機。

    // 等待模組啟動
    vTaskDelay(pdMS_TO_TICKS(5000));

    char resp[AT_RESP_BUF_SIZE];

    // 測試 AT 連線 (重試最多 5 次確認模組可通訊)
    bool at_ok = false;
    for (int i = 0; i < 5; i++) {
        int len = modem_send_at("AT", resp, sizeof(resp), 2000);
        ESP_LOGI(TAG, "AT test %d/5 (TX=GPIO%d, RX=GPIO%d): len=%d resp=[%s]",
                 i + 1, SIM7670G_TX_PIN, SIM7670G_RX_PIN, len, len > 0 ? resp : "(empty)");
        if (len > 0 && strstr(resp, "OK")) {
            at_ok = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    // 如果主腳位失敗，嘗試其他可能的 GPIO 組合
    if (!at_ok) {
        ESP_LOGW(TAG, "Primary pins failed. Trying alternate GPIO pairs...");
        static const int alt_tx[] = {11, 43, 14};
        static const int alt_rx[] = {12, 44, 21};
        for (int p = 0; p < 3 && !at_ok; p++) {
            ESP_LOGI(TAG, "Trying TX=GPIO%d, RX=GPIO%d ...", alt_tx[p], alt_rx[p]);
            uart_set_pin(SIM7670G_UART_NUM, alt_tx[p], alt_rx[p],
                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
            uart_flush_input(SIM7670G_UART_NUM);
            vTaskDelay(pdMS_TO_TICKS(500));
            for (int i = 0; i < 3 && !at_ok; i++) {
                int len = modem_send_at("AT", resp, sizeof(resp), 2000);
                ESP_LOGI(TAG, "  AT try %d/3: len=%d resp=[%s]", i + 1, len, len > 0 ? resp : "(empty)");
                if (len > 0 && strstr(resp, "OK")) {
                    at_ok = true;
                    ESP_LOGW(TAG, "*** FOUND MODEM on TX=GPIO%d, RX=GPIO%d ***", alt_tx[p], alt_rx[p]);
                    ESP_LOGW(TAG, "*** Update SIM7670G_TX_PIN/RX_PIN in board_pins.h! ***");
                }
                vTaskDelay(pdMS_TO_TICKS(1000));
            }
        }
        if (!at_ok) {
            // 恢復原腳位
            uart_set_pin(SIM7670G_UART_NUM, SIM7670G_TX_PIN, SIM7670G_RX_PIN,
                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
            ESP_LOGE(TAG, "MODEM NOT RESPONDING on any known pin combination!");
            ESP_LOGE(TAG, "Check: 1) 4G DIP=ON  2) USB DIP=OFF  3) Module powered (LED blinking?)");
        }
    }

    // 關閉回顯
    modem_send_at("ATE0", resp, sizeof(resp), 1000);

    // 重啟射頻
    ESP_LOGI(TAG, "Resetting network function...");
    modem_send_at("AT+CFUN=0", resp, sizeof(resp), 3000);
    vTaskDelay(pdMS_TO_TICKS(2000));
    modem_send_at("AT+CFUN=1", resp, sizeof(resp), 3000);

    // 等待模組完成初始化
    ESP_LOGI(TAG, "Waiting for module initialization...");
    vTaskDelay(pdMS_TO_TICKS(10000));

    // 清空緩衝區
    uart_flush_input(SIM7670G_UART_NUM);

    // 檢查 SIM 卡 (重試最多 3 次)
    bool sim_ready = false;
    for (int i = 0; i < 3 && !sim_ready; i++) {
        int len = modem_send_at("AT+CPIN?", resp, sizeof(resp), 3000);
        ESP_LOGI(TAG, "CPIN response (%d): %.*s", i + 1, len > 0 ? len : 0, resp);
        if (len > 0 && strstr(resp, "READY")) {
            sim_ready = true;
            ESP_LOGI(TAG, "SIM card is ready");
        } else {
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
    if (!sim_ready) {
        ESP_LOGW(TAG, "SIM card not ready!");
    }

    // 設定 APN
    char apn_cmd[64];
    snprintf(apn_cmd, sizeof(apn_cmd), "AT+CGDCONT=1,\"IP\",\"%s\"", SIM_APN);
    modem_send_at(apn_cmd, resp, sizeof(resp), 2000);

    // 啟動 PDP context
    modem_send_at("AT+CGACT=1,1", resp, sizeof(resp), 5000);

    vTaskDelay(pdMS_TO_TICKS(2000));
    ESP_LOGI(TAG, "SIM7670G initialized");
}

// ==================== AT 指令發送 ====================
int modem_send_at(const char *cmd, char *resp_buf, int resp_buf_size, uint32_t timeout_ms)
{
    // 發送指令
    uart_write_bytes(SIM7670G_UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(SIM7670G_UART_NUM, "\r\n", 2);

    // 接收回應
    int total = 0;
    uint32_t start = xTaskGetTickCount();
    uint32_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);

    memset(resp_buf, 0, resp_buf_size);

    while ((xTaskGetTickCount() - start) < timeout_ticks) {
        int avail = resp_buf_size - total - 1;
        if (avail <= 0) break;

        int len = uart_read_bytes(SIM7670G_UART_NUM, (uint8_t *)resp_buf + total,
                                   avail, pdMS_TO_TICKS(100));
        if (len > 0) {
            total += len;
            resp_buf[total] = '\0';

            // 檢查是否收到完整回應
            if (strstr(resp_buf, "OK\r\n") || strstr(resp_buf, "OK\n") ||
                strstr(resp_buf, "ERROR\r\n") || strstr(resp_buf, "ERROR\n")) {
                break;
            }
        }

        // 定期餵狗
        esp_task_wdt_reset();
    }

    if (total > 0) {
        ESP_LOGD(TAG, "AT [%s] -> %s", cmd, resp_buf);
    }
    return total > 0 ? total : -1;
}

// ==================== 檢查網路 ====================
bool modem_check_network(void)
{
    char resp[AT_RESP_BUF_SIZE];

    // 1. GPRS 附著
    modem_send_at("AT+CGATT?", resp, sizeof(resp), 2000);
    ESP_LOGI(TAG, "CGATT: %s", resp);
    if (!strstr(resp, "+CGATT: 1")) return false;

    // 2. 網路註冊 (LTE 用 CEREG，fallback 到 CREG)
    modem_send_at("AT+CEREG?", resp, sizeof(resp), 2000);
    ESP_LOGI(TAG, "CEREG: %s", resp);
    bool reg_ok = false;
    if (strstr(resp, ",1") || strstr(resp, ",5") || strstr(resp, ",6") || strstr(resp, ",7")) {
        reg_ok = true;
    } else {
        // fallback: 傳統 CS 註冊
        modem_send_at("AT+CREG?", resp, sizeof(resp), 2000);
        ESP_LOGI(TAG, "CREG: %s", resp);
        if (strstr(resp, ",1") || strstr(resp, ",5") || strstr(resp, ",6") || strstr(resp, ",7")) {
            reg_ok = true;
        }
    }
    if (!reg_ok) return false;

    // 3. IP 位址
    modem_send_at("AT+CGPADDR=1", resp, sizeof(resp), 2000);
    ESP_LOGI(TAG, "CGPADDR: %s", resp);
    if (!strstr(resp, "+CGPADDR:")) return false;
    if (strstr(resp, "0.0.0.0")) return false;

    // 解析 IP
    char *quote = strchr(resp, '"');
    if (quote) {
        char *end = strchr(quote + 1, '"');
        if (end) {
            *end = '\0';
            ESP_LOGI(TAG, "Module IP: %s", quote + 1);
        }
    }
    return true;
}

// ==================== PDP 重連 ====================
bool modem_reconnect_pdp(void)
{
    char resp[AT_RESP_BUF_SIZE];
    ESP_LOGW(TAG, "Attempting PDP reconnection...");

    modem_send_at("AT+CGACT=0,1", resp, sizeof(resp), 5000);
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(2000));

    modem_send_at("AT+CGACT=1,1", resp, sizeof(resp), 8000);
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(3000));

    if (modem_check_network()) {
        ESP_LOGI(TAG, "PDP reconnection successful");
        return true;
    }
    ESP_LOGE(TAG, "PDP reconnection failed");
    return false;
}

// ==================== AT 測試 ====================
bool modem_test_at(void)
{
    uart_flush_input(SIM7670G_UART_NUM);
    char resp[64];
    int len = modem_send_at("AT", resp, sizeof(resp), 2000);
    return (len > 0 && strstr(resp, "OK"));
}

// ==================== 健康檢查 ====================
bool modem_check_health(void)
{
    ESP_LOGI(TAG, "Checking 4G module health...");
    char resp[AT_RESP_BUF_SIZE];

    if (!modem_test_at()) {
        ESP_LOGE(TAG, "Health: No AT response");
        return false;
    }

    modem_send_at("AT+CPIN?", resp, sizeof(resp), 3000);
    if (!strstr(resp, "+CPIN: READY")) {
        ESP_LOGE(TAG, "Health: SIM not ready");
        return false;
    }

    modem_send_at("AT+CEREG?", resp, sizeof(resp), 3000);
    if (!strstr(resp, ",1") && !strstr(resp, ",5") && !strstr(resp, ",6") && !strstr(resp, ",7")) {
        // fallback 到 CREG
        modem_send_at("AT+CREG?", resp, sizeof(resp), 3000);
        if (!strstr(resp, ",1") && !strstr(resp, ",5") && !strstr(resp, ",6") && !strstr(resp, ",7")) {
            ESP_LOGE(TAG, "Health: Not registered");
            return false;
        }
    }

    ESP_LOGI(TAG, "Module health: OK");
    return true;
}

// ==================== 軟體重置 ====================
void modem_software_reset(void)
{
    char resp[AT_RESP_BUF_SIZE];
    ESP_LOGW(TAG, "Software resetting module...");

    modem_send_at("AT+CFUN=0", resp, sizeof(resp), 3000);
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(3000));

    modem_send_at("AT+CFUN=1,1", resp, sizeof(resp), 3000);
    esp_task_wdt_reset();

    // 等待重啟
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_task_wdt_reset();
    }

    uart_flush_input(SIM7670G_UART_NUM);
    vTaskDelay(pdMS_TO_TICKS(2000));
    modem_init();
}

// ==================== 硬體重置 ====================
// 注意: Waveshare ESP32-S3-SIM7670G-4G 開發板的 SIM7670G 電源由 DIP 開關控制，
// ESP32-S3 沒有 GPIO 連接到模組的 PWRKEY 或 RESET 腳位。
// 此函式僅記錄警告，無法執行實際硬體重置。
// 如模組完全無回應，需手動關閉再開啟 DIP 開關上的 4G 電源。
void modem_hardware_reset(void)
{
    ESP_LOGW(TAG, "Hardware reset NOT available on this board!");
    ESP_LOGW(TAG, "SIM7670G power is controlled by DIP switch only.");
    ESP_LOGW(TAG, "If module is unresponsive, manually toggle 4G DIP switch.");
}

// ==================== 完整重置 ====================
void modem_full_reset(void)
{
    ESP_LOGW(TAG, "=== Full module reset (software only) ===");

    modem_software_reset();
    vTaskDelay(pdMS_TO_TICKS(3000));

    if (modem_test_at()) {
        ESP_LOGI(TAG, "Software reset successful");
        return;
    }

    // 嘗試第二次軟體重置 (更積極的方式)
    ESP_LOGW(TAG, "First reset failed, attempting aggressive reset...");
    char resp[AT_RESP_BUF_SIZE];

    // 嘗試直接重開機指令
    modem_send_at("AT+CRESET", resp, sizeof(resp), 3000);
    esp_task_wdt_reset();

    // 等待模組重啟
    for (int i = 0; i < 25; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_task_wdt_reset();
    }

    uart_flush_input(SIM7670G_UART_NUM);
    vTaskDelay(pdMS_TO_TICKS(2000));
    modem_init();
    vTaskDelay(pdMS_TO_TICKS(3000));

    if (modem_test_at()) {
        ESP_LOGI(TAG, "Aggressive reset successful");
    } else {
        ESP_LOGE(TAG, "CRITICAL: All software resets failed!");
        ESP_LOGE(TAG, "Manual power cycle required (toggle 4G DIP switch)");
        modem_hardware_reset();  // 記錄提示
    }
}

// ==================== NTP 時間同步 ====================
bool modem_sync_ntp(int *out_year, int *out_month, int *out_day,
                    int *out_hour, int *out_minute, int *out_second)
{
    char resp[AT_RESP_BUF_SIZE];
    ESP_LOGI(TAG, "Syncing NTP time...");

    for (int attempt = 0; attempt < NTP_SERVER_COUNT; attempt++) {
        int idx = (current_ntp_server + attempt) % NTP_SERVER_COUNT;
        ESP_LOGI(TAG, "Trying NTP server: %s", ntp_servers[idx]);
        esp_task_wdt_reset();

        // DNS 解析測試
        char dns_cmd[80];
        snprintf(dns_cmd, sizeof(dns_cmd), "AT+CDNSGIP=\"%s\"", ntp_servers[idx]);
        modem_send_at(dns_cmd, resp, sizeof(resp), 10000);
        esp_task_wdt_reset();

        if (!strstr(resp, "+CDNSGIP: 1")) {
            ESP_LOGW(TAG, "DNS failed for %s", ntp_servers[idx]);
            continue;
        }

        // 使用 AT+CNTP 直接 NTP 同步 (時區 +32 = UTC+8)
        char ntp_cmd[80];
        snprintf(ntp_cmd, sizeof(ntp_cmd), "AT+CNTP=\"%s\",32", ntp_servers[idx]);
        modem_send_at(ntp_cmd, resp, sizeof(resp), 2000);
        esp_task_wdt_reset();

        // 觸發 NTP 同步 (AT+CNTP 先回 OK，再異步推送 +CNTP: x)
        modem_send_at("AT+CNTP", resp, sizeof(resp), 2000);
        esp_task_wdt_reset();

        // 等待異步 URC "+CNTP: 0" (成功) 或 "+CNTP: 1" (超時)
        vTaskDelay(pdMS_TO_TICKS(3000));
        int urc_len = uart_read_bytes(SIM7670G_UART_NUM, (uint8_t *)resp,
                                       sizeof(resp) - 1, pdMS_TO_TICKS(5000));
        esp_task_wdt_reset();
        if (urc_len > 0) {
            resp[urc_len] = '\0';
            ESP_LOGI(TAG, "CNTP URC: %s", resp);
        } else {
            resp[0] = '\0';
            ESP_LOGW(TAG, "CNTP: no URC received");
        }

        if (!strstr(resp, "+CNTP: 0")) {
            ESP_LOGW(TAG, "CNTP sync failed for %s, fallback to CTZU", ntp_servers[idx]);
            modem_send_at("AT+CTZU=1", resp, sizeof(resp), 2000);
            vTaskDelay(pdMS_TO_TICKS(5000));
            esp_task_wdt_reset();
        }

        // 讀取 CCLK
        modem_send_at("AT+CCLK?", resp, sizeof(resp), 2000);
        ESP_LOGI(TAG, "CCLK: %s", resp);

        char *p = strstr(resp, "+CCLK: \"");
        if (!p) continue;
        p += 8; // 跳過 "+CCLK: \""

        int yr, mo, dy, hr, mn, sc;
        int tz_quarter = 0; // 時區偏移，單位為 15 分鐘
        int slash1 = -1;
        for (int i = 0; p[i] && i < 5; i++) {
            if (p[i] == '/') { slash1 = i; break; }
        }

        if (slash1 == 2) {
            if (strlen(p) < 17) {
                ESP_LOGW(TAG, "CCLK response too short");
                continue;
            }
            // YY/MM/DD,HH:MM:SS+TZ or YY/MM/DD,HH:MM:SS-TZ
            yr = 2000 + atoi(p);
            mo = atoi(p + 3);
            dy = atoi(p + 6);
            hr = atoi(p + 9);
            mn = atoi(p + 12);
            sc = atoi(p + 15);
            // 解析時區: "+32" 或 "-08" (單位為 quarter-hour)
            char *tz = p + 17;
            if (*tz == '+' || *tz == '-') {
                tz_quarter = atoi(tz); // 已含正負號
            }
        } else if (slash1 == 4) {
            if (strlen(p) < 19) {
                ESP_LOGW(TAG, "CCLK response too short");
                continue;
            }
            // YYYY/MM/DD,HH:MM:SS+TZ
            yr = atoi(p);
            mo = atoi(p + 5);
            dy = atoi(p + 8);
            hr = atoi(p + 11);
            mn = atoi(p + 14);
            sc = atoi(p + 17);
            char *tz = p + 19;
            if (*tz == '+' || *tz == '-') {
                tz_quarter = atoi(tz);
            }
        } else {
            continue;
        }

        if (yr < 2020) {
            ESP_LOGW(TAG, "Module time not synced yet (year=%d)", yr);
            continue;
        }

        // 將本地時間轉回 UTC (tz_quarter 單位為 15 分鐘)
        if (tz_quarter != 0) {
            ESP_LOGI(TAG, "Local time: %04d-%02d-%02d %02d:%02d:%02d (TZ=%+d quarters = UTC%+d:%02d)",
                     yr, mo, dy, hr, mn, sc, tz_quarter,
                     tz_quarter / 4, (abs(tz_quarter) % 4) * 15);
            // 使用 struct tm 來做日期計算
            struct tm t = {
                .tm_year = yr - 1900,
                .tm_mon  = mo - 1,
                .tm_mday = dy,
                .tm_hour = hr - tz_quarter / 4,
                .tm_min  = mn - (abs(tz_quarter) % 4) * 15 * (tz_quarter < 0 ? -1 : 1),
                .tm_sec  = sc,
                .tm_isdst = 0,
            };
            time_t epoch = mktime(&t);
            struct tm *utc = gmtime(&epoch);
            yr = utc->tm_year + 1900;
            mo = utc->tm_mon + 1;
            dy = utc->tm_mday;
            hr = utc->tm_hour;
            mn = utc->tm_min;
            sc = utc->tm_sec;
        }

        if (rtc_time_is_valid(yr, mo, dy, hr, mn, sc)) {
            *out_year = yr; *out_month = mo; *out_day = dy;
            *out_hour = hr; *out_minute = mn; *out_second = sc;
            current_ntp_server = idx;
            ESP_LOGI(TAG, "NTP time: %04d-%02d-%02d %02d:%02d:%02d", yr, mo, dy, hr, mn, sc);
            return true;
        }
    }

    ESP_LOGE(TAG, "NTP sync failed from all servers");
    return false;
}
