// main/bailian_client.c —— 阿里云百炼 Coding Plan 真实用量查询
// 流程与官方 bailian-cli 2.10.1 一致：
// 1. AK/SK 通过 ACS3-HMAC-SHA256 调用 generateAccessToken。
// 2. 携带 Bearer 令牌调用控制台 Coding Plan 查询接口。
// 凭据仅用于签名与请求，不写入日志。
#include "bailian_client.h"
#include "app_config.h"
#include "usage_store.h"
#include "time_sync.h"

#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "cJSON.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <time.h>

static const char *TAG = "bailian";

#define RESPONSE_MAX (16 * 1024)
#define BAILIAN_SIGNED_HEADERS \
    "content-type;host;x-acs-action;x-acs-content-sha256;x-acs-date;" \
    "x-acs-signature-nonce;x-acs-version"

static void hex_encode(char *out, const uint8_t *data, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hex[data[i] >> 4];
        out[i * 2 + 1] = hex[data[i] & 0x0f];
    }
    out[len * 2] = '\0';
}

static void sha256_hex(char out[65], const char *data)
{
    uint8_t digest[32];
    mbedtls_sha256((const unsigned char *)data, strlen(data), digest, 0);
    hex_encode(out, digest, sizeof(digest));
    memset(digest, 0, sizeof(digest));
}

static void hmac_sha256_hex(char out[65], const char *key, const char *data)
{
    uint8_t digest[32];
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_hmac(info, (const unsigned char *)key, strlen(key),
                    (const unsigned char *)data, strlen(data), digest);
    hex_encode(out, digest, sizeof(digest));
    memset(digest, 0, sizeof(digest));
}

// extra_headers：NULL 结尾的 "名值对" 数组（h[0]=名 h[1]=值 ...）。
// ACS3 要求 SignedHeaders 里列出的每个头都必须真的随请求发出，否则服务端
// 直接回 400 MissingHeader，签名根本走不到验签阶段。
static esp_err_t http_post(const char *url, const char *body,
                           const char *content_type, const char *authorization,
                           const char *const *extra_headers,
                           char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = APP_BAILIAN_HTTP_TIMEOUT_MS,
        // IDF 5.5 收发缓冲分开：请求头（Bearer + x-acs-* 共 ~600B）走 tx，
        // 默认 512 字节会报 "Buffer length is small to fit all the headers"
        // 并把请求头发坏，服务端虽然回 200 但 body 读不出来
        .buffer_size = 4096,
        .buffer_size_tx = 8192,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_FAIL;
    esp_http_client_set_header(client, "Content-Type", content_type);
    ESP_LOGI(TAG, "POST %s: Content-Type=%s, Authorization 长度 %u",
             strstr(url, "generateAccessToken") ? "换令牌" : "查用量",
             content_type, authorization ? (unsigned)strlen(authorization) : 0u);
    if (authorization) {
        esp_http_client_set_header(client, "Authorization", authorization);
    }
    for (const char *const *h = extra_headers; h && h[0] && h[1]; h += 2) {
        esp_http_client_set_header(client, h[0], h[1]);
    }
    esp_http_client_set_post_field(client, body, (int)strlen(body));

    // 不用 esp_http_client_perform：它结束后不保留响应体，read 恒为 0。
    // 手动 open → write → fetch_headers → read 才能拿到 body。
    esp_err_t err = esp_http_client_open(client, (int)strlen(body));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTPS 连接失败: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return err;
    }
    int wlen = esp_http_client_write(client, body, (int)strlen(body));
    if (wlen < 0 || wlen != (int)strlen(body)) {
        ESP_LOGE(TAG, "请求体发送失败 %d", wlen);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }
    int64_t len = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "HTTPS POST 状态 %d len=%lld", status, (long long)len);
    if (status != 200) {
        // 把阿里云的错误码带进日志（AccessDenied / MissingHeader 等），
        // 响应体里不含密钥，可安全打印。
        char msg[321];
        int n = esp_http_client_read(client, msg, (int)sizeof(msg) - 1);
        if (n > 0) {
            msg[n] = '\0';
            ESP_LOGW(TAG, "错误响应: %s", msg);
        }
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }
    if (len > RESPONSE_MAX) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    size_t cap = len > 0 ? (size_t)len + 1 : 4096;
    char *buf = malloc(cap);
    if (!buf) {
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }
    size_t used = 0;
    while (used + 1 < cap) {
        int n = esp_http_client_read(client, buf + used, (int)(cap - 1 - used));
        if (n < 0) {
            free(buf);
            esp_http_client_cleanup(client);
            return ESP_FAIL;
        }
        if (n == 0) break;
        used += (size_t)n;
        if (len < 0 && used + 1 == cap) {
            size_t new_cap = cap * 2;
            if (new_cap > RESPONSE_MAX + 1) break;
            char *next = realloc(buf, new_cap);
            if (!next) {
                free(buf);
                esp_http_client_cleanup(client);
                return ESP_ERR_NO_MEM;
            }
            buf = next;
            cap = new_cap;
        }
    }
    esp_http_client_cleanup(client);
    if (used == 0 || (len >= 0 && used != (size_t)len)) {
        ESP_LOGW(TAG, "响应体读取异常 used=%u content_length=%lld",
                 (unsigned)used, (long long)len);
        free(buf);
        return ESP_FAIL;
    }
    buf[used] = '\0';
    *out = buf;
    *out_len = used;
    return ESP_OK;
}

