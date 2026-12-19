// main/usage_store.c —— NVS 存取实现
//
// 命名空间：
//   wifi    ssid/pass      配网门户写入，wifi_manager 读取
//   ark     ak/sk/host/plan/title
//                          火山方舟 V4 签名密钥、套餐标签与页面大标题
//                          （host/title 可选，title 缺省 "Coding Plan"）
//   zcode   apikey/plan    智谱 GLM Coding Plan 查询密钥与兜底套餐标签
//           zjwt/zdevid    ZCode Start Plan 会话令牌与登录设备 ID（扫码登录流获得）
//   bailian ak/sk          阿里云百炼控制台查询凭据
//   server  srvN/*         SSH 服务器地址、端口与凭据
//   ui      refresh/show_* 自动刷新间隔（秒）、平台页显示开关（u8，1=显示）
#include "usage_store.h"
#include "app_config.h"

#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

esp_err_t usage_store_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

// ---------------- 通用小工具 ----------------

static esp_err_t get_str(const char *ns, const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(ns, NVS_READONLY, &h);
    if (err != ESP_OK) return err;
    size_t sz = len;
    err = nvs_get_str(h, key, out, &sz);
    nvs_close(h);
    if (err != ESP_OK) out[0] = '\0';
    return err;
}

static esp_err_t set_str(const char *ns, const char *key, const char *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(ns, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, key, value ? value : "");
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static bool has_str(const char *ns, const char *key)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
    bool found = nvs_find_key(h, key, NULL) == ESP_OK;
    nvs_close(h);
    return found;
}

// ---------------- WiFi ----------------

esp_err_t usage_store_get_wifi(char *ssid, size_t ssid_len,
                               char *pass, size_t pass_len)
{
    esp_err_t err = get_str("wifi", "ssid", ssid, ssid_len);
    if (err != ESP_OK) return err;
    return get_str("wifi", "pass", pass, pass_len);
}

esp_err_t usage_store_set_wifi(const char *ssid, const char *pass)
{
    esp_err_t err = set_str("wifi", "ssid", ssid);
    if (err == ESP_OK) err = set_str("wifi", "pass", pass ? pass : "");
    return err;
}

bool usage_store_has_wifi(void)
{
    return has_str("wifi", "ssid");
}

// ---------------- 火山方舟 ----------------

esp_err_t usage_store_get_ark(char *ak, size_t ak_len,
                              char *sk, size_t sk_len,
                              char *host, size_t host_len)
{
    esp_err_t err = get_str("ark", "ak", ak, ak_len);
    if (err != ESP_OK) return err;
    err = get_str("ark", "sk", sk, sk_len);
    if (err != ESP_OK) return err;
    if (host && host_len) {
        if (get_str("ark", "host", host, host_len) != ESP_OK) host[0] = '\0';
    }
    return ESP_OK;
}

esp_err_t usage_store_set_ark(const char *ak, const char *sk, const char *host)
{
    esp_err_t err = set_str("ark", "ak", ak);
    if (err == ESP_OK) err = set_str("ark", "sk", sk ? sk : "");
    if (err == ESP_OK && host) err = set_str("ark", "host", host);
    return err;
}

esp_err_t usage_store_get_ark_plan(char *plan, size_t plan_len)
{
    esp_err_t err = get_str("ark", "plan", plan, plan_len);
    if (!plan[0]) strlcpy(plan, "pro", plan_len);
    return err;
}

esp_err_t usage_store_set_ark_plan(const char *plan)
{
    return set_str("ark", "plan", plan ? plan : "");
}

esp_err_t usage_store_get_ark_title(char *title, size_t title_len)
{
    // 不填默认：空串表示"第一行显示所选套餐类型"
    esp_err_t err = get_str("ark", "title", title, title_len);
    if (err != ESP_OK && title_len) title[0] = '\0';
    return err;
}

esp_err_t usage_store_set_ark_title(const char *title)
{
    return set_str("ark", "title", title ? title : "");
}

esp_err_t usage_store_get_ark_kind(char *kind, size_t kind_len)
{
    esp_err_t err = get_str("ark", "kind", kind, kind_len);
    if (err != ESP_OK || !kind[0]) {
        strlcpy(kind, APP_ARK_KIND_DEFAULT, kind_len);
    }
    return err;
}

