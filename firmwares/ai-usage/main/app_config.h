// main/app_config.h —— ai-usage 全局配置与默认值
#pragma once

#include <stdint.h>

// ---------------- 配网热点 ----------------
#define APP_AP_PASS_8371 "12345678"   // 热点密码：8 位（WPA2 要求 >=8）
#define APP_AP_CHANNEL 6

// ---------------- 对时（火山 V4 签名的 X-Date 依赖真实时间） ----------------
#define APP_SNTP_HOST_1 "ntp.aliyun.com"
#define APP_SNTP_HOST_2 "pool.ntp.org"
// 有效时间下限：2026-01-01 UTC+8 之前的时间视为无效（还没对上）
#define APP_MIN_VALID_TIME 1767196800
#define APP_TZ "CST-8"

// ---------------- 火山方舟（Coding Plan / Agent Plan 用量查询） ----------------
// 与 pc-monitor/tools/pc_status_bridge.py 的 ArkUsageSampler 相同的 V4 签名接口。
// host/region/service/version 可在配网门户覆盖（留空用默认）。
#define APP_ARK_HOST_DEFAULT "ark.cn-beijing.volcengineapi.com"
#define APP_ARK_REGION_DEFAULT "cn-beijing"
#define APP_ARK_SERVICE_DEFAULT "ark"
#define APP_ARK_ACTION_PRIMARY "GetCodingPlanUsage"   // Coding Plan 个人版
#define APP_ARK_ACTION_FALLBACK "GetAFPUsage"         // Agent Plan 个人版
#define APP_ARK_API_VERSION "2024-01-01"
#define APP_ARK_HTTP_TIMEOUT_MS 25000

// 页面套餐类型（配网门户可选，存 NVS）：第一行大字显示对应文本
#define APP_ARK_KIND_DEFAULT "agent"
#define APP_ARK_TITLE_CODING "Coding Plan"
#define APP_ARK_TITLE_AGENT "Agent Plan"

// ---------------- 阿里云百炼 Coding Plan ----------------
// 官方 CLI 使用的 OpenAPI 与控制台网关（设备端不暴露密钥）。
// 与 bailian-cli 2.10.1 一致：OpenAPI AK/SK 换取控制台令牌，再查询真实额度
#define APP_BAILIAN_OPENAPI_HOST "modelstudio.cn-beijing.aliyuncs.com"
#define APP_BAILIAN_OPENAPI_PATH "/modelstudio/cli/generateAccessToken"
#define APP_BAILIAN_OPENAPI_URL "https://" APP_BAILIAN_OPENAPI_HOST APP_BAILIAN_OPENAPI_PATH
#define APP_BAILIAN_OPENAPI_VERSION "2026-02-10"
#define APP_BAILIAN_CONSOLE_API "broadscope-bailian.codingPlan.queryCodingPlanInstanceInfoV2"
#define APP_BAILIAN_CONSOLE_URL "https://bailian-cs.console.aliyun.com/cli/api.json?action=BroadScopeAspnGateway&product=sfm_bailian&api=" APP_BAILIAN_CONSOLE_API
#define APP_BAILIAN_COMMODITY "sfm_codingplan_public_cn"

// Token Plan（个人版，按月订阅 Credits）：与 Coding Plan 同一个控制台网关与令牌，
// 只是 action 不同。响应只有 per<N>(Hour|Day|Week|Month)Percentage（0~1 小数）
// 与 ...ResetTime（毫秒），没有已用/总额绝对值 —— 与 bailian-cli 2.25.0 一致。
// action 里的 "/" 必须百分号编码，否则会被当作路径分隔符。
#define APP_BAILIAN_TP_API "zeldaHttp.apikeyMgr./tokenplan/personal/api/v2/usage"
#define APP_BAILIAN_TP_QUERY \
    "zeldaHttp.apikeyMgr.%2Ftokenplan%2Fpersonal%2Fapi%2Fv2%2Fusage"
#define APP_BAILIAN_TP_URL \
    "https://bailian-cs.console.aliyun.com/cli/api.json?action=BroadScopeAspnGateway" \
    "&product=sfm_bailian&api=" APP_BAILIAN_TP_QUERY

// 页面显示缺省值（配网门户可覆盖，存 NVS）
// 第一行大字是套餐类型：token = "Token Plan"，coding = "Coding Plan"
#define APP_BAILIAN_KIND_DEFAULT "token"
#define APP_BAILIAN_BRAND "阿里云百炼"
#define APP_BAILIAN_HTTP_TIMEOUT_MS 10000

// Token Plan 额度绝对值（Credits 已用/总额 + 订阅周期结束时间），
// 与 bailian-cli 的 `token-plan quota` 用同一个控制台网关接口
#define APP_BAILIAN_EQUITY_API \
    "zeldaEasy.bailian-commerce.tokenPlan.queryTokenPlanEquityInfo"
