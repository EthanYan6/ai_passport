// main/ui_zcode.c —— zcode 用量页实现
//
// 两种形态：
//   数据形态：大标题 + 智谱/套餐 chips + 3 行。quota 通道为近5小时/每周/
//     MCP 月度窗口；Start Plan 余额通道行标题换成模型名（GLM-5.3 等），
//     行内数字为 used/total 单位数。每行显示重置倒计时、进度条、三角位置
//     标记和右侧两位小数百分比。
//   登录形态：会话令牌缺失/过期时显示扫码登录二维码（ZCode 设备登录流），
//     手机扫码确认后轮询自动完成并回到数据形态。
#include "ui_zcode.h"
#include "ui_common.h"
#include "qrcodegen.h"

#include "esp_log.h"
#include <string.h>

static const char *TAG = "ui_zcode";

#define ZCODE_TITLE_W_MAX 180
#define ZCODE_QR_CARD_S 170
#define ZCODE_QR_VERSION_MAX 10   // authorize_url ~139 字符，v8 足够，留余量

static lv_obj_t *s_title;
static lv_obj_t *s_level_chip;
static lv_obj_t *s_reset[ZCODE_ROWS];
static lv_obj_t *s_bar[ZCODE_ROWS];
static lv_obj_t *s_pct[ZCODE_ROWS];
static lv_obj_t *s_marker[ZCODE_ROWS];
static lv_obj_t *s_row_title[ZCODE_ROWS];
static char s_row_title_txt[ZCODE_ROWS][ZCODE_LABEL_MAX];
static char s_level_txt[ZCODE_LEVEL_MAX];

// 登录形态
static lv_obj_t *s_login_card;
static lv_obj_t *s_login_canvas;
static lv_obj_t *s_login_status;
static uint8_t s_login_qr[qrcodegen_BUFFER_LEN_FOR_VERSION(ZCODE_QR_VERSION_MAX)];
static uint8_t s_login_tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(ZCODE_QR_VERSION_MAX)];
static int s_login_qr_size;
static char s_login_url_last[ZCODE_LOGIN_URL_MAX];

// 数据形态可见对象清单（登录形态整体隐藏）：chips 2 + 每行 5 对象 × 3 行
static lv_obj_t *s_data_objs[20];
static int s_data_obj_n;

