/**
 * @file    scope_ui.h
 * @brief   示波器 UI 绘制 (荧光示波器风)
 * @note    在 SSD1963 7寸 LCD (800x480) 上绘制示波器界面
 *          布局: 顶部参数栏(32) + 波形区(368) + 底部状态栏(80)
 */

#ifndef __SCOPE_UI_H
#define __SCOPE_UI_H

#include "lcd_tft.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== 颜色定义 (经典荧光示波器风 - 黑底黄波形 + 暗灰网格, RGB565) ==========
 * 传统模拟示波器/早期数字示波器配色:
 *   - 纯黑背景 (最高对比度, 无眩光, 荧光屏基底)
 *   - 暗灰网格 (中性参考线, 不抢眼, 不与波形混淆)
 *   - 白色中心十字 (加粗, 与黄色波形区分, 定位基准)
 *   - 亮荧光黄波形 (经典示波器波形色, 高亮度)
 *   - 白色文字 (清晰易读)
 */
#define SCOPE_COLOR_BG            0x0000   // 纯黑背景
#define SCOPE_COLOR_GRID_MAJOR    0x8410   // 中灰主网格 (R=16, G=32, B=16 → ~132,130,132)
#define SCOPE_COLOR_GRID_MINOR    0x4208   // 暗灰次网格 (R=8,  G=16, B=8  → ~66,65,66)
#define SCOPE_COLOR_GRID_CENTER   0xFFFF   // 白色中心十字 (加粗, 与黄波形区分)
#define SCOPE_COLOR_WAVE          0xFFE0   // 亮荧光黄 (波形, R=31, G=63, B=0)
#define SCOPE_COLOR_WAVE_PREV     0x8400   // 暗黄 (上一帧残影, 可选)
#define SCOPE_COLOR_TEXT          0xFFFF   // 白色 (文字)
#define SCOPE_COLOR_HIGHLIGHT     0xFFE0   // 荧光黄 (高亮/选中)
#define SCOPE_COLOR_CH_INDICATOR  0xFFE0   // 黄色 (通道指示)
#define SCOPE_COLOR_RUN           0x07E0   // 绿色 RUN
#define SCOPE_COLOR_STOP          0xF800   // 红色 STOP
#define SCOPE_COLOR_BORDER        0x8410   // 中灰边框
#define SCOPE_COLOR_TRIGGER       0xF800   // 红色触发线 (虚线)

/* ========== 布局参数 ========== */
#define SCOPE_TOP_BAR_H           32      // 顶部参数栏高度
#define SCOPE_BOTTOM_BAR_H        80      // 底部状态栏高度

/* 左侧电压刻度区 + 中间波形区 + 右侧测量面板 */
#define SCOPE_VOLT_SCALE_W        40      // 左侧电压刻度区宽度
#define SCOPE_MEASURE_PANEL_W     160     // 右侧测量面板宽度
#define SCOPE_WAVE_AREA_X0        SCOPE_VOLT_SCALE_W                       // 波形区左边界 40
#define SCOPE_WAVE_AREA_X1        (LCD_WIDTH - SCOPE_MEASURE_PANEL_W - 1)  // 波形区右边界 639
#define SCOPE_WAVE_AREA_Y0        SCOPE_TOP_BAR_H                          // 波形区顶边界 32
#define SCOPE_WAVE_AREA_Y1        (LCD_HEIGHT - SCOPE_BOTTOM_BAR_H - 1)   // 波形区底边界 399
#define SCOPE_WAVE_AREA_W         (SCOPE_WAVE_AREA_X1 - SCOPE_WAVE_AREA_X0 + 1)  // 600
#define SCOPE_WAVE_AREA_H         (SCOPE_WAVE_AREA_Y1 - SCOPE_WAVE_AREA_Y0 + 1)  // 368
#define SCOPE_WAVE_CENTER_X       (SCOPE_WAVE_AREA_X0 + SCOPE_WAVE_AREA_W / 2)   // 340
#define SCOPE_WAVE_CENTER_Y       (SCOPE_WAVE_AREA_Y0 + SCOPE_WAVE_AREA_H / 2)   // 216

/* 网格参数 (10列 × 8行) */
#define SCOPE_GRID_COLS           10
#define SCOPE_GRID_ROWS           8
#define SCOPE_GRID_CELL_W         (SCOPE_WAVE_AREA_W / SCOPE_GRID_COLS)   // 60
#define SCOPE_GRID_CELL_H         (SCOPE_WAVE_AREA_H / SCOPE_GRID_ROWS)   // 46

/* ========== 量程/波形/时基枚举 ========== */
typedef enum {
    SCOPE_RANGE_0_1X = 0,   // π型衰减 0.1倍 (大信号)
    SCOPE_RANGE_2X,         // 放大2倍 (中信号)
    SCOPE_RANGE_100X,       // 放大100倍 (小信号)
    SCOPE_RANGE_MAX
} scope_range_t;

typedef enum {
    SCOPE_WAVE_SINE = 0,
    SCOPE_WAVE_SQUARE,
    SCOPE_WAVE_TRIANGLE,
    SCOPE_WAVE_MAX
} scope_wave_t;

typedef enum {
    SCOPE_TIMEBASE_100NS = 0,   /* 100ns/div — EQ专用, 1MHz=1周期 */
    SCOPE_TIMEBASE_2US,         /* 2µs/div  — EQ专用, 50kHz=1周期 */
    SCOPE_TIMEBASE_20US,        /* 20µs/div — RT上限 2MSPS→512µs屏宽 */
    SCOPE_TIMEBASE_100US,       /* 100µs/div */
    SCOPE_TIMEBASE_1MS,         /* 1ms/div */
    SCOPE_TIMEBASE_5MS,         /* 5ms/div */
    SCOPE_TIMEBASE_10MS,        /* 10ms/div */
    SCOPE_TIMEBASE_20MS,        /* 20ms/div — 比赛要求, 5.12kSPS */
    SCOPE_TIMEBASE_MAX
} scope_timebase_t;

