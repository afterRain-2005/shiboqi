/**
 * @file    scope_debug.h
 * @brief   UART 通信调试页面 (LCD 全屏显示通信统计)
 * @note    按 '1' 键 toggle 切换示波器 UI ⇄ 调试页面
 *          数据源: fpga_comm_get_stats() (TX/RX 字节, 帧数, 校验失败等)
 */

#ifndef __SCOPE_DEBUG_H
#define __SCOPE_DEBUG_H

#include <stdint.h>
#include "fpga_comm.h"     /* fpga_measure_result_t */
#include "scope_ui.h"      /* scope_range_t */
#include "ext_adc.h"       /* ext_adc 调试变量 */

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * ADC 调试数据 (由 scope_main.c 在调试模式下填充)
 * ========================================================================= */
typedef struct {
    fpga_measure_result_t meas;        /* FPGA 原始测量结果 (peak/rms/freq/period) */
    scope_range_t         range;       /* 当前量程 (电压换算用) */
    uint16_t              wave_first;  /* 最新一帧波形首点 (8-bit, 0~255) */
    uint8_t               valid;       /* 1=已收到过测量数据 */
} scope_adc_debug_t;

/* =========================================================================
 * Ext-ADC 调试数据结构 (诊断 "频率正常但无波形" 问题)
 * ========================================================================= */
typedef struct {
    uint8_t  scope_mode;     /* 当前采样源: 0=FPGA, 1=MCU, 2=Ext */
    uint8_t  adc_mode;       /* Ext-ADC 模式: 0=RT, 1=EQ */
    uint8_t  timer_running;  /* TIMG0 运行标志 */
    uint8_t  frame_ready;    /* 帧就绪标志 */
    uint32_t isr_cnt;        /* ISR 触发总次数 */
    uint16_t frame_idx;      /* 当前帧写入位置 (0~1023) */
    uint32_t timer_load;     /* TIMG0 重载值 */
    uint16_t last_raw;       /* 最近一次 GPIOA 读取值 (0~4095) */
    uint16_t frame_min;      /* 当前帧内 ADC 最小值 */
    uint16_t frame_max;      /* 当前帧内 ADC 最大值 */
    uint32_t freq_hz;        /* 当前测频值 (FPGA UART) */
    uint32_t stall_cnt;      /* 波形停顿计数 */
    uint32_t eq_step;        /* EQ 相位步进 (tick, 0=RT模式) */
} scope_ext_adc_debug_t;

/**
 * @brief  设置 ADC 调试数据 (供右列显示)
 * @param  data  ADC 调试数据快照
 * @note   scope_main.c 在调试模式刷新前调用, 内部拷贝一份缓存
 */
void scope_debug_set_adc_data(const scope_adc_debug_t *data);

/**
 * @brief  设置 Ext-ADC 调试数据 (供 Ext-ADC 诊断列显示)
 * @param  data  Ext-ADC 调试数据快照
 */
void scope_debug_set_ext_adc_data(const scope_ext_adc_debug_t *data);

/**
 * @brief  绘制调试页面静态框架 (标题 + 分隔线 + 标签)
 * @note   进入调试模式时调用一次, 后续刷新只更新数值区
 */
void scope_debug_draw_frame(void);

/**
 * @brief  刷新调试页面统计数值 (增量, 不清屏)
 * @note   调试模式下周期性调用 (建议 500ms)
 */
void scope_debug_refresh_stats(void);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_DEBUG_H */