static esp_err_t generate_console_token(const char *ak, const char *sk,
                                        char *token_out, size_t token_out_len)
{
    char date[24];
    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);

    char nonce[37];
    uint8_t uuid[16];
    esp_fill_random(uuid, sizeof(uuid));
    uuid[6] = (uuid[6] & 0x0f) | 0x40;
    uuid[8] = (uuid[8] & 0x3f) | 0x80;
    snprintf(nonce, sizeof(nonce),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5],
             uuid[6], uuid[7], uuid[8], uuid[9], uuid[10], uuid[11],
             uuid[12], uuid[13], uuid[14], uuid[15]);

    static const char body[] = "{}";
    char body_sha[65];
    char canonical[1536];
    char canonical_sha[65];
    char string_to_sign[128];
    char signature[65];
    char authorization[512];
    sha256_hex(body_sha, body);
    int n = snprintf(canonical, sizeof(canonical),
                     "POST\n" APP_BAILIAN_OPENAPI_PATH "\n\n"
                     "content-type:application/json\n"
                     "host:" APP_BAILIAN_OPENAPI_HOST "\n"
                     "x-acs-action:GenerateCLIAccessToken\n"
                     "x-acs-content-sha256:%s\n"
                     "x-acs-date:%s\n"
                     "x-acs-signature-nonce:%s\n"
                     "x-acs-version:" APP_BAILIAN_OPENAPI_VERSION "\n"
                     "\n" BAILIAN_SIGNED_HEADERS "\n%s",
                     body_sha, date, nonce, body_sha);
    if (n < 0 || n >= (int)sizeof(canonical)) return ESP_FAIL;
    sha256_hex(canonical_sha, canonical);
    snprintf(string_to_sign, sizeof(string_to_sign),
             "ACS3-HMAC-SHA256\n%s", canonical_sha);
    hmac_sha256_hex(signature, sk, string_to_sign);
    n = snprintf(authorization, sizeof(authorization),
                 "ACS3-HMAC-SHA256 Credential=%s,SignedHeaders=%s,Signature=%s",
                 ak, BAILIAN_SIGNED_HEADERS, signature);
    if (n < 0 || n >= (int)sizeof(authorization)) return ESP_FAIL;

    char *resp = NULL;
    size_t resp_len = 0;
    // SignedHeaders 里声明的头必须逐个发出，否则 400 MissingHeader
    const char *acs_headers[] = {
        "x-acs-action", "GenerateCLIAccessToken",
        "x-acs-content-sha256", body_sha,
        "x-acs-date", date,
        "x-acs-signature-nonce", nonce,
        "x-acs-version", APP_BAILIAN_OPENAPI_VERSION,
        NULL, NULL,
    };
    esp_err_t err = http_post(APP_BAILIAN_OPENAPI_URL, body, "application/json",
                              authorization, acs_headers, &resp, &resp_len);
    memset(canonical, 0, sizeof(canonical));
    memset(string_to_sign, 0, sizeof(string_to_sign));
    memset(signature, 0, sizeof(signature));
    memset(authorization, 0, sizeof(authorization));
    if (err != ESP_OK) return err;

    cJSON *root = cJSON_Parse(resp);
    free(resp);
    const cJSON *token = cJSON_GetObjectItemCaseSensitive(root, "cliAccessToken");
    if (!cJSON_IsString(token) || !token->valuestring || !token->valuestring[0]) {
        ESP_LOGE(TAG, "令牌响应缺少 cliAccessToken");
        cJSON_Delete(root);
        return ESP_FAIL;
    }
    if (strlen(token->valuestring) >= token_out_len) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    strcpy(token_out, token->valuestring);
    cJSON_Delete(root);
    return ESP_OK;
}

