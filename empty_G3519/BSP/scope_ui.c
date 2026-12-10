/**
 * @file    scope_ui.c
 * @brief   示波器 UI 绘制实现 (经典荧光示波器风 - 黑底黄波形 + 暗灰网格)
 * @note    布局 (800x480):
 *            顶部参数栏  [ 0,   0] ~ [800,  32]  (32px)
 *            左电压刻度 [ 0,  32] ~ [ 40, 400]  (40px 宽)
 *            波形区     [40,  32] ~ [640, 400]  (600x368, 10x8 网格, 每格 60x46)
 *            右测量面板 [640, 32] ~ [800, 400]  (160px 宽)
 *            底部状态栏 [ 0, 400] ~ [800, 480]  (80px, 4 触摸区)
 */

#include "scope_ui.h"
#include "measurement.h"
#include "ciallo_img.h"
#include <stdio.h>
#include <string.h>

/* 前向声明: adc_scope 触发模式查询 (避免循环包含) */
extern uint8_t adc_scope_get_trigger_mode(void);

/* ========== 辅助: 获取枚举的显示字符串 ========== */

const char *scope_range_str(scope_range_t r)
{
    static const char *str[] = {"0.1x", "2x", "100x"};
    if (r >= SCOPE_RANGE_MAX) return "?";
    return str[r];
}

const char *scope_wave_str(scope_wave_t w)
{
    static const char *str[] = {"Sine", "Square", "Triangle"};
    if (w >= SCOPE_WAVE_MAX) return "?";
    return str[w];
}

const char *scope_timebase_str(scope_timebase_t t)
{
    static const char *str[] = {"100ns", "2us", "20us", "100us", "1ms", "5ms", "10ms", "20ms"};
    if (t >= SCOPE_TIMEBASE_MAX) return "?";
    return str[t];
}

const char *scope_coupling_str(scope_coupling_t c)
{
    static const char *str[] = {"DC", "AC", "GND"};
    if (c > SCOPE_COUPLING_GND) return "?";
    return str[c];
}

const char *scope_trigger_str(scope_trigger_mode_t t)
{
    static const char *str[] = {"Auto", "Norm", "Single"};
    if (t > SCOPE_TRIGGER_SINGLE) return "?";
    return str[t];
}

/* ========== 网格绘制 (仅在波形区 40~639, 32~399 内) ========== */

