# ESP32-S3 自動氣象站 (v3.1)

基於 **Waveshare ESP32-S3-SIM7670G-4G** 開發板的自動氣象站系統。

## 系統概述

| 項目 | 規格 |
|------|------|
| 核心板 | Waveshare ESP32-S3-SIM7670G-4G |
| MCU | ESP32-S3 QFN56 rev v0.2 (LX7 dual-core, 240MHz) |
| 記憶體 | 16MB Flash (DIO 80MHz), 8MB Octal PSRAM (80MHz) |
| 感測器 | Gill GMX551 Non-GPS (UART 19200) |
| 通訊 | SIM7670G 4G LTE Cat-1 (UART AT 指令, 115200 baud) |
| 時鐘 | DS3231 RTC (外接 I2C) |
| 儲存 | TF Card (SDMMC 1-bit) |
| 供電 | 外部 5V + 18650 電池備援 |
| SIM 卡 | 中華電信 (APN: internet) |
| 框架 | ESP-IDF v5.5.1 (C 語言) |
| Console | UART (primary) + USB Serial JTAG (secondary mirror) |

## 功能特性

- 每 60 秒讀取氣象資料並 HTTP POST 上傳至 PHP 伺服器
- 資料新鮮度檢查（僅上傳有新感測器資料時才上傳，避免重複上傳過時資料）
- NTP 時間同步 (透過 4G 模組 AT+CNTP，含非同步 URC 處理)
- 每日 00:00 自動 NTP 校時並重啟系統
- 48 小時 uptime 硬上限強制重啟（當午夜重啟未觸發時的安全網）
- SD 卡本地資料記錄 (按日期分檔)
- SD 卡寫入安全保護（fsync + 安全 rename 順序，防止斷電資料損毀）
- SD 卡故障自動重掛載（連續寫入失敗 5 次後嘗試 unmount/remount）
- 上傳失敗佇列 (最多 100 筆，FIFO)
- 自動重傳失敗資料 (每 5 分鐘)
- 4G 模組健康監控 (AT+CEREG LTE 註冊檢查) 與自動重置
- 感測器離線偵測（無資料輸出時記錄日誌）
- I2C bus recovery（DS3231 通訊連續失敗 3 次後自動 SCL toggle 恢復）
- WS2812B LED 狀態指示燈（綠=正常，黃閃=感測器離線，橙閃=上傳失敗，紅=硬體錯誤）
- 記憶體監控與低記憶體保護 (臨界值自動重啟)
- 120 秒看門狗
- 系統健康日誌 (含自動輪轉)
- RTC 時間以 UTC 儲存，顯示/上傳時自動轉換 UTC+8

## 快速開始

### 前置需求

- ESP-IDF v5.5.1 已安裝 (路徑: `C:\Users\user\esp\v5.5.1\esp-idf`)
- VS Code + ESP-IDF Extension
- PowerShell 環境

### 設定

1. 複製設定檔範本：
   ```
   copy include\config_example.h include\config.h
   ```

2. 編輯 `include/config.h` 填入實際部署資訊

3. 編譯與燒錄：
   ```powershell
   C:\Users\user\esp\v5.5.1\esp-idf\export.ps1
   idf.py -p COM5 build flash monitor
   ```

### DIP 開關設定

| 開關 | 狀態 | 說明 |
|------|------|------|
| CAM | OFF | 不使用攝影頭 |
| HUB | ON | USB Hub 啟用 |
| 4G | ON | SIM7670G 啟用 |
| USB | OFF | USB 不直通 |

## 硬體接線

詳見 [docs/HARDWARE.md](docs/HARDWARE.md)

### GPIO 分配總覽

| 功能 | GPIO | 說明 |
|------|------|------|
| SIM7670G TX | 18 | ESP32 TX → GPIO18/4G_RXD (板載) |
| SIM7670G RX | 17 | ESP32 RX ← GPIO17/4G_TXD (板載) |
| GMX551 RX | 2 | 氣象站資料輸入 (需 RS232→TTL) |
| GMX551 TX | 1 | (預留，通常不需要) |
| DS3231 SDA | 15 | RTC I2C 資料 (外接) |
| DS3231 SCL | 16 | RTC I2C 時鐘 (外接) |
| TF Card CLK | 5 | SD 卡時鐘 (板載) |
| TF Card CMD | 4 | SD 卡命令 (板載) |
| TF Card DATA | 6 | SD 卡資料 (板載) |
| TF Card CD | 46 | 卡片偵測 (板載) |
| RGB LED | 38 | WS2812b (板載) |

> ⚠️ GMX551 為 RS-232 電平輸出，**必須**經過 MAX3232 (3.3V) 轉換模組才能連接 ESP32-S3。

## 專案結構

