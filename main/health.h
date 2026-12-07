#pragma once

#include <stdbool.h>

// ==================== 系統健康監控 ====================

// 顯示系統資訊
void health_print_system_info(void);

// 檢查重啟原因
void health_check_reset_reason(void);

// 記憶體監控（定期呼叫）
void health_monitor_memory(void);

// 系統健康檢查（定期呼叫）
void health_perform_check(void);