void scope_ui_draw_grid(void)
{
    uint16_t i;
    uint16_t x, y;

    /* 主网格线 (中灰, 10列×8行) */
    POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
    for (i = 0; i <= SCOPE_GRID_COLS; i++) {
        x = SCOPE_WAVE_AREA_X0 + i * SCOPE_GRID_CELL_W;
        LCD_DrawLine(x, SCOPE_WAVE_AREA_Y0, x, SCOPE_WAVE_AREA_Y1);
    }
    for (i = 0; i <= SCOPE_GRID_ROWS; i++) {
        y = SCOPE_WAVE_AREA_Y0 + i * SCOPE_GRID_CELL_H;
        LCD_DrawLine(SCOPE_WAVE_AREA_X0, y, SCOPE_WAVE_AREA_X1, y);
    }

    /* 次网格线 (暗灰, 每主格内 1 条中线) */
    POINT_COLOR = SCOPE_COLOR_GRID_MINOR;
    for (i = 0; i < SCOPE_GRID_COLS; i++) {
        x = SCOPE_WAVE_AREA_X0 + i * SCOPE_GRID_CELL_W + SCOPE_GRID_CELL_W / 2;
        LCD_DrawLine(x, SCOPE_WAVE_AREA_Y0, x, SCOPE_WAVE_AREA_Y1);
    }
    for (i = 0; i < SCOPE_GRID_ROWS; i++) {
        y = SCOPE_WAVE_AREA_Y0 + i * SCOPE_GRID_CELL_H + SCOPE_GRID_CELL_H / 2;
        LCD_DrawLine(SCOPE_WAVE_AREA_X0, y, SCOPE_WAVE_AREA_X1, y);
    }

    /* 中心十字线 (白色加粗, 画 3 条平行线模拟) */
    POINT_COLOR = SCOPE_COLOR_GRID_CENTER;
    /* 垂直中心线 x = SCOPE_WAVE_CENTER_X (340) */
    LCD_DrawLine(SCOPE_WAVE_CENTER_X - 1, SCOPE_WAVE_AREA_Y0, SCOPE_WAVE_CENTER_X - 1, SCOPE_WAVE_AREA_Y1);
    LCD_DrawLine(SCOPE_WAVE_CENTER_X,     SCOPE_WAVE_AREA_Y0, SCOPE_WAVE_CENTER_X,     SCOPE_WAVE_AREA_Y1);
    LCD_DrawLine(SCOPE_WAVE_CENTER_X + 1, SCOPE_WAVE_AREA_Y0, SCOPE_WAVE_CENTER_X + 1, SCOPE_WAVE_AREA_Y1);
    /* 水平中心线 y = SCOPE_WAVE_CENTER_Y (216) */
    LCD_DrawLine(SCOPE_WAVE_AREA_X0, SCOPE_WAVE_CENTER_Y - 1, SCOPE_WAVE_AREA_X1, SCOPE_WAVE_CENTER_Y - 1);
    LCD_DrawLine(SCOPE_WAVE_AREA_X0, SCOPE_WAVE_CENTER_Y,     SCOPE_WAVE_AREA_X1, SCOPE_WAVE_CENTER_Y);
    LCD_DrawLine(SCOPE_WAVE_AREA_X0, SCOPE_WAVE_CENTER_Y + 1, SCOPE_WAVE_AREA_X1, SCOPE_WAVE_CENTER_Y + 1);
}

/* ========== 擦除波形区 (保留左刻度区/右面板) ========== */

void scope_ui_clear_waveform(void)
{
    LCD_Fill(SCOPE_WAVE_AREA_X0, SCOPE_WAVE_AREA_Y0,
             SCOPE_WAVE_AREA_X1, SCOPE_WAVE_AREA_Y1, SCOPE_COLOR_BG);
}

/* ========== 波形绘制 (增量刷新: 擦除上一帧轨迹 + 画新帧) ==========
 * 性能优化: 网格只在 scope_ui_init() 画一次, 波形刷新时不重画网格.
 *           每帧只擦除上一帧波形的线段轨迹 (用背景色重画), 再画新帧.
 *           X 坐标映射到波形区 [40, 640), 共 600px.
 */
static uint16_t s_prev_y[SCOPE_SAMPLE_COUNT];
static uint8_t  s_has_prev = 0;

void scope_ui_draw_waveform(uint16_t *samples, uint16_t count)
{
    uint16_t i;
    uint16_t x0, y0, x1, y1;
    static uint16_t cur_y[SCOPE_SAMPLE_COUNT];  /* static: 1024×2=2KB, 避免栈溢出 */

    if (count == 0 || samples == NULL) return;

    /* 1. 计算当前帧每个采样点的 (x, y) */
    for (i = 0; i < count; i++) {
        /* X: 均匀分布在波形区 [X0, X1] */
        x1 = SCOPE_WAVE_AREA_X0 + (uint16_t)(i * SCOPE_WAVE_AREA_W / count);
        /* Y: 0~255 映射到 [Y1, Y0] (倒置, ADC=255 在最上方) */
        y1 = SCOPE_WAVE_AREA_Y1 - (uint16_t)(samples[i] * SCOPE_WAVE_AREA_H / 256);
        if (y1 < SCOPE_WAVE_AREA_Y0) y1 = SCOPE_WAVE_AREA_Y0;
        if (y1 > SCOPE_WAVE_AREA_Y1) y1 = SCOPE_WAVE_AREA_Y1;
        cur_y[i] = y1;
    }

    /* 2. 擦除上一帧轨迹 (用背景色重画) */
    if (s_has_prev) {
        POINT_COLOR = SCOPE_COLOR_BG;
        x0 = SCOPE_WAVE_AREA_X0;
        y0 = s_prev_y[0];
        for (i = 1; i < count; i++) {
            x1 = SCOPE_WAVE_AREA_X0 + (uint16_t)(i * SCOPE_WAVE_AREA_W / count);
            y1 = s_prev_y[i];
            LCD_DrawLine(x0, y0, x1, y1);
            x0 = x1;
            y0 = y1;
        }
    }

    /* 3. 画当前帧波形 (亮荧光黄) */
    POINT_COLOR = SCOPE_COLOR_WAVE;
    x0 = SCOPE_WAVE_AREA_X0;
    y0 = cur_y[0];
    for (i = 1; i < count; i++) {
        x1 = SCOPE_WAVE_AREA_X0 + (uint16_t)(i * SCOPE_WAVE_AREA_W / count);
        y1 = cur_y[i];
        LCD_DrawLine(x0, y0, x1, y1);
        x0 = x1;
        y0 = y1;
    }

    /* 4. 保存当前帧 y 坐标 */
    for (i = 0; i < count; i++) {
        s_prev_y[i] = cur_y[i];
    }
    s_has_prev = 1;
}

