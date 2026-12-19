// main/ui_bailian.c —— 阿里云百炼 Token Plan / Coding Plan 用量页
// 版式：第一行大字＝套餐类型（配网页选 token/coding）
//       第二行标签＝"阿里云百炼" | 自定义标签（可空） | 状态
//       三档额度行名可由配网页改写
#include "ui_bailian.h"
#include "ui_common.h"
#include "usage_store.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>

static const char *const DEFAULT_NAMES[BAILIAN_QUOTA_MAX] = {
    "5小时", "每周", "每月"};

#define BAILIAN_TITLE_W_MAX 200   // 大字可用宽度（右侧留给状态点）

static lv_obj_t *s_brand_chip;
static lv_obj_t *s_state_chip;
static lv_obj_t *s_name[BAILIAN_QUOTA_MAX];
static lv_obj_t *s_used[BAILIAN_QUOTA_MAX];
static lv_obj_t *s_percent[BAILIAN_QUOTA_MAX];
static lv_obj_t *s_bar[BAILIAN_QUOTA_MAX];
static lv_obj_t *s_state;
static lv_obj_t *s_elapsed;
static lv_obj_t *s_pct;     // 进度条下方的百分比（Token Plan 单块版式）
static lv_obj_t *s_marker;  // 进度条下方三角位置标记（同火山页）

// 套餐大字：按宽度挑最大字号（纯 ASCII，走 montserrat）
static void fit_plan_title(lv_obj_t *lbl, const char *text)
{
    const lv_font_t *cands[3] = {
        &lv_font_montserrat_40, &lv_font_montserrat_28, &lv_font_montserrat_20};
    const lv_font_t *font = cands[2];
    for (int i = 0; i < 3; i++) {
        lv_point_t size;
        lv_text_get_size(&size, text, cands[i], 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_EXPAND);
        if (size.x <= BAILIAN_TITLE_W_MAX) {
            font = cands[i];
            break;
        }
    }
    lv_obj_set_style_text_font(lbl, font, 0);
    int y = (46 - (int)font->line_height) / 2;
    lv_obj_set_y(lbl, y < 0 ? 0 : y);
}

// chip 宽度按文字自适应：文字宽 + 左右留白（同火山页的套餐 chip）
static int chip_width_for(const char *text, int min_w)
{
    lv_point_t size;
    lv_text_get_size(&size, text, &app_font_14, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_EXPAND);
    int w = (int)size.x + 12;
    return w < min_w ? min_w : w;
}

