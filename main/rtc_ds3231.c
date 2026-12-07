// ==================== rtc_ds3231.c ====================
// DS3231 RTC 控制 (I2C)
// DS3231 暫存器地址: 0x68 (7-bit)
// 時間暫存器: 0x00-0x06 (秒/分/時/星期/日/月/年)

#include "rtc_ds3231.h"
#include "board_pins.h"
#include "common.h"

#include <string.h>
#include <stdio.h>
#include <time.h>

#include "driver/i2c.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

static const char *TAG = "RTC";

#define DS3231_ADDR  0x68

// BCD ↔ DEC 轉換
static uint8_t bcd_to_dec(uint8_t bcd) { return (bcd >> 4) * 10 + (bcd & 0x0F); }
static uint8_t dec_to_bcd(uint8_t dec) { return ((dec / 10) << 4) | (dec % 10); }

static int s_i2c_fail_count = 0;

static void i2c_bus_recovery(void)
{
    ESP_LOGW(TAG, "I2C bus recovery (SCL toggle)...");
    i2c_driver_delete(RTC_I2C_NUM);

    gpio_set_direction(RTC_SCL_PIN, GPIO_MODE_OUTPUT_OD);
    gpio_set_direction(RTC_SDA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(RTC_SDA_PIN, GPIO_PULLUP_ONLY);

    for (int i = 0; i < 9; i++) {
        gpio_set_level(RTC_SCL_PIN, 0);
        esp_rom_delay_us(5);
        gpio_set_level(RTC_SCL_PIN, 1);
        esp_rom_delay_us(5);
        if (gpio_get_level(RTC_SDA_PIN)) break;
    }

    gpio_reset_pin(RTC_SCL_PIN);
    gpio_reset_pin(RTC_SDA_PIN);
}

bool rtc_ds3231_init(void)
{
    ESP_LOGI(TAG, "Initializing DS3231 on I2C (SDA=GPIO%d, SCL=GPIO%d)...",
             RTC_SDA_PIN, RTC_SCL_PIN);

    i2c_config_t conf = {
        .mode             = I2C_MODE_MASTER,
        .sda_io_num       = RTC_SDA_PIN,
        .scl_io_num       = RTC_SCL_PIN,
        .sda_pullup_en    = GPIO_PULLUP_ENABLE,
        .scl_pullup_en    = GPIO_PULLUP_ENABLE,
        .master.clk_speed = RTC_I2C_FREQ,
    };
    esp_err_t err = i2c_param_config(RTC_I2C_NUM, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C config failed: %s", esp_err_to_name(err));
        return false;
    }

    err = i2c_driver_install(RTC_I2C_NUM, I2C_MODE_MASTER, 0, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "I2C driver install failed: %s", esp_err_to_name(err));
        return false;
    }

    // 探測 DS3231
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (DS3231_ADDR << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    err = i2c_master_cmd_begin(RTC_I2C_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DS3231 not found on I2C!");
        return false;
    }

    // 讀取並顯示當前時間
    int y, mo, d, h, mi, s;
    if (rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) {
        ESP_LOGI(TAG, "RTC Time: %04d-%02d-%02d %02d:%02d:%02d", y, mo, d, h, mi, s);
    }

    ESP_LOGI(TAG, "DS3231 initialized");
    return true;
}

bool rtc_ds3231_read(int *year, int *month, int *day,
                     int *hour, int *minute, int *second)
{
    uint8_t reg = 0x00;
    uint8_t data[7];

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (DS3231_ADDR << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, reg, true);
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (DS3231_ADDR << 1) | I2C_MASTER_READ, true);
    i2c_master_read(cmd, data, 7, I2C_MASTER_LAST_NACK);
    i2c_master_stop(cmd);

    esp_err_t err = i2c_master_cmd_begin(RTC_I2C_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Read failed: %s", esp_err_to_name(err));
        s_i2c_fail_count++;
        if (s_i2c_fail_count >= 3) {
            i2c_bus_recovery();
            rtc_ds3231_init();
            s_i2c_fail_count = 0;
        }
        return false;
    }
    s_i2c_fail_count = 0;

    *second = bcd_to_dec(data[0] & 0x7F);
    *minute = bcd_to_dec(data[1] & 0x7F);
    *hour   = bcd_to_dec(data[2] & 0x3F);
    // data[3] = day of week (skip)
    *day    = bcd_to_dec(data[4] & 0x3F);
    *month  = bcd_to_dec(data[5] & 0x1F);
    *year   = 2000 + bcd_to_dec(data[6]);

    return true;
}

