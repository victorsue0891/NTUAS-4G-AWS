// ==================== upload.c ====================
// HTTP 上傳 (透過 SIM7670G AT 指令)

#include "upload.h"
#include "modem.h"
#include "weather.h"
#include "sdcard.h"
#include "rtc_ds3231.h"
#include "board_pins.h"
#include "config.h"

#include <string.h>
#include <stdio.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "UPLOAD";

// 建立 JSON 字串
static int build_json(const sensor_data_t *data, char *buf, int buf_size)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "Time",     data->timestamp);
    cJSON_AddStringToObject(root, "id",       data->id);
    cJSON_AddStringToObject(root, "WD",       data->WD);
    cJSON_AddStringToObject(root, "WS",       data->WS);
    cJSON_AddStringToObject(root, "CDIR",     data->CDIR);
    cJSON_AddStringToObject(root, "PRESS",    data->PRESS);
    cJSON_AddStringToObject(root, "RH",       data->RH);
    cJSON_AddStringToObject(root, "TEMP",     data->TEMP);
    cJSON_AddStringToObject(root, "DEWPOINT", data->DEWPOINT);
    cJSON_AddStringToObject(root, "PRECIPt",  data->PRECIPt);
    cJSON_AddStringToObject(root, "PRECIPi",  data->PRECIPi);
    cJSON_AddStringToObject(root, "SOLAR",    data->SOLAR);

    char *str = cJSON_PrintUnformatted(root);
    int len = 0;
    if (str) {
        len = snprintf(buf, buf_size, "%s", str);
        cJSON_free(str);
    }
    cJSON_Delete(root);
    return len;
}

bool upload_data(const sensor_data_t *data)
{
    ESP_LOGI(TAG, "--- Uploading data ---");

    char json[512];
    int json_len = build_json(data, json, sizeof(json));
    if (json_len <= 0) {
        ESP_LOGE(TAG, "JSON build failed");
        return false;
    }
    ESP_LOGI(TAG, "JSON: %s", json);

    char resp[512];

    // 關閉之前的 HTTP 連線
    modem_send_at("AT+HTTPTERM", resp, sizeof(resp), 1000);
    vTaskDelay(pdMS_TO_TICKS(100));

    // 初始化 HTTP
    int len = modem_send_at("AT+HTTPINIT", resp, sizeof(resp), 2000);
    if (len <= 0 || !strstr(resp, "OK")) {
        ESP_LOGE(TAG, "HTTPINIT failed");
        modem_send_at("AT+HTTPTERM", resp, sizeof(resp), 1000);
        return false;
    }

    // 設定 URL
    char url_cmd[256];
    snprintf(url_cmd, sizeof(url_cmd), "AT+HTTPPARA=\"URL\",\"%s\"", NTUAS_URL);
    modem_send_at(url_cmd, resp, sizeof(resp), 1000);

    // 設定 Content-Type
    modem_send_at("AT+HTTPPARA=\"CONTENT\",\"application/json\"", resp, sizeof(resp), 1000);

    // 設定 POST 資料長度
    char data_cmd[64];
    snprintf(data_cmd, sizeof(data_cmd), "AT+HTTPDATA=%d,10000", json_len);

    // 發送 HTTPDATA 指令並等待 DOWNLOAD 提示
    uart_write_bytes(SIM7670G_UART_NUM, data_cmd, strlen(data_cmd));
    uart_write_bytes(SIM7670G_UART_NUM, "\r\n", 2);

    // 等待 DOWNLOAD
    memset(resp, 0, sizeof(resp));
    int total = 0;
    uint32_t start = xTaskGetTickCount();
    bool download_ready = false;

    while ((xTaskGetTickCount() - start) < pdMS_TO_TICKS(5000)) {
        int n = uart_read_bytes(SIM7670G_UART_NUM, (uint8_t *)resp + total,
                                sizeof(resp) - total - 1, pdMS_TO_TICKS(100));
        if (n > 0) {
            total += n;
            resp[total] = '\0';
            if (strstr(resp, "DOWNLOAD")) {
                download_ready = true;
                break;
            }
        }
        esp_task_wdt_reset();
    }

    if (!download_ready) {
        ESP_LOGE(TAG, "No DOWNLOAD prompt");
        modem_send_at("AT+HTTPTERM", resp, sizeof(resp), 1000);
        return false;
    }

    // 發送 JSON
    uart_write_bytes(SIM7670G_UART_NUM, json, json_len);
    vTaskDelay(pdMS_TO_TICKS(1000));

    // 執行 POST
    // AT+HTTPACTION=1 先回 OK，之後異步推送 +HTTPACTION: 1,<status>,<len>
    modem_send_at("AT+HTTPACTION=1", resp, sizeof(resp), 2000);

    // 等待異步 URC "+HTTPACTION:"
    memset(resp, 0, sizeof(resp));
    total = 0;
    start = xTaskGetTickCount();
    bool got_action = false;

    while ((xTaskGetTickCount() - start) < pdMS_TO_TICKS(30000)) {
        int n = uart_read_bytes(SIM7670G_UART_NUM, (uint8_t *)resp + total,
                                sizeof(resp) - total - 1, pdMS_TO_TICKS(500));
        if (n > 0) {
            total += n;
            resp[total] = '\0';
            if (strstr(resp, "+HTTPACTION:")) {
                got_action = true;
                break;
            }
        }
        esp_task_wdt_reset();
    }

    bool success = false;
    if (got_action && (strstr(resp, "+HTTPACTION: 1,200") || strstr(resp, "+HTTPACTION: 1,201"))) {
        ESP_LOGI(TAG, "Upload successful");
        success = true;
    } else {
        ESP_LOGE(TAG, "Upload failed: %s", got_action ? resp : "(no HTTPACTION response)");
    }

    modem_send_at("AT+HTTPTERM", resp, sizeof(resp), 1000);

    g_health.upload_attempts++;
    if (!success) g_health.failed_uploads++;

    return success;
}

