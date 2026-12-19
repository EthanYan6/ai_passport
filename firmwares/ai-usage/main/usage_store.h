// main/usage_store.h —— NVS 存取：WiFi 凭据 + 火山/智谱密钥 + 界面偏好
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define USAGE_WIFI_SSID_MAX 33
#define USAGE_WIFI_PASS_MAX 65
#define USAGE_ARK_AK_MAX 128
#define USAGE_ARK_SK_MAX 128
#define USAGE_ARK_HOST_MAX 96
#define USAGE_ARK_PLAN_MAX 32
#define USAGE_ARK_TITLE_MAX 32
#define USAGE_ARK_KIND_MAX 8
#define USAGE_ZCODE_KEY_MAX 128
#define USAGE_ZCODE_PLAN_MAX 32
#define USAGE_ZCODE_JWT_MAX 1024
#define USAGE_ZCODE_DEVID_MAX 40
#define USAGE_BAILIAN_AK_MAX 128
#define USAGE_BAILIAN_SK_MAX 128
#define USAGE_BAILIAN_KIND_MAX 8
#define USAGE_BAILIAN_TAG_MAX 16
#define USAGE_BAILIAN_LABEL_MAX 16
#define USAGE_BAILIAN_LABELS 3
#define USAGE_BAILIAN_WS_MAX 40

// NVS 初始化（nvs_flash_init + 满表擦除恢复）。启动时先调一次。
esp_err_t usage_store_init(void);

// ---------------- WiFi 凭据（命名空间 "wifi"） ----------------
esp_err_t usage_store_get_wifi(char *ssid, size_t ssid_len,
                               char *pass, size_t pass_len);
esp_err_t usage_store_set_wifi(const char *ssid, const char *pass);
bool usage_store_has_wifi(void);

// ---------------- 火山方舟密钥（命名空间 "ark"） ----------------
// host 可选：未配置时调用方用 APP_ARK_HOST_DEFAULT。
esp_err_t usage_store_get_ark(char *ak, size_t ak_len,
                              char *sk, size_t sk_len,
                              char *host, size_t host_len);
esp_err_t usage_store_set_ark(const char *ak, const char *sk, const char *host);
esp_err_t usage_store_get_ark_plan(char *plan, size_t plan_len);
esp_err_t usage_store_set_ark_plan(const char *plan);

// 页面大标题：门户手填，留空则显示套餐类型（Coding Plan / Agent Plan）
esp_err_t usage_store_get_ark_title(char *title, size_t title_len);
esp_err_t usage_store_set_ark_title(const char *title);
// 套餐类型："coding"（GetCodingPlanUsage）/ "agent"（GetAFPUsage）
esp_err_t usage_store_get_ark_kind(char *kind, size_t kind_len);
esp_err_t usage_store_set_ark_kind(const char *kind);
bool usage_store_has_ark(void);

// ---------------- 智谱 zcode API Key（命名空间 "zcode"） ----------------
esp_err_t usage_store_get_zcode_key(char *key, size_t key_len);
esp_err_t usage_store_set_zcode_key(const char *key);
bool usage_store_has_zcode(void);

// 套餐标签：门户手填的兜底显示文案；接口返回的标签优先
esp_err_t usage_store_get_zcode_plan(char *plan, size_t plan_len);
esp_err_t usage_store_set_zcode_plan(const char *plan);

// ZCode Start Plan 的会话令牌（设备扫码登录流获得）与登录用设备 ID
esp_err_t usage_store_get_zcode_jwt(char *jwt, size_t jwt_len);
esp_err_t usage_store_set_zcode_jwt(const char *jwt);
esp_err_t usage_store_get_zcode_devid(char *devid, size_t devid_len);
esp_err_t usage_store_set_zcode_devid(const char *devid);

// ---------------- 阿里云百炼 AK/SK（命名空间 "bailian"） ----------------
esp_err_t usage_store_get_bailian(char *ak, size_t ak_len,
                                  char *sk, size_t sk_len);
esp_err_t usage_store_set_bailian(const char *ak, const char *sk);
bool usage_store_has_bailian(void);

// 页面显示（门户可改，存 NVS）：
// kind = 套餐类型，第一行大字（"token" → Token Plan / "coding" → Coding Plan）
// tag  = 标签行里的自定义小标签（空 = 不显示；第一个标签固定是"阿里云百炼"）
// 行名 = 三个额度档位的名称（空 = 用接口推出来的窗口名）
esp_err_t usage_store_get_bailian_kind(char *kind, size_t kind_len);
esp_err_t usage_store_set_bailian_kind(const char *kind);
esp_err_t usage_store_get_bailian_tag(char *tag, size_t tag_len);
esp_err_t usage_store_set_bailian_tag(const char *tag);
esp_err_t usage_store_get_bailian_label(int idx, char *label, size_t label_len);
esp_err_t usage_store_set_bailian_label(int idx, const char *label);
// 业务空间 ID（llm-xxxxxxxx），查"模型用量"统计必须带，留空则不查
esp_err_t usage_store_get_bailian_ws(char *ws, size_t ws_len);
esp_err_t usage_store_set_bailian_ws(const char *ws);

// ---------------- 刷新间隔（命名空间 "ui"，秒） ----------------
uint32_t usage_store_get_refresh_s(void);
void usage_store_set_refresh_s(uint32_t seconds);

// ---------------- 平台页显示开关（命名空间 "ui"，缺省显示） ----------------
// 取消勾选后设备轮播不含该平台页，且不查询其用量。
bool usage_store_get_show_ark(void);
void usage_store_set_show_ark(bool show);
bool usage_store_get_show_zcode(void);
void usage_store_set_show_zcode(bool show);
bool usage_store_get_show_bailian(void);
void usage_store_set_show_bailian(bool show);

// ---------------- 服务器（SSH 监控，命名空间 "srv0".."srv3"，槽位即 idx） ----------------
// used = ip 非空；槽位固定 0..3，删除即清空槽位（页面数 = count）。
#define USAGE_SRV_MAX 4
#define USAGE_SRV_IP_MAX 64
#define USAGE_SRV_USER_MAX 32
#define USAGE_SRV_PASS_MAX 64

typedef struct {
    int idx;                        // 槽位号（get/list 时回填）
    char ip[USAGE_SRV_IP_MAX];
    uint16_t port;                  // SSH 端口（旧配置缺省为 22）
    char user[USAGE_SRV_USER_MAX];
    char pass[USAGE_SRV_PASS_MAX];
} usage_srv_t;

// 已配置台数（ip 非空的槽位数）
int usage_store_srv_count(void);
// 按槽位升序列出已配置的服务器，返回条数（<= max）
int usage_store_srv_list(usage_srv_t *out, int max);
// 在第一个空槽添加，成功返回槽位号；满返回 -1
int usage_store_srv_add(const char *ip, const char *user, const char *pass,
                        uint16_t port);
// 读指定槽位；未配置返回 false
bool usage_store_srv_get(int idx, usage_srv_t *out);
// 修改指定槽位（idx 由门户提交）
void usage_store_srv_set(int idx, const char *ip, const char *user,
                         const char *pass, uint16_t port);
// 删除指定槽位（清空配置）
void usage_store_srv_del(int idx);