void scope_ui_reset_waveform(void)
{
    s_has_prev = 0;
}

/* ========== 左侧电压刻度 (40px 宽, 8 行) ==========
 * 中心 (第4行底) = 0V, 顶部 = +4×Vdiv, 底部 = -4×Vdiv
 * 每行标注一个电压值 (12 号字, 4 字符宽度)
 */
void scope_ui_draw_voltage_scale(scope_range_t range)
{
    uint8_t  i;
    float    vdiv = scope_get_vdiv(range);
    float    v;
    char     buf[12];
    uint16_t y;

    /* 清除左刻度区 */
    LCD_Fill(0, SCOPE_WAVE_AREA_Y0,
             SCOPE_VOLT_SCALE_W - 1, SCOPE_WAVE_AREA_Y1, SCOPE_COLOR_BG);

    BACK_COLOR = SCOPE_COLOR_BG;
    POINT_COLOR = SCOPE_COLOR_TEXT;

    /* 9 个刻度 (8 行 = 9 条线), 从顶 +4Vdiv 到底 -4Vdiv */
    for (i = 0; i <= SCOPE_GRID_ROWS; i++) {
        v = (4.0f - (float)i) * vdiv;   /* i=0 → +4Vdiv, i=4 → 0, i=8 → -4Vdiv */
        y = SCOPE_WAVE_AREA_Y0 + i * SCOPE_GRID_CELL_H - 6;  /* 文字垂直居中 */

        if (v >= 0) {
            snprintf(buf, sizeof(buf), "+%.1f", v);
        } else {
            snprintf(buf, sizeof(buf), "%.1f", v);
        }
        LCD_ShowString(2, y, 38, 12, 12, (uint8_t *)buf);
    }
}

/* ========== 波形区底部时间刻度 (10 列) ==========
 * 中心 (第5列底) = 0, 左端 = -5×tdiv, 右端 = +5×tdiv
 * 每列标注一个时间值 (ms 或 s)
 */
void scope_ui_draw_time_scale(scope_timebase_t tb)
{
    uint8_t  i;
    float    tdiv = scope_get_tdiv_ms(tb);
    float    t;
    char     buf[12];
    uint16_t x;

    BACK_COLOR = SCOPE_COLOR_BG;
    POINT_COLOR = SCOPE_COLOR_TEXT;

    /* 11 个刻度 (10 列 = 11 条线) */
    for (i = 0; i <= SCOPE_GRID_COLS; i++) {
        t = ((float)i - 5.0f) * tdiv;   /* i=0 → -5tdiv, i=5 → 0, i=10 → +5tdiv */
        x = SCOPE_WAVE_AREA_X0 + i * SCOPE_GRID_CELL_W - 12;  /* 文字水平居中 */

        if (t >= 1.0f) {
            snprintf(buf, sizeof(buf), "%.0fm", t);
        } else if (t > -1.0f && t < 0.0f) {
            snprintf(buf, sizeof(buf), "%.0fm", t);
        } else if (t == 0.0f) {
            snprintf(buf, sizeof(buf), "0");
        } else {
            snprintf(buf, sizeof(buf), "%.0fm", t);
        }
        /* 画在波形区底部内边缘 (Y1-12) */
        LCD_ShowString(x, SCOPE_WAVE_AREA_Y1 - 12, 24, 12, 12, (uint8_t *)buf);
    }
}

