// main/zcode_client.c —— 智谱 zcode 用量查询实现
//
// 两种凭据两条通道（按存储情况自动选择）：
//   会话令牌（JWT，设备扫码登录流获得）
//     → GET https://zcode.z.ai/api/v1/zcode-plan/billing/balance?app_version=...
//       Authorization: Bearer <jwt>，X-Device-Mid: <设备ID>，UA: ZCode/3.18.2。
//       响应 {code:0,data:{plans:[{name,status}],balances:[{show_name,
//       used_units,total_units}]}}，按模型分桶展示（ZCode Start Plan）。
//       HTTP 401 = 令牌过期 → err=3 回到扫码登录。
//   API Key
//     → GET https://open.bigmodel.cn/api/monitor/usage/quota/limit（raw key，
//       与官方/cc-switch 脚本一致）。响应 {success,code,data:{level,limits:[
//       TOKENS_LIMIT|CREDIT_LIMIT(窗口), TIME_LIMIT(MCP 月度)]}}。
//       国内 BigModel 部分套餐把窗口标成 CREDIT_LIMIT，两者同义；窗口归属
//       优先看 unit+number（3/5=近5小时、6/1=每周），缺省按 nextResetTime
//       升序兜底。账号没有 GLM Coding Plan（只有 Start Plan）时业务拒绝
//       → err=3 导向扫码登录；密钥本身被拒（code 401）→ err=2。
//
// 扫码登录流（zcode.z.ai，设备即 ZCode 客户端）：
//   POST /api/v1/oauth/cli/init  {"provider":"bigmodel"}，Authorization 为
//   客户端自造的随机 Bearer，返回 {flow_id, authorize_url, poll_interval_sec,
//   expires_at}；手机打开 authorize_url 登录后，轮询
//   GET /api/v1/oauth/cli/poll/<flow_id> 直到 data.status=ready，data.token
//   即会话令牌，入库后走 balance 通道。
// 两条链（open.bigmodel.cn / zcode.z.ai）同为沃通签发 → 锚定 zcode_ca.h 的
// 公开根证书（内置 bundle 对该链验签失败，见 zcode_ca.h 注释）。
#include "zcode_client.h"
#include "usage_store.h"
#include "app_config.h"
#include "zcode_ca.h"
#include "time_sync.h"

#include "esp_http_client.h"
#include "esp_random.h"
#include "esp_log.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <time.h>
#include <errno.h>

static const char *TAG = "zcode_client";

#define RESP_MAX 4096
#define WINDOW_MAX 4

// 响应缓冲：worker 任务串行调用，静态共享免 TLS 期大块分配（握手后堆
// 碎片化，8KB 连续块可能拿不到）
static char s_resp[RESP_MAX + 1];
static char s_jwt[USAGE_ZCODE_JWT_MAX];       // Bearer 组装用
static char s_auth[USAGE_ZCODE_JWT_MAX + 8];

// ---- Start Plan 扫码登录流状态（worker 串行访问） ----
static struct {
    bool active;
    char poll_tok[65];                        // 客户端自造的轮询 Bearer（32B hex）
    char device[USAGE_ZCODE_DEVID_MAX];
    char flow_id[40];
    char url[ZCODE_LOGIN_URL_MAX];
    long expires_at;                          // 流过期时刻（epoch 秒），0=未知
} s_login;

// 窗口结构（quota 通道）
typedef struct {
    float pct;
    long reset;
    int unit;      // 窗口单位枚举：3=小时、6=周；缺省/未知 -1
    int number;    // 单位内数量（unit=3 配 number=5 即近5小时窗口）
} zcode_window_t;

// Coding Plan 窗口：TOKENS_LIMIT 与 CREDIT_LIMIT 同义（平台/套餐版本不同）
static bool is_plan_window(const char *type)
{
    return type && (strcmp(type, "TOKENS_LIMIT") == 0 ||
                    strcmp(type, "CREDIT_LIMIT") == 0);
}

// 排序键：未知重置时间(-1)排最后
static long window_sort_key(long reset)
{
    return reset < 0 ? LONG_MAX : reset;
}

// nextResetTime 兼容数字/数字字符串，>1e11 视为毫秒时间戳。无有效值返回 -1。
static long next_reset_seconds(cJSON *item)
{
    cJSON *n = cJSON_GetObjectItem(item, "nextResetTime");
    double v = -1;
    if (cJSON_IsNumber(n)) {
        v = n->valuedouble;
    } else if (cJSON_IsString(n) && n->valuestring[0]) {
        char *end = NULL;
        v = strtod(n->valuestring, &end);
        if (end == n->valuestring) v = -1;
    }
    if (v <= 0) return -1;
    if (v > 1e11) v /= 1000.0;
    if (!time_sync_valid()) return -1;
    long remain = (long)(v - (double)time(NULL));
    return remain > 0 ? remain : 0;
}

