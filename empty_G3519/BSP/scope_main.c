/**
 * @file    scope_main.c
 * @brief   示波器主循环 (键盘交互 + UI 刷新 + FPGA 实时数据流)
 * @note    数据源: FPGA UART 实时采集 (fpga_comm)
 *          波形: 主循环定期请求 → FPGA 回传 → on_fpga_wave_point 回调填充 → 绘制
 *          测量: FPGA 自动上报 → on_fpga_measure 回调 → measurement_convert 转换 → 刷新 UI
 *          频率: fpga_comm_start_freq 启动 → on_fpga_freq 回调
 *
 *          键盘驱动在 scope_keyboard.c, 通过 scope_keyboard_scan() 获取按键事件
 *          键盘映射 (4x4 矩阵键盘九宫格):
 *            '8'=上 (菜单项上移)
 *            '2'=下 (菜单项下移)
 *            '4'=左 (值减小)
 *            '6'=右 (值增大)
 *            '5'=OK (确认/进入)
 *            '0'=AUTO 快捷键
 *            'x'=Run/Stop 快捷键
 *
 *          菜单项 (纵向 5 项, 对应底部栏 5 区):
 *            AUTO     — 按 OK 执行自动设置
 *            Range    — 左右切换量程
 *            Wave     — 左右切换波形
 *            Time     — 左右切换时基
 *            Run/Stop — 按 OK 切换运行/暂停
 *
 *          刷新策略:
 *            - 静态 UI (网格/刻度/触发线/面板/顶部/底部) 仅在 init 与状态变化时重画
 *            - 波形增量刷新 (擦上一帧 + 画新帧, ~2ms/帧), 由 FPGA 波形回调驱动
 *            - 测量值由 FPGA 上报事件驱动刷新 (非轮询)
 */

#include "scope_ui.h"
#include "scope_auto.h"
#include "scope_keyboard.h"
#include "scope_debug.h"
#include "fpga_comm.h"
#include "measurement.h"
#include "adc_scope.h"
#include "ext_adc.h"
#include "wave_detect.h"
#include "ti_msp_dl_config.h"
#include <stdint.h>

/* 全局状态 */
static scope_range_t         g_range      = SCOPE_RANGE_2X;
static scope_wave_t          g_wave       = SCOPE_WAVE_SINE;
static scope_timebase_t      g_timebase   = SCOPE_TIMEBASE_100US; /* 中速起步, 避免奈奎斯特边界 */
static scope_state_t         g_state      = SCOPE_STATE_RUN;
static scope_coupling_t      g_coupling   = SCOPE_COUPLING_DC;
static scope_trigger_mode_t  g_trig       = SCOPE_TRIGGER_AUTO;
static float                 g_trig_level = 0.0f;   /* 触发电平 (V), 默认 Vdiv/2, 切量程时更新 */

/* 当前选中菜单项 (默认 Range, 最常用调节项) */
static scope_menu_item_t     g_menu_item  = SCOPE_MENU_RANGE;

/* 采样数据 + 测量值 */
static scope_data_t    g_data;
static scope_measure_t g_measure;

/* =========================================================================
 * FPGA 数据接收状态 (回调写, 主循环读)
 * ========================================================================= */
static volatile fpga_measure_result_t g_fpga_measure;
static volatile uint8_t               g_fpga_measure_updated = 0;
static volatile uint8_t               g_waveform_updated     = 0;   /* 一帧波形接收完成标志 */
static uint32_t waveform_request_timer = 0;   /* 波形请求节拍计数 */
static volatile uint8_t  g_wave_xfer_active = 0;   /* 一帧波形接收进行中 (FPGA 流式回传) */
static uint16_t          g_wave_xfer_cnt    = 0;   /* 当前帧已收点数 */
static uint16_t          g_wave_xfer_to     = 0;   /* 接收超时计数器 (~10ms/次) */

/* 波形请求调试计数器（非 static，供 scope_debug.c extern 引用） */
volatile uint32_t g_wave_req_cnt   = 0;  /* fpga_comm_request_waveform() 被调用次数 */
volatile uint32_t g_wave_req_done  = 0;  /* fpga_comm_request_waveform() 返回次数 */
volatile uint32_t g_wave_pt_cnt    = 0;  /* on_fpga_wave_point() 被调用次数 */
volatile uint32_t g_wave_frame_cnt = 0;  /* 完整波形帧接收次数 (g_waveform_updated) */
volatile uint32_t g_main_loop_cnt  = 0;  /* 主循环心跳计数器 (用于诊断卡死) */
static uint32_t   g_wave_stall_cnt = 0;  /* 波形停顿检测: 无帧绘制的循环次数 */

/* 采样模式: 0=实时, 1=等效 (频率>50kHz自动切换) */
static volatile uint8_t g_sample_mode          = 0;
static volatile uint8_t g_mode_switch_pending  = 0;  /* 0=无, 1=切到等效, 2=切到实时 */
static volatile uint8_t g_freq_updated         = 0;  /* 频率更新标志 (独立于ADC) */

/* UART 调试页面: 0=示波器UI, 1=调试页面 (按'1'键 toggle) */
static uint8_t  g_debug_mode       = 0;
static uint16_t g_debug_refresh_cnt = 0;   /* 调试页面刷新节拍 (10ms/帧, 50帧=500ms) */
static uint8_t  g_adc_live_req_cnt = 0;    /* 实时原始 ADC 码值请求节拍 */

/* 采样模式: 0=FPGA, 1=MCU-ADC, 2=Ext-ADC (按'3'键切换)
 * 非 static — scope_ui.c 底部栏 ADCSrc 区域通过 extern 读取 */
uint8_t  g_scope_mode       = 2;    /* 默认 Ext-ADC 外部 ADS805 */

/* MCU-ADC 等效采样状态 (频率 >30kHz 自动启用 FPGA 等效采样) */
static uint8_t g_mcu_eq_active = 0;

/* EQ 模式频率跟踪: 用于检测频率显著变化时重启 EQ 参数 */
static uint32_t s_eq_last_freq = 0;

/* FPGA 频率计数器重触发: 每 ~2s 重发 CMD=0x01 获取最新测频值
 * 修复: 原代码只在 init 时调用一次 fpga_comm_start_freq(),
 *       此后 g_measure.freq 在非 FPGA 模式下永远不更新 */