static void data_visible(bool show)
{
    for (int i = 0; i < s_data_obj_n; i++) {
        if (show) {
            lv_obj_clear_flag(s_data_objs[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_data_objs[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_login_status) {
        if (show) {
            lv_obj_add_flag(s_login_status, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(s_login_status, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_login_card) {
        if (show) {
            lv_obj_add_flag(s_login_card, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(s_login_card, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void login_qr_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (s_login_qr_size <= 0) return;

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    int w = a.x2 - a.x1 + 1;
    int h = a.y2 - a.y1 + 1;

    const int quiet = 2;   // 静区 2 模块
    int scale = w / (s_login_qr_size + quiet * 2);
    if (scale < 2) scale = 2;
    int total = (s_login_qr_size + quiet * 2) * scale;
    int ox = a.x1 + (w - total) / 2;
    int oy = a.y1 + (h - total) / 2;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(0x1A1A1A);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = 0;

    lv_area_t cell;
    for (int y = 0; y < s_login_qr_size; y++) {
        for (int x = 0; x < s_login_qr_size; x++) {
            if (!qrcodegen_getModule(s_login_qr, x, y)) continue;
            cell.x1 = ox + (x + quiet) * scale;
            cell.y1 = oy + (y + quiet) * scale;
            cell.x2 = cell.x1 + scale - 1;
            cell.y2 = cell.y1 + scale - 1;
            lv_draw_rect(layer, &dsc, &cell);
        }
    }
}

void ui_zcode_build(lv_obj_t *p)
{
    static const char *const row_titles[ZCODE_ROWS] = {
        "近5小时用量", "每周用量", "MCP 月度"};
    static const lv_point_precise_t marker_points[] = {
        { 0, 6 }, { 4, 0 }, { 8, 6 }, { 0, 6 }};

    s_data_obj_n = 0;

    // 页面切换会销毁重建本页：清零跨重建的文本/二维码缓存，
    // 否则渲染层的"内容没变就跳过更新"会让新控件停留在占位文本
    s_level_txt[0] = '\0';
    s_login_url_last[0] = '\0';
    s_login_qr_size = 0;

    s_title = ui_put_label(p, "GLM Coding", 10, 0, &lv_font_montserrat_40, C_TEXT);
    lv_obj_set_width(s_title, ZCODE_TITLE_W_MAX);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);

    // ui_make_chip 返回的是内部文字 label；入清单时取其父对象（chip 框），
    // 否则隐藏时只消失文字、边框仍在
    lv_obj_t *chip = ui_make_chip(p, "智谱", 10, 50, 56, C_CYAN);
    s_data_objs[s_data_obj_n++] = lv_obj_get_parent(chip);
    // 宽度容纳 "ZCode Start Plan"（~128px），避免换行被 chip 高度裁切
    s_level_chip = ui_make_chip(p, "--", 74, 50, 150, C_AMBER);
    lv_label_set_long_mode(s_level_chip, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_level_chip, 148);
    s_data_objs[s_data_obj_n++] = lv_obj_get_parent(s_level_chip);

    for (int i = 0; i < ZCODE_ROWS; i++) {
        int y = 86 + i * 58;
        s_row_title[i] = ui_put_label(p, row_titles[i], 10, y, &app_font_14, C_MUTED);
        strlcpy(s_row_title_txt[i], row_titles[i], sizeof(s_row_title_txt[i]));
        s_reset[i] = ui_make_label(p, "--", &app_font_14, C_CYAN);
        lv_obj_align(s_reset[i], LV_ALIGN_TOP_RIGHT, -10, y);
        s_bar[i] = ui_make_bar(p, 10, y + 22, 148, 12, C_CYAN);
        s_pct[i] = ui_put_label(p, "--", 166, y + 21, &lv_font_montserrat_14, C_TEXT);
        s_marker[i] = lv_line_create(p);
        lv_line_set_points(s_marker[i], marker_points, 4);
        lv_obj_set_size(s_marker[i], 9, 7);
        lv_obj_set_style_line_width(s_marker[i], 2, 0);
        lv_obj_set_pos(s_marker[i], 6, y + 36);
        s_data_objs[s_data_obj_n++] = s_row_title[i];
        s_data_objs[s_data_obj_n++] = s_reset[i];
        s_data_objs[s_data_obj_n++] = s_bar[i];
        s_data_objs[s_data_obj_n++] = s_pct[i];
        s_data_objs[s_data_obj_n++] = s_marker[i];
    }

    // 登录形态：白底二维码卡 + 状态行，构建时隐藏
    s_login_card = lv_obj_create(p);
    lv_obj_set_size(s_login_card, ZCODE_QR_CARD_S, ZCODE_QR_CARD_S);
    lv_obj_set_pos(s_login_card, 35, 48);
    lv_obj_set_style_bg_color(s_login_card, lv_color_hex(0xF4F0E6), 0);
    lv_obj_set_style_bg_opa(s_login_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_login_card, 0, 0);
    lv_obj_set_style_radius(s_login_card, 8, 0);
    lv_obj_set_style_pad_all(s_login_card, 0, 0);
    lv_obj_clear_flag(s_login_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_login_card, LV_OBJ_FLAG_CLICKABLE);

    s_login_canvas = lv_obj_create(s_login_card);
    lv_obj_remove_style_all(s_login_canvas);
    lv_obj_set_pos(s_login_canvas, 0, 0);
    lv_obj_set_size(s_login_canvas, ZCODE_QR_CARD_S, ZCODE_QR_CARD_S);
    lv_obj_add_event_cb(s_login_canvas, login_qr_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    s_login_status = ui_put_label(p, "", 0, 226, &app_font_14, C_TEXT);
    lv_obj_set_width(s_login_status, 240);
    lv_obj_set_style_text_align(s_login_status, LV_TEXT_ALIGN_CENTER, 0);

    s_login_qr_size = 0;
    s_login_url_last[0] = '\0';
    lv_obj_add_flag(s_login_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_login_status, LV_OBJ_FLAG_HIDDEN);
}

// 与火山页相同的标题自适应字号
static void set_title_font(const char *title)
{
    const lv_font_t *cands[3];
    int n = 0;
    cands[n++] = &lv_font_montserrat_40;
    cands[n++] = &lv_font_montserrat_28;
    cands[n++] = &lv_font_montserrat_20;
    const lv_font_t *font = cands[n - 1];
    for (int i = 0; i < n; i++) {
        lv_point_t size;
        lv_text_get_size(&size, title, cands[i], 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_EXPAND);
        if (size.x <= ZCODE_TITLE_W_MAX) {
            font = cands[i];
            break;
        }
    }
    int title_y = (46 - (int)font->line_height) / 2;
    if (title_y < 0) {
        title_y = 0;
    }
    lv_obj_set_style_text_font(s_title, font, 0);
    lv_obj_set_y(s_title, title_y);
    lv_label_set_text(s_title, title);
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

// 数据形态：窗口/模型桶渲染
void ui_zcode_render(const zcode_data_t *d, long elapsed_s)
{
    bool ok = d->valid && d->err == 0;

    set_title_font("GLM Coding");

    const char *level = d->level[0] ? d->level : "--";
    if (strcmp(level, s_level_txt) != 0) {
        strlcpy(s_level_txt, level, sizeof(s_level_txt));
        lv_label_set_text(s_level_chip, level);
    }

    for (int i = 0; i < ZCODE_ROWS; i++) {
        // 行标题：balance 模式为模型名，quota 模式保持默认
        const char *want = d->row_label[i][0] ? d->row_label[i] : s_row_title_txt[i];
        if (strcmp(want, lv_label_get_text(s_row_title[i])) != 0) {
            lv_label_set_text(s_row_title[i], want);
        }

        if (ok && d->has_row[i]) {
            float pct = d->pct[i];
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
            } else if (d->cur[i] >= 0 && d->total[i] > 0) {
                // 无重置时间时展示单位数（Start Plan 的 token 桶）
                ui_label_printf(s_reset[i], "%ld/%ld", d->cur[i], d->total[i]);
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

    data_visible(true);
}

// 登录形态：二维码 + 状态行（url 变化时才重新编码）
void ui_zcode_render_login(const char *url, const char *status)
{
    set_title_font("GLM Coding");
    data_visible(false);

    if (url && url[0] && strcmp(url, s_login_url_last) != 0) {
        bool ok = qrcodegen_encodeText(url, s_login_tmp, s_login_qr,
                                       qrcodegen_Ecc_LOW,
                                       qrcodegen_VERSION_MIN,
                                       ZCODE_QR_VERSION_MAX,
                                       qrcodegen_Mask_AUTO, true);
        s_login_qr_size = ok ? (int)qrcodegen_getSize(s_login_qr) : 0;
        if (!ok) {
            ESP_LOGE(TAG, "QR encode failed (url %u chars)",
                     (unsigned)strlen(url));
        }
        strlcpy(s_login_url_last, url, sizeof(s_login_url_last));
        lv_obj_invalidate(s_login_canvas);
    }
    if (status && strcmp(status, lv_label_get_text(s_login_status)) != 0) {
        lv_label_set_text(s_login_status, status);
    }
    lv_obj_clear_flag(s_login_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_login_status, LV_OBJ_FLAG_HIDDEN);
}
