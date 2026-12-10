/**
 * @file    scope_auto.c
 * @brief   示波器 AUTO 自动设置算法实现
 */

#include "scope_auto.h"
#include <math.h>

/* 量程参数表 (与 measurement.c 中 range_vdiv 对应) */
static const float s_vdiv_table[SCOPE_RANGE_MAX] = {2.5f, 0.125f, 0.0025f};

/* 时基参数表 (与 measurement.c 中 timebase_ms 对应) */
static const float s_tdiv_ms_table[SCOPE_TIMEBASE_MAX] = {
    0.0001f, 0.002f, 0.02f, 0.1f, 1.0f, 5.0f, 10.0f, 20.0f
};

/**
 * 量程选择: Vdiv ≥ Vpp / 2.6 (让 Vpp 占屏幕 ~65%)
 *   - Vpp=3.2V → Vdiv≥1.23 → 选 5.0V (0.1x)
 *   - Vpp=0.8V → Vdiv≥0.31 → 选 0.5V (2x)
 *   - Vpp=0.05V → Vdiv≥0.019 → 选 0.05V (100x)
 */
scope_range_t scope_auto_pick_range(float vpp)
{
    uint8_t i;
    float   needed = vpp / 2.6f;

    for (i = 0; i < SCOPE_RANGE_MAX; i++) {
        if (s_vdiv_table[i] >= needed) {
            return (scope_range_t)i;
        }
    }
    /* Vpp 过大, 选最大量程 */
    return (scope_range_t)(SCOPE_RANGE_MAX - 1);
}

/**
 * 时基选择: 让屏幕显示 2-4 个周期 (优先 3 周期)
 *   屏宽 = 10×tdiv, 周期 T = 1000/freq (ms)
 *   想 10×tdiv ≈ 3T → tdiv ≈ 0.3T
 *   选 tdiv 使 显示周期数 N = 10×tdiv/T 落在 [2, 4] 内
 *   优先 N 接近 3
 */
scope_timebase_t scope_auto_pick_timebase(uint32_t freq)
{
    uint8_t i;
    float   T_ms;
    float   best_score = 1e9f;
    scope_timebase_t best = SCOPE_TIMEBASE_1MS;

    if (freq == 0) {
        /* 无频率信息: 选最慢时基, 显示稳定波形 */
        return SCOPE_TIMEBASE_10MS;
    }

    T_ms = 1000.0f / (float)freq;

    for (i = 0; i < SCOPE_TIMEBASE_MAX; i++) {
        float tdiv = s_tdiv_ms_table[i];
        float screen_ms = 10.0f * tdiv;        /* 屏幕总时长 */
        float N = screen_ms / T_ms;             /* 显示几个周期 */
        float score;

        /* 期望 N=3, 偏离越大分数越高 */
        if (N < 1.0f) {
            /* 显示不足 1 周期, 严重惩罚 */
            score = (3.0f - N) * 10.0f;
        } else if (N > 8.0f) {
            /* 显示超过 8 周期, 惩罚 */
            score = (N - 3.0f) * 2.0f;
        } else {
            /* [1, 8] 周期内, 优先接近 3 */
            score = (N - 3.0f) * (N - 3.0f);
        }

        if (score < best_score) {
            best_score = score;
            best = (scope_timebase_t)i;
        }
    }

    return best;
}

uint8_t scope_auto_set(const scope_data_t *data,
                       const scope_measure_t *measure,
                       scope_range_t         *out_range,
                       scope_timebase_t      *out_tb,
                       float                 *out_trig_lvl,
                       scope_trigger_mode_t  *out_trig,
                       scope_coupling_t      *out_coup)
{
    float vpp;
    uint32_t freq;
    float vdiv;

    if (data == NULL || measure == NULL ||
        out_range == NULL || out_tb == NULL ||
        out_trig_lvl == NULL || out_trig == NULL || out_coup == NULL) {
        return 1;
    }

    vpp  = measure->vpp;
    freq = measure->freq;

    /* 1. 量程 */
    *out_range = scope_auto_pick_range(vpp);
    vdiv = s_vdiv_table[*out_range];

    /* 2. 时基 */
    *out_tb = scope_auto_pick_timebase(freq);

    /* 3. 触发电平 = 信号中点 (Vmax+Vmin)/2 */
    *out_trig_lvl = (measure->vmax + measure->vmin) / 2.0f;

    /* 4. 触发模式: 频率 > 10Hz 用 Auto, 否则用 Normal */
    if (freq >= 10) {
        *out_trig = SCOPE_TRIGGER_AUTO;
    } else {
        *out_trig = SCOPE_TRIGGER_NORMAL;
    }

    /* 5. 耦合方式: 默认 DC */
    *out_coup = SCOPE_COUPLING_DC;

    return 0;
}