static uint16_t s_freq_retrigger_cnt = 0;

/* =========================================================================
 * 辅助换算
 * ========================================================================= */

/* 触发电平(V) → ADC 原始值 (12-bit, 中点 2048, 半屏 4×vdiv V 对应 ±2048) */
static uint16_t trig_level_v_to_adc(float level_v, scope_range_t range)
{
    float vdiv  = scope_get_vdiv(range);
    float adc_f = 2048.0f + (level_v / (4.0f * vdiv)) * 2048.0f;
    if (adc_f < 0.0f)    adc_f = 0.0f;
    if (adc_f > 4095.0f) adc_f = 4095.0f;
    return (uint16_t)adc_f;
}

/* 时基 → 采样率 (Hz): 屏宽 10 格 × tdiv ms, 1024 点 → rate = SCOPE_SAMPLE_COUNT / (10×tdiv×0.001) */
static uint32_t timebase_to_sample_rate(scope_timebase_t tb)
{
    float tdiv = scope_get_tdiv_ms(tb);
    if (tdiv <= 0.0f) return 60000u;
    uint32_t rate = (uint32_t)(SCOPE_SAMPLE_COUNT / (10.0f * tdiv * 0.001f));
    /* FPGA v1.2: 最低分频比=5 → 100MHz/5=20MHz, 已支持 20MSPS */
    if (rate > 60000u) rate = 60000u;
    return rate;
}

/* 时基 → 外部 ADC 实时采样率 (Hz): 上限 2MSPS, 下限 4kSPS
 * 屏宽 10 格 × tdiv ms, 1024 点 → rate = 1024 / (10×tdiv×0.001)
 * 注: FPGA ADC_CLK=20MHz, MCU 捕获受 ISR 开销限制 (~1.5MSPS 实际), 2MSPS 为软件上限 */
static uint32_t ext_timebase_to_rate(scope_timebase_t tb)
{
    float tdiv = scope_get_tdiv_ms(tb);
    if (tdiv <= 0.0f) return 2000000u;   /* 默认 2MSPS */
    uint32_t rate = (uint32_t)(SCOPE_SAMPLE_COUNT / (10.0f * tdiv * 0.001f));
    if (rate > 2000000u) rate = 2000000u; /* 2MSPS 上限 */
    if (rate < 4000u)    rate = 4000u;    /* 4kSPS 下限 */
    return rate;
}

/* 软件 DC-交叉测频: 从采样缓冲区估算信号频率 (v3: Schmidt 触发器 + 线性插值)
 *
 * 算法 (移植自 Software_Marathon 验证过的方案):
 *   1. 计算 DC 偏置 (vmin+vmax)/2 和幅度
 *   2. 施密特触发器双阈值: th_high = dc + hyst, th_low = dc - hyst
 *      - LOW→HIGH 需要 >= th_high (不是简单过 dc)
 *      - HIGH→LOW 需要 <= th_low
 *      - 带内抖动不切换状态, 抗噪声
 *   3. 线性插值亚采样点定位:
 *      fraction = (th_high - samples[i-1]) / (samples[i] - samples[i-1])
 *      cross_point = i - 1 + fraction  (分数采样点)
 *   4. 多周期平均: avg_period = (last_cross - first_cross) / (N-1)
 *      freq = sample_rate / avg_period
 *
 * 迟滞带: amplitude / 20 (5%), 最小 2 LSB
 *   例: 幅度 80 → hyst=4 → th_high=dc+4, th_low=dc-4, 噪声 ±3 被忽略
 *
 * 精度优势 (v3 vs v2):
 *   - 亚采样点插值消除整数采样点的 ±0.5 样本量化误差
 *   - 多周期平均消除单周期抖动
 *   - 5% 迟滞 vs 12.5%, 更紧致的噪声过滤
 *
 * 条件: ≥2 个上升沿 (完整周期), 幅度 ≥10 LSB
 * 返回: 频率 (Hz), 0 = 无法确定
 */
static uint32_t scope_estimate_freq_from_buffer(const uint16_t *samples,
                                                 uint16_t count,
                                                 uint32_t sample_rate)
{
    uint16_t i;
    uint16_t vmin, vmax, dc, amplitude, hysteresis;
    uint16_t th_high, th_low;
    uint8_t  state;          /* 0=LOW, 1=HIGH */
    float    first_cross;    /* 第一个上升沿位置 (分数采样点) */
    float    last_cross;     /* 最后一个上升沿位置 */
    uint32_t cross_count;    /* 上升沿总次数 */

    if (samples == NULL || count < 4 || sample_rate == 0) return 0;

    /* ---- Step 1: 统计幅度和 DC 偏置 ---- */
    vmin = 65535; vmax = 0;
    for (i = 0; i < count; i++) {
        uint16_t s = samples[i];
        if (s < vmin) vmin = s;
        if (s > vmax) vmax = s;
    }
    dc        = ((uint16_t)vmin + (uint16_t)vmax) >> 1;
    amplitude = vmax - vmin;
    if (amplitude < 10) return 0;

    /* ---- Step 2: 施密特触发器双阈值 ---- */
    hysteresis = amplitude / 20;        /* 5% 迟滞 */
    if (hysteresis < 2) hysteresis = 2;
    th_high = dc + hysteresis;
    th_low  = dc - hysteresis;

    /* ---- Step 3: 带线性插值的上升沿检测 ---- */
    /* 初始状态 */
    state = (samples[0] > th_high) ? 1 : 0;
    first_cross = 0;
    last_cross  = 0;
    cross_count = 0;

    for (i = 1; i < count; i++) {
        if (state == 0 && samples[i] >= th_high) {
            /* LOW → HIGH: 上升沿, 线性插值精确定位 */
            state = 1;
            float fraction = (float)(th_high - samples[i - 1])
                           / (float)((int16_t)samples[i] - (int16_t)samples[i - 1]);
            float cross_pt = (float)(i - 1) + fraction;
            if (cross_count == 0) {
                first_cross = cross_pt;
            }
            last_cross = cross_pt;
            cross_count++;
        } else if (state == 1 && samples[i] <= th_low) {
            /* HIGH → LOW: 下降沿, 不计数但切换状态 */
            state = 0;
        }
    }

    if (cross_count < 2) return 0;

    /* ---- Step 4: 多周期平均求频率 ---- */
    {
        float total_periods = (float)(cross_count - 1);
        float avg_period = (last_cross - first_cross) / total_periods;
        if (avg_period <= 0.0f) return 0;
        float freq_f = (float)sample_rate / avg_period;
        if (freq_f < 0.5f) return 0;
        return (uint32_t)(freq_f + 0.5f);  /* 四舍五入 */
    }
}