```
├── CMakeLists.txt          # 專案根 CMake
├── sdkconfig.defaults      # ESP-IDF 預設設定
├── partitions.csv          # 分區表
├── include/
│   ├── config.h            # 部署設定 (不提交)
│   └── config_example.h    # 設定範本
├── main/
│   ├── CMakeLists.txt      # 元件 CMake
│   ├── main.c              # 主程式 (app_main)
│   ├── common.h            # 共用定義與結構
│   ├── board_pins.h        # GPIO 腳位定義
│   ├── modem.c/h           # SIM7670G 控制
│   ├── weather.c/h         # GMX551 資料讀取
│   ├── sdcard.c/h          # SD 卡管理
│   ├── rtc_ds3231.c/h      # DS3231 RTC
│   ├── upload.c/h          # HTTP 上傳
│   ├── health.c/h          # 健康監控
│   └── led.c/h             # WS2812B LED 狀態指示燈
├── tools/
│   └── monitor_upload.py   # 上傳監控爬蟲
└── docs/
    ├── HARDWARE.md         # 硬體接線說明
    ├── CONNECTIONS.md      # 實體接線指南
    └── CodeFlow.md         # 程式架構說明
```

## 重要設計決策

- **Console**: 使用 UART 作為主 console（`CONFIG_ESP_CONSOLE_UART_DEFAULT`），USB Serial JTAG 作為 secondary mirror。避免使用 USB JTAG 作為主 console，因為斷電重啟時若無 host 連接會卡住。
- **LTE 註冊檢查**: 使用 `AT+CEREG?` (EPS network) 而非 `AT+CREG?` (CS network)。狀態碼 1/5/6/7 均視為已註冊。
- **NTP 同步**: `AT+CNTP` 為非同步命令，回覆 OK 後需等待 `+CNTP` URC。
- **HTTP 上傳**: `AT+HTTPACTION=1` 為非同步命令，需等待 `+HTTPACTION:` URC（最多 30 秒）。
- **時區處理**: RTC 儲存 UTC 時間，讀取時加 8 小時轉換為台灣時間。
- **每日重啟**: 每天 00:00~00:04 窗口內自動 NTP 校時後重啟，清理長期運行累積的問題。
- **Uptime 保護**: 48 小時未重啟強制重啟，當 RTC/網路同時故障時的安全網。
- **SD 寫入安全**: 所有 SD 寫入在 fclose 前執行 fsync，佇列輪轉使用安全 rename 順序（舊檔先保留再替換）。
- **I2C 復原**: DS3231 通訊連續失敗 3 次後執行 SCL toggle bus recovery，自動恢復匯流排鎖死。
- **LED 狀態指示**: 板載 WS2812B (GPIO 38) 用於快速診斷，優先順序：紅(硬體) > 黃(感測器) > 橙(上傳) > 綠(正常)。
- **Main task stack**: 8192 bytes（需足夠 JSON 序列化 + HTTP 操作）。

## 監控工具

`tools/monitor_upload.py` — 自動爬取伺服器 JSON API，監控氣象站是否持續正常上傳。

```powershell
# 持續監控（每 5 分鐘檢查，超過 10 分鐘未更新視為異常）
python tools/monitor_upload.py

# 同時存入 log 檔
python tools/monitor_upload.py --log tools/monitor.log

# 自訂間隔與超時
python tools/monitor_upload.py --interval 180 --timeout 900

# 搭配 LINE Notify 推播
python tools/monitor_upload.py --line YOUR_TOKEN --log tools/monitor.log

# 只檢查一次（適合排程 / cron）
python tools/monitor_upload.py --once
```

| 參數 | 預設 | 說明 |
|------|------|------|
| `--interval` | 300 | 檢查間隔秒數 |
| `--timeout` | 600 | 超過幾秒未更新視為異常 |
| `--log` | (無) | 同時寫入 log 檔案 (UTF-8, append) |
| `--line` | (無) | LINE Notify token |
| `--once` | (無) | 只檢查一次，exit code 0=正常 1=異常 |

## 從舊版遷移

本專案從 v2.4.0 (ESP32 + SIM7600E + Arduino) 遷移而來，主要變更：

| 項目 | v2.x (舊) | v3.0 (新) |
|------|-----------|-----------|
| MCU | ESP32 | ESP32-S3 |
| 4G 模組 | SIM7600E (獨立) | SIM7670G (板載) |
| 框架 | Arduino | **ESP-IDF** |
| SD 介面 | SPI | **SDMMC** |
| JSON | ArduinoJson | **cJSON** (ESP-IDF 內建) |
| 程式語言 | C++ (Arduino) | **C** |

## 參考資料

- [Waveshare Wiki](https://www.waveshare.com/wiki/ESP32-S3-A-SIM7670X-4G_HAT)
- [SIM76XX AT Command Manual](https://files.waveshare.com/wiki/ESP32-S3-A-SIM7670X-4G-HAT/SIM767XX_Series_AT_Command_Manual_V1.01.pdf)
- [ESP32-S3 Datasheet](https://www.espressif.com/en/support/documents/technical-documents)