/* ========== 触发电平线 + 触发位置线 (虚线) ==========
 * trig_level_v: 触发电平电压值 (V), 0 = 中心
 * range: 当前量程, 用于电压→Y 换算
 * 触发位置线: 默认在波形区中心 (X = SCOPE_WAVE_CENTER_X)
 */
void scope_ui_draw_trigger_lines(float trig_level_v, scope_range_t range)
{
    float    vdiv = scope_get_vdiv(range);
    int16_t  dy;          /* 相对中心的像素偏移 (向下为正) */
    uint16_t y_trig;
    uint16_t x;

    /* 电压 → Y 偏移: 半屏 4 格 = 4×Vdiv V, 半屏像素 = H/2 */
    dy = (int16_t)(-trig_level_v * (SCOPE_WAVE_AREA_H / 2) / (4.0f * vdiv));
    y_trig = SCOPE_WAVE_CENTER_Y + dy;
    if (y_trig < SCOPE_WAVE_AREA_Y0) y_trig = SCOPE_WAVE_AREA_Y0;
    if (y_trig > SCOPE_WAVE_AREA_Y1) y_trig = SCOPE_WAVE_AREA_Y1;

    POINT_COLOR = SCOPE_COLOR_TRIGGER;   /* 红色虚线 */

    /* 横向触发电平虚线 (每 8px 一段, 间隔 4px) */
    for (x = SCOPE_WAVE_AREA_X0; x < SCOPE_WAVE_AREA_X1; x += 12) {
        LCD_DrawLine(x, y_trig, x + 8, y_trig);
    }

    /* 纵向触发位置虚线 (在中心) */
    {
        uint16_t y;
        for (y = SCOPE_WAVE_AREA_Y0; y < SCOPE_WAVE_AREA_Y1; y += 12) {
            LCD_DrawLine(SCOPE_WAVE_CENTER_X, y, SCOPE_WAVE_CENTER_X, y + 8);
        }
    }
}

/* ========== 右侧测量值面板 (160px 宽) ========== */

void scope_ui_draw_measure_panel(const scope_measure_t *m)
{
    char buf[24];
    uint16_t panel_x = LCD_WIDTH - SCOPE_MEASURE_PANEL_W;   /* 640 */
    uint16_t y;
    uint16_t line_h = 24;
    uint8_t  i;

    /* 清除面板区 */
    LCD_Fill(panel_x, SCOPE_WAVE_AREA_Y0,
             LCD_WIDTH - 1, SCOPE_WAVE_AREA_Y1, SCOPE_COLOR_BG);

    /* 左侧分隔线 */
    POINT_COLOR = SCOPE_COLOR_BORDER;
    LCD_DrawLine(panel_x, SCOPE_WAVE_AREA_Y0, panel_x, SCOPE_WAVE_AREA_Y1);

    BACK_COLOR = SCOPE_COLOR_BG;

    /* 标题 */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(panel_x + 8, SCOPE_WAVE_AREA_Y0 + 4, 144, 16, 16, (uint8_t *)"Measure");

    if (m == NULL) return;

    y = SCOPE_WAVE_AREA_Y0 + 28;

    /* Vpp */
    POINT_COLOR = SCOPE_COLOR_TEXT;
    snprintf(buf, sizeof(buf), "Vpp: %.3fV", m->vpp);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Vmax */
    snprintf(buf, sizeof(buf), "Vmax:%.3fV", m->vmax);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Vmin */
    snprintf(buf, sizeof(buf), "Vmin:%.3fV", m->vmin);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Vavg */
    snprintf(buf, sizeof(buf), "Vavg:%.3fV", m->vavg);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Vrms */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    snprintf(buf, sizeof(buf), "Vrms:%.3fV", m->vrms);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Freq */
    POINT_COLOR = SCOPE_COLOR_TEXT;
    if (m->freq >= 1000) {
        snprintf(buf, sizeof(buf), "F:%.2fkHz", m->freq / 1000.0f);
    } else {
        snprintf(buf, sizeof(buf), "F:%luHz", (unsigned long)m->freq);
    }
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Period */
    snprintf(buf, sizeof(buf), "T:%.2fms", m->period);
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf); y += line_h;

    /* Duty */
    if (m->duty > 0) {
        snprintf(buf, sizeof(buf), "Duty:%.1f%%", m->duty);
    } else {
        snprintf(buf, sizeof(buf), "Duty:--");
    }
    LCD_ShowString(panel_x + 8, y, 144, 16, 16, (uint8_t *)buf);

    /* 底部空余区域显示 ciallo 图片 (150x150, 居中) */
    /* 测量值占用到 y≈244, 空余区 y=245~399 (155px), x=640~799 (160px) */
    /* 图片居中: x = 640 + (160-150)/2 = 645, y = 245 + (155-150)/2 = 247 */
    LCD_ShowImage(panel_x + 5, SCOPE_WAVE_AREA_Y0 + 215,
                  CIALLO_IMG_W, CIALLO_IMG_H, ciallo_img);
}