/* 频率自适应滤波: 用户手动选择波形类型 (g_wave) + 实测频率决定滤波方案
 * 在每个模式的 draw_waveform 前调用
 *
 * v3.1: 频率由调用者传入 (adc_measured_freq), 不再内部测频
 *       这样自动决策(模式切换/时基选择)可以在滤波前使用同一频率值,
 *       避免比较器频率污染 ADC 时基决策
 *
 * v3.2: EQ 模式跳过折返修复和时域滤波 (相位域数据不适用时域处理) */

/* 过零计数: 统计缓冲中信号跨过中点的次数 (v3.4: 适用0-4095全范围)
 * 用于启发式时基选择, 不依赖频率测量
 *   过零次数/2 ≈ 缓冲中的信号周期数
 *   >200 过零 (>100周期) = 视觉上太多 = 需要更快时基/EQ
 *   <2   过零 (<1周期)  = 不足一周期或奈奎斯特边界
 * 返回: 过零次数 */
static uint32_t count_zero_crossings(const uint16_t *samples, uint16_t count)
{
    uint16_t vmin = 65535, vmax = 0;
    uint16_t i;
    for (i = 0; i < count; i++) {
        if (samples[i] < vmin) vmin = samples[i];
        if (samples[i] > vmax) vmax = samples[i];
    }
    uint16_t mid = ((uint16_t)vmin + (uint16_t)vmax) >> 1;

    uint32_t crossings = 0;
    for (i = 1; i < count; i++) {
        if ((samples[i-1] < mid && samples[i] >= mid) ||
            (samples[i-1] >= mid && samples[i] < mid)) {
            crossings++;
        }
    }
    return crossings;
}

/* ===== 频率自适应滤波 (v3.2) =====
 *
 * v3.2 关键修复: EQ 等效采样模式的数据是相位域排列 (0→2π),
 * 时域的折返修复和滑动平均滤波会破坏相位信息, 必须跳过。
 *
 * @param adc_measured_freq  ADC 缓冲实测频率 (Hz), 0=未测到, 回退到 g_measure.freq */
static void scope_apply_adaptive_filter(uint32_t adc_measured_freq)
{
    wave_type_t wt   = (wave_type_t)g_wave;
    uint32_t    freq = adc_measured_freq;

    if (freq == 0) {
        freq = g_measure.freq;
    }

    /* v3.2: EQ 模式跳过时域处理 (数据是相位域, 不是时域!)
     * 折返修复和滑动滤波在相位域会产生伪影 */
    if (!(g_scope_mode == 2 && g_ext_adc_mode == EXT_ADC_MODE_EQUIV)) {
        wave_repair_foldback(g_data.samples, SCOPE_SAMPLE_COUNT, wt);
        wave_apply_freq_filter(g_data.samples, SCOPE_SAMPLE_COUNT, wt, freq);

        /* 正弦表拟合 (所有时域模式: RT/MCU/FPGA) */
        uint32_t sample_rate;
        if (g_scope_mode == 2) {
            sample_rate = ext_timebase_to_rate(g_timebase);
        } else {
            sample_rate = timebase_to_sample_rate(g_timebase);
        }
        wave_sine_table_fit(g_data.samples, SCOPE_SAMPLE_COUNT, wt,
                            freq, sample_rate);
    }
    /* EQ 模式: 裸数据直接显示, 不做任何时域后处理 */
}
static uint8_t trig_mode_to_fpga(scope_trigger_mode_t m)
{
    switch (m) {
        case SCOPE_TRIGGER_AUTO:   return 0;
        case SCOPE_TRIGGER_NORMAL: return 1;
        case SCOPE_TRIGGER_SINGLE: return 2;
        default:                   return 0;
    }
}

/* =========================================================================
 * FPGA 数据回调函数（在 fpga_comm_poll 上下文中被调用）
 * ========================================================================= */

static void on_fpga_freq(uint32_t freq_hz)
{
    /* 频率值由 FPGA freq_counter 自动上报 (CMD=0x01), 直接更新测量值
     * 不依赖 ADC 数据, 即使未接 ADC 也能在屏幕上显示频率 */
    g_measure.freq   = freq_hz;
    g_measure.period = (freq_hz > 0) ? (1000.0f / (float)freq_hz) : 0.0f;
    g_freq_updated   = 1;
}

static void on_fpga_measure(const fpga_measure_result_t *result)
{
    /* 缓存最新测量结果, 主循环在下一次刷新时读取 */
    g_fpga_measure = *result;
    g_fpga_measure_updated = 1;

    /* 自动模式切换: 频率跨越 50kHz 阈值
     *   > 50kHz: 实时采样点数不足 → 切换到等效采样
     *   ≤ 50kHz: 等效采样速度太慢 → 切换回实时采样 */
    if (result->frequency > 50000 && g_sample_mode == 0)
        g_mode_switch_pending = 1;   /* 请求切换到等效 */
    else if (result->frequency <= 50000 && g_sample_mode == 1)
        g_mode_switch_pending = 2;   /* 请求切换回实时 */
}

static void on_fpga_wave_point(uint16_t value, uint16_t index)
{
    (void)index;   /* index 由本状态机维护, FPGA 突发回传不携带序号 */
    g_wave_pt_cnt++;  /* 调试: 每次回调计一次数 */
    /* FPGA ADC 12-bit (0~4095) → 8-bit (0~255) 用于 UI 绘制 */
    if (!g_wave_xfer_active)
        return;
    if (g_wave_xfer_cnt < SCOPE_SAMPLE_COUNT) {
        g_data.samples[g_wave_xfer_cnt] = (uint16_t)(value >> 4);
        g_wave_xfer_cnt++;
        g_wave_xfer_to = 0;   /* 收到点, 重置超时 */
        if (g_wave_xfer_cnt >= SCOPE_SAMPLE_COUNT) {
            g_wave_xfer_active = 0;   /* 一帧接收完成 */
            g_wave_xfer_cnt    = 0;
            g_waveform_updated = 1;
            g_wave_frame_cnt++;       /* 调试: 完整帧 +1 */
        }
    }
}