void ui_bailian_build(lv_obj_t *p)
{
    // 页面切换会销毁重建：配置全部重读 NVS（门户可能刚改过）
    char kind[USAGE_BAILIAN_KIND_MAX];
    char tag[USAGE_BAILIAN_TAG_MAX];
    usage_store_get_bailian_kind(kind, sizeof(kind));
    usage_store_get_bailian_tag(tag, sizeof(tag));

    const char *plan = strcmp(kind, "coding") == 0 ? "Coding Plan" : "Token Plan";
    lv_obj_t *title = ui_put_label(p, plan, 10, 0, &lv_font_montserrat_28, C_TEXT);
    lv_obj_set_width(title, BAILIAN_TITLE_W_MAX);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    fit_plan_title(title, plan);

    // 标签行：品牌 chip + 状态 chip（自定义标签直接改写状态 chip 的文字，不再另起一个）
    int x = 10;
    int brand_w = chip_width_for(APP_BAILIAN_BRAND, 40);
    s_brand_chip = ui_make_chip(p, APP_BAILIAN_BRAND, x, 52, brand_w, C_CYAN);
    x += brand_w + 4;

    int state_w = tag[0] ? chip_width_for(tag, 54) : 54;
    if (x + state_w > 230) state_w = 230 - x;
    if (state_w < 40) state_w = 40;
    s_state_chip = ui_make_chip(p, tag[0] ? tag : "WAIT", x, 52, state_w, C_AMBER);
    lv_label_set_long_mode(s_state_chip, LV_LABEL_LONG_DOT);

    lv_obj_t *panel = ui_make_container(p, 10, 94, 220, 132);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_FRAME), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, 6, 0);

    for (int i = 0; i < BAILIAN_QUOTA_MAX; i++) {
        int y = 6 + i * 42;
        // Token Plan 固定语义：本月（其余行不再使用）
        static const char *const tp_names[BAILIAN_QUOTA_MAX] = {
            "本月", "Token", "缓存"};
        const char *dflt = strcmp(kind, "coding") == 0 ? DEFAULT_NAMES[i]
                                                       : tp_names[i];
        // 标题汉字统一用小一号（14），数值仍用 20 号
        s_name[i] = ui_put_label(panel, dflt, 12, y, &app_font_14, C_MUTED);
        s_percent[i] = ui_put_label(panel, "--", 12, y + 14,
                                    &app_font_20, C_TEXT);
        lv_obj_set_width(s_percent[i], 196);
        lv_obj_set_style_text_align(s_percent[i], LV_TEXT_ALIGN_CENTER, 0);
        // 右侧倒计时（第 1 行用），右对齐；文案含汉字，必须用中文字库
        s_used[i] = ui_put_label(panel, "--", 100, y,
                                 &app_font_14, C_MUTED);
        lv_obj_set_width(s_used[i], 110);
        lv_obj_set_style_text_align(s_used[i], LV_TEXT_ALIGN_RIGHT, 0);
        s_bar[i] = ui_make_bar(panel, 12, y + 27, 152, 6, C_GREEN);
    }
    // 进度条下方的百分比（Token Plan 单块版式）
    s_pct = ui_put_label(panel, "", 12, 52, &app_font_20, C_TEXT);
    lv_obj_set_width(s_pct, 196);
    lv_obj_set_style_text_align(s_pct, LV_TEXT_ALIGN_CENTER, 0);
    ui_set_hidden(s_pct, true);

    // 进度条下方的三角位置标记（同火山页）
    static const lv_point_precise_t mk_pts[] = {
        { 0, 6 }, { 4, 0 }, { 8, 6 }, { 0, 6 }};
    s_marker = lv_line_create(panel);
    lv_line_set_points(s_marker, mk_pts, 4);
    lv_obj_set_size(s_marker, 9, 7);
    lv_obj_set_style_line_width(s_marker, 2, 0);
    lv_obj_set_style_line_color(s_marker, lv_color_hex(C_TEXT), 0);
    lv_obj_set_pos(s_marker, 10, 43);
    ui_set_hidden(s_marker, true);

    s_state = ui_put_label(p, "等待配置", 10, 234, &app_font_20, C_AMBER);
    s_elapsed = ui_put_label(p, "", 184, 238, &lv_font_montserrat_14, C_MUTED);
}

// 剩余时间压缩成 "2h10m" / "35m"，放在原 used/total 的位置
static void format_remain(lv_obj_t *lbl, long remain)
{
    if (remain >= 86400) {
        ui_label_printf(lbl, "%ldd%ldh", remain / 86400, (remain % 86400) / 3600);
    } else if (remain >= 3600) {
        ui_label_printf(lbl, "%ldh%ldm", remain / 3600, (remain % 3600) / 60);
    } else {
        ui_label_printf(lbl, "%ldm", remain / 60);
    }
}

// Credits 绝对值带千分位与两位小数："1,670.05"
static void format_credits(char *buf, size_t len, double v)
{
    long i = (long)v;
    int frac = (int)((v - (double)i) * 100.0 + 0.5);
    if (frac >= 100) {
        i++;
        frac -= 100;
    }
    if (i >= 1000) {
        snprintf(buf, len, "%ld,%03ld.%02d", i / 1000, i % 1000, frac);
    } else {
        snprintf(buf, len, "%ld.%02d", i, frac);
    }
}

