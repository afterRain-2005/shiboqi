/**
 * @file    measurement.c
 * @brief   测量数据管理与格式化实现
 */

#include "measurement.h"
#include <stdio.h>
#include <math.h>

/* =========================================================================
 * 内部辅助：获取量程满量程电压 (V)
 * ========================================================================= */
static float get_full_scale_v(scope_range_t range)
{
    switch (range) {
        case SCOPE_RANGE_0_1X:  return RANGE_0_1X_FULL_SCALE;
        case SCOPE_RANGE_2X:    return RANGE_2X_FULL_SCALE;
        case SCOPE_RANGE_100X:  return RANGE_100X_FULL_SCALE;
        default:                return 5.0f;
    }
}

/* =========================================================================
 * API 实现
 * ========================================================================= */

void measurement_convert(scope_measure_t *m, const fpga_measure_result_t *fr,
                         scope_range_t range)
{
    float full_scale_v = get_full_scale_v(range);

    m->freq   = fr->frequency;
    m->vmax   = measurement_adc_to_voltage(fr->peak_max, range);
    m->vmin   = measurement_adc_to_voltage(fr->peak_min, range);
    m->vpp    = m->vmax - m->vmin;
    m->vavg   = (m->vmax + m->vmin) / 2.0f;

    /* RMS: Q12 定点 → 浮点 */
    /* Q12 格式: 真实值 = Q12值 / 4096 */
    float rms_adc = (float)(fr->rms) / 4096.0f;
    m->vrms = rms_adc * full_scale_v / ADC_FULL_SCALE;

    /* 周期 */
    m->period = (fr->period_ns > 0) ? ((float)fr->period_ns / 1000000.0f) : 0.0f; /* ns → ms */

    /* 占空比: 粗估 (基于峰值中点) */
    if (m->vpp > 0.01f) {
        m->duty = 50.0f;  /* 对称波形默认 50%, 精确值需 FPGA 提供脉宽 */
    } else {
        m->duty = 0.0f;
    }

    m->rise_time = 0.0f;  /* 暂不支持上升时间测量 */
}

float measurement_adc_to_voltage(uint16_t adc_val, scope_range_t range)
{
    float full_scale_v = get_full_scale_v(range);
    return ((float)adc_val / ADC_FULL_SCALE) * full_scale_v;
}

char *measurement_format_freq(uint32_t freq_hz, char *buf)
{
    if (freq_hz >= 1000000) {
        snprintf(buf, 16, "%.3f MHz", (float)freq_hz / 1000000.0f);
    } else if (freq_hz >= 1000) {
        snprintf(buf, 16, "%.3f kHz", (float)freq_hz / 1000.0f);
    } else if (freq_hz >= 1) {
        snprintf(buf, 16, "%lu Hz", (unsigned long)freq_hz);
    } else {
        snprintf(buf, 16, "0 Hz");
    }
    return buf;
}

char *measurement_format_voltage(float voltage, char *buf)
{
    if (voltage < 1.0f) {
        snprintf(buf, 16, "%.1f mV", voltage * 1000.0f);
    } else {
        snprintf(buf, 16, "%.3f V", voltage);
    }
    return buf;
}

/* =========================================================================
 * 量程/时基 查询 (原 scope_input.c, 迁移至此)
 * ========================================================================= */

/* 量程对应的 V/div (每格电压 V): full_scale_v / 8 格
 *   ADS805 2V 满量程 → 量程映射下的满量程:
 *   RANGE_0_1X: 20V / 8 = 2.5 V/div
 *   RANGE_2X:   1V  / 8 = 0.125 V/div
 *   RANGE_100X: 20mV / 8 = 0.0025 V/div */
static const float range_vdiv[SCOPE_RANGE_MAX] = {2.5f, 0.125f, 0.0025f};

/* 时基对应的每格时间 (ms)
 * 100ns/div 和 2µs/div 用于 EQ 等效采样模式, RT 模式下自动降级
 *   - 100ns/div: EQ 1MHz T=1µs → 1µs/10 = 100ns/div
 *   - 2µs/div:   EQ 50kHz T=20µs → 20µs/10 = 2µs/div
 *   - 20ms/div:  比赛要求, RT 5.12kSPS */
static const float timebase_ms[SCOPE_TIMEBASE_MAX] = {
    0.0001f, 0.002f, 0.02f, 0.1f, 1.0f, 5.0f, 10.0f, 20.0f
};

float scope_get_vdiv(scope_range_t range)
{
    if (range >= SCOPE_RANGE_MAX) return 1.0f;
    return range_vdiv[range];
}

float scope_get_tdiv_ms(scope_timebase_t tb)
{
    if (tb >= SCOPE_TIMEBASE_MAX) return 1.0f;
    return timebase_ms[tb];
}
