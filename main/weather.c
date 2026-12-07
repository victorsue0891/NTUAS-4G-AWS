// ==================== weather.c ====================
// Gill GMX551 Non-GPS 氣象站資料讀取與解析
// 輸出格式 (逗號分隔, UART 19200 baud, 8N1):
//   [0]  Node        識別碼 (Q)
//   [1]  WD          相對風向 (degrees)
//   [2]  WS          相對風速 (m/s)
//   [3]  CDIR        修正風向 (degrees)
//   [4]  PRESS       氣壓 (hPa)
//   [5]  RH          相對濕度 (%)
//   [6]  TEMP        氣溫 (°C)
//   [7]  DEWPOINT    露點 (°C)
//   [8]  PRECIPt     累積降雨量 (mm)
//   [9]  PRECIPi     瞬間降雨強度 (mm/hr)
//   [10] SOLAR       太陽輻射 (W/m²)
//   [11] DateTime    日期時間
//   [12] Voltage     供電電壓 (V)
//   [13] Status      狀態碼
//   [14] Checksum    校驗碼

#include "weather.h"
#include "board_pins.h"
#include "rtc_ds3231.h"
#include "config.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "driver/uart.h"
#include "esp_log.h"

static const char *TAG = "WEATHER";

#define WEATHER_UART_BUF_SIZE  512
#define LINE_BUF_SIZE          256

void weather_init(void)
{
    ESP_LOGI(TAG, "Initializing GMX551 UART...");

    uart_config_t uart_cfg = {
        .baud_rate  = WEATHER_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(WEATHER_UART_NUM, WEATHER_UART_BUF_SIZE * 2,
                                        0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(WEATHER_UART_NUM, &uart_cfg));
    ESP_ERROR_CHECK(uart_set_pin(WEATHER_UART_NUM, WEATHER_TX_PIN, WEATHER_RX_PIN,
                                  UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    ESP_LOGI(TAG, "GMX551 UART initialized (RX=GPIO%d, TX=GPIO%d, %d baud)",
             WEATHER_RX_PIN, WEATHER_TX_PIN, WEATHER_BAUD);
}

// 從 UART 讀取一行（直到 \n）
static int read_line(char *buf, int buf_size, uint32_t timeout_ms)
{
    int pos = 0;
    uint32_t start = xTaskGetTickCount();
    uint32_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);

    while ((xTaskGetTickCount() - start) < timeout_ticks && pos < buf_size - 1) {
        uint8_t ch;
        int len = uart_read_bytes(WEATHER_UART_NUM, &ch, 1, pdMS_TO_TICKS(50));
        if (len > 0) {
            if (ch == '\n') {
                buf[pos] = '\0';
                // 去除行尾 \r
                if (pos > 0 && buf[pos - 1] == '\r') {
                    buf[pos - 1] = '\0';
                    pos--;
                }
                return pos;
            }
            buf[pos++] = (char)ch;
        }
    }
    buf[pos] = '\0';
    return pos;
}

bool weather_read(sensor_data_t *data)
{
    char line[LINE_BUF_SIZE];
    bool got_any = false;

    // 讀取所有可用行，保留最新的一筆
    size_t buffered = 0;
    uart_get_buffered_data_len(WEATHER_UART_NUM, &buffered);

    while (buffered > 0) {
        int len = read_line(line, sizeof(line), 200);
        if (len > 0) {
            ESP_LOGD(TAG, "Raw: %s", line);
            if (weather_parse(line, data)) {
                got_any = true;
            }
        }
        uart_get_buffered_data_len(WEATHER_UART_NUM, &buffered);
        if (buffered == 0) break;
    }

    if (got_any) {
        if (weather_validate(data)) {
            ESP_LOGI(TAG, "Weather data parsed OK");
        } else {
            ESP_LOGW(TAG, "Weather data validation failed");
        }
    }
    return got_any;
}

bool weather_parse(const char *line, sensor_data_t *data)
{
    char fields[MAX_FIELDS][FIELD_SIZE];
    int field_idx = 0;
    int char_idx = 0;

    memset(fields, 0, sizeof(fields));

    for (int i = 0; line[i] != '\0' && field_idx < MAX_FIELDS; i++) {
        if (line[i] == ',') {
            fields[field_idx][char_idx] = '\0';
            field_idx++;
            char_idx = 0;
        } else if (char_idx < FIELD_SIZE - 1) {
            fields[field_idx][char_idx++] = line[i];
        }
    }
    // 最後一個欄位
    if (char_idx > 0 && field_idx < MAX_FIELDS) {
        fields[field_idx][char_idx] = '\0';
        field_idx++;
    }

    if (field_idx < 11) {
        ESP_LOGW(TAG, "Invalid data: only %d fields (need >=11)", field_idx);
        return false;
    }

    // 取得時間戳
    rtc_get_timestamp(data->timestamp, sizeof(data->timestamp));
    strncpy(data->id, NTUASAWS_ID, sizeof(data->id) - 1);
    data->id[sizeof(data->id) - 1] = '\0';

    // 複製欄位 [1]..[10]
    strncpy(data->WD,       fields[1],  FIELD_SIZE - 1);
    strncpy(data->WS,       fields[2],  FIELD_SIZE - 1);
    strncpy(data->CDIR,     fields[3],  FIELD_SIZE - 1);
    strncpy(data->PRESS,    fields[4],  FIELD_SIZE - 1);
    strncpy(data->RH,       fields[5],  FIELD_SIZE - 1);
    strncpy(data->TEMP,     fields[6],  FIELD_SIZE - 1);
    strncpy(data->DEWPOINT, fields[7],  FIELD_SIZE - 1);
    strncpy(data->PRECIPt,  fields[8],  FIELD_SIZE - 1);
    strncpy(data->PRECIPi,  fields[9],  FIELD_SIZE - 1);
    strncpy(data->SOLAR,    fields[10], FIELD_SIZE - 1);

    return true;
}

bool weather_validate(const sensor_data_t *data)
{
    bool valid = true;

    float ws = strtof(data->WS, NULL);
    if (ws < 0 || ws > WIND_SPEED_MAX) {
        ESP_LOGW(TAG, "Invalid WS: %.2f", ws);
        valid = false;
    }

    float wd = strtof(data->WD, NULL);
    if (wd < 0 || wd > WIND_DIR_MAX) {
        ESP_LOGW(TAG, "Invalid WD: %.1f", wd);
        valid = false;
    }

    float temp = strtof(data->TEMP, NULL);
    if (temp < TEMP_MIN || temp > TEMP_MAX) {
        ESP_LOGW(TAG, "Invalid TEMP: %.2f", temp);
        valid = false;
    }

    float rh = strtof(data->RH, NULL);
    if (rh < HUMIDITY_MIN || rh > HUMIDITY_MAX) {
        ESP_LOGW(TAG, "Invalid RH: %.1f", rh);
        valid = false;
    }

    float press = strtof(data->PRESS, NULL);
    if (press < PRESSURE_MIN || press > PRESSURE_MAX) {
        ESP_LOGW(TAG, "Invalid PRESS: %.1f", press);
        valid = false;
    }

    float solar = strtof(data->SOLAR, NULL);
    if (solar < 0 || solar > SOLAR_MAX) {
        ESP_LOGW(TAG, "Invalid SOLAR: %.1f", solar);
        valid = false;
    }

    return valid;
}

void weather_flush_rx(void)
{
    uart_flush_input(WEATHER_UART_NUM);
}
