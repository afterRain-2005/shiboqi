/**
 * @file    scope_debug.c
 * @brief   Ext-ADC 调试页面 — 诊断 "频率正常但无波形" 问题
 * @note    全屏 800x480 黑底, 三栏布局:
 *            标题栏   [  0,  0] ~ [800, 28]   "Ext-ADC Debug v3"
 *            状态栏   [  0, 28] ~ [800, 54]   关键状态一览
 *            左  列   UART 通信统计 (12 行)
 *            右  列   Ext-ADC 诊断 (13 行)  ← 定位无波形问题的核心
 *            分隔线   x = DBG_MID_X = 400
 *            底部曲线 [  0,360] ~ [800,400]   Live Raw ADC
 *            提示栏   [  0,430] ~ [800,480]
 */

#include "scope_debug.h"
#include "scope_ui.h"      /* 复用颜色定义 + scope_range_str */
#include "measurement.h"   /* ADC → 电压换算 */
#include "lcd_tft.h"
#include "fpga_comm.h"
#include "ext_adc.h"
#include <stdio.h>

/* 波形请求调试计数器（定义于 scope_main.c） */
extern volatile uint32_t g_wave_req_cnt;
extern volatile uint32_t g_wave_req_done;
extern volatile uint32_t g_wave_pt_cnt;
extern volatile uint32_t g_wave_frame_cnt;
extern volatile uint32_t g_main_loop_cnt;

/* ========== 公共布局参数 ========== */
#define DBG_TITLE_Y        4      /* 标题 Y */
#define DBG_STATUS_Y       28     /* 状态栏 Y */
#define DBG_ROW_H          22     /* 统计行高 (压缩, 两列共用) */
#define DBG_FIRST_ROW_Y    58     /* 第一行数据 Y */
#define DBG_MID_X          400    /* 左右列分隔竖线 X */

/* ========== 左列 (UART) ========== */
#define DBG_L_LABEL_X      14     /* 标签 X */
#define DBG_L_LABEL_W      130    /* 标签宽度 */
#define DBG_L_VALUE_X      148    /* 数值 X */
#define DBG_L_VALUE_W      240    /* 数值区宽度 */

/* ========== 右列 (Ext-ADC) ========== */
#define DBG_R_LABEL_X      414    /* 标签 X */
#define DBG_R_LABEL_W      150    /* 标签宽度 */
#define DBG_R_VALUE_X      565    /* 数值 X */
#define DBG_R_VALUE_W      225    /* 数值区宽度 */

/* ADC 调试数据缓存 */
static scope_adc_debug_t      s_adc     = {0};
static scope_ext_adc_debug_t  s_ext_adc = {0};

/* =========================================================================
 *  辅助函数
 * ========================================================================= */

static const char *cmd_name(uint8_t cmd)
{
    switch (cmd) {
        case 0x01: return "FREQ_START";
        case 0x02: return "SAMPLE_START";
        case 0x03: return "READ_WAVE";
        case 0x04: return "SAMPLE_STOP";
        case 0x05: return "SET_TRIG";
        case 0x06: return "READ_MEAS";
        case 0x07: return "EQ_START";
        case 0x08: return "ADC_LIVE";
        default:   return "UNKNOWN";
    }
}

static const char *scope_mode_str(uint8_t m)
{
    switch (m) {
        case 0: return "FPGA";
        case 1: return "MCU-ADC";
        case 2: return "Ext-ADC";
        default: return "???";
    }
}

/* 在指定位置绘制数值 (先擦除再显示) */
static void dbg_draw_value(uint16_t x, uint16_t y, uint16_t w,
                           uint16_t color, const char *str)
{
    POINT_COLOR = color;
    LCD_Fill(x, y, x + w, y + 20, SCOPE_COLOR_BG);
    LCD_ShowString(x, y, w, 20, 16, (uint8_t *)str);
}

/* =========================================================================
 *  数据设置
 * ========================================================================= */

void scope_debug_set_adc_data(const scope_adc_debug_t *data)
{
    if (data) s_adc = *data;
}

void scope_debug_set_ext_adc_data(const scope_ext_adc_debug_t *data)
{
    if (data) s_ext_adc = *data;
}

/* =========================================================================
 *  绘制静态框架
 * ========================================================================= */