esp_err_t usage_store_set_ark_kind(const char *kind)
{
    const char *v = (kind && strcmp(kind, "agent") == 0) ? "agent" : "coding";
    return set_str("ark", "kind", v);
}

bool usage_store_has_ark(void)
{
    return has_str("ark", "ak");
}

// ---------------- 智谱 zcode ----------------

esp_err_t usage_store_get_zcode_key(char *key, size_t key_len)
{
    return get_str("zcode", "apikey", key, key_len);
}

esp_err_t usage_store_set_zcode_key(const char *key)
{
    return set_str("zcode", "apikey", key ? key : "");
}

bool usage_store_has_zcode(void)
{
    return has_str("zcode", "apikey");
}

esp_err_t usage_store_get_zcode_plan(char *plan, size_t plan_len)
{
    return get_str("zcode", "plan", plan, plan_len);
}

esp_err_t usage_store_set_zcode_plan(const char *plan)
{
    return set_str("zcode", "plan", plan ? plan : "");
}

esp_err_t usage_store_get_zcode_jwt(char *jwt, size_t jwt_len)
{
    return get_str("zcode", "zjwt", jwt, jwt_len);
}

esp_err_t usage_store_set_zcode_jwt(const char *jwt)
{
    return set_str("zcode", "zjwt", jwt ? jwt : "");
}

esp_err_t usage_store_get_zcode_devid(char *devid, size_t devid_len)
{
    return get_str("zcode", "zdevid", devid, devid_len);
}

esp_err_t usage_store_set_zcode_devid(const char *devid)
{
    return set_str("zcode", "zdevid", devid ? devid : "");
}

// ---------------- 阿里云百炼 Coding Plan ----------------

esp_err_t usage_store_get_bailian(char *ak, size_t ak_len,
                                  char *sk, size_t sk_len)
{
    esp_err_t err = get_str("bailian", "ak", ak, ak_len);
    if (err != ESP_OK) return err;
    return get_str("bailian", "sk", sk, sk_len);
}

esp_err_t usage_store_set_bailian(const char *ak, const char *sk)
{
    esp_err_t err = set_str("bailian", "ak", ak);
    if (err == ESP_OK) err = set_str("bailian", "sk", sk ? sk : "");
    return err;
}

bool usage_store_has_bailian(void)
{
    return has_str("bailian", "ak");
}

esp_err_t usage_store_get_bailian_kind(char *kind, size_t kind_len)
{
    esp_err_t err = get_str("bailian", "kind", kind, kind_len);
    if (err != ESP_OK || !kind[0]) {
        strlcpy(kind, APP_BAILIAN_KIND_DEFAULT, kind_len);
    }
    return err;
}

esp_err_t usage_store_set_bailian_kind(const char *kind)
{
    // 只接受 token / coding（其余按默认 token 处理）
    const char *v = (kind && strcmp(kind, "coding") == 0) ? "coding" : "token";
    return set_str("bailian", "kind", v);
}

esp_err_t usage_store_get_bailian_tag(char *tag, size_t tag_len)
{
    esp_err_t err = get_str("bailian", "tag", tag, tag_len);
    if (err != ESP_OK && tag_len) tag[0] = '\0';
    return err;
}

esp_err_t usage_store_set_bailian_tag(const char *tag)
{
    return set_str("bailian", "tag", tag ? tag : "");
}

esp_err_t usage_store_get_bailian_label(int idx, char *label, size_t label_len)
{
    char key[4];
    if (idx < 0 || idx >= USAGE_BAILIAN_LABELS) {
        if (label_len) label[0] = '\0';
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(key, sizeof(key), "l%d", idx);
    esp_err_t err = get_str("bailian", key, label, label_len);
    if (err != ESP_OK) label[0] = '\0';
    return err;
}

esp_err_t usage_store_set_bailian_label(int idx, const char *label)
{
    char key[4];
    if (idx < 0 || idx >= USAGE_BAILIAN_LABELS) return ESP_ERR_INVALID_ARG;
    snprintf(key, sizeof(key), "l%d", idx);
    return set_str("bailian", key, label ? label : "");
}

esp_err_t usage_store_get_bailian_ws(char *ws, size_t ws_len)
{
    esp_err_t err = get_str("bailian", "ws", ws, ws_len);
    if (err != ESP_OK && ws_len) ws[0] = '\0';
    return err;
}

esp_err_t usage_store_set_bailian_ws(const char *ws)
{
    return set_str("bailian", "ws", ws ? ws : "");
}

// ---------------- 刷新间隔 ----------------

uint32_t usage_store_get_refresh_s(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "refresh", &v);
        nvs_close(h);
    }
    if (v == 0) v = APP_REFRESH_DEFAULT_S;
    return v;
}

