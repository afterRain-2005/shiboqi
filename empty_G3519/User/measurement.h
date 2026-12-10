/**
 * @file    measurement.h
 * @brief   测量数据管理与格式化接口
 * @note    将 FPGA 原始数据转换为 scope_ui 使用的 scope_measure_t 格式
 */

#ifndef __MEASUREMENT_H
#define __MEASUREMENT_H

#include "fpga_comm.h"
#include "scope_ui.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 每个量程的信号输入 → ADC 输入 → 量程满量程电压
 *
 * ADS805 模拟输入范围: 0 ~ 2.0V (内部基准 2.5V, 单端模式)
 *   ADC 码值 4095 = 2.0V  (不是 5.0V!)
 *
 * 量程映射 (从信号输入反推, 令 ADC=2V 时的输入电压):
 *   0.1x 衰减: 信号输入×0.1 → ADC       → 满量程 = 2.0V / 0.1 = 20.0V
 *   2x   放大: 信号输入×2   → ADC       → 满量程 = 2.0V / 2   = 1.0V
 *   100x 放大: 信号输入×100 → ADC       → 满量程 = 2.0V / 100 = 0.02V (20mV)
 *
 * V/div: 屏宽 8 格, 每格 = full_scale / 8
 *   RANGE_0_1X: 20V / 8 = 2.5 V/div
 *   RANGE_2X:   1V  / 8 = 0.125 V/div (125mV/div)
 *   RANGE_100X: 20mV / 8 = 2.5 mV/div
 * ========================================================================= */
#define RANGE_0_1X_FULL_SCALE   20.0f    /* 0.1倍衰减: 输入20V → ADC 2V */
#define RANGE_2X_FULL_SCALE     1.0f     /* 2倍放大: 输入1V → ADC 2V */
#define RANGE_100X_FULL_SCALE   0.02f    /* 100倍放大: 输入20mV → ADC 2V */

/* ADC 满量程值 */
#define ADC_FULL_SCALE          4095.0f  /* 12-bit ADC */

/* =========================================================================
 * API 函数
 * ========================================================================= */

/**
 * @brief  将 FPGA 测量原始值转换为 scope_measure_t
 * @param  m      输出 scope_measure_t 结构
 * @param  fr     FPGA 原始测量结果
 * @param  range  当前量程
 */
void measurement_convert(scope_measure_t *m, const fpga_measure_result_t *fr,
                         scope_range_t range);

/**
 * @brief  将 ADC 原始值转换为电压 (V)
 * @param  adc_val ADC 原始值 (0~4095)
 * @param  range   当前量程
 * @return 电压值 (V)
 */
float measurement_adc_to_voltage(uint16_t adc_val, scope_range_t range);

/**
 * @brief  将频率格式化为显示字符串
 * @param  freq_hz 频率 Hz
 * @param  buf     输出缓冲区 (至少 16 字节)
 * @return buf
 */
char *measurement_format_freq(uint32_t freq_hz, char *buf);

/**
 * @brief  将电压格式化为显示字符串
 * @param  voltage 电压值 V
 * @param  buf     输出缓冲区 (至少 16 字节)
 * @return buf
 */
char *measurement_format_voltage(float voltage, char *buf);

/* =========================================================================
 * 量程/时基 查询 (原 scope_input.c, 迁移至此)
 * ========================================================================= */

/**
 * @brief  获取量程对应的 V/div (每格电压)
 */
float scope_get_vdiv(scope_range_t range);

/**
 * @brief  获取时基对应的 t/div (每格时间, 单位 ms)
 */
float scope_get_tdiv_ms(scope_timebase_t tb);

#ifdef __cplusplus
}
#endif

#endif /* __MEASUREMENT_H */
