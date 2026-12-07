# 程式碼流程與架構 (CodeFlow)

> **Waveshare ESP32-S3-SIM7670G-4G 自動氣象站 — 韌體架構說明**
>
> Framework: ESP-IDF v5.5.1 / FreeRTOS  
> 目標: 定時讀取 Gill GMX551 氣象資料，透過 4G 上傳伺服器，SD 卡備份

---

## 1. 模組總覽

```
┌──────────────────────────────────────────────────────────────────┐
│                          main.c                                   │
│                       (系統入口 + 主迴圈)                          │
└───────┬──────┬──────┬───────┬──────┬──────┬──────────────────────┘
        │      │      │       │      │      │
        ▼      ▼      ▼       ▼      ▼      ▼
   modem.c  weather.c upload.c sdcard.c rtc_ds3231.c health.c
   (4G AT)  (GMX551)  (HTTP)  (SDMMC)  (I2C)       (監控)
                                                      │
                                                    led.c
                                                  (WS2812B)
```

| 模組 | 檔案 | 責任 |
|------|------|------|
| **主控** | `main.c` | 初始化排程、主迴圈邏輯、計時器管理 |
| **4G 模組** | `modem.c` | UART AT 指令收發、網路檢查、PDP 重連、NTP 同步、模組重置 |
| **氣象站** | `weather.c` | GMX551 UART 資料讀取、CSV 解析、數值驗證 |
| **上傳** | `upload.c` | JSON 組裝、HTTP POST (AT 指令)、重試、失敗佇列重傳 |
| **SD 卡** | `sdcard.c` | SDMMC 初始化、日誌寫入、空間管理、失敗佇列 FIFO |
| **RTC** | `rtc_ds3231.c` | I2C 初始化、讀寫 DS3231 時間、BCD 轉換、時間格式化 |
| **健康** | `health.c` | 記憶體監控、重啟原因記錄、系統統計 |
| **LED** | `led.c` | WS2812B RMT 驅動、狀態指示燈控制 |
| **共用** | `common.h` | 資料結構定義、全域變數宣告、常數 |
| **腳位** | `board_pins.h` | 所有 GPIO 定義集中管理 |
| **設定** | `config.h` | 站點 ID、伺服器 URL、APN |

---

## 2. 啟動流程 (`app_main`)

```mermaid
flowchart TD
    A[系統上電/重啟] --> B[列印系統資訊]
    B --> C[啟用 WDT 120s]
    C --> D[設定站點 ID]
    D --> E[初始化 RTC I2C]
    E --> F[初始化 SD 卡 SDMMC]
    F --> G[檢查重啟原因並記錄]
    G --> G2[初始化 LED 指示燈]
    G2 --> H[初始化 GMX551 UART]
    H --> I[初始化 SIM7670G UART + AT]
    I --> J[等待網路就緒 最多 2min]
    J --> K{網路 OK?}
    K -->|是| L[NTP 同步 → 更新 RTC]
    K -->|否| M[主迴圈中重試]
    L --> N[進入主迴圈]
    M --> N
```

### 初始化順序與理由

| # | 動作 | 理由 |
|---|------|------|
| 1 | RTC | 時間戳記為最高優先，供後續所有日誌使用 |
| 2 | SD 卡 | 需要在網路就緒前就能寫入日誌 |
| 3 | 重啟原因 | 記錄到 SD (需 SD 已就緒) |
| 4 | LED | WS2812B RMT 初始化，開始顯示狀態 |
| 5 | GMX551 UART | 感測器可獨立運作，越早啟動越快有資料 |
| 6 | 4G 模組 | 最耗時 (AT+CFUN 重啟 ~10s)，放最後 |
| 7 | 網路等待 | 非阻塞式 24×5s = 最多 120s |
| 8 | NTP 同步 | 校正 RTC 誤差，需網路就緒後執行 |

---

## 3. 主迴圈流程

