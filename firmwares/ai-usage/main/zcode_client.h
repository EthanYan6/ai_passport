// main/zcode_client.h —— 智谱 zcode 用量查询（GLM Coding Plan / ZCode Start Plan）
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define ZCODE_LEVEL_MAX 32
#define ZCODE_ROWS 3                // 0..2：窗口行 / 模型桶行
#define ZCODE_LABEL_MAX 24          // 行标题（balance 模式为模型名；"近5小时用量"16B）
#define ZCODE_LOGIN_URL_MAX 256     // 扫码登录的 authorize_url

typedef struct {
    bool valid;
    int err;                     // 0=成功 1=未配置凭据 2=获取失败 3=需扫码登录
    char level[ZCODE_LEVEL_MAX]; // 套餐标签：门户手填兜底，接口返回覆盖
    char row_label[ZCODE_ROWS][ZCODE_LABEL_MAX]; // balance 模式的模型名，空=默认标题
    bool has_row[ZCODE_ROWS];
    float pct[ZCODE_ROWS];       // 0..100
    long cur[ZCODE_ROWS];        // TIME_LIMIT 的 currentValue / balance 的 used_units
    long total[ZCODE_ROWS];      // TIME_LIMIT 的 usage / balance 的 total_units
    long reset_s[ZCODE_ROWS];    // 距重置秒数；<0 未知
} zcode_data_t;

// 按存储的凭据拉取一次用量（worker 任务内调用，阻塞）：
//   会话令牌（扫码登录获得）→ zcode.z.ai balance（Start Plan）
//   API Key                 → bigmodel quota/limit（GLM Coding Plan）
// 令牌过期/账号无套餐时置 err=3，由应用层进入扫码登录。
void zcode_client_fetch(zcode_data_t *result);

// ---- Start Plan 扫码登录流（worker 任务内调用，阻塞 HTTPS） ----
typedef enum {
    ZCODE_LOGIN_NONE = 0,   // 未开始
    ZCODE_LOGIN_PENDING,    // 二维码展示中，等待手机确认
    ZCODE_LOGIN_DONE,       // 登录成功，会话令牌已入库
    ZCODE_LOGIN_FAILED,     // 过期/失败/被拒，需重新开始
} zcode_login_state_t;

// 开始一次登录流（已进行中则返回现有二维码）。成功返回 true，url 填 authorize_url。
bool zcode_login_begin(char *url, size_t url_len);
// 轮询一次登录状态（每次一次 HTTPS）。三个出参至少一个为 true。
void zcode_login_poll(bool *pending, bool *done, bool *failed);
// 登录流是否进行中（begin 成功且未到终态）
bool zcode_login_active(void);