typedef enum {
    SCOPE_STATE_RUN = 0,
    SCOPE_STATE_STOP
} scope_state_t;

/* 耦合方式 */
typedef enum {
    SCOPE_COUPLING_DC = 0,   // 直流耦合
    SCOPE_COUPLING_AC,       // 交流耦合
    SCOPE_COUPLING_GND       // 接地
} scope_coupling_t;

/* 触发模式 */
typedef enum {
    SCOPE_TRIGGER_AUTO = 0,    // 自动触发
    SCOPE_TRIGGER_NORMAL,      // 普通触发
    SCOPE_TRIGGER_SINGLE       // 单次触发
} scope_trigger_mode_t;

/* 菜单项 (键盘导航, 纵向 6 项, 对应底部栏 6 个区) */
typedef enum {
    SCOPE_MENU_AUTO = 0,       // AUTO 自动设置
    SCOPE_MENU_RANGE,          // 量程
    SCOPE_MENU_WAVE,           // 波形
    SCOPE_MENU_TIMEBASE,       // 时基
    SCOPE_MENU_RUNSTOP,        // 运行/暂停
    SCOPE_MENU_ADCSRC,         // 采样源 (FPGA/MCU-ADC/Ext-ADC)
    SCOPE_MENU_MAX             // 菜单项总数 (也用作"无选中"哨兵)
} scope_menu_item_t;

/* 自动测量值 */
typedef struct {
    float    vpp;        // 峰峰值 V
    float    vmax;       // 最大值 V
    float    vmin;       // 最小值 V
    float    vavg;       // 平均值 V
    float    vrms;       // 有效值 V
    uint32_t freq;       // 频率 Hz
    float    period;     // 周期 ms
    float    duty;       // 占空比 % (方波)
    float    rise_time;  // 上升时间 us (可选, 0=无)
} scope_measure_t;

/* ========== 采样数据结构 ========== */
#define SCOPE_SAMPLE_COUNT  1024  /* 一屏 1024 个采样点 (v2.0: 从 400 升级) */

/* 一帧采样数据 */
typedef struct {
    uint16_t samples[SCOPE_SAMPLE_COUNT];   // ADC 值 0~255 (8-bit, FPGA 12-bit 右移4位)
    uint32_t sample_rate;                    // 采样率 Hz
    uint32_t frequency;                      // 测频值 Hz (FPGA 提供)
    float    vpp;                            // 峰峰值 V
} scope_data_t;

/* ========== UI 函数 ========== */

/* 初始化示波器 UI (清屏 + 画网格 + 画边框 + 画刻度/面板背景) */
void scope_ui_init(void);

/* 画网格 (在波形区内画 10x8 网格 + 中心十字) */
void scope_ui_draw_grid(void);

/* 擦除波形区 (用于波形刷新前) */
void scope_ui_clear_waveform(void);

/* 画波形 (samples: 0~255, count: 采样点数)
 * @note 增量刷新: 内部自动擦除上一帧轨迹, 网格不重画.
 *       切换波形/量程/时基后须调用 scope_ui_reset_waveform() 清除历史. */
void scope_ui_draw_waveform(uint16_t *samples, uint16_t count);

/* 重置波形历史 (切换波形/量程/时基或 STOP→RUN 时调用, 避免残影) */
void scope_ui_reset_waveform(void);

/* 画左侧电压刻度 (根据量程标注电压值) */
void scope_ui_draw_voltage_scale(scope_range_t range);

/* 画底部时间刻度 (根据时基标注时间值, 画在波形区底部) */
void scope_ui_draw_time_scale(scope_timebase_t tb);

/* 画触发电平线(横向虚线) + 触发位置线(纵向虚线)
 * trig_level_v: 触发电平电压值(V), 0=中心
 * range: 当前量程, 用于电压→Y坐标换算 */
void scope_ui_draw_trigger_lines(float trig_level_v, scope_range_t range);

/* 画右侧测量值面板 (Vpp/Vmax/Vmin/Vavg/Vrms/Freq/Period/Duty) */
void scope_ui_draw_measure_panel(const scope_measure_t *m);

/* 画顶部参数栏 (增强: 通道+耦合+触发模式+量程+时基+频率+Vpp) */
void scope_ui_draw_top_bar(scope_range_t range, scope_timebase_t tb,
                           const scope_measure_t *m, scope_state_t state,
                           scope_coupling_t coupling, scope_trigger_mode_t trig);

/* 画底部状态栏 (含菜单高亮)
 * selected: 当前选中的菜单项 (0~4), SCOPE_MENU_MAX 表示无选中
 *           选中项用黄色边框 + 白色文字高亮, 未选中项用灰色文字
 *           左右调值时, 选中项的第二行显示当前值而非 <-> 提示 */
void scope_ui_draw_bottom_bar(scope_wave_t wave, scope_state_t state,
                              scope_menu_item_t selected, scope_range_t range,
                              scope_timebase_t tb);

/* 获取量程/波形/时基/耦合/触发的显示字符串 */
const char *scope_range_str(scope_range_t r);
const char *scope_wave_str(scope_wave_t w);
const char *scope_timebase_str(scope_timebase_t t);
const char *scope_coupling_str(scope_coupling_t c);
const char *scope_trigger_str(scope_trigger_mode_t t);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_UI_H */