```mermaid
flowchart TD
    LOOP[主迴圈 100ms/iteration] --> WDT[餵狗 WDT reset]
    WDT --> MEM[記憶體監控]
    MEM --> HC[系統健康檢查 每 10min]
    HC --> MOD[4G 模組健康 每 2min]
    MOD --> MOD_CHK{模組回應?}
    MOD_CHK -->|否| FAIL_INC[失敗計數++]
    FAIL_INC --> FAIL_CHK{≥ 3 次?}
    FAIL_CHK -->|是| RESET[full_reset + 記錄]
    FAIL_CHK -->|否| RTC_R
    MOD_CHK -->|是| RTC_R[RTC 重試 若未初始化]
    RESET --> RTC_R
    RTC_R --> SD_SP[SD 空間檢查 每 1hr]
    SD_SP --> RETRY[重傳失敗佇列 每 5min]
    RETRY --> NTP[午夜 NTP 同步 00:00~00:04]
    NTP --> UPTIME[檢查 uptime > 48hr?]
    UPTIME -->|>是| REBOOT[強制重啟]
    UPTIME -->|否| NET_CHK{網路就緒?}
    NET_CHK -->|否| NET_RETRY[每 5s 重試網路]
    NET_RETRY --> LOOP
    NET_CHK -->|是| READ[讀取氣象資料]
    READ --> FRESH{有新資料?}
    FRESH -->|否| OFFLINE[離線計數++]
    FRESH -->|是| UPL_CHK{到達上傳時間 60s?}
    OFFLINE --> UPL_CHK
    UPL_CHK -->|是| UPLOAD[上傳資料 (僅有新資料時)]
    UPL_CHK -->|否| LED_UPD[更新 LED 狀態]
    UPLOAD --> LED_UPD
    LED_UPD --> LOOP
```

### 計時器一覽

| 計時器 | 間隔 | 用途 |
|--------|------|------|
| `s_last_upload` | 60s | 資料上傳週期 |
| `s_last_module_check` | 120s | 4G 模組健康檢測 |
| `s_last_rtc_retry` | 60s | RTC 初始化重試 |
| `s_last_sd_check` | 1hr | SD 卡剩餘空間 |
| `s_last_retry_queue` | 5min | 重傳失敗佇列 |
| `s_last_net_retry` | 5s | 網路斷線重試 |
| `s_last_upload_ok` | - | 追蹤最後成功上傳時間 (LED 用) |
| `s_sensor_offline_count` | 100ms | 感測器離線計數 (LED 用) |
| `s_last_health_check` | 10min | 系統健康檢查 |
| `s_last_memory_check` | 30min | 記憶體監控 |

---

## 4. 資料流 — 從感測器到伺服器

```
GMX551 (RS-232) → MAX3232 → UART2 (GPIO 2)
                                │
                                ▼
                     weather_read() ─── 讀取所有可用行，保留最新一筆
                                │
                                ▼
                     weather_parse() ── CSV 分欄 (15 欄位)
                                │
                                ▼
                     weather_validate() ─ 範圍檢查
                                │
                                ▼
                     g_sensor_data (全域結構)
                                │
                    ┌───────────┴───────────┐
                    ▼                       ▼
           rtc_get_timestamp()      upload_data_with_retry()
           (填入 timestamp)                 │
                                           ▼
                                    build_json() ── cJSON 組裝
                                           │
                                           ▼
                                    upload_data() ── AT+HTTP 指令序列
                                           │
                                    ┌──────┴──────┐
                                    ▼             ▼
                              成功 (200/201)    失敗
                                    │             │
                                    ▼             ▼
                           sdcard_log_data()  retry (最多 3 次)
                           (日期.log)              │
                                              全部失敗
                                                  │
                                                  ▼
                                         sdcard_save_failed()
                                         (failed_queue.txt)
```

---

## 5. HTTP 上傳流程 (AT 指令序列)

```
upload_data()
│
├── AT+HTTPTERM          ← 關閉之前的連線 (防殘留)
├── AT+HTTPINIT          ← 初始化 HTTP 服務
├── AT+HTTPPARA="URL"   ← 設定目標 URL
├── AT+HTTPPARA="CONTENT" ← 設定 Content-Type: application/json
├── AT+HTTPDATA=len,10000 ← 告知資料長度，等待 DOWNLOAD 提示
├── [raw JSON data]      ← 發送 JSON 本體
├── AT+HTTPACTION=1      ← 執行 POST，等待回應 (30s timeout)
│   └── +HTTPACTION: 1,200,xxx  ← 200/201 = 成功
└── AT+HTTPTERM          ← 結束 HTTP 會話
```

