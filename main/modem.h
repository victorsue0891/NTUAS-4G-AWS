#pragma once

#include <stdbool.h>
#include <stdint.h>

// ==================== 4G SIM7670G 模組控制 ====================

// 初始化 SIM7670G UART 與模組
void modem_init(void);

// 發送 AT 指令並等待回應，回應寫入 resp_buf（最多 resp_buf_size 位元組）
// 返回: 回應的位元組數，-1 表示逾時
int modem_send_at(const char *cmd, char *resp_buf, int resp_buf_size, uint32_t timeout_ms);

// 檢查網路狀態 (CGATT, CREG, CGPADDR)
bool modem_check_network(void);

// PDP context 重連
bool modem_reconnect_pdp(void);

// 測試 AT 指令是否有回應
bool modem_test_at(void);

// 檢查模組健康 (AT + CPIN + CREG)
bool modem_check_health(void);

// 軟體重置 (CFUN=0 → CFUN=1,1)
void modem_software_reset(void);

// 硬體重置 (此板無 PWRKEY，僅記錄警告提示手動操作 DIP 開關)
void modem_hardware_reset(void);

// 完整重置流程 (先軟體，失敗再硬體)
void modem_full_reset(void);

// NTP 時間同步（透過 CTZU / CCLK）
// 成功時將 UTC 時間寫入 out_year..out_second
bool modem_sync_ntp(int *out_year, int *out_month, int *out_day,
                    int *out_hour, int *out_minute, int *out_second);