/* ========== 顶部参数栏 (增强版, 6 参数) ========== */

void scope_ui_draw_top_bar(scope_range_t range, scope_timebase_t tb,
                           const scope_measure_t *m, scope_state_t state,
                           scope_coupling_t coupling, scope_trigger_mode_t trig)
{
    char buf[40];

    /* 清除顶部栏 */
    LCD_Fill(0, 0, LCD_WIDTH - 1, SCOPE_TOP_BAR_H - 1, SCOPE_COLOR_BG);

    /* 底部分隔线 */
    POINT_COLOR = SCOPE_COLOR_BORDER;
    LCD_DrawLine(0, SCOPE_TOP_BAR_H - 1, LCD_WIDTH - 1, SCOPE_TOP_BAR_H - 1);

    BACK_COLOR = SCOPE_COLOR_BG;

    /* 通道指示 (黄色) */
    POINT_COLOR = SCOPE_COLOR_CH_INDICATOR;
    LCD_ShowString(4, 4, 40, 24, 24, (uint8_t *)"CH1");

    /* 运行/暂停状态 */
    if (state == SCOPE_STATE_RUN) {
        POINT_COLOR = SCOPE_COLOR_RUN;
        LCD_ShowString(48, 4, 48, 24, 24, (uint8_t *)"RUN");
    } else {
        POINT_COLOR = SCOPE_COLOR_STOP;
        LCD_ShowString(48, 4, 56, 24, 24, (uint8_t *)"STOP");
    }

    /* 耦合方式 */
    POINT_COLOR = SCOPE_COLOR_TEXT;
    snprintf(buf, sizeof(buf), "Cpl:%s", scope_coupling_str(coupling));
    LCD_ShowString(110, 4, 70, 24, 24, (uint8_t *)buf);

    /* 触发模式 */
    snprintf(buf, sizeof(buf), "Trg:%s", scope_trigger_str(trig));
    LCD_ShowString(184, 4, 90, 24, 24, (uint8_t *)buf);

    /* 量程 */
    snprintf(buf, sizeof(buf), "Rng:%s", scope_range_str(range));
    LCD_ShowString(280, 4, 80, 24, 24, (uint8_t *)buf);

    /* 时基 */
    snprintf(buf, sizeof(buf), "t/d:%s", scope_timebase_str(tb));
    LCD_ShowString(364, 4, 80, 24, 24, (uint8_t *)buf);

    /* 频率 (高亮黄) */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    if (m && m->freq >= 1000) {
        snprintf(buf, sizeof(buf), "F:%.2fkHz", m->freq / 1000.0f);
    } else if (m) {
        snprintf(buf, sizeof(buf), "F:%luHz", (unsigned long)m->freq);
    } else {
        snprintf(buf, sizeof(buf), "F:--");
    }
    LCD_ShowString(450, 4, 110, 24, 24, (uint8_t *)buf);

    /* Vpp */
    POINT_COLOR = SCOPE_COLOR_TEXT;
    if (m) {
        snprintf(buf, sizeof(buf), "Vpp:%.2fV", m->vpp);
    } else {
        snprintf(buf, sizeof(buf), "Vpp:--");
    }
    LCD_ShowString(566, 4, 100, 24, 24, (uint8_t *)buf);

    /* 触发源指示 (EVT=外部PA28触发, SW=软件回退) */
    POINT_COLOR = SCOPE_COLOR_TEXT;
    {
        uint8_t trg = adc_scope_get_trigger_mode();
        LCD_ShowString(672, 4, 72, 24, 16, (uint8_t *)(trg ? "TRG:EVT" : "TRG:SW"));
    }

    /* 版本号 */
    LCD_ShowString(760, 4, 40, 24, 12, (uint8_t *)"v1");
}