// URLSearchParams 的 application/x-www-form-urlencoded 编码。
// 本请求 JSON 不含空格，其他非保留字符统一百分号编码。
static bool form_encode(const char *src, char *out, size_t out_len)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        unsigned char c = *p;
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                     c == '.' || c == '~';
        size_t need = plain ? 1 : 3;
        if (used + need >= out_len) return false;
        if (plain) {
            out[used++] = (char)c;
        } else {
            out[used++] = '%';
            out[used++] = hex[c >> 4];
            out[used++] = hex[c & 0x0f];
        }
    }
    out[used] = '\0';
    return true;
}

static bool json_number(const cJSON *item, double *out)
{
    if (cJSON_IsNumber(item)) {
        *out = item->valuedouble;
        return true;
    }
    if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
        char *end = NULL;
        *out = strtod(item->valuestring, &end);
        return end && end != item->valuestring && *end == '\0';
    }
    return false;
}

static bool parse_quota(const cJSON *quota, const char *used_key,
                        const char *total_key, bailian_quota_t *out)
{
    double used = 0;
    double total = 0;
    if (!json_number(cJSON_GetObjectItemCaseSensitive(quota, used_key), &used) ||
        !json_number(cJSON_GetObjectItemCaseSensitive(quota, total_key), &total) ||
        used < 0 || total <= 0 || used > INT_MAX || total > INT_MAX) {
        return false;
    }
    out->used = (int)used;
    out->total = (int)total;
    int percent = (int)(used * 100.0 / total + 0.5);
    out->percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    out->valid = true;
    return true;
}

static cJSON *unwrap_response(cJSON *root)
{
    cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!data) return root;
    cJSON *data_v2 = cJSON_GetObjectItemCaseSensitive(data, "DataV2");
    if (data_v2) {
        cJSON *inner = cJSON_GetObjectItemCaseSensitive(data_v2, "data");
        if (inner) {
            cJSON *nested = cJSON_GetObjectItemCaseSensitive(inner, "data");
            return nested ? nested : inner;
        }
        return data_v2;
    }
    cJSON *nested = cJSON_GetObjectItemCaseSensitive(data, "data");
    return nested ? nested : data;
}

