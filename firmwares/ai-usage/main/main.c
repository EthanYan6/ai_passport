// main/main.c —— ai-usage：应用编排（事件队列 + 页面切换 + 自动刷新）
//
// 与 pc-monitor 不同，本固件自带网络栈：WiFi 连上后由 usage_worker 串行
// 拉取火山方舟、智谱 zcode、阿里云百炼与 SSH 服务器用量，结果经队列回传。
// 刷新为聚焦拉取：设备停在哪一页就按间隔只拉那一页，翻到过期页立即补拉。
// 模式：NORMAL（动态页面轮转）/ PROVISION（扫码配网覆盖页）。
// 页面按需构建（复用 pc-monitor 规避 80KB LVGL 池耗尽的手法）。
// 平台页（方舟/zcode/百炼）可在门户“显示设置”里逐个隐藏，隐藏后不采集不轮播。
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_battery.h"
#include "app_config.h"
#include "usage_store.h"
#include "wifi_manager.h"
#include "portal_http.h"
#include "time_sync.h"
#include "usage_worker.h"
#include "ui_common.h"
#include "ui_ark.h"
#include "ui_zcode.h"
#include "ui_bailian.h"
#include "ui_server.h"
#include "ui_settings.h"
#include "ui_provision.h"

#include "lvgl.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <assert.h>

static const char *TAG = "ai_usage";

// 平台 kind：顺序即轮播顺序（门户“显示设置”可逐个隐藏）
enum { PROV_ARK = 0, PROV_ZCODE, PROV_BAILIAN, PROV_NUM };
// 动态页布局：可见平台×k / 服务器×N / 设置（槽位上限 3+4+1）
#define PAGE_SLOTS_MAX (PROV_NUM + USAGE_SRV_MAX + 1)

typedef enum {
    MODE_NORMAL = 0,
    MODE_PROVISION,
} app_mode_t;

typedef struct {
    uint8_t kind;      // 0=按键 1=WiFi 状态
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
    wifi_mgr_state_t wifi;
} app_event_t;

#define EVT_BUTTON 0
#define EVT_WIFI 1
#define QUEUE_DEPTH 8

#define BATT_SAMPLE_MS 5000
#define RENDER_TICK_MS 1000

static QueueHandle_t s_queue;
static volatile app_mode_t s_mode = MODE_NORMAL;
static int s_view = 0;
static bool s_paused;
static bool s_fetch_pending;
// 聚焦刷新：按目标记最后结果时刻（自动刷新节拍）与是否已拉过（状态点 WAIT）
// 注：USAGE_FETCH_* 与 PROV_* 枚举顺序一致（方舟/zcode/百炼），可直接互作下标
static int64_t s_prov_fetch_ms[PROV_NUM];
static bool s_prov_fetched[PROV_NUM];
static int64_t s_srv_fetch_ms[USAGE_SRV_MAX];   // 按 NVS 槽位号记
static bool s_srv_fetched[USAGE_SRV_MAX];
static int64_t s_leave_at_ms;      // 配网成功后延迟返回 NORMAL 的时刻，0=无
static int s_batt_pct = -1;
static int64_t s_last_batt_ms;
static char s_ip_str[16];
static uint32_t s_refresh_s = APP_REFRESH_DEFAULT_S;

static lv_obj_t *s_scr;
static lv_obj_t *s_title;
static lv_obj_t *s_dot;
static lv_obj_t *s_link_lbl;
static lv_obj_t *s_batt_lbl;
static lv_obj_t *s_hint;
static lv_obj_t *s_page[PAGE_SLOTS_MAX];
static lv_obj_t *s_prov_page;
static int s_built_view = -1;

static ark_data_t s_ark;
static zcode_data_t s_zcode;
static bailian_data_t s_bailian;
static srv_data_t s_srv[USAGE_SRV_MAX];
static usage_srv_t s_srv_order[USAGE_SRV_MAX];   // 位置 -> 槽位映射（每 tick 刷新）
static int s_srv_count;
static bool s_show[PROV_NUM];                    // 平台显示开关（每 tick 重读）
static int s_prov_view[PROV_NUM];                // 位置 -> 平台 kind 映射（每 tick 刷新）
static int s_prov_count;

