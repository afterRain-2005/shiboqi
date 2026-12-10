/**
 * @file    adc_scope.h
 * @brief   MCU 板载 ADC 采样模式 (替代 FPGA 外部 ADC)
 * @note    使用 ADC12 + TIMG0 中断驱动采样
 *          仅在键盘切换到 "MCU-ADC 模式" 时启用, 不干扰原有 FPGA 模式
 */
#ifndef __ADC_SCOPE_H
#define __ADC_SCOPE_H

#include "scope_ui.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== 初始化 ========== */
/**
 * @brief  初始化 ADC12 (PA27) + TIMG0
 * @note   在 SYSCFG_DL_init 之后调用一次
 *         - ADC12: 单次模式, 软件触发, 通道0, SYSOSC时钟
 *         - TIMG0: 后续在 start_frame 中配置周期
 */
void adc_scope_init(void);

/* ========== 采样控制 ========== */
/**
 * @brief  启动一帧 MCU-ADC 采样
 * @param  tb  时基 (决定采样率)
 * @note   非阻塞: 配置 TIMG0 周期中断, 每周期 TIMG0 ISR 触发 ADC,
 *         转换完成后 ADC ISR 将结果存入缓冲。
 *         收满 SCOPE_SAMPLE_COUNT 点后自动停止, 设置 frame_ready 标志。
 */
void adc_scope_start_frame(scope_timebase_t tb);

/**
 * @brief  获取帧就绪标志
 * @return 1=一帧采集完成, 0=采集中/未启动
 */
uint8_t adc_scope_is_frame_ready(void);

/**
 * @brief  取走当前帧数据 + 测量值
 * @param  buffer   输出: 1024 个 12-bit ADC 原始值 (0~4095)
 * @param  measure  输出: 计算后的测量值
 * @note   调用后内部 frame_ready 清除
 */
void adc_scope_get_frame(uint16_t *buffer, scope_measure_t *measure);

/**
 * @brief  停止当前采样 (模式切换/STOP 时调用)
 */
void adc_scope_stop_frame(void);

/* ========== 辅助换算 ========== */
/**
 * @brief  时基 → 采样率 (Hz)
 */
uint32_t adc_scope_timebase_to_rate(scope_timebase_t tb);

/**
 * @brief  获取上一帧触发模式
 * @return 0=SOFTWARE(回退), 1=EVENT(PA28外部触发)
 */
uint8_t adc_scope_get_trigger_mode(void);

#ifdef __cplusplus
}
#endif

#endif /* __ADC_SCOPE_H */