### 上傳重試策略

```
upload_data_with_retry()
│
├── 嘗試 1: upload_data()
│   └── 失敗 → 檢查網路
├── 嘗試 2: 延遲 5s → upload_data()
│   └── 失敗 → 檢查網路
├── 嘗試 3: 延遲 5s → upload_data()
│   └── 失敗 → PDP 重連
│
└── 全部失敗:
    ├── JSON 存入 failed_queue.txt (FIFO)
    └── 原始資料仍寫入日期.log (確保不丟資料)
```

---

## 6. 4G 模組恢復機制

```mermaid
flowchart TD
    A[modem_check_health 每2min] --> B{AT 回應?}
    B -->|是| C{SIM Ready?}
    C -->|是| D{網路註冊?}
    D -->|是| E[模組正常 failures=0]
    B -->|否| F[failures++]
    C -->|否| F
    D -->|否| F
    F --> G{failures >= 3?}
    G -->|否| H[等待下次檢查]
    G -->|是| I[modem_full_reset]
    I --> J[AT+CFUN=0 → AT+CFUN=1,1]
    J --> K{恢復?}
    K -->|是| L[重新初始化 OK]
    K -->|否| M[AT+CRESET]
    M --> N{恢復?}
    N -->|是| L
    N -->|否| O[記錄 CRITICAL 日誌]
    O --> P[等待人工介入 DIP 開關]
```

### 恢復層級

| 層級 | 方法 | 說明 |
|------|------|------|
| L1 | PDP 重連 | `AT+CGACT=0/1`，僅重建數據連線 |
| L2 | 軟體重置 | `AT+CFUN=0` → `AT+CFUN=1,1`，重啟射頻 |
| L3 | 模組重開機 | `AT+CRESET`，完全重啟模組 |
| L4 | 手動介入 | DIP 開關關閉再開啟 (無軟體控制) |

---

## 7. SD 卡資料管理

### 7.1 檔案結構

```
/sdcard/
├── 20260713.log          ← 每日資料日誌 (日期命名)
├── 20260712.log
├── system_health.log     ← 系統健康事件 (≤ 1MB 輪轉)
├── failed_queue.txt      ← 上傳失敗佇列 (JSON/行)
└── failed_temp.txt       ← 重傳暫存 (處理中)
```

### 7.2 失敗佇列 FIFO

```
寫入 (失敗時):
    failed_queue.txt ← append JSON line

重傳 (每 5 min):
    1. 開啟 failed_queue.txt 讀取
    2. 建立 failed_temp.txt 收集失敗項
    3. 逐行讀取 → 重新上傳，失敗寫入 failed_temp.txt
    4. 結束時以 failed_temp.txt 取代 failed_queue.txt
```

### 7.3 空間管理

- 每小時檢查剩餘空間
- 低於 10MB 時觸發清理
- 刪除最舊的日期日誌檔 (依檔名排序)
- 最多刪除 5 個檔案/次

---

## 8. NTP 時間同步

```
同步時機:
├── 開機時 (首次)
└── 每日午夜 00:00~00:04 (自動)

同步流程:
modem_sync_ntp()
├── AT+CDNSGIP            ← DNS 解析測試 (確認網路可用)
├── AT+CTZU=1              ← 啟用自動時區更新
├── 等待 8s                ← 等待模組取得網路時間
├── AT+CCLK?              ← 讀取模組時間
├── 解析回應 "+CCLK: "yy/MM/dd,HH:mm:ss±tz""
└── 回傳年/月/日/時/分/秒

sync_ntp_to_rtc()
├── modem_sync_ntp() → 取得時間
└── rtc_ds3231_set() → 寫入 RTC 硬體

NTP 伺服器 (輪替):
├── time.google.com
├── pool.ntp.org
└── time.windows.com
```

---

## 9. 看門狗策略