static void on_fpga_error(uint8_t error_code)
{
    /* 通信错误回调, LED_L7 闪烁指示 */
    (void)error_code;
}

/* =========================================================================
 * 静态 UI 重画
 * ========================================================================= */

/**
 * @brief  重画所有静态 UI (网格 + 左刻度 + 时间刻度 + 触发线 + 测量面板 + 顶部/底部栏)
 * @note   在 init 与状态变化时调用, 约 50ms
 */
static void scope_redraw_static_ui(void)
{
    /* 网格 + 波形区背景 */
    scope_ui_clear_waveform();
    scope_ui_draw_grid();

    /* 左侧电压刻度 */
    scope_ui_draw_voltage_scale(g_range);

    /* 波形区底部时间刻度 */
    scope_ui_draw_time_scale(g_timebase);

    /* 触发线 (横向电平 + 纵向位置) */
    scope_ui_draw_trigger_lines(g_trig_level, g_range);

    /* 右侧测量面板 */
    scope_ui_draw_measure_panel(&g_measure);

    /* 顶部参数栏 + 底部状态栏 (含菜单高亮) */
    scope_ui_draw_top_bar(g_range, g_timebase, &g_measure, g_state, g_coupling, g_trig);
    scope_ui_draw_bottom_bar(g_wave, g_state, g_menu_item, g_range, g_timebase);

    /* 清除波形历史 (避免下一帧用旧坐标擦除新位置) */
    scope_ui_reset_waveform();
}

/* 重画层次 (按需重画, 避免每次按键都清屏重画 ~90ms 导致卡顿) */
typedef enum {
    REDRAW_NONE = 0,        /* 无变化 */
    REDRAW_BOTTOM_ONLY,     /* 只重画底部栏 (~15ms): 菜单切换 / Wave 调节 */
    REDRAW_BARS,            /* 重画顶部栏 + 底部栏 (~25ms): Run/Stop 切换 */
    REDRAW_SCALE,           /* 重画刻度 + 触发线 + 顶部栏 + 底部栏 (~40ms): Range/Timebase 调节 */
    REDRAW_FULL             /* 重画整个静态 UI (~90ms): AUTO (会改 range/timebase) */
} scope_redraw_level_t;

/* =========================================================================
 * 键盘处理
 * ========================================================================= */

/**
 * @brief  处理键盘事件
 *
 * @return 重画层次 (见 scope_redraw_level_t)
 * @note   交互逻辑:
 *           UP/DOWN  — 切换菜单项 (循环 0~4)
 *           LEFT/RIGHT — 调节当前项的值 (Range/Timebase/Wave)
 *           OK       — 对 AUTO 项执行自动设置; 对 Run/Stop 项切换运行/暂停
 *           AUTO 快捷键  — 直接执行 AUTO
 *           RUNSTOP 快捷键 — 直接切换运行/暂停
 *
 *         FPGA 联动: 调节 Range/Timebase/触发 后同步下发 FPGA 配置命令
 */