// zcode 扫码登录（Start Plan）：会话令牌缺失/过期时 zcode 页转二维码形态
static bool s_zlogin;
static char s_zlogin_url[ZCODE_LOGIN_URL_MAX];
static char s_zlogin_status[48];
static int64_t s_login_poll_ms;                  // 登录轮询节拍

// 平台显示开关 -> 轮播布局映射（固定顺序：方舟 / zcode / 百炼，跳过隐藏项）
static void refresh_prov_layout(void)
{
    s_prov_count = 0;
    for (int k = 0; k < PROV_NUM; k++) {
        if (s_show[k]) s_prov_view[s_prov_count++] = k;
    }
}

// ---------------- 事件入队（回调上下文只允许入队） ----------------

static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    if (!s_queue) return;
    const app_event_t e = { .kind = EVT_BUTTON, .btn = btn, .ev = ev };
    xQueueSendToFront(s_queue, &e, 0);
}

static void on_wifi_state(wifi_mgr_state_t state, void *user)
{
    (void)user;
    if (!s_queue) return;
    const app_event_t e = { .kind = EVT_WIFI, .wifi = state };
    xQueueSend(s_queue, &e, 0);
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id;
    ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
    snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&evt->ip_info.ip));
}

// ---------------- 刷新触发 ----------------
// 动态页布局：可见平台×k / 服务器×N / 设置（见 page_count/page_settings）

static int page_count(void);
static int page_settings(void);

static void request_refresh(bool force, const usage_fetch_t *t)
{
    if (!force && s_fetch_pending) return;
    s_fetch_pending = usage_worker_request(t);
}

// 当前页对应的拉取目标；设置页返回 false（无可拉数据）
static bool current_target(usage_fetch_t *t)
{
    if (s_view < s_prov_count) {
        switch (s_prov_view[s_view]) {
        case PROV_ARK:
            t->kind = USAGE_FETCH_ARK;
            break;
        case PROV_ZCODE:
            t->kind = USAGE_FETCH_ZCODE;
            break;
        default:
            t->kind = USAGE_FETCH_BAILIAN;
            break;
        }
        t->slot = 0;
        return true;
    }
    if (s_view < page_settings()) {
        t->kind = USAGE_FETCH_SRV;
        t->slot = (uint8_t)s_srv_order[s_view - s_prov_count].idx;
        return true;
    }
    return false;
}

static int64_t target_fetch_ms(const usage_fetch_t *t)
{
    if (t->kind == USAGE_FETCH_SRV) {
        return t->slot < USAGE_SRV_MAX ? s_srv_fetch_ms[t->slot] : 0;
    }
    return s_prov_fetch_ms[t->kind];
}

// 当前页数据龄超过间隔（或从未拉过）时发起聚焦拉取
static void maybe_refresh_current(void)
{
    usage_fetch_t t;
    if (s_fetch_pending || !current_target(&t)) return;
    // 登录形态下 zcode 页不拉数据，由登录轮询接管
    if (t.kind == USAGE_FETCH_ZCODE && s_zlogin) return;
    if (esp_timer_get_time() / 1000 - target_fetch_ms(&t) >=
        (int64_t)s_refresh_s * 1000) {
        request_refresh(false, &t);
    }
}

static void cycle_refresh_preset(void)
{
    int cur = 0;
    for (int i = 0; i < (int)APP_REFRESH_PRESETS_NUM; i++) {
        if (APP_REFRESH_PRESETS_S[i] == s_refresh_s) cur = i;
    }
    s_refresh_s = APP_REFRESH_PRESETS_S[(cur + 1) % APP_REFRESH_PRESETS_NUM];
    usage_store_set_refresh_s(s_refresh_s);
    ESP_LOGI(TAG, "刷新间隔 -> %lus", (unsigned long)s_refresh_s);
}

// ---------------- 配网启停 ----------------

static void enter_provision(void)
{
    if (s_mode == MODE_PROVISION) return;
    char ap_name[24];
    wifi_manager_start_ap(ap_name, sizeof(ap_name));
    portal_http_start(ap_name);
    if (bsp_lvgl_lock(500)) {
        if (s_built_view >= 0 && s_page[s_built_view]) {
            lv_obj_delete(s_page[s_built_view]);
            s_page[s_built_view] = NULL;
            s_built_view = -1;
        }
        s_prov_page = ui_make_container(s_scr, 0, 34, 240, 262);
        ui_provision_build(s_prov_page, ap_name, APP_AP_PASS_8371);
        ui_provision_set_state(0);
        bsp_lvgl_unlock();
    }
    s_mode = MODE_PROVISION;
    s_leave_at_ms = 0;
}