| 設定 | 數值 | 說明 |
|------|------|------|
| 超時 | 120 秒 | 涵蓋最長 AT 指令等待 (30s HTTP) + 重試 |
| 觸發 | Panic → 重啟 | 確保系統不會永久卡住 |
| 餵狗點 | 主迴圈每圈 + AT 等待中 + 延遲中 | 避免長時間操作觸發 |

記憶體監控：

- **警告門檻** (20KB): 記錄到 SD 卡
- **臨界門檻** (15KB): 觸發系統重啟

---

## 10. LED 狀態指示燈

板載 WS2812B (GPIO 38) 用於快速視覺診斷，由 RMT TX 驅動。

| 優先序 | 顏色 | 模式 | 條件 |
|--------|------|------|------|
| 1 (最高) | 🔴 紅色 | 常亮 | RTC/SD/4G 任一故障 |
| 2 | 🟡 黃色 | 閃爍 4Hz | GMX551 無資料 >3 分鐘 |
| 3 | 🟠 橙色 | 閃爍 4Hz | 上傳失敗 >3 分鐘 |
| 4 (最低) | 🟢 綠色 | 常亮 | 一切正常 |

---

## 11. 可靠性機制

| 機制 | 說明 |
|------|------|
| fsync | 所有 SD 寫入在 fclose 前執行 fsync，確保資料落盤 |
| 安全 rename | 佇列輪轉用 rename-old → rename-new → remove-old，任何時刻至少保留一份 |
| SD 重掛載 | 連續寫入失敗 5 次後自動 unmount/remount |
| I2C recovery | DS3231 連續失敗 3 次後 SCL toggle 9 次釋放匯流排 |
| Uptime 保護 | 48 小時未重啟強制重啟，當午夜重啟未觸發時的安全網 |
| 資料新鮮度 | 僅上傳有新感測器資料的小周期，避免重複上傳過時資料 |
| CCLK 檢查 | AT+CCLK 回應解析前驗證字串長度，防止異常回覆當機 |

---

## 10. 錯誤處理策略

```
┌──────────────────────────────────────────────┐
│ 原則: 永不丟資料、自動恢復、記錄一切         │
└──────────────────────────────────────────────┘
```

| 錯誤類型 | 處理方式 |
|---------|---------|
| 網路斷線 | 每 5s 重試 `modem_check_network()` |
| 上傳失敗 | 3 次重試 → PDP 重連 → 存佇列 |
| 4G 無回應 | 3 次健康檢查失敗 → `full_reset` |
| RTC 不可用 | 60s 重試初始化，使用 NTP 時間替代 |
| SD 卡滿 | 自動刪除最舊日誌 |
| 記憶體不足 | 記錄 → 重啟 |
| 任務卡住 | WDT 120s → Panic 重啟 |

---

## 11. 全域狀態

```c
// common.h 中宣告
sensor_data_t   g_sensor_data;    // 最新氣象資料
system_health_t g_health;         // 統計計數器
bool g_rtc_initialized;           // RTC 是否可用
bool g_network_ready;             // 網路是否就緒
bool g_sd_initialized;            // SD 卡是否可用
```

這些旗標在主迴圈中控制各功能的啟停：

- `g_network_ready = false` → 跳過上傳、佇列重傳
- `g_sd_initialized = false` → 跳過日誌寫入、空間檢查
- `g_rtc_initialized = false` → 定期重試 RTC 初始化

---

## 12. 建置與分區配置

```
分區表 (partitions.csv):
┌──────────┬──────┬──────────┬──────────┬────────┐
│ Name     │ Type │ SubType  │ Offset   │ Size   │
├──────────┼──────┼──────────┼──────────┼────────┤
│ nvs      │ data │ nvs      │ 0x9000   │ 24K    │
│ phy_init │ data │ phy      │ 0xF000   │ 4K     │
│ factory  │ app  │ factory  │ 0x10000  │ 3MB    │ ← 韌體 (~387KB)
│ storage  │ data │ fat      │ 0x310000 │ 960K   │ ← NVS/FAT
└──────────┴──────┴──────────┴──────────┴────────┘

韌體大小: ~387KB / 3MB (88% 空間剩餘)
RAM 使用: ~20%
```