/* ========== 底部状态栏 (6 触摸区: AUTO/Range/Wave/Time/Run/ADCSrc) ========== */

void scope_ui_draw_bottom_bar(scope_wave_t wave, scope_state_t state,
                              scope_menu_item_t selected, scope_range_t range,
                              scope_timebase_t tb)
{
    extern uint8_t g_scope_mode;   /* 定义于 scope_main.c */
    extern uint8_t g_ext_adc_mode; /* 定义于 ext_adc.c: 0=RT, 1=EQ */
    uint16_t bar_y = LCD_HEIGHT - SCOPE_BOTTOM_BAR_H;
    uint16_t i;
    /* 6 个区的 X 边界 (左闭右开), 800/6 ≈ 133px */
    static const uint16_t zone_x[SCOPE_MENU_MAX + 1] = {0, 133, 267, 400, 533, 667, 800};
    /* 6 个区的标题文字 */
    static const char *const titles[SCOPE_MENU_MAX] = {
        "AUTO", "Range", "Wave", "Time", "RunStop", "ADCSrc"
    };

    /* 清除底部栏 */
    LCD_Fill(0, bar_y, LCD_WIDTH - 1, LCD_HEIGHT - 1, SCOPE_COLOR_BG);

    /* 顶部分隔线 */
    POINT_COLOR = SCOPE_COLOR_BORDER;
    LCD_DrawLine(0, bar_y, LCD_WIDTH - 1, bar_y);

    BACK_COLOR = SCOPE_COLOR_BG;

    /* 区块分隔线 */
    POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
    for (i = 1; i < SCOPE_MENU_MAX; i++) {
        LCD_DrawLine(zone_x[i], bar_y, zone_x[i], LCD_HEIGHT - 1);
    }

    /* 逐区绘制: 选中项高亮 (黄色边框 + 白字 + 显示当前值),
     *          未选中项灰色文字 + <-> 提示 */
    for (i = 0; i < SCOPE_MENU_MAX; i++) {
        uint16_t x0 = zone_x[i];
        uint16_t x1 = zone_x[i + 1] - 1;
        uint8_t  is_selected = (i == selected);

        /* 选中项画黄色边框 (2px 矩形, 突出当前焦点) */
        if (is_selected) {
            POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
            LCD_DrawRectangle(x0 + 2, bar_y + 2, x1 - 2, LCD_HEIGHT - 3);
            LCD_DrawRectangle(x0 + 3, bar_y + 3, x1 - 3, LCD_HEIGHT - 4);
        }

        /* 标题: 选中=白, 未选中=灰 */
        POINT_COLOR = is_selected ? SCOPE_COLOR_TEXT : SCOPE_COLOR_GRID_MAJOR;
        LCD_ShowString(x0 + 8, bar_y + 8, 120, 16, 16, (uint8_t *)titles[i]);

        /* 第二行: 选中项显示当前值, 未选中项显示 <-> 提示 */
        POINT_COLOR = is_selected ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_GRID_MAJOR;
        if (is_selected) {
            const char *val_str = "<->";
            switch (i) {
                case SCOPE_MENU_AUTO:     val_str = "[OK]";           break;
                case SCOPE_MENU_RANGE:    val_str = scope_range_str(range);    break;
                case SCOPE_MENU_WAVE:     val_str = scope_wave_str(wave);      break;
                case SCOPE_MENU_TIMEBASE: val_str = scope_timebase_str(tb);    break;
                case SCOPE_MENU_RUNSTOP:
                    val_str = (state == SCOPE_STATE_RUN) ? "PAUSE" : "RUN";
                    break;
                case SCOPE_MENU_ADCSRC:
                    switch (g_scope_mode) {
                        case 0: val_str = "FPGA";   break;
                        case 1: val_str = "MCU";    break;
                        case 2:
                            val_str = (g_ext_adc_mode == 0) ? "ExtRT" : "ExtEQ";
                            break;
                        default: val_str = "?";      break;
                    }
                    break;
                default: break;
            }
            LCD_ShowString(x0 + 8, bar_y + 36, 125, 24, 24, (uint8_t *)val_str);
        } else {
            /* 未选中项: 显示当前值或提示 */
            const char *hint = "<->";
            if (i == SCOPE_MENU_AUTO) {
                hint = "[OK]";
            } else if (i == SCOPE_MENU_RUNSTOP) {
                hint = (state == SCOPE_STATE_RUN) ? "PAUSE" : "RUN";
            } else if (i == SCOPE_MENU_WAVE) {
                hint = scope_wave_str(wave);
            } else if (i == SCOPE_MENU_ADCSRC) {
                switch (g_scope_mode) {
                    case 0: hint = "FPGA";   break;
                    case 1: hint = "MCU";    break;
                    case 2:
                        hint = (g_ext_adc_mode == 0) ? "ExtRT" : "ExtEQ";
                        break;
                    default: hint = "?";      break;
                }
            }
            LCD_ShowString(x0 + 8, bar_y + 36, 125, 24, 24, (uint8_t *)hint);
        }

        /* 第三行: 按键提示 (12px 小字, 灰色) */
        {
            const char *key_hint = "";
            switch (i) {
                case SCOPE_MENU_AUTO:     key_hint = "5=OK 0=go"; break;
                case SCOPE_MENU_RANGE:    key_hint = "4/6 adj";   break;
                case SCOPE_MENU_WAVE:     key_hint = "4/6 adj";   break;
                case SCOPE_MENU_TIMEBASE: key_hint = "4/6 adj";   break;
                case SCOPE_MENU_RUNSTOP:  key_hint = "5=OK x=go"; break;
                case SCOPE_MENU_ADCSRC:   key_hint = "4/6 chg";   break;
                default: break;
            }
            POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
            LCD_ShowString(x0 + 8, bar_y + 64, 125, 12, 12, (uint8_t *)key_hint);
        }
    }

    /* Run/Stop 区的状态色单独处理 (绿=RUN, 红=STOP)
     * 注: 仅当 Run/Stop 选中时, 用状态色画边框; 否则用普通色 */
    if (selected == SCOPE_MENU_RUNSTOP) {
        /* 已在上方画了黄色边框, 这里改成状态色重画一遍 */
        uint16_t x0 = zone_x[SCOPE_MENU_RUNSTOP];
        uint16_t x1 = zone_x[SCOPE_MENU_RUNSTOP + 1] - 1;
        POINT_COLOR = (state == SCOPE_STATE_RUN) ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
        LCD_DrawRectangle(x0 + 2, bar_y + 2, x1 - 2, LCD_HEIGHT - 3);
        LCD_DrawRectangle(x0 + 3, bar_y + 3, x1 - 3, LCD_HEIGHT - 4);
    }
}

/* ========== UI 初始化 (清屏 + 画网格) ========== */

void scope_ui_init(void)
{
    LCD_Clear(SCOPE_COLOR_BG);
    scope_ui_draw_grid();
}