static void leave_provision(void)
{
    portal_http_stop();
    wifi_manager_stop_ap();
    if (bsp_lvgl_lock(500)) {
        ui_provision_hide();
        if (s_prov_page) {
            lv_obj_delete(s_prov_page);
            s_prov_page = NULL;
        }
        bsp_lvgl_unlock();
    }
    s_mode = MODE_NORMAL;
    s_built_view = -1;
    s_leave_at_ms = 0;
    memset(s_prov_fetch_ms, 0, sizeof(s_prov_fetch_ms));   // 时间戳清零=立即到期
    memset(s_srv_fetch_ms, 0, sizeof(s_srv_fetch_ms));
}

// ---------------- WiFi 事件 ----------------

static void handle_wifi_event(wifi_mgr_state_t state)
{
    if (state == WIFI_MGR_CONNECTED) {
        time_sync_start();
        if (s_mode == MODE_NORMAL) {
            // 时间戳清零=当前页立即到期拉取
            memset(s_prov_fetch_ms, 0, sizeof(s_prov_fetch_ms));
            memset(s_srv_fetch_ms, 0, sizeof(s_srv_fetch_ms));
        }
    }

    if (s_mode != MODE_PROVISION) return;

    if (!bsp_lvgl_lock(500)) return;
    switch (state) {
    case WIFI_MGR_CONNECTED:
        ui_provision_set_state(2);
        s_leave_at_ms = esp_timer_get_time() / 1000 + 1500;
        break;
    case WIFI_MGR_STA_ASSOC:
        // 未拿到 IP 时保持门户，避免填写过程中 AP 自动关闭；可长按 OK 手动退出
        ui_provision_set_state(1);
        break;
    case WIFI_MGR_CONNECTING:
        ui_provision_set_state(1);
        break;
    case WIFI_MGR_FAILED:
        ui_provision_set_state(3);
        break;
    default:
        break;
    }
    bsp_lvgl_unlock();
}

// ---------------- 结果事件 ----------------

static void handle_result(const usage_result_t *res)
{
    int64_t now = esp_timer_get_time() / 1000;
    switch (res->kind) {
    case USAGE_RES_ARK:
        s_ark = res->ark;
        s_prov_fetch_ms[PROV_ARK] = now;
        s_prov_fetched[PROV_ARK] = true;
        ESP_LOGI(TAG, "火山 err=%d", s_ark.err);
        break;
    case USAGE_RES_ZCODE:
        s_zcode = res->zcode;
        s_prov_fetch_ms[PROV_ZCODE] = now;
        s_prov_fetched[PROV_ZCODE] = true;
        ESP_LOGI(TAG, "zcode err=%d", s_zcode.err);
        // 令牌缺失/过期/账号无套餐（err=3）→ zcode 页转扫码登录
        if (s_zcode.err == 3) {
            s_zlogin = true;
            strlcpy(s_zlogin_status, "手机扫码登录 完成后自动刷新",
                    sizeof(s_zlogin_status));
            s_login_poll_ms = 0;
        }
        break;
    case USAGE_RES_ZLOGIN:
        if (res->login.state == ZCODE_LOGIN_PENDING) {
            strlcpy(s_zlogin_url, res->login.url, sizeof(s_zlogin_url));
            strlcpy(s_zlogin_status, "手机扫码登录 完成后自动刷新",
                    sizeof(s_zlogin_status));
            s_zlogin = true;
        } else if (res->login.state == ZCODE_LOGIN_DONE) {
            ESP_LOGI(TAG, "zcode login done");
            s_zlogin = false;
            s_zlogin_url[0] = '\0';
            s_prov_fetch_ms[PROV_ZCODE] = 0;   // 立即拉一次余额
        } else {   // FAILED：稍后自动重新起流
            ESP_LOGW(TAG, "zcode login failed, retrying");
            s_zlogin = true;
            strlcpy(s_zlogin_status, "登录已过期 正在重试",
                    sizeof(s_zlogin_status));
        }
        break;
    case USAGE_RES_BAILIAN:
        s_bailian = res->bailian;
        s_prov_fetch_ms[PROV_BAILIAN] = now;
        s_prov_fetched[PROV_BAILIAN] = true;
        ESP_LOGI(TAG, "百炼 err=%d", s_bailian.err);
        break;
    case USAGE_RES_SRV:
        if (res->srv.slot < USAGE_SRV_MAX) {
            s_srv[res->srv.slot] = res->srv;
            s_srv_fetch_ms[res->srv.slot] = now;
            s_srv_fetched[res->srv.slot] = true;
        }
        break;
    default:   // USAGE_RES_DONE：本次拉取结束
        s_fetch_pending = false;
        break;
    }
}

