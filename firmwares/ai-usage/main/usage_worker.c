// main/usage_worker.c —— 后台拉取任务实现
//
// 聚焦拉取：一次请求只执行一个目标（方舟/zcode/百炼/单台服务器），
// 设备停在哪一页 app 就请求哪一页。目标串行执行（ESP32-C3 无 PSRAM，
// 多路 TLS 同时握手内存吃紧）。未配置密钥时客户端直接返回 err=1，
// 不发起请求。结果结构体按值进队列，由 app 任务在 LVGL 锁内消费渲染。
#include "usage_worker.h"
#include "usage_store.h"
#include "ark_client.h"
#include "zcode_client.h"
#include "bailian_client.h"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "usage_worker";

static QueueHandle_t s_result_queue;   // 深度 4，usage_result_t
static QueueHandle_t s_req_queue;      // 深度 1：忙时新请求直接被拒
static volatile bool s_busy;

static void worker_task(void *arg)
{
    (void)arg;
    // 结果队列项约 4KB（srv_data_t 为最大成员），放 static 避免占满 12KB 任务栈
    static usage_result_t res;
    usage_fetch_t t;
    for (;;) {
        if (xQueueReceive(s_req_queue, &t, portMAX_DELAY) != pdTRUE) continue;

        // 空闲堆/最大连续块/堆完整性随日志输出，TLS 期分配与内存破坏一眼可辨
        ESP_LOGI(TAG, "fetch kind=%d slot=%u heap=%lu maxblk=%lu integ=%d",
                 t.kind, (unsigned)t.slot,
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
                 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT),
                 heap_caps_check_integrity_all(true));

        res = (usage_result_t){ 0 };
        res.kind = USAGE_RES_DONE;   // 未产结果的路径（如槽位已删）直接走 DONE
        switch (t.kind) {
        case USAGE_FETCH_ARK: {
            ark_client_fetch(&res.ark);
            res.kind = USAGE_RES_ARK;
            ESP_LOGI(TAG, "ark err=%d plan=%s", res.ark.err,
                     res.ark.plan[0] ? res.ark.plan : "-");
            break;
        }
        case USAGE_FETCH_ZCODE: {
            zcode_client_fetch(&res.zcode);
            res.kind = USAGE_RES_ZCODE;
            ESP_LOGI(TAG, "zcode err=%d level=%s", res.zcode.err,
                     res.zcode.level[0] ? res.zcode.level : "-");
            break;
        }
        case USAGE_FETCH_BAILIAN: {
            bailian_client_fetch(&res.bailian);
            res.kind = USAGE_RES_BAILIAN;
            ESP_LOGI(TAG, "bailian err=%d quotas=%d", res.bailian.err,
                     res.bailian.quota_count);
            break;
        }
        case USAGE_FETCH_SRV: {
            usage_srv_t srv;
            if (usage_store_srv_get(t.slot, &srv)) {
                srv_client_fetch(&srv, &res.srv);
                res.kind = USAGE_RES_SRV;
                ESP_LOGI(TAG, "srv[%d] %s:%u err=%d cpu=%.1f mem=%d dsk=%d ct=%d",
                         srv.idx, srv.ip, (unsigned)srv.port, res.srv.err,
                         (double)res.srv.cpu_pct, res.srv.mem_pct,
                         res.srv.disk_pct, res.srv.container_count);
            }
            break;
        }
        case USAGE_FETCH_ZLOGIN: {
            bool pending = false, done = false, failed = false;
            if (!zcode_login_active()) {
                if (zcode_login_begin(res.login.url, sizeof(res.login.url))) {
                    res.login.state = ZCODE_LOGIN_PENDING;
                    res.kind = USAGE_RES_ZLOGIN;
                    ESP_LOGI(TAG, "zcode login flow started");
                }
            } else {
                zcode_login_poll(&pending, &done, &failed);
                res.login.state = done   ? ZCODE_LOGIN_DONE
                                : failed ? ZCODE_LOGIN_FAILED
                                         : ZCODE_LOGIN_PENDING;
                res.kind = USAGE_RES_ZLOGIN;
                ESP_LOGI(TAG, "zcode login poll: pending=%d done=%d failed=%d",
                         pending, done, failed);
            }
            break;
        }
        }

        if (res.kind != USAGE_RES_DONE) {
            xQueueSend(s_result_queue, &res, 0);
        }
        res = (usage_result_t){ 0 };
        res.kind = USAGE_RES_DONE;
        xQueueSend(s_result_queue, &res, 0);

        s_busy = false;
    }
}

bool usage_worker_start(void)
{
    s_result_queue = xQueueCreate(4, sizeof(usage_result_t));
    if (!s_result_queue) return false;
    s_req_queue = xQueueCreate(1, sizeof(usage_fetch_t));
    if (!s_req_queue) return false;
    return xTaskCreate(worker_task, "usage_work", 12288, NULL, 4, NULL) == pdPASS;
}

QueueHandle_t usage_worker_result_queue(void)
{
    return s_result_queue;
}

bool usage_worker_request(const usage_fetch_t *target)
{
    if (s_busy || !target) return false;
    if (xQueueSend(s_req_queue, target, 0) != pdTRUE) return false;
    s_busy = true;
    return true;
}