static scope_redraw_level_t scope_process_keyboard(void)
{
    scope_key_t key = scope_keyboard_scan();
    if (key == SCOPE_KEY_NONE) {
        return REDRAW_NONE;
    }

    switch (key) {
    case SCOPE_KEY_UP:
        /* 菜单项上移 (循环) — 只需重画底部栏高亮 */
        g_menu_item = (scope_menu_item_t)((g_menu_item + SCOPE_MENU_MAX - 1) % SCOPE_MENU_MAX);
        return REDRAW_BOTTOM_ONLY;

    case SCOPE_KEY_DOWN:
        /* 菜单项下移 (循环) — 只需重画底部栏高亮 */
        g_menu_item = (scope_menu_item_t)((g_menu_item + 1) % SCOPE_MENU_MAX);
        return REDRAW_BOTTOM_ONLY;

    case SCOPE_KEY_LEFT:
    case SCOPE_KEY_RIGHT:
        /* 左右调节当前项的值 */
        {
            int8_t dir = (key == SCOPE_KEY_RIGHT) ? 1 : -1;
            switch (g_menu_item) {
            case SCOPE_MENU_AUTO:
                /* AUTO 项左右无操作 */
                return REDRAW_NONE;
            case SCOPE_MENU_RANGE:
                /* Range 变化: 影响电压刻度 + 触发线 + 顶部栏 + 底部栏 */
                g_range = (scope_range_t)((g_range + dir + SCOPE_RANGE_MAX) % SCOPE_RANGE_MAX);
                g_trig_level = scope_get_vdiv(g_range) / 2;
                if (g_scope_mode == 0) {
                    /* FPGA 模式: 同步触发电平到 FPGA */
                    fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
                }
                return REDRAW_SCALE;
            case SCOPE_MENU_WAVE:
                /* Wave 变化: 只影响底部栏显示 (波形区下一帧自动刷新) */
                g_wave = (scope_wave_t)((g_wave + dir + SCOPE_WAVE_MAX) % SCOPE_WAVE_MAX);
                return REDRAW_BOTTOM_ONLY;
            case SCOPE_MENU_TIMEBASE:
                /* Timebase 变化: 影响时间刻度 + 顶部栏 + 底部栏 + 采样率 */
                g_timebase = (scope_timebase_t)((g_timebase + dir + SCOPE_TIMEBASE_MAX) % SCOPE_TIMEBASE_MAX);
                if (g_scope_mode == 0) {
                    /* FPGA 模式: 同步采样率到 FPGA */
                    fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                           0, 0, trig_mode_to_fpga(g_trig));
                } else if (g_scope_mode == 1) {
                    /* MCU-ADC 模式: 重启板载 ADC 采样 */
                    adc_scope_start_frame(g_timebase);
                } else {
                    /* Ext-ADC 模式: 重启外部 ADC 实时采样 (v2.1: 之前遗漏) */
                    ext_adc_stop();
                    ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
                }
                return REDRAW_SCALE;
            case SCOPE_MENU_RUNSTOP:
                /* Run/Stop 项左右无操作 */
                return REDRAW_NONE;
            case SCOPE_MENU_ADCSRC:
                /* 采样源切换: 0=FPGA → 1=MCU → 2=Ext → 0 (循环)
                 * 左键反向, 右键正向; 停旧源, 启新源, 重画全部 UI */
                {
                    /* 停止旧数据源 */
                    if (g_scope_mode == 0) {
                        g_wave_xfer_active = 0;
                        g_waveform_updated = 0;
                        fpga_comm_stop_sample();
                    } else if (g_scope_mode == 1) {
                        adc_scope_stop_frame();
                        if (g_mcu_eq_active) {
                            fpga_comm_stop_sample();
                            g_mcu_eq_active = 0;
                        }
                    } else {
                        ext_adc_stop();
                    }
                    /* 循环切换 */
                    g_scope_mode = (uint8_t)((g_scope_mode + dir + 3) % 3);
                    /* 启动新数据源 */
                    if (g_scope_mode == 0) {
                        fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                               0, 0, trig_mode_to_fpga(g_trig));
                        fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
                    } else if (g_scope_mode == 1) {
                        adc_scope_start_frame(g_timebase);
                    } else {
                        ext_adc_init();
                        ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
                    }
                    scope_redraw_static_ui();
                }
                return REDRAW_NONE;  /* 已手动重画 */
            default:
                return REDRAW_NONE;
            }
        }

    case SCOPE_KEY_OK:
        /* OK 确认: 对 AUTO 项执行自动设置; 对 Run/Stop 项切换运行/暂停 */
        switch (g_menu_item) {
        case SCOPE_MENU_AUTO:
            /* 用最新测量数据执行 AUTO (FPGA 持续上报, g_measure 通常已是最新) */
            if (g_fpga_measure_updated) {
                g_fpga_measure_updated = 0;
                measurement_convert(&g_measure, &g_fpga_measure, g_range);
            }
            scope_auto_set(&g_data, &g_measure,
                           &g_range, &g_timebase, &g_trig_level,
                           &g_trig, &g_coupling);
            /* AUTO 改了 range/timebase/trig, 同步到 FPGA */
            fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
            fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                   0, 0, trig_mode_to_fpga(g_trig));
            return REDRAW_FULL;
        case SCOPE_MENU_RUNSTOP:
            g_state = (g_state == SCOPE_STATE_RUN) ? SCOPE_STATE_STOP : SCOPE_STATE_RUN;
            /* 状态变化: Run→启动采样, Stop→停止采样 */
            if (g_state == SCOPE_STATE_RUN) {
                if (g_scope_mode == 0) {
                    fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                           0, 0, trig_mode_to_fpga(g_trig));
                } else if (g_scope_mode == 1) {
                    adc_scope_start_frame(g_timebase);
                } else {
                    /* Ext-ADC: 根据当前模式启动 RT 或 EQ */
                    if (g_ext_adc_mode == EXT_ADC_MODE_REALTIME) {
                        s_eq_last_freq = 0;
                        ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
                    } else {
                        s_eq_last_freq = g_measure.freq > 0 ? g_measure.freq : 50000;
                        ext_adc_eq_start(g_measure.freq > 0 ? g_measure.freq : 50000);
                    }
                }
            } else {
                if (g_scope_mode == 0) {
                    fpga_comm_stop_sample();
                } else if (g_scope_mode == 1) {
                    adc_scope_stop_frame();
                    if (g_mcu_eq_active) {
                        fpga_comm_stop_sample();
                        g_mcu_eq_active = 0;
                    }
                } else {
                    ext_adc_stop();
                }
            }
            return REDRAW_BARS;
        default:
            return REDRAW_NONE;
        }

    case SCOPE_KEY_AUTO:
        /* AUTO 快捷键: 直接执行自动设置 (不论当前选中哪项) */
        if (g_fpga_measure_updated) {
            g_fpga_measure_updated = 0;
            measurement_convert(&g_measure, &g_fpga_measure, g_range);
        }
        scope_auto_set(&g_data, &g_measure,
                       &g_range, &g_timebase, &g_trig_level,
                       &g_trig, &g_coupling);
        if (g_scope_mode == 0) {
            /* FPGA 模式: 同步采样率和触发电平到 FPGA */
            fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
            fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                   0, 0, trig_mode_to_fpga(g_trig));
        } else if (g_scope_mode == 1) {
            /* MCU-ADC 模式: 重启板载 ADC */
            adc_scope_start_frame(g_timebase);
        } else {
            /* Ext-ADC 模式: 重启外部 ADC 实时采样 (v2.1: 之前遗漏) */
            ext_adc_stop();
            ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
        }
        return REDRAW_FULL;

    case SCOPE_KEY_RUNSTOP:
        /* Run/Stop 快捷键: 直接切换运行/暂停 */
        g_state = (g_state == SCOPE_STATE_RUN) ? SCOPE_STATE_STOP : SCOPE_STATE_RUN;
        if (g_state == SCOPE_STATE_RUN) {
            if (g_scope_mode == 0) {
                fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                       0, 0, trig_mode_to_fpga(g_trig));
            } else if (g_scope_mode == 1) {
                adc_scope_start_frame(g_timebase);
            } else {
                if (g_ext_adc_mode == EXT_ADC_MODE_REALTIME) {
                    s_eq_last_freq = 0;
                    ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
                } else {
                    s_eq_last_freq = g_measure.freq > 0 ? g_measure.freq : 50000;
                    ext_adc_eq_start(g_measure.freq > 0 ? g_measure.freq : 50000);
                }
            }
        } else {
            if (g_scope_mode == 0) {
                fpga_comm_stop_sample();
            } else if (g_scope_mode == 1) {
                adc_scope_stop_frame();
                if (g_mcu_eq_active) {
                    fpga_comm_stop_sample();
                    g_mcu_eq_active = 0;
                }
            } else {
                ext_adc_stop();
            }
        }
        return REDRAW_BARS;

    case SCOPE_KEY_DEBUG:
        /* '1' 键: toggle 示波器UI ⇄ UART 调试页面 */
        g_debug_mode = !g_debug_mode;
        if (g_debug_mode) {
            /* 进入调试页面: 清屏 + 画框架 */
            scope_debug_draw_frame();
            g_debug_refresh_cnt = 0;
        } else {
            /* 退出调试页面: 重画示波器静态 UI */
            scope_redraw_static_ui();
        }
        return REDRAW_NONE;   /* 调试页面不走分层重画 */

    case SCOPE_KEY_MODE:
        /* '3' 键: 循环切换采样源 0=FPGA → 1=MCU-ADC → 2=Ext-ADC → 0 */
        {
            /* 停止旧数据源 */
            if (g_scope_mode == 0) {
                g_wave_xfer_active = 0;
                g_waveform_updated = 0;
                fpga_comm_stop_sample();
            } else if (g_scope_mode == 1) {
                adc_scope_stop_frame();
                if (g_mcu_eq_active) {
                    fpga_comm_stop_sample();
                    g_mcu_eq_active = 0;
                }
            } else {
                ext_adc_stop();
            }
            /* 三态循环 */
            g_scope_mode = (g_scope_mode + 1) % 3;
            /* 启动新数据源 */
            if (g_scope_mode == 0) {
                /* FPGA 模式: 启动采样 + 触发电平 */
                fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                       0, 0, trig_mode_to_fpga(g_trig));
                fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
            } else if (g_scope_mode == 1) {
                /* MCU-ADC 模式 */
                adc_scope_start_frame(g_timebase);
            } else {
                /* Ext-ADC 模式: 初始化并启动实时采样 */
                ext_adc_init();
                ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
            }
            scope_redraw_static_ui();   /* 模式切换重画全部静态 UI */
        }
        return REDRAW_NONE;

    default:
        return REDRAW_NONE;
    }
}

