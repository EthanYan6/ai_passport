// main/usage_worker.h —— 后台刷新任务：串行 HTTPS，结果经队列回传 UI
#pragma once

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "ark_client.h"
#include "zcode_client.h"
#include "bailian_client.h"
#include "srv_client.h"

typedef enum {
    USAGE_RES_ARK = 0,    // 火山结果
    USAGE_RES_ZCODE,      // zcode 结果
    USAGE_RES_BAILIAN,    // 阿里云百炼结果
    USAGE_RES_SRV,        // 单台服务器结果（res.srv.slot 为槽位号）
    USAGE_RES_ZLOGIN,     // zcode 扫码登录流推进一格（res.login）
    USAGE_RES_DONE,       // 本次拉取结束（app 据此清 pending）
} usage_res_kind_t;

// Start Plan 扫码登录流的单步结果
typedef struct {
    zcode_login_state_t state;
    char url[ZCODE_LOGIN_URL_MAX];   // PENDING 时为二维码内容
} zcode_login_data_t;

typedef struct {
    usage_res_kind_t kind;
    union {               // 按类型只用其一；联合体让结果队列省 ~2/3 内存
        ark_data_t ark;
        zcode_data_t zcode;
        bailian_data_t bailian;
        srv_data_t srv;
        zcode_login_data_t login;
    };
} usage_result_t;

// 拉取目标：聚焦刷新——设备停在哪一页就只拉那一页
typedef enum {
    USAGE_FETCH_ARK = 0,
    USAGE_FETCH_ZCODE,
    USAGE_FETCH_BAILIAN,
    USAGE_FETCH_SRV,      // slot 字段指定服务器槽位
    USAGE_FETCH_ZLOGIN,   // zcode 登录流：未开始则 init，进行中则 poll
} usage_fetch_kind_t;

typedef struct {
    usage_fetch_kind_t kind;
    uint8_t slot;
} usage_fetch_t;

// 启动 worker 任务（内部自建结果队列，深度 4）。
bool usage_worker_start(void);

// 结果队列句柄（usage_result_t）。app 任务以 0 超时轮询消费。
QueueHandle_t usage_worker_result_queue(void);

// 请求一次单目标拉取。忙时返回 false，本次调用被忽略。
bool usage_worker_request(const usage_fetch_t *target);