void scope_debug_draw_frame(void)
{
    uint16_t y;

    LCD_Clear(SCOPE_COLOR_BG);
    BACK_COLOR = SCOPE_COLOR_BG;

    /* 标题 (荧光黄) */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(16, DBG_TITLE_Y, 300, 24, 24, (uint8_t *)"Ext-ADC Debug v3");

    /* 版本号 (右上角灰字) */
    POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
    LCD_ShowString(760, DBG_TITLE_Y, 40, 24, 12, (uint8_t *)"v3");

    /* 标题下分隔线 */
    POINT_COLOR = SCOPE_COLOR_BORDER;
    LCD_DrawLine(0, 26, LCD_WIDTH - 1, 26);

    /* 状态栏背景分隔 */
    LCD_DrawLine(0, 54, LCD_WIDTH - 1, 54);

    /* 中间竖直分隔线 */
    LCD_DrawLine(DBG_MID_X, 28, DBG_MID_X, 410);

    /* ---- 左列: UART 标签 ---- */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(DBG_L_LABEL_X, DBG_FIRST_ROW_Y - 18, 140, 16, 16, (uint8_t *)"-- UART --");

    POINT_COLOR = SCOPE_COLOR_TEXT;
    y = DBG_FIRST_ROW_Y;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"TX bytes");    y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"RX bytes");    y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Valid frames");y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Chk failures");y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Buf used");    y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Parse state"); y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Wave Req");    y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Wave Done");   y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Wave Frame");  y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Loop Cnt");    y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Connected");   y += DBG_ROW_H;
    LCD_ShowString(DBG_L_LABEL_X, y, DBG_L_LABEL_W, 20, 16, (uint8_t *)"Last cmd");

    /* ---- 右列: Ext-ADC 诊断标签 ---- */
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(DBG_R_LABEL_X, DBG_FIRST_ROW_Y - 18, 160, 16, 16, (uint8_t *)"-- Ext-ADC Diag --");

    POINT_COLOR = SCOPE_COLOR_TEXT;
    y = DBG_FIRST_ROW_Y;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Scope Mode");  y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"ADC Mode");    y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"ISR Count");   y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Frame Idx");   y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Frame Ready"); y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Timer Run");   y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Timer Load");  y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Last Raw");    y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Raw Min");     y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Raw Max");     y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Frequency");   y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Stall Cnt");   y += DBG_ROW_H;
    LCD_ShowString(DBG_R_LABEL_X, y, DBG_R_LABEL_W, 20, 16, (uint8_t *)"Ext-OK");

    /* 底部提示 (灰色) */
    POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
    LCD_ShowString(14, 440, 400, 16, 16, (uint8_t *)"Press '1' to return scope");

    /* 首次绘制刷新一次数值 */
    scope_debug_refresh_stats();
}

/* =========================================================================
 *  状态栏: 关键诊断一目了然
 * ========================================================================= */