// ---------------- 按键 ----------------

static void handle_button(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (s_mode == MODE_PROVISION) {
        if (btn == BSP_BTN_OK && ev == BSP_BTN_LONG) {
            if (usage_store_has_wifi()) {
                leave_provision();
            }
        }
        return;
    }

    if (!bsp_lvgl_lock(500)) return;

    if (ev == BSP_BTN_CLICK) {
        if (btn == BSP_BTN_UP) {
            s_view = (s_view + page_count() - 1) % page_count();
            maybe_refresh_current();   // 翻到过期页立即补拉
        } else if (btn == BSP_BTN_DOWN) {
            s_view = (s_view + 1) % page_count();
            maybe_refresh_current();
        } else if (btn == BSP_BTN_OK) {
            if (s_view >= page_settings()) {
                cycle_refresh_preset();
            } else {
                usage_fetch_t t;
                if (current_target(&t)) request_refresh(true, &t);
            }
        }
    } else if (ev == BSP_BTN_LONG) {
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            // 服务器页：长按上/下翻容器列表（页面已构建才碰 LVGL 对象）
            if (s_view >= s_prov_count && s_view < page_settings() &&
                s_built_view == s_view) {
                ui_server_page_step(btn == BSP_BTN_UP ? -1 : 1);
            }
        } else if (btn == BSP_BTN_OK) {
            if (s_view >= page_settings()) {
                bsp_lvgl_unlock();
                enter_provision();
                return;
            }
            s_paused = !s_paused;
            ESP_LOGI(TAG, "auto refresh %s", s_paused ? "paused" : "resumed");
        }
    }
    bsp_lvgl_unlock();
}

// ---------------- 页面按需构建 ----------------
// 视图布局：可见平台×k（顺序方舟/zcode/百炼）/ 服务器×N / 设置

static int page_count(void)
{
    return s_prov_count + s_srv_count + 1;
}

static int page_settings(void)
{
    return s_prov_count + s_srv_count;
}

static void page_show(int view)
{
    if (s_built_view == view) return;
    if (s_built_view >= 0 && s_page[s_built_view]) {
        lv_obj_delete(s_page[s_built_view]);
        s_page[s_built_view] = NULL;
    }
    s_page[view] = ui_make_container(s_scr, 0, 34, 240, 262);
    if (view < s_prov_count) {
        switch (s_prov_view[view]) {
        case PROV_ARK:
            ui_ark_build(s_page[view]);
            break;
        case PROV_ZCODE:
            ui_zcode_build(s_page[view]);
            break;
        default:
            ui_bailian_build(s_page[view]);
            break;
        }
    } else if (view < page_settings()) {
        ui_server_build(s_page[view]);
    } else {
        ui_settings_build(s_page[view]);
    }
    s_built_view = view;
}

// ---------------- 渲染 ----------------