bool rtc_ds3231_set(int year, int month, int day,
                    int hour, int minute, int second)
{
    if (!rtc_time_is_valid(year, month, day, hour, minute, second)) {
        ESP_LOGE(TAG, "Invalid time to set");
        return false;
    }

    uint8_t data[8];
    data[0] = 0x00; // 起始暫存器
    data[1] = dec_to_bcd(second);
    data[2] = dec_to_bcd(minute);
    data[3] = dec_to_bcd(hour);
    data[4] = 0x01; // day of week (dummy)
    data[5] = dec_to_bcd(day);
    data[6] = dec_to_bcd(month);
    data[7] = dec_to_bcd(year - 2000);

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (DS3231_ADDR << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write(cmd, data, sizeof(data), true);
    i2c_master_stop(cmd);

    esp_err_t err = i2c_master_cmd_begin(RTC_I2C_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Set failed: %s", esp_err_to_name(err));
        return false;
    }

    ESP_LOGI(TAG, "RTC set to %04d-%02d-%02d %02d:%02d:%02d",
             year, month, day, hour, minute, second);
    return true;
}

void rtc_get_timestamp(char *buf, int buf_size)
{
    int y, mo, d, h, mi, s;
    if (g_rtc_initialized && rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) {
        // RTC 存的是 UTC，轉換為台灣時間 (UTC+8)
        struct tm utc = {
            .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d,
            .tm_hour = h + 8, .tm_min = mi, .tm_sec = s, .tm_isdst = 0,
        };
        mktime(&utc); // 正規化（處理溢位，如 h+8 >= 24 → 進位到隔天）
        snprintf(buf, buf_size, "%04d%02d%02d%02d%02d%02d",
                 utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                 utc.tm_hour, utc.tm_min, utc.tm_sec);
    } else {
        snprintf(buf, buf_size, "00000000000000");
    }
}

void rtc_get_timestamp_str(char *buf, int buf_size)
{
    int y, mo, d, h, mi, s;
    if (g_rtc_initialized && rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) {
        // RTC 存的是 UTC，轉換為台灣時間 (UTC+8)
        struct tm utc = {
            .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d,
            .tm_hour = h + 8, .tm_min = mi, .tm_sec = s, .tm_isdst = 0,
        };
        mktime(&utc);
        snprintf(buf, buf_size, "%04d-%02d-%02d %02d:%02d:%02d",
                 utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                 utc.tm_hour, utc.tm_min, utc.tm_sec);
    } else {
        snprintf(buf, buf_size, "%lu", (unsigned long)(xTaskGetTickCount() * portTICK_PERIOD_MS));
    }
}

void rtc_get_date_str(char *buf, int buf_size)
{
    int y, mo, d, h, mi, s;
    if (g_rtc_initialized && rtc_ds3231_read(&y, &mo, &d, &h, &mi, &s)) {
        snprintf(buf, buf_size, "%04d%02d%02d", y, mo, d);
    } else {
        snprintf(buf, buf_size, "notime");
    }
}

bool rtc_time_is_valid(int year, int month, int day,
                       int hour, int minute, int second)
{
    return (year >= 2025 && year <= 2100 &&
            month >= 1 && month <= 12 &&
            day >= 1 && day <= 31 &&
            hour >= 0 && hour <= 23 &&
            minute >= 0 && minute <= 59 &&
            second >= 0 && second <= 59);
}
