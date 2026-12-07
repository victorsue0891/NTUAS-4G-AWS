#pragma once

#include <stdbool.h>
#include <stdint.h>

// ==================== DS3231 RTC 控制 ====================

// 初始化 I2C 並探測 DS3231
bool rtc_ds3231_init(void);

// 讀取當前時間
bool rtc_ds3231_read(int *year, int *month, int *day,
                     int *hour, int *minute, int *second);

// 設定時間
bool rtc_ds3231_set(int year, int month, int day,
                    int hour, int minute, int second);

// 取得 YYYYMMDDHHMMSS 格式時間戳
void rtc_get_timestamp(char *buf, int buf_size);

// 取得 YYYY-MM-DD HH:MM:SS 格式時間戳（供日誌用）
void rtc_get_timestamp_str(char *buf, int buf_size);

// 取得 YYYYMMDD 日期字串
void rtc_get_date_str(char *buf, int buf_size);

// 檢查 RTC 時間是否合理
bool rtc_time_is_valid(int year, int month, int day,
                       int hour, int minute, int second);