static void render(void)
{
    if (!s_scr) return;

    bool provision = s_mode == MODE_PROVISION;

    // 平台显示开关每 tick 重读（门户“显示设置”可能改过）；
    // 开关变化时布局改变，强制下方的 page_show 重建当前页。
    bool show_changed = false;
    bool show_now[PROV_NUM] = {
        usage_store_get_show_ark(),
        usage_store_get_show_zcode(),
        usage_store_get_show_bailian(),
    };
    for (int k = 0; k < PROV_NUM; k++) {
        if (show_now[k] != s_show[k]) show_changed = true;
        s_show[k] = show_now[k];
    }
    refresh_prov_layout();
    if (show_changed) {
        s_built_view = -1;
    }

    // 位置->槽位映射每 tick 刷新（门户可能增删服务器，页面数随之变化）
    s_srv_count = usage_store_srv_list(s_srv_order, USAGE_SRV_MAX);
    if (!provision && s_view >= page_count()) {
        s_view = page_count() - 1;
    }

    if (!provision) {
        page_show(s_view);
    }

    // 页名：火山 / zcode / 百炼 / 服务器N / 设置 / 配网
    static char srv_title[24];
    static const char *const prov_titles[PROV_NUM] = {"火山", "zcode", "百炼"};
    if (provision) {
        lv_label_set_text(s_title, "配网");
    } else if (s_view < s_prov_count) {
        lv_label_set_text(s_title, prov_titles[s_prov_view[s_view]]);
    } else if (s_view < page_settings()) {
        snprintf(srv_title, sizeof(srv_title), "服务器%d",
                 s_view - s_prov_count + 1);
        lv_label_set_text(s_title, srv_title);
    } else {
        lv_label_set_text(s_title, "设置");
    }

    // 状态点（聚焦刷新，只反映当前页）：AP=配网中；NO WIFI=未连接；
    // 平台页 WAIT=等结果 / NO KEY=未配置密钥 / WIFI=最新拉取成功 / FAIL=失败；
    // 服务器页 WAIT/WIFI/FAIL；设置页无数据，只看连接状态
    bool connected = wifi_manager_state() == WIFI_MGR_CONNECTED;
    uint32_t dot_color;
    const char *link;
    if (provision) {
        dot_color = C_AMBER;
        link = "AP";
    } else if (!connected) {
        dot_color = C_RED;
        link = "NO WIFI";
    } else if (s_view >= page_settings()) {
        dot_color = C_GREEN;
        link = "WIFI";
    } else if (s_view < s_prov_count) {
        int kind = s_prov_view[s_view];
        int err;
        bool ok;
        switch (kind) {
        case PROV_ARK:
            err = s_ark.err;
            ok = s_ark.err == 1 || (s_ark.valid && s_ark.err == 0);
            break;
        case PROV_ZCODE:
            err = s_zcode.err;
            ok = s_zcode.err == 1 || (s_zcode.valid && s_zcode.err == 0);
            break;
        default:
            err = s_bailian.err;
            ok = s_bailian.err == 1 || s_bailian.err == 0;
            break;
        }
        if (!s_prov_fetched[kind]) {
            dot_color = C_AMBER;
            link = "WAIT";
        } else if (err == 1) {
            dot_color = C_AMBER;
            link = "NO KEY";
        } else if (ok) {
            dot_color = C_GREEN;
            link = "WIFI";
        } else {
            dot_color = C_AMBER;
            link = "FAIL";
        }
    } else {
        uint8_t slot = (uint8_t)s_srv_order[s_view - s_prov_count].idx;
        if (slot < USAGE_SRV_MAX && s_srv_fetched[slot]) {
            dot_color = s_srv[slot].err == 0 ? C_GREEN : C_AMBER;
            link = s_srv[slot].err == 0 ? "WIFI" : "FAIL";
        } else {
            dot_color = C_AMBER;
            link = "WAIT";
        }
    }
    lv_obj_set_style_bg_color(s_dot, lv_color_hex(dot_color), 0);
    lv_label_set_text(s_link_lbl, link);
    lv_obj_set_style_text_color(s_link_lbl, lv_color_hex(dot_color), 0);

    if (s_batt_pct < 0) {
        lv_label_set_text(s_batt_lbl, "--");
    } else {
        uint32_t c = s_batt_pct > 50 ? C_GREEN : (s_batt_pct > 20 ? C_AMBER : C_RED);
        ui_label_printf(s_batt_lbl, "%d%%", s_batt_pct);
        lv_obj_set_style_text_color(s_batt_lbl, lv_color_hex(c), 0);
    }

    if (provision) {
        lv_label_set_text(s_hint, "HOLD OK:exit (after saved)");
    } else if (s_view >= page_settings()) {
        lv_label_set_text(s_hint, "OK:time  HOLD:provision");
    } else if (s_paused) {
        lv_label_set_text(s_hint, "PAUSED  OK:refr  HOLD:resume");
    } else if (s_view >= s_prov_count && s_view < page_settings()) {
        lv_label_set_text(s_hint, "HOLD UP/DN:ct page  OK:refr");
    } else {
        lv_label_set_text(s_hint, "UP/DN page  OK:refr  HOLD:pause");
    }

    if (provision) return;

    // 倒计时按当前页自己的最后拉取时刻走（聚焦刷新后各页数据龄不同）
    long elapsed_s = 0;
    usage_fetch_t t;
    if (current_target(&t)) {
        elapsed_s = (long)((esp_timer_get_time() / 1000 - target_fetch_ms(&t)) / 1000);
    }
    if (s_view < s_prov_count) {
        switch (s_prov_view[s_view]) {
        case PROV_ARK:
            ui_ark_render(&s_ark, elapsed_s);
            break;
        case PROV_ZCODE:
            if (s_zlogin) {
                ui_zcode_render_login(s_zlogin_url, s_zlogin_status);
            } else {
                ui_zcode_render(&s_zcode, elapsed_s);
            }
            break;
        default:
            ui_bailian_render(&s_bailian, elapsed_s);
            break;
        }
    } else if (s_view < page_settings()) {
        int slot = s_srv_order[s_view - s_prov_count].idx;
        ui_server_render(&s_srv[slot], elapsed_s);
    } else {
        ui_settings_info_t info = { 0 };
        info.refresh_s = s_refresh_s;
        info.wifi_ok = connected;
        wifi_manager_get_ssid(info.ssid, sizeof(info.ssid));
        if (connected) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                info.rssi = ap.rssi;
            }
        }
        info.ip = s_ip_str;
        info.time_ok = time_sync_valid();
        if (info.time_ok) {
            static char clock_str[9];
            time_t now = time(NULL);
            struct tm lt;
            localtime_r(&now, &lt);
            strftime(clock_str, sizeof(clock_str), "%H:%M:%S", &lt);
            info.clock = clock_str;
        } else {
            info.clock = "--:--:--";
        }
        info.batt_pct = s_batt_pct;
        info.srv_count = s_srv_count;
        ui_settings_render(&info);
    }
}

