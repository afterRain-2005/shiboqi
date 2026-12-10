/**
 * @file    wave_detect.h
 * @brief   波形类型自动检测与自适应软件滤波 (v2.0 优化版)
 * @note    双模式检测: RT(时间连续, 边沿+极值) / EQ(相位步进, 幅值直方图)
 *          2 帧迟滞防止抖动, 排序网络替代冒泡, 乘法逆元替代除法
 */

#ifndef __WAVE_DETECT_H
#define __WAVE_DETECT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 *  波形检测结果
 * ================================================================ */
typedef enum {
    WAVE_TYPE_SINE     = 0,  /* 正弦波 */
    WAVE_TYPE_SQUARE   = 1,  /* 方波 */
    WAVE_TYPE_TRIANGLE = 2,  /* 三角波 */
    WAVE_TYPE_UNKNOWN  = 3   /* 未识别 (不滤波) */
} wave_type_t;

/* 检测模式: 告知算法采样数据的时间排列方式 */
typedef enum {
    WAVE_DETECT_MODE_RT = 0,  /* 实时采样, 相邻点时间连续 */
    WAVE_DETECT_MODE_EQ = 1   /* 等效采样, 相邻点跨周期排列 */
} wave_detect_mode_t;

/* 迟滞状态: 需 2 帧同类型才更新输出, 防止类型抖动 */
typedef struct {
    wave_type_t candidate;  /* 当前候选类型 */
    uint8_t     count;      /* 连续相同帧数 */
    wave_type_t output;     /* 经迟滞确认的输出类型 */
} wave_hysteresis_t;

/* ================================================================
 *  除法加速宏 (M0+ 无硬件除法, 用乘法逆元)
 *  已验证: max sum = N*255, 乘法逆元在该范围内精确等价于整除
 * ================================================================ */
#define DIV_BY_3(x) ((uint16_t)(((uint32_t)(x) * 0x5556UL) >> 16))
#define DIV_BY_5(x) ((uint16_t)(((uint32_t)(x) * 0xCCCDUL) >> 18))

/* ================================================================
 *  直方图配置
 * ================================================================ */
#define HIST_BINS      8
#define HIST_BIN_WIDTH 32   /* 256/8 = 32 */

/* ================================================================
 *  API
 * ================================================================ */

/**
 * @brief  自动检测波形类型 (根据 mode 选择检测策略)
 * @param  samples 采样数据 (8-bit 钳位后, 0~255)
 * @param  count   采样点数 (通常 1024)
 * @param  mode    检测模式 (WAVE_DETECT_MODE_RT / WAVE_DETECT_MODE_EQ)
 * @return 波形类型枚举
 *
 * RT 模式 (时间连续):
 *   统计极值区占比 + 相邻点突变率 → 查表分类
 *   适合 实时采样 / Ext-ADC RT 模式
 *
 * EQ 模式 (相位步进):
 *   构建 8-bin 幅值直方图, 相邻点无时间关联
 *   方波: 极端 bin 占比 >60%
 *   正弦: 极端 bin 占比 30~60%
 *   三角: 极端 bin 占比 <30% (均匀分布)
 *   适合 Ext-ADC EQ 模式
 *
 * 时间复杂度: O(N), 内存: O(1) + 8B 直方图
 */
wave_type_t wave_detect(const uint16_t *samples, uint16_t count,
                        wave_detect_mode_t mode);

/**
 * @brief  带迟滞的类型确认 (供渲染循环使用)
 * @param  detected  本次 wave_detect() 结果
 * @param  hs        迟滞状态 (调用方持有一个实例)
 * @return 经迟滞确认的类型 (新类型需连续 2 帧才生效)
 *
 * 用法:
 *   static wave_hysteresis_t hs = {WAVE_TYPE_UNKNOWN, 0, WAVE_TYPE_UNKNOWN};
 *   wave_type_t t = wave_detect(samples, 1024, mode);
 *   t = wave_detect_with_hysteresis(t, &hs);
 *   wave_apply_filter(samples, 1024, t);
 */