static void draw_status_bar(void)
{
    char buf[128];
    uint16_t status_color;

    /* 背景填充 */
    LCD_Fill(0, DBG_STATUS_Y, LCD_WIDTH - 1, DBG_STATUS_Y + 24, SCOPE_COLOR_BG);

    /* ISR 计数 — 最关键指标: 0 表示 TIMG0 未触发 */
    uint16_t isr_color = (s_ext_adc.isr_cnt == 0) ? SCOPE_COLOR_STOP : SCOPE_COLOR_RUN;
    snprintf(buf, sizeof(buf), "ISR:%lu", (unsigned long)s_ext_adc.isr_cnt);
    POINT_COLOR = isr_color;
    LCD_ShowString(10, DBG_STATUS_Y + 2, 120, 20, 16, (uint8_t *)buf);

    /* 帧进度 */
    snprintf(buf, sizeof(buf), "Idx:%u/1024", s_ext_adc.frame_idx);
    POINT_COLOR = (s_ext_adc.frame_idx > 0 && s_ext_adc.frame_idx < 1024) ? SCOPE_COLOR_RUN : SCOPE_COLOR_TEXT;
    LCD_ShowString(130, DBG_STATUS_Y + 2, 100, 20, 16, (uint8_t *)buf);

    /* 帧就绪 */
    snprintf(buf, sizeof(buf), "RDY:%s", s_ext_adc.frame_ready ? "YES" : "NO");
    status_color = s_ext_adc.frame_ready ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
    POINT_COLOR = status_color;
    LCD_ShowString(230, DBG_STATUS_Y + 2, 80, 20, 16, (uint8_t *)buf);

    /* 定时器状态 */
    snprintf(buf, sizeof(buf), "TMR:%s", s_ext_adc.timer_running ? "ON " : "OFF");
    status_color = s_ext_adc.timer_running ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
    POINT_COLOR = status_color;
    LCD_ShowString(310, DBG_STATUS_Y + 2, 80, 20, 16, (uint8_t *)buf);

    /* 模式 */
    snprintf(buf, sizeof(buf), "MODE:%s", s_ext_adc.adc_mode ? "EQ" : "RT");
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(390, DBG_STATUS_Y + 2, 80, 20, 16, (uint8_t *)buf);

    /* 频率 */
    snprintf(buf, sizeof(buf), "F:%luHz", (unsigned long)s_ext_adc.freq_hz);
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(470, DBG_STATUS_Y + 2, 120, 20, 16, (uint8_t *)buf);

    /* EQ 步进 */
    snprintf(buf, sizeof(buf), "Stp:%lut", (unsigned long)s_ext_adc.eq_step);
    POINT_COLOR = (s_ext_adc.adc_mode == EXT_ADC_MODE_EQUIV)
                  ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_TEXT;
    LCD_ShowString(580, DBG_STATUS_Y + 2, 80, 20, 16, (uint8_t *)buf);

    /* 综合状态 */
    const char *ok_str;
    if (s_ext_adc.freq_hz > EXT_ADC_EQ_MAX_FREQ_HZ)
        ok_str = ">MAX";
    else if (!s_ext_adc.timer_running && s_ext_adc.isr_cnt == 0)
        ok_str = "TMR?";
    else if (s_ext_adc.isr_cnt > 0 && s_ext_adc.frame_idx == 0)
        ok_str = "IDX?";
    else if (s_ext_adc.frame_idx > 0 && !s_ext_adc.frame_ready)
        ok_str = "FILL...";
    else if (s_ext_adc.frame_ready && s_ext_adc.frame_max == s_ext_adc.frame_min)
        ok_str = "FLAT!";
    else if (s_ext_adc.frame_ready)
        ok_str = "OK";
    else
        ok_str = "???";
    snprintf(buf, sizeof(buf), "%s", ok_str);
    status_color = (ok_str[0] == 'O' && ok_str[1] == 'K') ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
    POINT_COLOR = status_color;
    LCD_ShowString(600, DBG_STATUS_Y + 2, 190, 20, 16, (uint8_t *)buf);
}

/* =========================================================================
 *  左列: UART 通信统计
 * ========================================================================= */

static void refresh_uart_column(void)
{
    fpga_comm_stats_t s;
    char buf[48];
    uint16_t y = DBG_FIRST_ROW_Y;

    fpga_comm_get_stats(&s);

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s.tx_bytes);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s.rx_bytes);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s.valid_frames);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s.chk_failures);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W,
                   (s.chk_failures > 0) ? SCOPE_COLOR_STOP : SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%u/%u", s.buf_used, FPGA_RX_BUF_SIZE);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W,
                   (s.buf_used > (FPGA_RX_BUF_SIZE * 4 / 5)) ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%u (%s)", s.parse_state,
             s.parse_state == 0 ? "IDLE" :
             s.parse_state == 1 ? "HDR2" :
             s.parse_state == 2 ? "CMD" :
             s.parse_state == 3 ? "LEN" :
             s.parse_state == 4 ? "DATA" :
             s.parse_state == 5 ? "CHK" : "?");
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W,
                   (s.parse_state != 0) ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)g_wave_req_cnt);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    if (g_wave_req_done < g_wave_req_cnt) {
        snprintf(buf, sizeof(buf), "%lu BLK!", (unsigned long)g_wave_req_done);
        dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_STOP, buf);
    } else {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)g_wave_req_done);
        dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    }
    y += DBG_ROW_H;

    if (g_wave_frame_cnt > 0) {
        snprintf(buf, sizeof(buf), "%lu OK", (unsigned long)g_wave_frame_cnt);
        dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_RUN, buf);
    } else {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)g_wave_frame_cnt);
        dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    }
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)g_main_loop_cnt);
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "%s", s.connected ? "YES" : "NO");
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W,
                   s.connected ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP, buf);
    y += DBG_ROW_H;

    snprintf(buf, sizeof(buf), "0x%02X %s", s.last_cmd, cmd_name(s.last_cmd));
    dbg_draw_value(DBG_L_VALUE_X, y, DBG_L_VALUE_W, SCOPE_COLOR_TEXT, buf);
}

/* =========================================================================
 *  右列: Ext-ADC 诊断 — 核心诊断区
 * ========================================================================= */