// ---------------- app 任务 ----------------

static void app_task(void *arg)
{
    (void)arg;
    int64_t last_tick = 0;
    QueueHandle_t result_queue = usage_worker_result_queue();

    for (;;) {
        int64_t now = esp_timer_get_time() / 1000;

        app_event_t e;
        if (xQueueReceive(s_queue, &e, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (e.kind == EVT_BUTTON) {
                handle_button(e.btn, e.ev);
            } else {
                handle_wifi_event(e.wifi);
            }
        }
        // 结果队列项约 4KB（srv_data_t 为最大成员），放 static 避免占满 6KB 任务栈
        static usage_result_t res;
        while (xQueueReceive(result_queue, &res, 0) == pdTRUE) {
            handle_result(&res);
        }

        // 配网成功提示后延迟返回 NORMAL
        if (s_mode == MODE_PROVISION && s_leave_at_ms != 0 &&
            now >= s_leave_at_ms) {
            leave_provision();
        }

        // 自动刷新：WiFi 连上、未暂停时，当前页数据龄到达间隔即聚焦拉取
        //（设置页停留时不拉取；门户改过的间隔在这里重读）
        if (s_mode == MODE_NORMAL &&
            wifi_manager_state() == WIFI_MGR_CONNECTED && !s_paused) {
            s_refresh_s = usage_store_get_refresh_s();
            maybe_refresh_current();
        }

        // zcode 扫码登录轮询：仅登录形态且 zcode 页在前台时推进
        //（后台不空转，流程服务端 30 分钟自然过期，回页重新起流即可）
        if (s_mode == MODE_NORMAL && s_zlogin && !s_fetch_pending &&
            wifi_manager_state() == WIFI_MGR_CONNECTED &&
            s_view < s_prov_count && s_prov_view[s_view] == PROV_ZCODE &&
            now - s_login_poll_ms >= APP_ZCODE_LOGIN_POLL_S * 1000) {
            const usage_fetch_t t = { .kind = USAGE_FETCH_ZLOGIN };
            s_login_poll_ms = now;
            s_fetch_pending = usage_worker_request(&t);
        }

        if (now - s_last_batt_ms >= BATT_SAMPLE_MS) {
            s_batt_pct = bsp_battery_soc();
            s_last_batt_ms = now;
        }

        if (now - last_tick >= RENDER_TICK_MS) {
            last_tick = now;
            if (bsp_lvgl_lock(200)) {
                render();
                bsp_lvgl_unlock();
            }
        }
    }
}

// ---------------- 启动 ----------------

void app_main(void)
{
    ESP_LOGI(TAG, "ai-usage 启动");

    ESP_ERROR_CHECK(usage_store_init());
    s_refresh_s = usage_store_get_refresh_s();

    ESP_ERROR_CHECK(bsp_display_init());
    if (!bsp_lvgl_init()) {
        ESP_LOGE(TAG, "LVGL 初始化失败");
        return;
    }
    bsp_display_backlight(100);
    bsp_battery_init();

    // WiFi 栈先起（事件要流入队列）
    ESP_ERROR_CHECK(wifi_manager_init(on_wifi_state, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               on_got_ip, NULL));

    memset(&s_ark, 0, sizeof(s_ark));
    memset(&s_zcode, 0, sizeof(s_zcode));
    memset(s_srv, 0, sizeof(s_srv));
    for (int i = 0; i < ARK_WINDOWS; i++) s_ark.reset_s[i] = -1;
    for (int i = 0; i < ZCODE_ROWS; i++) s_zcode.reset_s[i] = -1;
    s_show[PROV_ARK] = usage_store_get_show_ark();
    s_show[PROV_ZCODE] = usage_store_get_show_zcode();
    s_show[PROV_BAILIAN] = usage_store_get_show_bailian();
    refresh_prov_layout();
    s_srv_count = usage_store_srv_list(s_srv_order, USAGE_SRV_MAX);

    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(app_event_t));
    assert(s_queue);
    ESP_ERROR_CHECK(bsp_button_init(on_key, NULL));

    if (!bsp_lvgl_lock(1000)) return;
    s_scr = lv_obj_create(NULL);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);
    lv_obj_set_style_border_width(s_scr, 0, 0);

    lv_obj_t *frame = lv_obj_create(s_scr);
    lv_obj_set_size(frame, 232, 312);
    lv_obj_set_pos(frame, 4, 4);
    lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(frame, 1, 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(C_FRAME), 0);
    lv_obj_set_style_radius(frame, 6, 0);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_CLICKABLE);

    s_title = ui_put_label(s_scr, "火山", 12, 10, &app_font_14, C_CYAN);

    s_dot = lv_obj_create(s_scr);
    lv_obj_set_size(s_dot, 8, 8);
    lv_obj_set_pos(s_dot, 100, 14);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_dot, 0, 0);
    lv_obj_set_style_bg_color(s_dot, lv_color_hex(C_RED), 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_dot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_dot, LV_OBJ_FLAG_SCROLLABLE);

    s_link_lbl = ui_put_label(s_scr, "NO WIFI", 112, 10, &lv_font_montserrat_14,
                              C_RED);

    s_batt_lbl = ui_make_label(s_scr, "--", &lv_font_montserrat_14, C_MUTED);
    lv_obj_align(s_batt_lbl, LV_ALIGN_TOP_RIGHT, -10, 10);

    lv_obj_t *sep = lv_obj_create(s_scr);
    lv_obj_set_size(sep, 216, 1);
    lv_obj_set_pos(sep, 12, 30);
    lv_obj_set_style_bg_color(sep, lv_color_hex(C_FRAME), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE);

    s_hint = ui_put_label(s_scr, "UP/DN page  OK:refr  HOLD:pause", 12, 298,
                          &lv_font_montserrat_14, C_MUTED);

    lv_screen_load(s_scr);
    bsp_lvgl_unlock();

    if (!usage_worker_start()) {
        ESP_LOGE(TAG, "usage worker 启动失败");
    }

    if (usage_store_has_wifi()) {
        wifi_manager_connect_saved();
    } else {
        enter_provision();
    }

    if (xTaskCreate(app_task, "ai_usage", 6144, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "app 任务创建失败");
        return;
    }

    ESP_LOGI(TAG, "就绪");
}
