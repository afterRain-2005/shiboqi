/**
 * @file    scope_auto.h
 * @brief   示波器 AUTO 自动设置算法
 * @note    AUTO 功能: 分析输入信号 → 自动选择合适量程/时基/触发电平
 *          算法参考通用示波器 AUTO 标准:
 *            1. 测 Vpp → 选量程使波形占屏幕 ~60-70%
 *            2. 测频率 → 选时基使屏幕显示 2-4 个周期
 *            3. 触发电平 = 信号中点 (Vmax+Vmin)/2
 *            4. 触发模式 = Auto (周期信号) / Normal (低频或非周期)
 *            5. 耦合方式 = DC
 */

#ifndef __SCOPE_AUTO_H
#define __SCOPE_AUTO_H

#include "scope_ui.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  AUTO 自动设置
 * @param  data         采样数据 (含 samples[], frequency, vpp)
 * @param  measure      已计算的测量值 (Vmax/Vmin/Vavg/Freq)
 * @param  out_range    输出: 自动选择的量程
 * @param  out_tb       输出: 自动选择的时基
 * @param  out_trig_lvl 输出: 触发电平 (V)
 * @param  out_trig     输出: 触发模式
 * @param  out_coup     输出: 耦合方式
 * @retval 0=成功, 1=输入无效
 * @note   调用前需先 measurement_convert() 转换 FPGA 测量值
 */
uint8_t scope_auto_set(const scope_data_t *data,
                       const scope_measure_t *measure,
                       scope_range_t         *out_range,
                       scope_timebase_t      *out_tb,
                       float                 *out_trig_lvl,
                       scope_trigger_mode_t  *out_trig,
                       scope_coupling_t      *out_coup);

/**
 * @brief  根据信号 Vpp 自动选择量程
 * @note   选择使 Vpp 占屏幕 60-70% 的最小量程 (波形尽可能大但不超)
 *         半屏 4 格 × Vdiv ≥ Vpp/0.65 → Vdiv ≥ Vpp/2.6
 */
scope_range_t scope_auto_pick_range(float vpp);

/**
 * @brief  根据信号频率自动选择时基
 * @note   选择使屏幕显示 2-4 个周期的时基 (优先接近 3 周期)
 *         屏宽 = 10×tdiv, 想让 10×tdiv ≈ 3×T → tdiv ≈ 0.3×T
 */
scope_timebase_t scope_auto_pick_timebase(uint32_t freq);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_AUTO_H */