static void refresh_ext_adc_column(void)
{
    char buf[48];
    char vbuf[16];
    uint16_t y = DBG_FIRST_ROW_Y;
    uint16_t color;

    /* Scope Mode */
    snprintf(buf, sizeof(buf), "%u (%s)", s_ext_adc.scope_mode,
             scope_mode_str(s_ext_adc.scope_mode));
    color = (s_ext_adc.scope_mode == 2) ? SCOPE_COLOR_RUN : SCOPE_COLOR_HIGHLIGHT;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* ADC Mode */
    snprintf(buf, sizeof(buf), "%s", s_ext_adc.adc_mode ? "EQUIV" : "REALTIME");
    color = s_ext_adc.adc_mode ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_RUN;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* ISR Count — 红色=0(未触发), 绿色=递增 */
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_ext_adc.isr_cnt);
    color = (s_ext_adc.isr_cnt == 0) ? SCOPE_COLOR_STOP : SCOPE_COLOR_RUN;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Frame Index */
    snprintf(buf, sizeof(buf), "%u / 1024", s_ext_adc.frame_idx);
    if (s_ext_adc.frame_idx == 0)
        color = SCOPE_COLOR_STOP;
    else if (s_ext_adc.frame_idx >= 1024)
        color = SCOPE_COLOR_RUN;
    else
        color = SCOPE_COLOR_HIGHLIGHT;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Frame Ready — 红色=NO, 绿色=YES */
    snprintf(buf, sizeof(buf), "%s", s_ext_adc.frame_ready ? "YES" : "NO");
    color = s_ext_adc.frame_ready ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Timer Running — 红色=OFF, 绿色=ON */
    snprintf(buf, sizeof(buf), "%s", s_ext_adc.timer_running ? "ON" : "OFF");
    color = s_ext_adc.timer_running ? SCOPE_COLOR_RUN : SCOPE_COLOR_STOP;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Timer Load */
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_ext_adc.timer_load);
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    /* EQ Step (EQ模式下高亮, RT 模式灰色) */
    snprintf(buf, sizeof(buf), "%lu tick", (unsigned long)s_ext_adc.eq_step);
    color = (s_ext_adc.adc_mode == EXT_ADC_MODE_EQUIV)
            ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_TEXT;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Last Raw (hex + 电压) */
    measurement_format_voltage(measurement_adc_to_voltage(s_ext_adc.last_raw, s_adc.range), vbuf);
    snprintf(buf, sizeof(buf), "0x%03X %s", s_ext_adc.last_raw, vbuf);
    color = (s_ext_adc.last_raw == 0 || s_ext_adc.last_raw == 4095)
            ? SCOPE_COLOR_HIGHLIGHT : SCOPE_COLOR_TEXT;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Raw Min */
    measurement_format_voltage(measurement_adc_to_voltage(s_ext_adc.frame_min, s_adc.range), vbuf);
    snprintf(buf, sizeof(buf), "0x%03X %s", s_ext_adc.frame_min, vbuf);
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    /* Raw Max */
    measurement_format_voltage(measurement_adc_to_voltage(s_ext_adc.frame_max, s_adc.range), vbuf);
    snprintf(buf, sizeof(buf), "0x%03X %s", s_ext_adc.frame_max, vbuf);
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, SCOPE_COLOR_TEXT, buf);
    y += DBG_ROW_H;

    /* Frequency */
    measurement_format_freq(s_ext_adc.freq_hz, vbuf);
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, SCOPE_COLOR_HIGHLIGHT, vbuf);
    y += DBG_ROW_H;

    /* Stall Count */
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s_ext_adc.stall_cnt);
    color = (s_ext_adc.stall_cnt > 100) ? SCOPE_COLOR_STOP : SCOPE_COLOR_TEXT;
    dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    y += DBG_ROW_H;

    /* Ext-OK: 综合诊断结论 */
    {
        const char *diag;
        if (s_ext_adc.scope_mode != 2) {
            diag = "NOT Ext-ADC!";  color = SCOPE_COLOR_STOP;
        } else if (s_ext_adc.freq_hz > EXT_ADC_EQ_MAX_FREQ_HZ
                   && s_ext_adc.adc_mode == EXT_ADC_MODE_EQUIV) {
            diag = ">200k, fallback"; color = SCOPE_COLOR_HIGHLIGHT;
        } else if (s_ext_adc.isr_cnt == 0) {
            diag = "ISR dead?";     color = SCOPE_COLOR_STOP;
        } else if (s_ext_adc.last_raw == 0 || s_ext_adc.last_raw == 4095) {
            diag = "ADC saturate";  color = SCOPE_COLOR_HIGHLIGHT;
        } else if (s_ext_adc.frame_min == s_ext_adc.frame_max && s_ext_adc.frame_ready) {
            diag = "DC signal?";    color = SCOPE_COLOR_HIGHLIGHT;
        } else if (s_ext_adc.frame_ready) {
            diag = "DATA OK";       color = SCOPE_COLOR_RUN;
        } else if (s_ext_adc.frame_idx > 0) {
            diag = "Filling...";    color = SCOPE_COLOR_HIGHLIGHT;
        } else if (!s_ext_adc.timer_running) {
            diag = "Timer off";     color = SCOPE_COLOR_STOP;
        } else {
            diag = "Waiting...";    color = SCOPE_COLOR_HIGHLIGHT;
        }
        snprintf(buf, sizeof(buf), "%s", diag);
        dbg_draw_value(DBG_R_VALUE_X, y, DBG_R_VALUE_W, color, buf);
    }
}