// 数字或数字字符串读 double；无有效值返回 false
static bool num_of(const cJSON *obj, const char *key, double *out)
{
    cJSON *n = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsNumber(n)) {
        *out = n->valuedouble;
        return true;
    }
    if (cJSON_IsString(n) && n->valuestring[0]) {
        char *end = NULL;
        double v = strtod(n->valuestring, &end);
        if (end != n->valuestring) {
            *out = v;
            return true;
        }
    }
    return false;
}

// 一次 HTTPS 请求，响应进 s_resp。返回 HTTP 状态码（<0 传输失败）。
// method NULL=GET；auth NULL=不带 Authorization；devid NULL=不带设备头；
// body NULL=无请求体。
static int zcode_http(const char *url, const char *method, const char *auth,
                      const char *devid, const char *body)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .cert_pem = ZCODE_CA_PEM,
        .timeout_ms = APP_ZCODE_HTTP_TIMEOUT_MS,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGW(TAG, "client init failed");
        return -1;
    }

    do {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_header(client, "Accept", "application/json");
        esp_http_client_set_header(client, "User-Agent",
                                   "ZCode/" APP_ZCODE_APP_VER);
        if (auth) esp_http_client_set_header(client, "Authorization", auth);
        if (devid) esp_http_client_set_header(client, "X-Device-Mid", devid);
        if (method && strcmp(method, "POST") == 0) {
            esp_http_client_set_method(client, HTTP_METHOD_POST);
        }

        int write_len = body ? (int)strlen(body) : 0;
        esp_err_t open_err = esp_http_client_open(client, write_len);
        if (open_err != ESP_OK) {
            ESP_LOGW(TAG, "open failed: %s", esp_err_to_name(open_err));
            break;
        }
        if (write_len &&
            esp_http_client_write(client, body, write_len) < 0) {
            ESP_LOGW(TAG, "write body failed");
            break;
        }
        if (esp_http_client_fetch_headers(client) < 0) {
            ESP_LOGW(TAG, "fetch headers failed");
            break;
        }
        int status = esp_http_client_get_status_code(client);
        int total = 0;
        int n;
        while (total < RESP_MAX &&
               (n = esp_http_client_read(client, s_resp + total, RESP_MAX - total)) > 0) {
            total += n;
        }
        if (n < 0) {
            ESP_LOGW(TAG, "read failed after %d bytes", total);
            break;
        }
        s_resp[total] = '\0';
        ESP_LOGI(TAG, "HTTP %d, %d bytes", status, total);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return status;
    } while (0);

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return -1;
}

// 套餐标签：level 为常用字段，部分套餐/版本改用别名，按序取第一个
static void copy_plan_label(cJSON *data, char *out, size_t len)
{
    static const char *const label_keys[] = {
        "level", "planName", "plan", "plan_type", "packageName" };
    for (size_t i = 0; i < sizeof(label_keys) / sizeof(label_keys[0]); i++) {
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(data, label_keys[i]));
        if (v && v[0]) {
            strlcpy(out, v, len);
            return;
        }
    }
}