void usage_store_set_refresh_s(uint32_t seconds)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u32(h, "refresh", seconds) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// ---------------- 平台页显示开关（缺省显示） ----------------

static bool show_get(const char *key)
{
    nvs_handle_t h;
    uint8_t v = 1;   // 未写入过 = 显示
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, key, &v);
        nvs_close(h);
    }
    return v != 0;
}

static void show_set(const char *key, bool show)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, key, show ? 1 : 0) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

bool usage_store_get_show_ark(void)
{
    return show_get("show_ark");
}

void usage_store_set_show_ark(bool show)
{
    show_set("show_ark", show);
}

bool usage_store_get_show_zcode(void)
{
    return show_get("show_zcode");
}

void usage_store_set_show_zcode(bool show)
{
    show_set("show_zcode", show);
}

bool usage_store_get_show_bailian(void)
{
    return show_get("show_bailian");
}

void usage_store_set_show_bailian(bool show)
{
    show_set("show_bailian", show);
}

// ---------------- 服务器（SSH 监控） ----------------
//
// 每台服务器一个命名空间 "srvN"（N=槽位 0..3），键 ip/port/user/pass。
// 槽位固定：删除只清配置不复位编号，页面映射 = 有内容的槽位。

static esp_err_t srv_get(int idx, usage_srv_t *out)
{
    char ns[8];
    snprintf(ns, sizeof(ns), "srv%d", idx);
    if (get_str(ns, "ip", out->ip, sizeof(out->ip)) != ESP_OK) {
        out->ip[0] = '\0';
    }
    get_str(ns, "user", out->user, sizeof(out->user));
    get_str(ns, "pass", out->pass, sizeof(out->pass));
    out->port = APP_SRV_SSH_PORT;
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) {
        uint16_t port = 0;
        if (nvs_get_u16(h, "port", &port) == ESP_OK && port > 0) {
            out->port = port;
        }
        nvs_close(h);
    }
    out->idx = idx;
    return out->ip[0] ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static void srv_set(int idx, const char *ip, const char *user, const char *pass,
                    uint16_t port)
{
    char ns[8];
    snprintf(ns, sizeof(ns), "srv%d", idx);
    set_str(ns, "ip", ip ? ip : "");
    set_str(ns, "user", user ? user : "");
    set_str(ns, "pass", pass ? pass : "");
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u16(h, "port", port ? port : APP_SRV_SSH_PORT) == ESP_OK) {
            nvs_commit(h);
        }
        nvs_close(h);
    }
}

int usage_store_srv_count(void)
{
    usage_srv_t tmp;
    int n = 0;
    for (int i = 0; i < USAGE_SRV_MAX; i++) {
        if (srv_get(i, &tmp) == ESP_OK) n++;
    }
    return n;
}

int usage_store_srv_list(usage_srv_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < USAGE_SRV_MAX && n < max; i++) {
        if (srv_get(i, &out[n]) == ESP_OK) n++;
    }
    return n;
}

int usage_store_srv_add(const char *ip, const char *user, const char *pass,
                        uint16_t port)
{
    if (!ip || !ip[0]) return -1;
    for (int i = 0; i < USAGE_SRV_MAX; i++) {
        usage_srv_t tmp;
        if (srv_get(i, &tmp) != ESP_OK) {
            srv_set(i, ip, user, pass, port);
            return i;
        }
    }
    return -1;
}

bool usage_store_srv_get(int idx, usage_srv_t *out)
{
    if (idx < 0 || idx >= USAGE_SRV_MAX) return false;
    return srv_get(idx, out) == ESP_OK;
}

void usage_store_srv_set(int idx, const char *ip, const char *user,
                         const char *pass, uint16_t port)
{
    if (idx < 0 || idx >= USAGE_SRV_MAX) return;
    srv_set(idx, ip, user, pass, port);
}

void usage_store_srv_del(int idx)
{
    if (idx < 0 || idx >= USAGE_SRV_MAX) return;
    srv_set(idx, "", "", "", APP_SRV_SSH_PORT);
}