// 控制台网关 POST：params 表单 + Bearer 令牌（两条查询链共用）
static esp_err_t console_post(const char *url, const char *params,
                              const char *token, char **resp)
{
    char body[1536];
    strcpy(body, "params=");
    if (!form_encode(params, body + 7, sizeof(body) - 7)) return ESP_FAIL;
    if (strlcat(body, "&region=cn-beijing", sizeof(body)) >= sizeof(body)) {
        return ESP_FAIL;
    }

    size_t bearer_len = strlen(token) + 8;
    char *bearer = malloc(bearer_len);
    if (!bearer) return ESP_ERR_NO_MEM;
    snprintf(bearer, bearer_len, "Bearer %s", token);
    size_t resp_len = 0;
    esp_err_t err = http_post(url, body, "application/x-www-form-urlencoded",
                              bearer, NULL, resp, &resp_len);
    memset(bearer, 0, bearer_len);
    free(bearer);
    return err;
}

// ---------------- Coding Plan（旧套餐，Token Plan 查不到时回退） ----------------

static bool parse_coding_plan(const char *json, bailian_data_t *out)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    cJSON *data = unwrap_response(root);
    cJSON *instances = cJSON_GetObjectItemCaseSensitive(data, "codingPlanInstanceInfos");
    const cJSON *instance = NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, instances) {
        const cJSON *status = cJSON_GetObjectItemCaseSensitive(entry, "status");
        if (cJSON_IsString(status) && status->valuestring &&
            strcmp(status->valuestring, "VALID") == 0) {
            instance = entry;
            break;
        }
    }
    const cJSON *quota = cJSON_GetObjectItemCaseSensitive(instance, "codingPlanQuotaInfo");
    bool ok = quota &&
        parse_quota(quota, "per5HourUsedQuota", "per5HourTotalQuota", &out->quotas[0]) &&
        parse_quota(quota, "perWeekUsedQuota", "perWeekTotalQuota", &out->quotas[1]) &&
        parse_quota(quota, "perBillMonthUsedQuota", "perBillMonthTotalQuota", &out->quotas[2]);
    if (ok) out->quota_count = BAILIAN_QUOTA_MAX;
    cJSON_Delete(root);
    return ok;
}

static esp_err_t query_coding_plan(const char *token, bailian_data_t *out)
{
    static const char params[] =
        "{\"Api\":\"" APP_BAILIAN_CONSOLE_API "\",\"V\":\"1.0\",\"Data\":{"
        "\"queryCodingPlanInstanceInfoRequest\":{"
        "\"commodityCode\":\"" APP_BAILIAN_COMMODITY "\",\"onlyLatestOne\":true},"
        "\"cornerstoneParam\":{\"protocol\":\"V2\",\"console\":\"ONE_CONSOLE\","
        "\"productCode\":\"p_efm\",\"switchUserType\":3,"
        "\"consoleSite\":\"BAILIAN_ALIYUN\"}}}";
    char *resp = NULL;
    esp_err_t err = console_post(APP_BAILIAN_CONSOLE_URL, params, token, &resp);
    if (err != ESP_OK) return err;
    bool ok = parse_coding_plan(resp, out);
    free(resp);
    if (!ok) {
        ESP_LOGE(TAG, "控制台响应缺少有效 Coding Plan 三档额度");
        return ESP_FAIL;
    }
    out->kind = 0;
    ESP_LOGI(TAG, "Coding Plan 三档额度解析成功");
    return ESP_OK;
}

// ---------------- Token Plan（个人版订阅，只有百分比 + 重置时间） ----------------

// 单位折算成小时，用于按窗口长度排序（与官方 CLI 一致）
static int win_unit_hours(const char *unit, int len)
{
    if (len == 4 && strncmp(unit, "Hour", 4) == 0) return 1;
    if (len == 3 && strncmp(unit, "Day", 3) == 0) return 24;
    if (len == 4 && strncmp(unit, "Week", 4) == 0) return 168;
    if (len == 5 && strncmp(unit, "Month", 5) == 0) return 720;
    return 0;
}