// quota 通道解析：data.limits 窗口行 + TIME_LIMIT 行
static void parse_quota(cJSON *root, zcode_data_t *out)
{
    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) {
        ESP_LOGW(TAG, "missing data object");
        out->err = 2;
        return;
    }

    copy_plan_label(data, out->level, sizeof(out->level));

    cJSON *limits = cJSON_GetObjectItem(data, "limits");
    if (!cJSON_IsArray(limits)) {
        ESP_LOGW(TAG, "data.limits is not an array");
        out->err = 2;
        return;
    }

    // Coding Plan 窗口（TOKENS/CREDIT）收集后统一分配行位；
    // TIME_LIMIT 照旧进 MCP 月度行
    zcode_window_t windows[WINDOW_MAX];
    int win_n = 0;
    bool have_time = time_sync_valid();

    cJSON *item;
    cJSON_ArrayForEach(item, limits) {
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(item, "type"));
        cJSON *pct = cJSON_GetObjectItem(item, "percentage");
        float p;
        if (cJSON_IsNumber(pct)) {
            p = (float)pct->valuedouble;
        } else if (is_plan_window(type)) {
            // percentage 缺失时用已用量/总额兜底（usage 已用、remaining 剩余）
            double used = -1, remain = 0;
            if (!num_of(item, "usage", &used)) used = -1;
            if (!num_of(item, "remaining", &remain)) remain = 0;
            if (used < 0 || used + remain <= 0) continue;
            p = (float)(used * 100.0 / (used + remain));
        } else {
            continue;
        }
        if (p < 0.0f) p = 0.0f;
        if (p > 100.0f) p = 100.0f;

        if (is_plan_window(type) && win_n < WINDOW_MAX) {
            double unit = -1, number = -1;
            windows[win_n].pct = p;
            windows[win_n].reset = have_time ? next_reset_seconds(item) : -1;
            windows[win_n].unit = num_of(item, "unit", &unit) ? (int)unit : -1;
            windows[win_n].number = num_of(item, "number", &number) ? (int)number : -1;
            win_n++;
        } else if (type && strcmp(type, "TIME_LIMIT") == 0) {
            double cur = -1, total = -1;
            out->pct[ZCODE_ROWS - 1] = p;
            out->cur[ZCODE_ROWS - 1] = num_of(item, "currentValue", &cur) ? (long)cur : -1;
            out->total[ZCODE_ROWS - 1] = num_of(item, "usage", &total) ? (long)total : -1;
            out->reset_s[ZCODE_ROWS - 1] = -1;
            out->has_row[ZCODE_ROWS - 1] = true;
        }
    }

    // 升序插入排序（条目少，直接排；未知重置时间排最后）
    for (int i = 1; i < win_n; i++) {
        zcode_window_t t = windows[i];
        long tk = window_sort_key(t.reset);
        int j = i - 1;
        while (j >= 0 && window_sort_key(windows[j].reset) > tk) {
            windows[j + 1] = windows[j];
            j--;
        }
        windows[j + 1] = t;
    }

    // 行位分配：unit+number 明确的窗口直接定行（unit3/number5=近5小时、
    // unit6/number1=每周，先于排序兜底避免被未知重置时间的条目抢占）；
    // 无 unit 字段的旧版响应（-1）按升序落空行，其余未知窗口（如月度）
    // 不与两行硬套，丢弃
    bool row_used[2] = { false, false };
    for (int i = 0; i < win_n; i++) {
        int row = windows[i].unit == 3 && windows[i].number == 5 ? 0
                : windows[i].unit == 6 && windows[i].number == 1 ? 1 : -1;
        if (row >= 0 && !row_used[row]) {
            out->pct[row] = windows[i].pct;
            out->reset_s[row] = windows[i].reset;
            out->has_row[row] = true;
            row_used[row] = true;
            windows[i].unit = -2;   // 标记已消费，兜底轮跳过
        }
    }
    for (int i = 0; i < win_n && (!row_used[0] || !row_used[1]); i++) {
        if (windows[i].unit != -1 || windows[i].number != -1) continue;
        int row = row_used[0] ? 1 : 0;
        out->pct[row] = windows[i].pct;
        out->reset_s[row] = windows[i].reset;
        out->has_row[row] = true;
        row_used[row] = true;
        windows[i].unit = -2;
    }
    // 最终兜底：窗口都在但 unit 编码与预期不符时，退回升序填充，
    // 避免整页空白（等价旧版行为）
    for (int i = 0; i < win_n && (!row_used[0] || !row_used[1]); i++) {
        if (windows[i].unit == -2) continue;
        int row = row_used[0] ? 1 : 0;
        out->pct[row] = windows[i].pct;
        out->reset_s[row] = windows[i].reset;
        out->has_row[row] = true;
        row_used[row] = true;
    }
}

// balance 通道解析：plans 取激活套餐名，balances 按模型分桶进行位
static void parse_balance(cJSON *root, zcode_data_t *out)
{
    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) {
        ESP_LOGW(TAG, "balance missing data object");
        out->err = 2;
        return;
    }

    cJSON *plans = cJSON_GetObjectItem(data, "plans");
    cJSON *plan;
    cJSON_ArrayForEach(plan, plans) {
        const char *st = cJSON_GetStringValue(cJSON_GetObjectItem(plan, "status"));
        if (st && strcmp(st, "active") == 0) {
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(plan, "name"));
            if (name && name[0]) strlcpy(out->level, name, sizeof(out->level));
            break;
        }
    }

    cJSON *bal = cJSON_GetObjectItem(data, "balances");
    if (!cJSON_IsArray(bal)) {
        ESP_LOGW(TAG, "balance missing balances array");
        out->err = 2;
        return;
    }
    int row = 0;
    cJSON *b;
    cJSON_ArrayForEach(b, bal) {
        if (row >= ZCODE_ROWS) break;
        double used = 0, total = 0;
        bool have_used = num_of(b, "used_units", &used);
        bool have_total = num_of(b, "total_units", &total);
        if (!have_used && !have_total) continue;
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(b, "show_name"));
        if (name && name[0]) {
            strlcpy(out->row_label[row], name, sizeof(out->row_label[row]));
        }
        out->cur[row] = have_used ? (long)used : -1;
        out->total[row] = have_total ? (long)total : -1;
        out->pct[row] = (have_total && total > 0)
                            ? (float)(used * 100.0 / total) : 0.0f;
        if (out->pct[row] > 100.0f) out->pct[row] = 100.0f;
        double exp_at = 0;
        out->reset_s[row] = -1;
        if (time_sync_valid() && num_of(b, "expires_at", &exp_at) && exp_at > 0) {
            long remain = (long)(exp_at - (double)time(NULL));
            out->reset_s[row] = remain > 0 ? remain : 0;
        }
        out->has_row[row] = true;
        row++;
    }
}