bool upload_data_with_retry(const sensor_data_t *data)
{
    for (int retry = 0; retry < MAX_UPLOAD_RETRIES; retry++) {
        if (retry > 0) {
            ESP_LOGW(TAG, "Retry %d/%d...", retry + 1, MAX_UPLOAD_RETRIES);
            for (int i = 0; i < RETRY_DELAY_MS / 500; i++) {
                esp_task_wdt_reset();
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        }

        if (upload_data(data)) {
            // 成功，記錄到 SD 卡
            if (g_sd_initialized) {
                char log_line[256];
                snprintf(log_line, sizeof(log_line),
                    "Time:%s|WD:%s|WS:%s|CDIR:%s|PRESS:%s|RH:%s|TEMP:%s|DEWPOINT:%s|PRECIPt:%s|PRECIPi:%s|SOLAR:%s",
                    data->timestamp, data->WD, data->WS, data->CDIR,
                    data->PRESS, data->RH, data->TEMP, data->DEWPOINT,
                    data->PRECIPt, data->PRECIPi, data->SOLAR);

                char date_str[16];
                rtc_get_date_str(date_str, sizeof(date_str));
                sdcard_log_data(log_line, date_str);
            }
            return true;
        }

        // 檢查網路
        if (!modem_check_network()) {
            ESP_LOGW(TAG, "Network lost, attempting PDP reconnect...");
            if (!modem_reconnect_pdp()) {
                g_network_ready = false;
                break;
            }
        }
    }

    // 全部失敗，存入佇列
    ESP_LOGW(TAG, "Upload failed after %d attempts, saving to queue", MAX_UPLOAD_RETRIES);
    if (g_sd_initialized) {
        char json[512];
        build_json(data, json, sizeof(json));
        sdcard_save_failed(json);

        // 即使失敗也記錄到 SD
        char log_line[256];
        snprintf(log_line, sizeof(log_line),
            "Time:%s|WD:%s|WS:%s|CDIR:%s|PRESS:%s|RH:%s|TEMP:%s|DEWPOINT:%s|PRECIPt:%s|PRECIPi:%s|SOLAR:%s",
            data->timestamp, data->WD, data->WS, data->CDIR,
            data->PRESS, data->RH, data->TEMP, data->DEWPOINT,
            data->PRECIPt, data->PRECIPi, data->SOLAR);
        char date_str[16];
        rtc_get_date_str(date_str, sizeof(date_str));
        sdcard_log_data(log_line, date_str);
    }
    return false;
}

void upload_retry_failed(void)
{
    if (!g_sd_initialized || !g_network_ready) return;

    int count = sdcard_get_failed_count();
    if (count == 0) return;

    ESP_LOGI(TAG, "=== Retrying %d failed uploads ===", count);

    FILE *rf = fopen(FAILED_QUEUE_FILE, "r");
    if (!rf) return;

    if (!sdcard_retry_begin()) {
        fclose(rf);
        return;
    }

    // 備份 sensor_data
    sensor_data_t saved = g_sensor_data;
    char line[512];

    while (fgets(line, sizeof(line), rf)) {
        // 去除換行
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        nl = strchr(line, '\r');
        if (nl) *nl = '\0';
        if (strlen(line) == 0) continue;

        // 解析 JSON 並填入 g_sensor_data
        cJSON *root = cJSON_Parse(line);
        if (!root) {
            ESP_LOGW(TAG, "Corrupt JSON, discarding");
            continue;
        }

        sensor_data_t tmp;
        snprintf(tmp.timestamp, sizeof(tmp.timestamp), "%s",
                 cJSON_GetStringValue(cJSON_GetObjectItem(root, "Time")) ?: "00000000000000");
        snprintf(tmp.id, sizeof(tmp.id), "%s",
                 cJSON_GetStringValue(cJSON_GetObjectItem(root, "id")) ?: NTUASAWS_ID);

        #define COPY_FIELD(name) \
            snprintf(tmp.name, sizeof(tmp.name), "%s", \
                     cJSON_GetStringValue(cJSON_GetObjectItem(root, #name)) ?: "0")

        COPY_FIELD(WD); COPY_FIELD(WS); COPY_FIELD(CDIR); COPY_FIELD(PRESS);
        COPY_FIELD(RH); COPY_FIELD(TEMP); COPY_FIELD(DEWPOINT);
        COPY_FIELD(PRECIPt); COPY_FIELD(PRECIPi); COPY_FIELD(SOLAR);
        #undef COPY_FIELD

        cJSON_Delete(root);

        bool ok = upload_data(&tmp);
        sdcard_retry_mark(line, ok);

        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_task_wdt_reset();
        weather_flush_rx();
    }

    fclose(rf);
    g_sensor_data = saved;

    sdcard_retry_end();
    weather_read(&g_sensor_data);  // 刷新感測器資料
}