#define APP_BAILIAN_EQUITY_URL \
    "https://bailian-cs.console.aliyun.com/cli/api.json?action=BroadScopeAspnGateway" \
    "&product=sfm_bailian&api=" APP_BAILIAN_EQUITY_API

// 模型用量统计（控制台"模型用量"页）：一次性给出本月 token 总量与缓存命中率。
// 请求 Data = {reqDTO:{startTime,endTime,modelCallSource:"Online"}, cornerstoneParam}，
// 响应 usages[] 的 key 有 total_token / input_token / input_token_cache_read 等。
#define APP_BAILIAN_USAGE_API \
    "zeldaEasy.bailian-telemetry.model.getModelUsageStatistic"
#define APP_BAILIAN_USAGE_URL \
    "https://bailian-cs.console.aliyun.com/cli/api.json?action=BroadScopeAspnGateway" \
    "&product=sfm_bailian&api=" APP_BAILIAN_USAGE_API

// ---------------- zcode 用量（智谱 GLM Coding Plan，国内版） ----------------
#define APP_ZCODE_URL \
    "https://open.bigmodel.cn/api/monitor/usage/quota/limit"
// 认证头直接放 API Key 本体（无 Bearer 前缀），与官方/cc-switch 脚本一致。
#define APP_ZCODE_HTTP_TIMEOUT_MS 10000

// ZCode Start Plan（体验套餐）：会话 JWT 余额查询与设备扫码登录流。
// bigmodel 账号没有 GLM Coding Plan（只有 Start Plan）时 quota/limit 会
// 报"没有配置 coding plan"，需走 zcode.z.ai 的登录流换取会话令牌。
#define APP_ZCODE_SITE "https://zcode.z.ai"
#define APP_ZCODE_BALANCE_URL \
    APP_ZCODE_SITE "/api/v1/zcode-plan/billing/balance?app_version=" APP_ZCODE_APP_VER
#define APP_ZCODE_LOGIN_INIT_URL APP_ZCODE_SITE "/api/v1/oauth/cli/init"
#define APP_ZCODE_LOGIN_POLL_URL APP_ZCODE_SITE "/api/v1/oauth/cli/poll/"
#define APP_ZCODE_APP_VER "3.18.2"
#define APP_ZCODE_LOGIN_POLL_S 3    // 登录轮询节奏（服务端建议 2s，放宽一点）

// ---------------- 服务器 SSH 监控 ----------------
// 一条 exec 命令采集全部数据（两次 /proc/stat 采样算 CPU，procfs 内存，
// df 根分区，docker ps 容器列表）。S1/S2/MEM/DSK 为段落前缀，C| 为容器行。
#define APP_SRV_CMD \
    "awk 'NR==1{idle=$5+$6; total=$2+$3+$4+$5+$6+$7+$8+$9+$10; printf \"S1 %d %d %d\\n\",total-idle,idle,total}' /proc/stat; " \
    "sleep 1; " \
    "awk 'NR==1{idle=$5+$6; total=$2+$3+$4+$5+$6+$7+$8+$9+$10; printf \"S2 %d %d %d\\n\",total-idle,idle,total}' /proc/stat; " \
    "awk '/MemTotal/{t=$2}/MemAvailable/{a=$2}END{printf \"MEM %d %d %d\\n\",(t-a)*100/t,t-a,t}' /proc/meminfo; " \
    "df -kP / | awk 'NR==2{printf \"DSK %d %d %d\\n\",$3*100/$2,$3,$2}'; " \
    "docker ps --format 'C|{{.ID}}|{{.Names}}|{{.State}}|{{.Ports}}' 2>/dev/null || echo NODOCKER"
#define APP_SRV_SSH_PORT 22               // 未配置或旧 NVS 数据的默认 SSH 端口
#define APP_SRV_CONNECT_TIMEOUT_MS 5000   // TCP 连接超时
#define APP_SRV_TOTAL_TIMEOUT_MS 15000    // 握手+采集总预算
#define APP_SRV_RESP_MAX 16384            // 输出累积上限
#define APP_SRV_CONTAINERS_MAX 20         // 采集保留的容器数（长按上/下翻页用）
#define APP_SRV_CONTAINERS_PAGE 5         // 屏上每页显示的容器行

// ---------------- 刷新间隔（秒） ----------------
// 设置页 OK 循环切换，门户下拉选择；存 NVS。
#define APP_REFRESH_DEFAULT_S 60
static const uint32_t APP_REFRESH_PRESETS_S[] = { 30, 60, 120, 300, 600, 1800 };
#define APP_REFRESH_PRESETS_NUM \
    (sizeof(APP_REFRESH_PRESETS_S) / sizeof(APP_REFRESH_PRESETS_S[0]))
