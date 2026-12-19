// main/ui_ark.c —— 火山方舟用量页实现
//
// 布局（页容器 240x262，深色底）：
//   大标题（门户可配；留空则显示所选套餐类型 Coding Plan / Agent Plan，宽度受限自动降字号）
//   + 火山方舟/套餐 chips（套餐 chip 宽度随内容自适应）
//   3 个窗口行：标题 + 右侧重置倒计时 + 进度条 + 百分比 + 三角位置标记
#include "ui_ark.h"
#include "ui_common.h"
#include "usage_store.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>

// 大标题止步于顶栏电池标签（右对齐 ~40px）之外
#define ARK_TITLE_W_MAX 180
// 套餐 chip 左缘 86，页宽 240，右侧留 10 → 自适应宽度上限
#define ARK_CHIP_X 86
#define ARK_CHIP_W_MAX 144

static lv_obj_t *s_title;
static lv_obj_t *s_plan_chip;
static char s_title_txt[USAGE_ARK_TITLE_MAX];
static char s_plan_last[ARK_PLAN_MAX];
static lv_obj_t *s_reset[ARK_WINDOWS];
static lv_obj_t *s_bar[ARK_WINDOWS];
static lv_obj_t *s_pct[ARK_WINDOWS];
static lv_obj_t *s_marker[ARK_WINDOWS];

static void set_title_font(const char *title);

// 第一行大字内容：固定显示配网页选的套餐类型（不再支持自定义标题）
static void ark_title_text(char *out, size_t len)
{
    char kind[USAGE_ARK_KIND_MAX];
    usage_store_get_ark_kind(kind, sizeof(kind));
    strlcpy(out, strcmp(kind, "agent") == 0 ? APP_ARK_TITLE_AGENT : APP_ARK_TITLE_CODING, len);
}

void ui_ark_build(lv_obj_t *p)
{
    static const char *const win_titles[ARK_WINDOWS] = {
        "近5小时用量", "近一周用量", "近一月用量"};
    static const lv_point_precise_t marker_points[] = {
        { 0, 6 }, { 4, 0 }, { 8, 6 }, { 0, 6 }};

    // 页面切换会销毁重建本页：标题重读 NVS（配网门户可能改过套餐类型/标题）
    ark_title_text(s_title_txt, sizeof(s_title_txt));
    s_plan_last[0] = '\0';

    s_title = ui_put_label(p, s_title_txt, 10, 0, &lv_font_montserrat_40, C_TEXT);
    lv_obj_set_width(s_title, ARK_TITLE_W_MAX);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);
    set_title_font(s_title_txt);

    ui_make_chip(p, "火山方舟", 10, 50, 68, C_CYAN);
    s_plan_chip = ui_make_chip(p, "--", ARK_CHIP_X, 50, 60, C_AMBER);
    lv_label_set_long_mode(s_plan_chip, LV_LABEL_LONG_DOT);

    for (int i = 0; i < ARK_WINDOWS; i++) {
        int y = 86 + i * 58;
        ui_put_label(p, win_titles[i], 10, y, &app_font_14, C_MUTED);
        s_reset[i] = ui_make_label(p, "--", &app_font_14, C_CYAN);
        lv_obj_align(s_reset[i], LV_ALIGN_TOP_RIGHT, -10, y);
        s_bar[i] = ui_make_bar(p, 10, y + 22, 148, 12, C_CYAN);
        s_pct[i] = ui_put_label(p, "--", 166, y + 21, &lv_font_montserrat_14, C_TEXT);
        s_marker[i] = lv_line_create(p);
        lv_line_set_points(s_marker[i], marker_points, 4);
        lv_obj_set_size(s_marker[i], 9, 7);
        lv_obj_set_style_line_width(s_marker[i], 2, 0);
        lv_obj_set_pos(s_marker[i], 6, y + 36);
    }
}