// 按存储凭据拉取一次用量。结果总是可渲染。
void zcode_client_fetch(zcode_data_t *result)
{
    memset(result, 0, sizeof(*result));
    for (int i = 0; i < ZCODE_ROWS; i++) result->reset_s[i] = -1;

    // 门户手填的套餐标签先兜底显示；接口返回标签时在解析处覆盖
    usage_store_get_zcode_plan(result->level, sizeof(result->level));

    char devid[USAGE_ZCODE_DEVID_MAX];
    usage_store_get_zcode_devid(devid, sizeof(devid));

    // 会话令牌优先：Start Plan 余额通道
    if (usage_store_get_zcode_jwt(s_jwt, sizeof(s_jwt)) == ESP_OK && s_jwt[0]) {
        snprintf(s_auth, sizeof(s_auth), "Bearer %s", s_jwt);
        int status = zcode_http(APP_ZCODE_BALANCE_URL, NULL, s_auth,
                                devid[0] ? devid : NULL, NULL);
        if (status == 200) {
            cJSON *root = cJSON_Parse(s_resp);
            if (!root) {
                ESP_LOGW(TAG, "invalid balance JSON (%u bytes)", (unsigned)strlen(s_resp));
                result->err = 2;
                return;
            }
            parse_balance(root, result);
            cJSON_Delete(root);
        } else if (status == 401) {
            ESP_LOGW(TAG, "session token expired");
            result->err = 3;   // 令牌过期 → 扫码续期
        } else {
            result->err = 2;
        }
        result->valid = result->err == 0;
        return;
    }

    // API Key：GLM Coding Plan quota 通道
    char key[USAGE_ZCODE_KEY_MAX];
    if (usage_store_get_zcode_key(key, sizeof(key)) != ESP_OK || !key[0]) {
        result->err = 3;   // 无凭据 → 扫码登录
        return;
    }
    int status = zcode_http(APP_ZCODE_URL, NULL, key, NULL, NULL);
    if (status != 200) {
        result->err = 2;
        return;
    }
    cJSON *root = cJSON_Parse(s_resp);
    if (!root) {
        ESP_LOGW(TAG, "invalid quota JSON (%u bytes)", (unsigned)strlen(s_resp));
        result->err = 2;
        return;
    }
    cJSON *success = cJSON_GetObjectItem(root, "success");
    cJSON *code = cJSON_GetObjectItem(root, "code");
    bool rejected = (cJSON_IsBool(success) && !cJSON_IsTrue(success)) ||
                    (cJSON_IsNumber(code) && code->valuedouble != 200);
    if (rejected) {
        const char *msg = cJSON_GetStringValue(cJSON_GetObjectItem(root, "msg"));
        if (!msg) msg = cJSON_GetStringValue(cJSON_GetObjectItem(root, "message"));
        int env_code = cJSON_IsNumber(code) ? (int)code->valuedouble : -1;
        ESP_LOGW(TAG, "API rejected: code=%d message=%s", env_code, msg ? msg : "-");
        // 密钥本身被拒（401）报获取失败；业务上没有套餐（500 等）导向扫码登录
        result->err = env_code == 401 ? 2 : 3;
        cJSON_Delete(root);
        return;
    }
    parse_quota(root, result);
    cJSON_Delete(root);
}

// ---- Start Plan 扫码登录流 ----

// 随机数转 hex（nbytes 字节 → 2n 字符 + NUL）
static void gen_hex(char *out, size_t nbytes)
{
    uint8_t raw[32];
    if (nbytes > sizeof(raw)) nbytes = sizeof(raw);
    esp_fill_random(raw, nbytes);
    for (size_t i = 0; i < nbytes; i++) {
        snprintf(out + 2 * i, 3, "%02x", raw[i]);
    }
}

