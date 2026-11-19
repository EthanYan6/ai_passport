// main/ui_zcode.h —— zcode（智谱 GLM Coding Plan / ZCode Start Plan）用量页
#pragma once

#include "lvgl.h"
#include "zcode_client.h"

void ui_zcode_build(lv_obj_t *parent);
// elapsed_s：数据获取至今的秒数（用于重置倒计时递减）
void ui_zcode_render(const zcode_data_t *d, long elapsed_s);
// 登录形态：二维码（url）+ 状态行；url 变化时重新编码
void ui_zcode_render_login(const char *url, const char *status);