/* =========================================================================
 *  底部: 实时原始 ADC 码值滚动曲线
 * ========================================================================= */

#define LIVE_X0 14
#define LIVE_X1 786
#define LIVE_Y0 364
#define LIVE_Y1 406

static void draw_live_adc_strip(void)
{
    char buf[48];
    char vbuf[16];
    uint16_t hist[ADC_LIVE_HIST_LEN];
    uint8_t  n = fpga_comm_get_adc_live_hist(hist, ADC_LIVE_HIST_LEN);
    uint16_t latest = fpga_comm_get_adc_live_latest();
    int h = LIVE_Y1 - LIVE_Y0;

    /* 背景 + 边框 */
    LCD_Fill(LIVE_X0, LIVE_Y0, LIVE_X1, LIVE_Y1, SCOPE_COLOR_BG);
    POINT_COLOR = SCOPE_COLOR_BORDER;
    LCD_DrawLine(LIVE_X0, LIVE_Y0, LIVE_X1, LIVE_Y0);
    LCD_DrawLine(LIVE_X0, LIVE_Y1, LIVE_X1, LIVE_Y1);
    LCD_DrawLine(LIVE_X0, LIVE_Y0, LIVE_X0, LIVE_Y1);
    LCD_DrawLine(LIVE_X1, LIVE_Y0, LIVE_X1, LIVE_Y1);

    /* 中值 2048 参考线 */
    POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
    {
        int ymid = LIVE_Y1 - (int)((2048.0f / 4095.0f) * (float)h);
        LCD_DrawLine(LIVE_X0, ymid, LIVE_X1, ymid);
    }

    if (!s_adc.valid || n == 0) {
        POINT_COLOR = SCOPE_COLOR_GRID_MAJOR;
        LCD_ShowString(LIVE_X0 + 6, LIVE_Y0 + 10, 240, 16, 16,
                       (uint8_t *)"Live ADC: --");
        return;
    }

    /* 滚动 trace */
    {
        int w = LIVE_X1 - LIVE_X0;
        int prev_x = LIVE_X0, prev_y = LIVE_Y1;
        POINT_COLOR = SCOPE_COLOR_RUN;
        for (uint8_t i = 0; i < n; i++) {
            int x = LIVE_X0 + (n > 1 ? (int)((uint32_t)i * (uint32_t)w / (uint32_t)(n - 1)) : 0);
            int y = LIVE_Y1 - (int)((float)hist[i] / 4095.0f * (float)h);
            if (i > 0)
                LCD_DrawLine(prev_x, prev_y, x, y);
            prev_x = x; prev_y = y;
        }
    }

    /* 最新值叠加在左上角 */
    measurement_format_voltage(measurement_adc_to_voltage(latest, s_adc.range), vbuf);
    snprintf(buf, sizeof(buf), "Live ADC: 0x%03X %s", latest, vbuf);
    POINT_COLOR = SCOPE_COLOR_HIGHLIGHT;
    LCD_ShowString(LIVE_X0 + 6, LIVE_Y0 + 6, 360, 16, 16, (uint8_t *)buf);

    /* 右侧叠加 Ext-ADC 当前原始值 (对比 FPGA live vs GPIOA 直读) */
    snprintf(buf, sizeof(buf), "GPIOA: 0x%03X", s_ext_adc.last_raw);
    POINT_COLOR = SCOPE_COLOR_RUN;
    LCD_ShowString(LIVE_X0 + 400, LIVE_Y0 + 6, 200, 16, 16, (uint8_t *)buf);
}

/* =========================================================================
 *  主刷新入口
 * ========================================================================= */

void scope_debug_refresh_stats(void)
{
    BACK_COLOR = SCOPE_COLOR_BG;

    draw_status_bar();
    refresh_uart_column();
    refresh_ext_adc_column();
    draw_live_adc_strip();
}
