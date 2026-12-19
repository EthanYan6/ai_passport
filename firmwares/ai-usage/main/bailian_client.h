// main/bailian_client.h —— 阿里云百炼 Token Plan / Coding Plan 用量查询
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define BAILIAN_QUOTA_MAX 3
#define BAILIAN_LABEL_MAX 16

typedef struct {
    bool valid;
    int used;                       // Token Plan 无绝对值（-1）
    int total;                      // Token Plan 无绝对值（-1）
    int percent;                    // 0~100
    long reset_s;                   // 距下一窗口重置的秒数，-1 = 未知
    char label[BAILIAN_LABEL_MAX];  // 接口推出来的窗口名（"5小时"/"每月"），空=未知
} bailian_quota_t;

typedef struct {
    bailian_quota_t quotas[BAILIAN_QUOTA_MAX];   // 按窗口长度升序：短 → 长
    int quota_count;
    int kind;               // 0=Coding Plan 1=Token Plan（决定页面默认套餐文案）
    int err;                // 0=正常 1=未配置 2=HTTP/鉴权失败 3=未对时 4=响应异常
    // Token Plan 的额度绝对值（Credits）与统计指标，取不到时 -1
    long used_credits;
    long total_credits;
    double credits_used_f;  // 未取整的已用额度（1,670.05 这种显示要用）
    double credits_total_f;
    double percent_f;       // 0~100 的原始百分比（0.84 这种）
    long tokens;            // 本月消耗总 token（接口未提供时为 -1）
    int cache_hit;          // 缓存命中率 %（接口未提供时为 -1）
} bailian_data_t;

// 阻塞拉取一次用量。AK/SK 仅用于生成控制台访问令牌，不写入日志。
// 先查 Token Plan，账号下没有订阅时回退 Coding Plan。
void bailian_client_fetch(bailian_data_t *out);