// per<N>(Hour|Day|Week|Month)(Percentage|ResetTime)
// 注意：单位段不能用"连续字母"来切，因为 "MonthPercentage" 整体都是字母，
// 会一路吞到字符串末尾。改为先按固定后缀（Percentage / ResetTime）定位结尾。
static bool parse_tp_key(const char *key, int *count, const char **unit,
                         int *unit_len, bool *is_reset)
{
    if (strncmp(key, "per", 3) != 0) return false;
    const char *p = key + 3;
    int n = 0;
    while (*p >= '0' && *p <= '9') {
        n = n * 10 + (*p - '0');
        p++;
    }
    if (p == key + 3 || n <= 0) return false;

    size_t len = strlen(key);
    const char *tail = NULL;
    if (len > 10 && strcmp(key + len - 10, "Percentage") == 0) {
        tail = key + len - 10;
        *is_reset = false;
    } else if (len > 9 && strcmp(key + len - 9, "ResetTime") == 0) {
        tail = key + len - 9;
        *is_reset = true;
    } else {
        return false;
    }
    if (tail <= p) return false;
    *count = n;
    *unit = p;
    *unit_len = (int)(tail - p);
    return true;
}

// 找真正放配额字段的对象：响应可能包在 data / DataV2 / data.data 里
static const cJSON *find_tp_object(const cJSON *obj, int depth)
{
    if (!obj || !cJSON_IsObject(obj) || depth > 4) return NULL;
    int count = 0;
    const char *unit = NULL;
    int unit_len = 0;
    bool is_reset = false;
    const cJSON *child;
    cJSON_ArrayForEach(child, obj) {
        if (child->string && parse_tp_key(child->string, &count, &unit,
                                          &unit_len, &is_reset)) {
            return obj;
        }
    }
    static const char *const wrap[] = { "data", "DataV2", "Data" };
    for (size_t i = 0; i < sizeof(wrap) / sizeof(wrap[0]); i++) {
        const cJSON *found = find_tp_object(
            cJSON_GetObjectItemCaseSensitive(obj, wrap[i]), depth + 1);
        if (found) return found;
    }
    return NULL;
}

typedef struct {
    int count;
    int unit_hours;
    const char *unit;
    int unit_len;
    double pct;        // 0~1（少数网关给 0~100，解析时归一）
    double reset_ms;
    bool has_pct;
    bool has_reset;
} tp_win_t;

#define TP_WIN_MAX 8

static void tp_label(const tp_win_t *w, char *out, size_t n)
{
    out[0] = '\0';
    if (w->unit_len == 5 && strncmp(w->unit, "Month", 5) == 0) {
        strlcpy(out, "每月", n);
    } else if (w->unit_len == 4 && strncmp(w->unit, "Week", 4) == 0) {
        strlcpy(out, "每周", n);
    } else if (w->unit_len == 4 && strncmp(w->unit, "Hour", 4) == 0) {
        if (w->count == 5) {
            strlcpy(out, "5小时", n);
        } else if (w->count == 168) {
            strlcpy(out, "每周", n);
        }
    }
    // 其余窗口（每天 / 自定义）留空，页面用配网页设置的名称
}