static void set_title_font(const char *title)
{
    // 选最大能放进宽度限制的字号；纯 ASCII 用 montserrat，中文用子集字库
    bool ascii = true;
    for (const char *q = title; *q; q++) {
        if ((unsigned char)*q >= 0x80) {
            ascii = false;
            break;
        }
    }
    const lv_font_t *cands[3];
    int n = 0;
    if (ascii) {
        cands[n++] = &lv_font_montserrat_40;
        cands[n++] = &lv_font_montserrat_28;
        cands[n++] = &lv_font_montserrat_20;
    } else {
        cands[n++] = &app_font_40;
        cands[n++] = &app_font_20;
    }
    const lv_font_t *font = cands[n - 1];
    for (int i = 0; i < n; i++) {
        lv_point_t size;
        lv_text_get_size(&size, title, cands[i], 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_EXPAND);
        if (size.x <= ARK_TITLE_W_MAX) {
            font = cands[i];
            break;
        }
    }
    // 在 chips 行上方的 ~46px 带内垂直居中
    int title_y = (46 - (int)font->line_height) / 2;
    if (title_y < 0) {
        title_y = 0;
    }
    lv_obj_set_style_text_font(s_title, font, 0);
    lv_obj_set_y(s_title, title_y);
    lv_label_set_text(s_title, title);
}

// 套餐 chip 宽度随内容自适应（缩小/放大）：文字宽 + 左右留白，封顶页面右缘。
// chip 框是文字 label 的父对象（ui_make_chip 返回 label）。
static void fit_plan_chip(const char *text)
{
    lv_point_t size;
    lv_text_get_size(&size, text, &app_font_14, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_EXPAND);
    int w = (int)size.x + 12;
    if (w < 36) {
        w = 36;
    }
    if (w > ARK_CHIP_W_MAX) {
        w = ARK_CHIP_W_MAX;
    }
    lv_obj_set_width(lv_obj_get_parent(s_plan_chip), w);
}

static void format_reset(lv_obj_t *lbl, long remain)
{
    if (remain >= 86400) {
        ui_label_printf(lbl, "%ldd%ldh后重置", remain / 86400,
                        (remain % 86400) / 3600);
    } else if (remain >= 3600) {
        ui_label_printf(lbl, "%ldh%ldm后重置", remain / 3600, (remain % 3600) / 60);
    } else {
        ui_label_printf(lbl, "%ldm后重置", remain / 60);
    }
}

void ui_ark_render(const ark_data_t *d, long elapsed_s)
{
    bool ok = d->valid && d->err == 0;

    // 配网页可能改了套餐类型或标题，不重建页面也要生效
    char title[USAGE_ARK_TITLE_MAX];
    ark_title_text(title, sizeof(title));
    if (strcmp(title, s_title_txt) != 0) {
        strlcpy(s_title_txt, title, sizeof(s_title_txt));
        lv_label_set_text(s_title, s_title_txt);
        set_title_font(s_title_txt);
    }

    const char *plan = d->plan[0] ? d->plan : "--";
    if (strcmp(plan, s_plan_last) != 0) {
        strlcpy(s_plan_last, plan, sizeof(s_plan_last));
        lv_label_set_text(s_plan_chip, plan);
        fit_plan_chip(plan);
    }

    for (int i = 0; i < ARK_WINDOWS; i++) {
        bool has = ok && d->has_win[i] && d->quota[i] > 0.0f;
        if (has) {
            float pct = d->used[i] * 100.0f / d->quota[i];
            int v = ui_clamp100(pct);
            int y = 86 + i * 58;
            lv_bar_set_value(s_bar[i], v, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(s_bar[i],
                                      lv_color_hex(ui_level_color(pct)),
                                      LV_PART_INDICATOR);
            ui_label_printf(s_pct[i], "%.2f%%", (double)pct);
            lv_obj_set_style_line_color(s_marker[i],
                                        lv_color_hex(ui_level_color(pct)), 0);
            lv_obj_set_pos(s_marker[i], 10 + (v * 148) / 100 - 4, y + 36);
            lv_obj_set_hidden(s_marker[i], false);
            long remain = d->reset_s[i] >= 0 ? d->reset_s[i] - elapsed_s : -1;
            if (remain >= 0) {
                format_reset(s_reset[i], remain);
            } else {
                lv_label_set_text(s_reset[i], "--");
            }
        } else {
            lv_bar_set_value(s_bar[i], 0, LV_ANIM_OFF);
            lv_label_set_text(s_pct[i], "--");
            lv_label_set_text(s_reset[i], "--");
            lv_obj_set_hidden(s_marker[i], true);
        }
    }
}