void ui_bailian_render(const bailian_data_t *data, long elapsed_s)
{
    if (!s_state) return;

    bool ok = data->err == 0 && data->quota_count > 0;
    bool token_plan = data->kind == 1;

    // Token Plan 只占一块（本月）：其余行交给单块版式自己排
    int rows = token_plan ? 1
                          : (ok ? data->quota_count : BAILIAN_QUOTA_MAX);
    if (rows < 1) rows = 1;
    if (rows > BAILIAN_QUOTA_MAX) rows = BAILIAN_QUOTA_MAX;
    int base = (132 - rows * 42) / 2;
    if (base < 0) base = 0;

    for (int i = 0; i < BAILIAN_QUOTA_MAX; i++) {
        bool show = i < rows;
        ui_set_hidden(s_name[i], !show);
        ui_set_hidden(s_percent[i], !show);
        ui_set_hidden(s_used[i], !show);
        ui_set_hidden(s_bar[i], !show);
        if (!show) continue;

        int y = base + i * 42;
        lv_obj_set_y(s_name[i], y);
        lv_obj_set_y(s_percent[i], y);
        lv_obj_set_y(s_used[i], y + 4);
        lv_obj_set_y(s_bar[i], y + 27);
    }

    if (token_plan && ok) {
        const bailian_quota_t *q = data->quotas[0].valid ? &data->quotas[0] : NULL;

        // Token Plan 单块版式，自上而下撑满卡片（同火山页的层次）：
        //   本月
        //   [==============--------]      ← 进度条
        //            ▲                    ← 三角位置标记
        //          0.84%                  ← 百分比
        //      1,670.05/200000            ← 已用/总额
        //        36d3h后重置               ← 距重置
        lv_label_set_text(s_name[0], "本月");
        lv_obj_set_pos(s_name[0], 12, 6);

        lv_obj_set_pos(s_bar[0], 12, 30);
        lv_obj_set_size(s_bar[0], 196, 14);

        lv_obj_set_pos(s_pct, 12, 52);
        lv_obj_set_width(s_pct, 196);
        lv_obj_set_style_text_align(s_pct, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(s_pct, &lv_font_montserrat_20, 0);
        ui_set_hidden(s_pct, false);

        lv_obj_set_pos(s_percent[0], 12, 80);
        lv_obj_set_width(s_percent[0], 196);
        lv_obj_set_style_text_align(s_percent[0], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(s_percent[0], &lv_font_montserrat_20, 0);

        // 倒计时：内容宽度 + 居中（含汉字，必须用中文字库）
        lv_obj_set_style_text_font(s_used[0], &app_font_14, 0);
        lv_obj_set_pos(s_used[0], 12, 108);
        lv_obj_set_width(s_used[0], 196);
        lv_label_set_long_mode(s_used[0], LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(s_used[0], LV_TEXT_ALIGN_CENTER, 0);
        if (q) {
            uint32_t c1 = ui_level_color(q->percent >= 90 ? 2 :
                                         q->percent >= 70 ? 1 : 0);
            lv_obj_set_style_bg_color(s_bar[0], lv_color_hex(c1), LV_PART_INDICATOR);
            lv_bar_set_value(s_bar[0], q->percent, LV_ANIM_OFF);

            // 进度条下方三角：指示当前位置（条宽 196，起点 12）
            int v = q->percent;
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            lv_obj_set_style_line_color(s_marker, lv_color_hex(c1), 0);
            lv_obj_set_pos(s_marker, 12 + (v * 196) / 100 - 4, 45);
            ui_set_hidden(s_marker, false);

            // 进度条下方：已用/总额
            if (data->credits_used_f >= 0 && data->credits_total_f > 0) {
                char uv[24], txt[40];
                format_credits(uv, sizeof(uv), data->credits_used_f);
                snprintf(txt, sizeof(txt), "%s/%ld", uv,
                         (long)data->credits_total_f);
                lv_label_set_text(s_percent[0], txt);
            } else {
                lv_label_set_text(s_percent[0], "--");
            }
            lv_obj_set_style_text_color(s_percent[0], lv_color_hex(C_TEXT), 0);

            // 进度条右侧：两位小数百分比
            double pct = data->percent_f >= 0 ? data->percent_f
                                              : (double)q->percent;
            ui_label_printf(s_pct, "%.2f%%", pct);
            lv_obj_set_style_text_color(s_pct, lv_color_hex(c1), 0);

            // 标题行右侧：距重置时间，与火山页一致（36d3h后重置）
            if (q->reset_s >= 0) {
                long remain = q->reset_s - elapsed_s;
                if (remain < 0) remain = 0;
                if (remain >= 86400) {
                    ui_label_printf(s_used[0], "%ldd%ldh后重置", remain / 86400,
                                    (remain % 86400) / 3600);
                } else if (remain >= 3600) {
                    ui_label_printf(s_used[0], "%ldh%ldm后重置", remain / 3600,
                                    (remain % 3600) / 60);
                } else {
                    ui_label_printf(s_used[0], "%ldm后重置", remain / 60);
                }
                lv_obj_set_style_text_color(s_used[0], lv_color_hex(C_CYAN), 0);
            } else {
                lv_label_set_text(s_used[0], "--");
                lv_obj_set_style_text_color(s_used[0], lv_color_hex(C_MUTED), 0);
            }
        } else {
            lv_bar_set_value(s_bar[0], 0, LV_ANIM_OFF);
            ui_set_hidden(s_marker, true);
            lv_label_set_text(s_percent[0], "--");
            lv_label_set_text(s_pct, "--");
            lv_label_set_text(s_used[0], "--");
        }
    } else {
        ui_set_hidden(s_pct, true);
        ui_set_hidden(s_marker, true);
        for (int i = 0; i < rows; i++) {
            // Coding Plan 保持原版式：标题 + 右侧百分比 + 已用/总额 + 进度条
            lv_obj_set_pos(s_percent[i], 72, base + i * 42);
            lv_obj_set_width(s_percent[i], LV_SIZE_CONTENT);
            lv_obj_set_style_text_align(s_percent[i], LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_set_style_text_font(s_percent[i], &app_font_20, 0);
            lv_obj_set_pos(s_used[i], 126, base + i * 42 + 4);
            lv_obj_set_width(s_used[i], LV_SIZE_CONTENT);
            lv_obj_set_style_text_align(s_used[i], LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_set_style_text_font(s_used[i], &lv_font_montserrat_14, 0);
            lv_obj_set_width(s_bar[i], 196);

            bool valid = i < data->quota_count && data->quotas[i].valid;
            if (!valid) {
                lv_label_set_text(s_used[i], "--");
                lv_label_set_text(s_percent[i], "--");
                lv_bar_set_value(s_bar[i], 0, LV_ANIM_OFF);
                continue;
            }
            const bailian_quota_t *quota = &data->quotas[i];

            // 行名用接口推出来的窗口名（配网页不再提供自定义档名）
            if (quota->label[0]) {
                lv_label_set_text(s_name[i], quota->label);
            }

            uint32_t color = ui_level_color(quota->percent >= 90 ? 2 :
                                            quota->percent >= 70 ? 1 : 0);
            ui_label_printf(s_percent[i], "%d%%", quota->percent);
            lv_obj_set_style_text_color(s_percent[i], lv_color_hex(color), 0);
            lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(color), LV_PART_INDICATOR);
            lv_bar_set_value(s_bar[i], quota->percent, LV_ANIM_OFF);

            if (quota->total > 0) {
                // Coding Plan：接口给了绝对值，显示 已用/总额
                ui_label_printf(s_used[i], "%d/%d", quota->used, quota->total);
                lv_obj_set_style_text_color(s_used[i], lv_color_hex(C_MUTED), 0);
            } else if (quota->reset_s >= 0) {
                long remain = quota->reset_s - elapsed_s;
                if (remain < 0) remain = 0;
                format_remain(s_used[i], remain);
                lv_obj_set_style_text_color(s_used[i], lv_color_hex(C_CYAN), 0);
            } else {
                lv_label_set_text(s_used[i], "--");
                lv_obj_set_style_text_color(s_used[i], lv_color_hex(C_MUTED), 0);
            }
        }
    }

    const char *state = "真实用量";
    const char *chip = "LIVE";
    uint32_t color = C_GREEN;
    if (data->err == 0 && data->quota_count == 0) {
        state = "等待首次查询";
        chip = "WAIT";
        color = C_AMBER;
    } else if (data->err == 1) {
        state = "配置百炼 AK/SK";
        chip = "NO KEY";
        color = C_AMBER;
    } else if (data->err == 2) {
        state = "查询或鉴权失败";
        chip = "ERROR";
        color = C_RED;
    } else if (data->err == 3) {
        state = "等待网络对时";
        chip = "WAIT";
        color = C_AMBER;
    } else if (data->err == 4) {
        state = "响应格式异常";
        chip = "ERROR";
        color = C_RED;
    }
    lv_label_set_text(s_state, state);
    lv_obj_set_style_text_color(s_state, lv_color_hex(color), 0);
    // 状态 chip 的文字：配网页填了自定义标签就显示它，留空才显示 LIVE/WAIT 之类
    char tag[USAGE_BAILIAN_TAG_MAX];
    usage_store_get_bailian_tag(tag, sizeof(tag));
    lv_label_set_text(s_state_chip, tag[0] ? tag : chip);
    lv_obj_set_style_text_color(s_state_chip, lv_color_hex(color), 0);

    if (elapsed_s > 0) {
        ui_label_printf(s_elapsed, "%lds", elapsed_s);
    } else {
        lv_label_set_text(s_elapsed, "");
    }
}