static bool parse_token_plan(const char *json, bailian_data_t *out)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    const cJSON *quota = find_tp_object(root, 0);
    if (!quota) {
        cJSON_Delete(root);
        return false;
    }

    tp_win_t wins[TP_WIN_MAX];
    int nwin = 0;
    const cJSON *field;
    cJSON_ArrayForEach(field, quota) {
        if (!field->string) continue;
        int count = 0;
        const char *unit = NULL;
        int unit_len = 0;
        bool is_reset = false;
        if (!parse_tp_key(field->string, &count, &unit, &unit_len, &is_reset)) {
            continue;
        }
        int hours = win_unit_hours(unit, unit_len);
        if (hours <= 0) continue;
        double val = 0;
        if (!json_number(field, &val)) continue;

        int slot = -1;
        for (int i = 0; i < nwin; i++) {
            if (wins[i].count == count && wins[i].unit_len == unit_len &&
                strncmp(wins[i].unit, unit, (size_t)unit_len) == 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            if (nwin >= TP_WIN_MAX) continue;
            slot = nwin++;
            memset(&wins[slot], 0, sizeof(wins[slot]));
            wins[slot].count = count;
            wins[slot].unit = unit;
            wins[slot].unit_len = unit_len;
            wins[slot].unit_hours = hours;
        }
        if (is_reset) {
            wins[slot].reset_ms = val;
            wins[slot].has_reset = true;
        } else {
            wins[slot].pct = val;
            wins[slot].has_pct = true;
        }
    }

    // 按窗口长度升序：5 小时 → 每周 → 每月
    for (int i = 1; i < nwin; i++) {
        tp_win_t key = wins[i];
        int j = i - 1;
        while (j >= 0 && wins[j].count * wins[j].unit_hours >
                         key.count * key.unit_hours) {
            wins[j + 1] = wins[j];
            j--;
        }
        wins[j + 1] = key;
    }

    time_t now = time(NULL);
    int n = 0;
    for (int i = 0; i < nwin && n < BAILIAN_QUOTA_MAX; i++) {
        if (!wins[i].has_pct) continue;   // 没有百分比视为该窗口无数据
        bailian_quota_t *q = &out->quotas[n];
        double pct = wins[i].pct <= 1.0 ? wins[i].pct * 100.0 : wins[i].pct;
        int v = (int)(pct + 0.5);
        q->percent = v < 0 ? 0 : v > 100 ? 100 : v;
        out->percent_f = pct;
        q->used = -1;
        q->total = -1;
        q->reset_s = -1;
        if (wins[i].has_reset && wins[i].reset_ms > 0) {
            double ms = wins[i].reset_ms;
            if (ms < 1e12) ms *= 1000.0;   // 兼容秒级时间戳
            long remain = (long)(ms / 1000.0) - (long)now;
            q->reset_s = remain > 0 ? remain : 0;
        }
        tp_label(&wins[i], q->label, sizeof(q->label));
        q->valid = true;
        n++;
    }
    if (n > 0) out->quota_count = n;

    // 同一条响应里就带绝对值：per<N><Unit>UsedCredits / TotalCredits
    // （实测 Token Plan 返回 per1MonthUsedCredits / per1MonthTotalCredits）
    cJSON_ArrayForEach(field, quota) {
        if (!field->string) continue;
        size_t len = strlen(field->string);
        double v = 0;
        if (len > 11 && strcmp(field->string + len - 11, "UsedCredits") == 0) {
            if (json_number(field, &v) && v >= 0) {
                out->used_credits = (long)(v + 0.5);
                out->credits_used_f = v;
            }
        } else if (len > 12 && strcmp(field->string + len - 12, "TotalCredits") == 0) {
            if (json_number(field, &v) && v > 0) {
                out->total_credits = (long)(v + 0.5);
                out->credits_total_f = v;
            }
        }
    }

    cJSON_Delete(root);
    return n > 0;
}

// 在 JSON 树里按候选键名找第一个数值（深度 ≤ 4）：
// 兼容数字、字符串、以及 {value:n,unit:...} 形式的指标对象
static bool deep_find_num(cJSON *node, const char *const *names, int n,
                          int depth, double *val)
{
    if (!node || depth > 4) return false;
    if (cJSON_IsObject(node)) {
        for (int i = 0; i < n; i++) {
            cJSON *v = cJSON_GetObjectItem(node, names[i]);
            if (!v) continue;
            if (cJSON_IsNumber(v)) {
                *val = v->valuedouble;
                return true;
            }
            if (cJSON_IsString(v) && v->valuestring[0]) {
                *val = atof(v->valuestring);
                return true;
            }
            if (cJSON_IsObject(v)) {
                cJSON *vv = cJSON_GetObjectItem(v, "value");
                if (cJSON_IsNumber(vv)) {
                    *val = vv->valuedouble;
                    return true;
                }
            }
        }
        for (cJSON *c = node->child; c; c = c->next) {
            if (deep_find_num(c, names, n, depth + 1, val)) return true;
        }
    } else if (cJSON_IsArray(node)) {
        for (cJSON *c = node->child; c; c = c->next) {
            if (deep_find_num(c, names, n, depth + 1, val)) return true;
        }
    }
    return false;
}