/**
 * @brief  按重画层次分层重画 UI
 *
 * @param  level 重画层次 (见 scope_redraw_level_t)
 *
 * 层次说明 (从轻到重):
 *   REDRAW_BOTTOM_ONLY — 只重画底部栏 (~15ms)
 *   REDRAW_BARS       — 重画顶部栏 + 底部栏 (~25ms)
 *   REDRAW_SCALE      — 重画刻度 + 触发线 + 顶部栏 + 底部栏 (~40ms, 不清屏)
 *   REDRAW_FULL       — 重画整个静态 UI (~90ms, 含清屏)
 */
static void scope_redraw_by_level(scope_redraw_level_t level)
{
    if (level == REDRAW_NONE) {
        return;
    }

    if (level == REDRAW_FULL) {
        /* 完整重画 (含清屏 + 网格 + 波形区重置) */
        scope_redraw_static_ui();
        return;
    }

    /* 顶部栏 + 底部栏 (所有非 FULL 层次都需要重画底部栏) */
    if (level >= REDRAW_BARS) {
        scope_ui_draw_top_bar(g_range, g_timebase, &g_measure, g_state, g_coupling, g_trig);
    }
    scope_ui_draw_bottom_bar(g_wave, g_state, g_menu_item, g_range, g_timebase);

    if (level == REDRAW_SCALE) {
        /* 刻度 + 触发线 (Range/Timebase 变化时需要) */
        scope_ui_draw_voltage_scale(g_range);
        scope_ui_draw_time_scale(g_timebase);
        scope_ui_draw_trigger_lines(g_trig_level, g_range);
        /* 右侧测量面板 (Range/Timebase 变化后频率/Vpp 也会变) */
        scope_ui_draw_measure_panel(&g_measure);
        /* 清除波形区 + 波形历史 (v2.1: 修复波形叠加 Bug) */
        scope_ui_clear_waveform();
        scope_ui_reset_waveform();
    }
}

/**
 * @brief  示波器主循环
 */