wave_type_t wave_detect_with_hysteresis(wave_type_t detected,
                                        wave_hysteresis_t *hs);

/**
 * @brief  自适应滤波 (in-place, 原地修改)
 * @param  samples  输入/输出采样数据
 * @param  count    采样点数
 * @param  type     波形类型 (由 wave_detect 返回)
 *
 * 滤波策略 (按波形适配):
 *   - 正弦波: 3 点加权移动平均 [1,2,1]/4 (高斯核, 幅值保持好)
 *   - 三角波: 3 点中值滤波 (保留尖峰角点, 不被平均模糊)
 *   - 方波:   3 点中值滤波 (去毛刺不伤边沿)
 *   - 未识别: 不滤波
 *
 * 时间复杂度: O(N), 内存: O(1)
 */
void wave_apply_filter(uint16_t *samples, uint16_t count, wave_type_t type);

/**
 * @brief  频率自适应滤波 (手动挡: 按波形+基频分档)
 * @param  samples  输入/输出采样数据
 * @param  count    采样点数
 * @param  type     波形类型
 * @param  freq_hz  实测基频 (Hz)
 *
 * 窗口宽度 (按波形+频率分档):
 *   正弦波: <500→5pt, 500~10k→3pt, ≥10k→不滤波
 *   三角/方波: <200→5pt, 200~2k→3pt, ≥2k→不滤波
 *
 * 滤波类型 (按波形适配):
 *   正弦波 → 加权移动平均 [1,4,6,4,1]/16 或 [1,2,1]/4
 *   三角波 → 中值滤波 (保留尖峰角点)
 *   方波   → 中值滤波 (去毛刺不伤边沿)
 *   未识别 → 直通
 */
void wave_apply_freq_filter(uint16_t *samples, uint16_t count,
                            wave_type_t type, uint32_t freq_hz);

/**
 * @brief  正弦表拟合校验 (对滤波后数据, 仅正弦波)
 * @param  samples     已滤波的 8-bit 数据 (in-place)
 * @param  count       采样点数
 * @param  type        波形类型 (非正弦直接返回)
 * @param  freq_hz     实测基频
 * @param  sample_rate 实时采样率 (用于相位步进)
 *
 * 原理:
 *   对已滤波的正弦波, 用 256 点 LUT 生成理论值。
 *   逐点比对: 若 |实际-理论| > 幅度*4%, 用理论值替换。
 *   本质是波形先验纠错: 已知正弦, 偏离太远的点 = 噪声/残留折叠。
 *
 * 注意: 仅对正弦波生效, 三角/方波/未识别直接返回。
 *       须在 wave_apply_freq_filter() 之后调用。
 */
void wave_sine_table_fit(uint16_t *samples, uint16_t count,
                         wave_type_t type,
                         uint32_t freq_hz, uint32_t sample_rate);

/**
 * @brief  ADC 折返修复: 利用信号连续性检测并修复流水线 ADC 过驱折叠
 * @param  samples  输入/输出采样数据 (in-place)
 * @param  count    采样点数
 * @param  type     波形类型 (仅对正弦/三角波生效, 方波直接跳过)
 *
 * 检测原理:
 *   正弦/三角波在高位区 (>200) 是连续缓变的 (相邻点差值 <10)。
 *   ADC 过驱折叠会产生不自然的跳变:
 *     - 正弦波: 跳变 >13 LSB 即判为折叠 (最严格, 保证线条流畅)
 *     - 三角波: 跳变 >50 LSB (三角线性变化快, 放宽避免误判)
 *   方波的正常边沿跳变远大于此, 跳过不处理。
 *
 * 修复策略:
 *   记录折叠起止点, 对区间内样点做线性插值,
 *   过渡自然不削平。折叠延续到缓冲区末尾则用起始值平替。
 *
 * 适用场景: Ext-ADC 模式 (ADS805 外部 ADC) 大信号输入时
 * 时间复杂度: O(N), 内存: O(1)
 */
void wave_repair_foldback(uint16_t *samples, uint16_t count,
                          wave_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* __WAVE_DETECT_H */