// usage 响应里如果带总量/缓存指标就顺手取出来（接口字段未公开，按常见命名探测）
static void pick_usage_metrics(const char *resp, bailian_data_t *out)
{
    cJSON *root = cJSON_Parse(resp);
    if (!root) return;
    double v = 0;
    static const char *const tok_keys[] = {"total_tokens", "totalTokens"};
    if (deep_find_num(root, tok_keys, 2, 0, &v) && v >= 0) {
        out->tokens = (long)v;
    }
    static const char *const cache_keys[] = {
        "cache_hit_ratio", "cacheHitRatio", "cacheHitRate", "cache_hit_rate"};
    if (deep_find_num(root, cache_keys, 4, 0, &v) && v >= 0) {
        out->cache_hit = (int)(v <= 1.0 ? v * 100.0 + 0.5 : v);
    }
    cJSON_Delete(root);
}

static esp_err_t query_token_plan(const char *token, bailian_data_t *out)
{
    static const char params[] =
        "{\"Api\":\"" APP_BAILIAN_TP_API "\",\"V\":\"1.0\",\"Data\":{"
        "\"cornerstoneParam\":{\"protocol\":\"V2\",\"console\":\"ONE_CONSOLE\","
        "\"productCode\":\"p_efm\",\"switchUserType\":3,"
        "\"consoleSite\":\"BAILIAN_ALIYUN\"}}}";
    char *resp = NULL;
    esp_err_t err = console_post(APP_BAILIAN_TP_URL, params, token, &resp);
    if (err != ESP_OK) return err;
    bool ok = parse_token_plan(resp, out);
    if (!ok) {
        // 打印响应体片段便于对照接口结构（不含密钥）
        ESP_LOGW(TAG, "Token Plan 响应无配额窗口: %.400s", resp ? resp : "(null)");
    } else {
        pick_usage_metrics(resp, out);
    }
    free(resp);
    if (!ok) return ESP_FAIL;
    out->kind = 1;
    ESP_LOGI(TAG, "Token Plan 配额解析成功（%d 档, tokens=%ld, 缓存命中=%d%%）",
             out->quota_count, out->tokens, out->cache_hit);
    return ESP_OK;
}