void scope_main(void)
{
    /* 初始化键盘驱动 (4x4 矩阵键盘) */
    scope_keyboard_init();

    /* 调试: LED_L2 亮, 确认键盘初始化完成 */
    DL_GPIO_setPins(LED_L2_PORT, LED_L2_PIN);

    /* 初始化 FPGA 通信协议栈 (UART0 中断接收) */
    fpga_comm_init();

    /* 注册 FPGA 数据回调 */
    fpga_comm_set_callback(on_fpga_freq, on_fpga_measure,
                           on_fpga_wave_point, on_fpga_error);

    /* 初始化 MCU 板载 ADC (PA27), 默认处于非活动状态 */
    adc_scope_init();

    /* 上电后自动启动 FPGA 频率测量 (1s 门控) */
    fpga_comm_start_freq(0);

    /* 触发电平默认 Vdiv/2 */
    g_trig_level = scope_get_vdiv(g_range) / 2;

    /* 根据默认采样模式启动对应数据源 (仅非阻塞操作) */
    if (g_scope_mode == 0) {
        /* FPGA 模式: 启动 FPGA 采样 + 触发电平配置 */
        fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                               0, 0, trig_mode_to_fpga(g_trig));
        fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
    } else if (g_scope_mode == 1) {
        /* MCU-ADC 模式: 仅初始化 ADC, 首帧在主循环中触发 */
    } else {
        /* Ext-ADC 模式: 初始化并启动实时采样 (默认 1MSPS) */
        ext_adc_init();
        ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
    }

    /* 初始化 UI (清屏黑色 + 画网格) */
    scope_ui_init();

    /* 重画所有静态 UI */
    scope_redraw_static_ui();

    /* 调试: LED_L3 已让给 ADS805 D5 (v2.3) */
    /* DL_GPIO_setPins(LED_L3_PORT, LED_L3_PIN); */

    /* ========================================================================
     * DIAGNOSTIC TEST: 连续发送10次0x03(波形请求)验证FPGA RX
     * 观察: FPGA数码管最右位(cmd03_cnt)是否从0递增
     * 若仍为0 → FPGA uart_rx物理层未收到0x03帧字节
     * 若递增 → FPGA收到了0x03, 问题在MCU侧波形接收/绘制
     * ======================================================================== */
    {
        volatile uint32_t dly;

        for (int i = 0; i < 10; i++) {
            fpga_comm_request_waveform(0, SCOPE_SAMPLE_COUNT);

            /* 延时 ~200ms, 期间持续轮询处理FPGA响应(0x06/波形数据) */
            for (dly = 0; dly < 800000; dly++) {
                if ((dly & 0x3FF) == 0) {
                    fpga_comm_poll();
                }
            }
        }
    }

    while (1) {
        g_main_loop_cnt++;  /* 诊断: 心跳计数器, 若冻结则停止递增 */

        /* 1. 扫描键盘 (按重画层次分层刷新, 避免每次按键都清屏 ~90ms 卡顿) */
        scope_redraw_by_level(scope_process_keyboard());

        /* 2. FPGA 通信轮询处理 (解析响应帧, 触发回调) */
        fpga_comm_poll();

        /* 2a. FPGA 频率计数器周期性重触发 (~2s 间隔)
         * 修复: 原代码只在 init 时调用一次 fpga_comm_start_freq(0),
         *       g_measure.freq 在 Ext-ADC/MCU-ADC 模式下永远不更新。
         *       现在每 200 个主循环 (~2s) 重发 CMD=0x01 获取最新频率。 */
        s_freq_retrigger_cnt++;
        if (s_freq_retrigger_cnt >= 200) {
            s_freq_retrigger_cnt = 0;
            fpga_comm_start_freq(0);   /* 1s 门控, 1Hz 分辨率 */
        }

        /* 2b. 采样模式切换处理 (仅 FPGA 模式, 回调中设标志, 此处执行避免阻塞) */
        if (g_scope_mode == 0) {
            if (g_mode_switch_pending == 1) {
                g_mode_switch_pending = 0;
                g_sample_mode = 1;
                fpga_comm_start_eq_sample();
            } else if (g_mode_switch_pending == 2) {
                g_mode_switch_pending = 0;
                g_sample_mode = 0;
                fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                       0, 0, trig_mode_to_fpga(g_trig));
            }
        } else {
            /* Ext-ADC 模式不处理 FPGA 内部的模式切换标志 */
            g_mode_switch_pending = 0;
        }

        /* 3. 运行中: 波形 + 测量值事件驱动刷新 */
        if (g_debug_mode) {
            /* ===== 调试页面模式: 只刷新统计, 屏蔽示波器波形/测量刷新 ===== */
            /* 实时原始 ADC 码值: 每 2 个主循环 (~20ms) 请求一次 0x08, 供滚动显示 */
            g_adc_live_req_cnt++;
            if (g_adc_live_req_cnt >= 2) {
                g_adc_live_req_cnt = 0;
                fpga_comm_request_adc_live();
            }

            g_debug_refresh_cnt++;
            if (g_debug_refresh_cnt >= 50) {   /* 50×10ms = 500ms */
                g_debug_refresh_cnt = 0;

                /* 填充 ADC 调试数据 (FPGA 自动上报, g_fpga_measure 持续更新) */
                scope_adc_debug_t adc_dbg;
                adc_dbg.meas       = g_fpga_measure;   /* volatile → 值拷贝 */
                adc_dbg.range      = g_range;
                adc_dbg.wave_first = g_data.samples[0];
                adc_dbg.valid      = fpga_comm_is_connected();
                scope_debug_set_adc_data(&adc_dbg);

                /* 填充 Ext-ADC 诊断数据 (实时读取 GPIOA → TIMG0 ISR 状态) */
                scope_ext_adc_debug_t ext_dbg;
                ext_dbg.scope_mode    = g_scope_mode;
                ext_dbg.adc_mode      = g_ext_adc_mode;
                ext_dbg.timer_running = g_timer_running;
                ext_dbg.frame_ready   = ext_adc_frame_ready() ? 1 : 0;
                ext_dbg.isr_cnt       = g_ext_isr_cnt;
                ext_dbg.frame_idx     = g_frame_idx;
                ext_dbg.timer_load    = g_timer_load;
                ext_dbg.last_raw      = ext_adc_get_last_raw();
                ext_dbg.frame_min     = g_frame_min;
                ext_dbg.frame_max     = g_frame_max;
                ext_dbg.freq_hz       = g_measure.freq;
                ext_dbg.stall_cnt     = g_wave_stall_cnt;
                ext_dbg.eq_step       = g_eq_step_ticks;
                scope_debug_set_ext_adc_data(&ext_dbg);

                scope_debug_refresh_stats();
            }
        } else if (g_scope_mode == 1) {
            /* ===== MCU-ADC 模式: 使用 MCU 板载 ADC 采样波形, FPGA 仅提供测频 ===== */
            if (g_state == SCOPE_STATE_RUN) {
                /* 上一帧就绪 → 取帧绘制 */
                if (adc_scope_is_frame_ready()) {
                    adc_scope_get_frame(g_data.samples, &g_measure);
                    scope_apply_adaptive_filter(g_measure.freq);
                    scope_ui_draw_waveform(g_data.samples, SCOPE_SAMPLE_COUNT);

                    /* 自适应时基: 根据实测频率自动调整, 保持屏幕约3周期
                     * MCU-ADC 最快 20µs/div (板载 ADC ~1MSPS 上限) */
                    if (g_measure.freq >= 100) {
                        scope_timebase_t new_tb = scope_auto_pick_timebase(g_measure.freq);
                        if (new_tb < SCOPE_TIMEBASE_20US) new_tb = SCOPE_TIMEBASE_20US;
                        g_timebase = new_tb;
                    }
                }

                /* 等效采样模式管理: freq >30kHz → FPGA等效采样 (5ns精度延时脉冲)
                 *   freq ≤30kHz → TRIG_OUT 直通比较器方波 (EVENT触发) */
                if (g_measure.freq > 30000 && !g_mcu_eq_active) {
                    fpga_comm_start_eq_sample();   /* 0x07: FPGA→等效模式, TRIG_OUT=eq_sample_req */
                    g_mcu_eq_active = 1;
                } else if (g_measure.freq <= 30000 && g_mcu_eq_active) {
                    fpga_comm_stop_sample();        /* 0x04: FPGA→退出等效, TRIG_OUT=MEAS_CLK直通 */
                    g_mcu_eq_active = 0;
                }

                /* 启动下一帧 (阻塞采集, 完成后自动置 frame_ready) */
                adc_scope_start_frame(g_timebase);
            }
            /* 频率由 FPGA 持续提供 (测频功能独立于采样模式) */
            if (g_freq_updated) {
                g_freq_updated = 0;
                scope_ui_draw_top_bar(g_range, g_timebase, &g_measure,
                                      g_state, g_coupling, g_trig);
            }
        } else if (g_scope_mode == 2) {
            /* ===== Ext-ADC 模式: 外部 ADS805 RT/EQ 双模 (v3.6 纯手动) =====
             *
             * 12bit修复 (v3.4): count_zero_crossings/scope_estimate_freq_from_buffer 适配0-4095
             * 纯手动 (v3.6): 不做任何自动时基/EQ切换, 隔离显示问题 */
            static uint32_t adc_freq_ema   = 0;

            if (g_state == SCOPE_STATE_RUN) {
                if (ext_adc_frame_ready()) {
                    uint16_t n = ext_adc_get_frame(g_data.samples, SCOPE_SAMPLE_COUNT);

                    if (g_ext_adc_mode == EXT_ADC_MODE_REALTIME) {
                        /* RT: 测频(仅用于显示) + 画图, 不调整时基 */
                        uint32_t raw_freq = scope_estimate_freq_from_buffer(
                            g_data.samples, n, ext_timebase_to_rate(g_timebase));
                        if (raw_freq > 0) {
                            if (adc_freq_ema == 0) adc_freq_ema = raw_freq;
                            else adc_freq_ema = (adc_freq_ema * 7 + raw_freq) / 8;
                        }
                        scope_apply_adaptive_filter(adc_freq_ema);
                        scope_ui_draw_waveform(g_data.samples, n);
                        g_wave_stall_cnt = 0;
                    } else {
                        /* EQ: 只画图 */
                        scope_apply_adaptive_filter(0);
                        scope_ui_draw_waveform(g_data.samples, n);
                        g_wave_stall_cnt = 0;
                    }

                } else {
                    g_wave_stall_cnt++;
                    if (g_wave_stall_cnt > 500) {
                        g_wave_stall_cnt = 0;
                        ext_adc_stop();
                        if (g_ext_adc_mode == EXT_ADC_MODE_REALTIME) {
                            s_eq_last_freq = 0;
                            ext_adc_rt_start(ext_timebase_to_rate(g_timebase));
                        } else {
                            s_eq_last_freq = g_measure.freq > 0 ? g_measure.freq : 50000;
                            ext_adc_eq_start(g_measure.freq > 0 ? g_measure.freq : 50000);
                        }
                    }
                }
            }

            if (g_freq_updated) {
                g_freq_updated = 0;
                scope_ui_draw_top_bar(g_range, g_timebase, &g_measure,
                                      g_state, g_coupling, g_trig);
            }
        } else if (g_state == SCOPE_STATE_RUN) {
            /* 3a. 波形请求/接收状态机 (FPGA 一次请求 → 流式回传 SCOPE_SAMPLE_COUNT 点) */
            if (g_wave_xfer_active) {
                /* 正在接收: 等待 FPGA 回传; 超时 (~2s) 放弃本次, 重新请求
                 * 设 2s 而非 1s: buffer_ready 自触发周期约 1.23s @ 40kSPS (2048 点),
                 * 1s 超时会在 buffer 重填期间误触发重试, 2s 留足余量 */
                g_wave_xfer_to++;
                if (g_wave_xfer_to > 200) {
                    g_wave_xfer_active = 0;
                    g_wave_xfer_cnt    = 0;
                    g_wave_xfer_to     = 0;
                }
            } else {
                /* 空闲: 每 ~50ms 发起一次波形读取 */
                waveform_request_timer++;
                if (waveform_request_timer >= 5) {
                    waveform_request_timer = 0;
                    g_wave_xfer_cnt    = 0;
                    g_wave_xfer_to     = 0;
                    g_wave_xfer_active = 1;
                    g_wave_req_cnt++;   /* 调试: 请求计数 +1 */
                    fpga_comm_request_waveform(0, SCOPE_SAMPLE_COUNT);
                    g_wave_req_done++;  /* 调试: 若 send_cmd 阻塞则此行永不执行 */
                }
            }

            /* 3b. 波形数据就绪 → 绘制 (增量刷新) */
            if (g_waveform_updated) {
                g_waveform_updated = 0;
                scope_apply_adaptive_filter(g_measure.freq);
                scope_ui_draw_waveform(g_data.samples, SCOPE_SAMPLE_COUNT);
                g_wave_stall_cnt = 0;  /* 有波形绘制, 复位停顿计数 */

                /* 自适应时基: 根据实测频率自动调整, 保持屏幕约3周期 (实时模式) */
                if (g_measure.freq >= 100 && g_sample_mode == 0) {
                    scope_timebase_t new_tb = scope_auto_pick_timebase(g_measure.freq);
                    if (new_tb != g_timebase) {
                        g_timebase = new_tb;
                        fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                               0, 0, trig_mode_to_fpga(g_trig));
                    }
                }
            } else {
                /* 波形停顿检测: ~5s 无帧绘制 → 复位 FPGA 采样状态机 */
                g_wave_stall_cnt++;
                if (g_wave_stall_cnt > 500) {
                    g_wave_stall_cnt = 0;
                    /* 强制复位: 先停采样, 再重发采样启动 + 触发电平 */
                    fpga_comm_stop_sample();
                    fpga_comm_start_sample((uint16_t)timebase_to_sample_rate(g_timebase),
                                           0, 0, trig_mode_to_fpga(g_trig));
                    fpga_comm_set_trigger_level(trig_level_v_to_adc(g_trig_level, g_range));
                    /* 复位本地传输状态, 下一轮循环自动发起波形请求 */
                    g_wave_xfer_active = 0;
                    g_wave_xfer_cnt    = 0;
                    g_wave_xfer_to     = 0;
                    waveform_request_timer = 5;  /* 立即触发新请求 */
                }
            }

            /* 3c. 测量数据更新 → 刷新顶部栏 + 测量面板 */
            if (g_fpga_measure_updated) {
                g_fpga_measure_updated = 0;
                measurement_convert(&g_measure, &g_fpga_measure, g_range);
                scope_ui_draw_top_bar(g_range, g_timebase, &g_measure,
                                      g_state, g_coupling, g_trig);
                scope_ui_draw_measure_panel(&g_measure);
            }

            /* 3d. 频率更新 → 刷新顶部栏 (不依赖 ADC, 独立显示) */
            if (g_freq_updated) {
                g_freq_updated = 0;
                scope_ui_draw_top_bar(g_range, g_timebase, &g_measure,
                                      g_state, g_coupling, g_trig);
            }
        } else {
            /* STOP 状态: 放弃进行中的波形传输 */
            g_wave_xfer_active = 0;
            g_wave_xfer_cnt    = 0;
            g_wave_xfer_to     = 0;
        }

        /* 4. 帧延时 (10ms, 约 100fps 键盘扫描 + 事件轮询) */
        LCD_delay_ms(10);
    }
}
