#pragma once

// ==================== Waveshare ESP32-S3-SIM7670G-4G 腳位定義 ====================
// 此檔案集中管理所有 GPIO 分配，方便硬體變更時統一修改。
//
// 參考: Waveshare ESP32-S3-A-SIM7670X-4G HAT 電路圖
// 已佔用 GPIO (板載功能，不可挪用):
//   - TF-Card SDMMC: GPIO 4(CMD), 5(CLK), 6(DATA), 46(CD)
//   - Camera:  GPIO 7-16, 34-37 (相機介面，本專案不使用但避免衝突)
//   - RGB LED: GPIO 38 (WS2812b)
//   - USB:     GPIO 19(D-), 20(D+)
//   - Battery: MAX17048 I2C (需確認 GPIO)

// ==================== SIM7670G 4G 模組 (UART) ====================
// 板載 SIM7670G 可透過 UART 或 USB 通訊。
// 使用 UART 模式時需將背面 DIP 開關切到對應位置。
// UART 腳位根據電路圖: ESP32-S3 的 UART 連接到 SIM7670G
#define SIM7670G_UART_NUM    UART_NUM_1
#define SIM7670G_TX_PIN      18   // ESP32-S3 TX → GPIO18 (4G_RXD)
#define SIM7670G_RX_PIN      17   // ESP32-S3 RX ← GPIO17 (4G_TXD)
#define SIM7670G_BAUD        115200
// 注意: 此開發板的 SIM7670G 電源由板載 DIP 開關控制，
// ESP32-S3 沒有 GPIO 連接到模組的 PWRKEY 或 RESET，
// 因此無法透過軟體執行硬體層級的開關機重置。
// 模組重置僅能透過 AT+CFUN 軟體重啟實現。

// ==================== Gill GMX551 氣象站 (UART) ====================
// 使用 UART2，連接到開發板預留的 GPIO
// GMX551 Non-GPS: UART 19200 baud, 8N1
#define WEATHER_UART_NUM     UART_NUM_2
#define WEATHER_TX_PIN       1    // ESP32-S3 TX → GMX551 RX (通常不需要)
#define WEATHER_RX_PIN       2    // ESP32-S3 RX ← GMX551 TX (主要資料接收)
#define WEATHER_BAUD         19200

// ==================== DS3231 RTC (I2C) ====================
// 外接 DS3231 模組，使用預留 GPIO
#define RTC_I2C_NUM          I2C_NUM_0
#define RTC_SDA_PIN          15
#define RTC_SCL_PIN          16
#define RTC_I2C_FREQ         100000  // 100 kHz

// ==================== SD 卡 (SDMMC，板載) ====================
// Waveshare 板載 TF 卡槽使用 SDMMC 1-bit 模式
#define SD_CLK_PIN           5
#define SD_CMD_PIN           4
#define SD_DATA_PIN          6
#define SD_CD_PIN            46   // Card Detect

// ==================== RGB LED (WS2812b，板載) ====================
#define RGB_LED_PIN          38
#define RGB_LED_COUNT        1

// ==================== 電池電量 MAX17048 (I2C，板載) ====================
// MAX17048 通常在同一 I2C 匯流排上，地址 0x36
#define BAT_I2C_NUM          I2C_NUM_0  // 與 DS3231 共用 I2C bus
#define MAX17048_ADDR        0x36