// Token Plan 额度绝对值（Credits 已用/总额 + 周期结束时间）。
// 失败不影响百分比那一行，所以不改变 err。
static void query_token_equity(const char *token, bailian_data_t *out)
{
    if (out->total_credits > 0 && out->used_credits >= 0) {
        return;   // usage 响应里已经带了绝对值，不必再发一次请求
    }
    char params[512];
    snprintf(params, sizeof(params),
             "{\"Api\":\"%s\",\"V\":\"1.0\",\"Data\":{"
             "\"cornerstoneParam\":{\"protocol\":\"V2\",\"console\":\"ONE_CONSOLE\","
             "\"productCode\":\"p_efm\",\"switchUserType\":3,"
             "\"consoleSite\":\"BAILIAN_ALIYUN\"},"
             "\"queryTokenPlanEquityInfoRequest\":{\"requestId\":\"%08lx%08lx\"}}}",
             APP_BAILIAN_EQUITY_API,
             (unsigned long)esp_random(), (unsigned long)esp_random());

    char *resp = NULL;
    if (console_post(APP_BAILIAN_EQUITY_URL, params, token, &resp) != ESP_OK) {
        ESP_LOGW(TAG, "额度接口请求失败");
        return;
    }
    cJSON *root = cJSON_Parse(resp);
    if (!root) {
        free(resp);
        return;
    }

    // 结构：{tokenPlanEquityInfos:[{totalQuota, availableQuota, instanceEndTime,...}]}
    cJSON *infos = cJSON_GetObjectItem(root, "tokenPlanEquityInfos");
    cJSON *item = cJSON_IsArray(infos) ? cJSON_GetArrayItem(infos, 0) : NULL;
    if (!item) {
        ESP_LOGW(TAG, "额度响应无 tokenPlanEquityInfos: %.400s", resp);
        cJSON_Delete(root);
        free(resp);
        return;
    }
    double total = -1, avail = -1, end_ms = -1;
    if (!deep_find_num(item, (const char *const[]){ "totalQuota" }, 1, 0, &total)) total = -1;
    if (!deep_find_num(item, (const char *const[]){ "availableQuota" }, 1, 0, &avail)) avail = -1;
    if (!deep_find_num(item, (const char *const[]){ "instanceEndTime" }, 1, 0, &end_ms)) end_ms = -1;
    if (total >= 0) out->total_credits = (long)total;
    if (total >= 0 && avail >= 0) {
        long used = (long)(total - avail);
        out->used_credits = used > 0 ? used : 0;
    }
    if (end_ms > 0) {
        // 毫秒时间戳 → 写回唯一那档的 reset_s（月额度就一个窗口）
        long now = (long)time(NULL);
        long sec = (long)(end_ms / (end_ms > 1e12 ? 1000 : 1));
        if (out->quota_count > 0) out->quotas[0].reset_s = sec > now ? sec - now : 0;
    }
    ESP_LOGI(TAG, "额度: 已用 %ld / 总额 %ld", out->used_credits, out->total_credits);
    cJSON_Delete(root);
    free(resp);
}


void bailian_client_fetch(bailian_data_t *out)
{
    memset(out, 0, sizeof(*out));
    out->used_credits = -1;
    out->total_credits = -1;
    out->credits_used_f = -1;
    out->credits_total_f = -1;
    out->percent_f = -1;
    out->tokens = -1;
    out->cache_hit = -1;
    char ak[USAGE_BAILIAN_AK_MAX];
    char sk[USAGE_BAILIAN_SK_MAX];
    if (usage_store_get_bailian(ak, sizeof(ak), sk, sizeof(sk)) != ESP_OK ||
        !ak[0] || !sk[0]) {
        out->err = 1;
        return;
    }
    if (!time_sync_valid()) {
        memset(sk, 0, sizeof(sk));
        out->err = 3;
        return;
    }

    char *token = malloc(2048);
    if (!token) {
        memset(sk, 0, sizeof(sk));
        out->err = 2;
        return;
    }
    esp_err_t err = generate_console_token(ak, sk, token, 2048);
    memset(sk, 0, sizeof(sk));
    if (err != ESP_OK) {
        free(token);
        out->err = 2;
        return;
    }

    // 按配网页选的套餐先查，失败再试另一种（容错：账号只订了其中一种）
    char kind[USAGE_BAILIAN_KIND_MAX];
    usage_store_get_bailian_kind(kind, sizeof(kind));
    bool prefer_token = strcmp(kind, "coding") != 0;
    err = prefer_token ? query_token_plan(token, out)
                       : query_coding_plan(token, out);
    if (err != ESP_OK) {
        bailian_data_t fallback;
        memset(&fallback, 0, sizeof(fallback));
        esp_err_t err2 = prefer_token ? query_coding_plan(token, &fallback)
                                      : query_token_plan(token, &fallback);
        if (err2 == ESP_OK) {
            *out = fallback;
            err = ESP_OK;
        }
    }
    if (err == ESP_OK && out->kind == 1) {
        // Token Plan 再补一次额度绝对值（失败也不影响百分比）
        query_token_equity(token, out);
    }
    memset(token, 0, 2048);
    free(token);
    out->err = err == ESP_OK ? 0 : 2;
}