bool zcode_login_active(void)
{
    return s_login.active;
}

bool zcode_login_begin(char *url, size_t url_len)
{
    if (s_login.active) {
        if (url) strlcpy(url, s_login.url, url_len);
        return true;
    }

    // 设备 ID：首次生成并入库，之后固定
    char devid[USAGE_ZCODE_DEVID_MAX];
    if (usage_store_get_zcode_devid(devid, sizeof(devid)) != ESP_OK || !devid[0]) {
        gen_hex(devid, 16);
        usage_store_set_zcode_devid(devid);
    }
    strlcpy(s_login.device, devid, sizeof(s_login.device));
    gen_hex(s_login.poll_tok, 32);
    char auth[80];
    snprintf(auth, sizeof(auth), "Bearer %s", s_login.poll_tok);

    int status = zcode_http(APP_ZCODE_LOGIN_INIT_URL, "POST", auth,
                            devid, "{\"provider\":\"bigmodel\"}");
    if (status != 200) {
        ESP_LOGW(TAG, "login init HTTP %d", status);
        return false;
    }

    cJSON *root = cJSON_Parse(s_resp);
    if (!root) {
        ESP_LOGW(TAG, "login init invalid JSON");
        return false;
    }
    cJSON *data = cJSON_GetObjectItem(root, "data");
    cJSON *fid = cJSON_GetObjectItem(data, "flow_id");
    cJSON *au = cJSON_GetObjectItem(data, "authorize_url");
    const char *flow_id = cJSON_GetStringValue(fid);
    const char *authorize = cJSON_GetStringValue(au);
    double expires = 0;
    bool ok = flow_id && flow_id[0] && authorize && authorize[0];
    if (ok) {
        strlcpy(s_login.flow_id, flow_id, sizeof(s_login.flow_id));
        strlcpy(s_login.url, authorize, sizeof(s_login.url));
        num_of(data, "expires_at", &expires);
        s_login.expires_at = expires > 0 ? (long)expires : 0;
        s_login.active = true;
        ESP_LOGI(TAG, "login flow started, url %u chars, expires in %ld s",
                 (unsigned)strlen(authorize),
                 s_login.expires_at > 0
                     ? s_login.expires_at - (long)time(NULL) : -1L);
    }
    cJSON_Delete(root);
    if (url && ok) strlcpy(url, s_login.url, url_len);
    return ok;
}

void zcode_login_poll(bool *pending, bool *done, bool *failed)
{
    *pending = false;
    *done = false;
    *failed = false;

    if (!s_login.active) {
        *failed = true;
        return;
    }
    if (s_login.expires_at > 0 && time_sync_valid() &&
        (long)time(NULL) > s_login.expires_at) {
        ESP_LOGW(TAG, "login flow expired");
        s_login.active = false;
        *failed = true;
        return;
    }

    char url[96];
    snprintf(url, sizeof(url), "%s%s", APP_ZCODE_LOGIN_POLL_URL, s_login.flow_id);
    char auth[80];
    snprintf(auth, sizeof(auth), "Bearer %s", s_login.poll_tok);
    int status = zcode_http(url, NULL, auth, s_login.device, NULL);
    if (status != 200) {
        *pending = true;   // 网络抖动：按继续等待处理
        return;
    }

    cJSON *root = cJSON_Parse(s_resp);
    if (!root) {
        *pending = true;
        return;
    }
    cJSON *data = cJSON_GetObjectItem(root, "data");
    const char *st = cJSON_GetStringValue(cJSON_GetObjectItem(data, "status"));
    if (!st) st = cJSON_GetStringValue(cJSON_GetObjectItem(root, "status"));
    if (st && strcmp(st, "ready") == 0) {
        // 会话令牌可能在 data 或顶层
        const char *jwt = cJSON_GetStringValue(cJSON_GetObjectItem(data, "token"));
        if (!jwt) jwt = cJSON_GetStringValue(cJSON_GetObjectItem(root, "token"));
        if (jwt && jwt[0]) {
            usage_store_set_zcode_jwt(jwt);
            ESP_LOGI(TAG, "login ready, session token stored (%u chars)",
                     (unsigned)strlen(jwt));
            *done = true;
        } else {
            ESP_LOGW(TAG, "login ready but no token");
            *failed = true;
        }
        s_login.active = false;
    } else if (st && strcmp(st, "failed") == 0) {
        ESP_LOGW(TAG, "login declined");
        s_login.active = false;
        *failed = true;
    } else {
        *pending = true;   // pending 或未知状态：继续等待
    }
    cJSON_Delete(root);
}
