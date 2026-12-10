/**
 * @file    wave_detect.c
 * @brief   波形类型自动检测与自适应滤波实现 (v2.0 优化版)
 *
 * 优化清单 (v2.0):
 *   1. 双模式检测: RT(边沿+极值) / EQ(8-bin 幅值直方图)
 *      — EQ 模式下相邻点无时间关联, 改用统计分布
 *   2. median_of_5 用排序网络 (9 次比较) 替代冒泡 (16 次)
 *   3. 移除无效边界检查 (samples 已在提取时钳位至 8-bit)
 *   4. 2 帧迟滞: wave_detect_with_hysteresis() 防止类型抖动
 *   5. 加权移动平均替代乘法逆元: 正弦波用高斯核 [1,2,1]/4 和 [1,4,6,4,1]/16
 *      (移位操作, M0+ 无惩罚), 三角波改用中值滤波保留尖峰
 */

#include "wave_detect.h"
#include <stddef.h>

/* ================================================================
 *  RT 模式检测阈值
 * ================================================================ */
#define EXTREME_PCT        10    /* 极值区: 幅值 top/bottom 10% */
#define ABRUPT_PCT         30    /* 突变阈值: 差值 >30% 幅值 */
#define SQUARE_EXTREME_MIN 40    /* 方波: 峰值处样本 >40% */
#define SINE_EXTREME_MAX   40    /* 正弦: 峰值处样本 ≤40% */
#define TRI_EXTREME_MAX    25    /* 三角: 峰值处样本 <25% */
#define ABRUPT_SQUARE_MIN   5    /* 方波: 突变点 >5% */

/* ================================================================
 *  EQ 模式检测阈值
 * ================================================================ */
#define EQ_SQUARE_EXTREME  60    /* 方波: 极端 bin 占比 >60% */
#define EQ_SINE_EXTREME    30    /* 正弦: 极端 bin 占比 >30% */
                                 /* 三角: 极端 bin 占比 <30% (均匀) */

/* ================================================================
 *  排序网络: median_of_5 (9 次比较, 无循环)
 *  参考: Knuth 排序网络, N=5 最优深度
 * ================================================================ */
static uint16_t median_of_5(uint16_t a, uint16_t b, uint16_t c,
                            uint16_t d, uint16_t e)
{
    uint16_t t;

    /* 层 1: (a,b) (c,d) */
    if (a > b) { t = a; a = b; b = t; }
    if (c > d) { t = c; c = d; d = t; }
    /* 层 2: (a,c) (b,e) */
    if (a > c) { t = a; a = c; c = t; }
    if (b > e) { t = b; b = e; e = t; }
    /* 层 3: (b,c) */
    if (b > c) { t = b; b = c; c = t; }
    /* 层 4: (d,e) (b,d) */
    if (d > e) { t = d; d = e; e = t; }
    if (b > d) { t = b; b = d; d = t; }
    /* 层 5: (c,d) */
    if (c > d) { t = c; c = d; d = t; }

    return c;  /* 中位数始终在 c 位置 */
}

/* 排序网络: median_of_3 (3 次比较, 无分支不可预测惩罚) */
static uint16_t median_of_3(uint16_t a, uint16_t b, uint16_t c)
{
    uint16_t t;
    if (a > b) { t = a; a = b; b = t; }
    if (b > c) { t = b; b = c; c = t; }
    if (a > b) { t = a; a = b; b = t; }
    return b;
}

/* ================================================================
 *  辅助: 三个数取最小 / 取最大, 去除孤立毛刺时用
 * ================================================================ */

/* ================================================================
 *  内部: RT 模式检测 (时间连续, 边沿+极值特征)
 * ================================================================ */
static wave_type_t detect_rt(const uint16_t *samples, uint16_t count)
{
    uint32_t sum = 0;
    uint16_t vmin = 255, vmax = 0;
    uint16_t i;
    uint8_t  threshold_extreme, threshold_abrupt;
    uint16_t at_extremes = 0, abrupt_cnt = 0;
    uint8_t  extremes_pct, abrupt_pct;

    /* Step 1: 扫描 min/max/sum */
    for (i = 0; i < count; i++) {
        uint16_t s = samples[i];
        if (s < vmin) vmin = s;
        if (s > vmax) vmax = s;
        sum += s;
    }

    /* 幅值过小 → 噪声 */
    if (vmax - vmin < 10) return WAVE_TYPE_UNKNOWN;

    /* Step 2: 计算阈值 */
    {
        uint16_t amp = (uint16_t)(vmax - vmin);
        threshold_extreme = (uint8_t)((amp * EXTREME_PCT) / 100);
        if (threshold_extreme < 1) threshold_extreme = 1;
        threshold_abrupt = (uint8_t)((amp * ABRUPT_PCT) / 100);
        if (threshold_abrupt < 1) threshold_abrupt = 1;
    }

    /* Step 3: 统计极值区占比 */
    {
        uint16_t lo = (uint16_t)(vmin + threshold_extreme);
        uint16_t hi = (uint16_t)(vmax - threshold_extreme);
        for (i = 0; i < count; i++) {
            uint16_t s = samples[i];
            if (s <= lo || s >= hi) at_extremes++;
        }
    }
    extremes_pct = (uint8_t)((at_extremes * 100) / count);

    /* Step 4: 统计突变次数 */
    for (i = 1; i < count; i++) {
        int16_t diff = (int16_t)samples[i] - (int16_t)samples[i - 1];
        if (diff < 0) diff = -diff;
        if ((uint16_t)diff > threshold_abrupt) abrupt_cnt++;
    }
    abrupt_pct = (uint8_t)((abrupt_cnt * 100) / count);

    /* Step 5: 分类 */
    if (extremes_pct > SQUARE_EXTREME_MIN && abrupt_pct >= ABRUPT_SQUARE_MIN) {
        return WAVE_TYPE_SQUARE;
    }
    if (extremes_pct < TRI_EXTREME_MAX) {
        return WAVE_TYPE_TRIANGLE;
    }
    if (extremes_pct <= SINE_EXTREME_MAX) {
        return WAVE_TYPE_SINE;
    }

    return WAVE_TYPE_UNKNOWN;
}

/* ================================================================
 *  内部: EQ 模式检测 (相位步进, 幅值直方图)
 *  核心思想: EQ 数据相邻点无时间关联, 但幅值分布反映波形类型
 *    - 方波: 样本集中在两端极端 bin (高+低压电平)
 *    - 正弦: arcsin 分布, 样本偏向两端但中间有过渡
 *    - 三角: 均匀分布, 各 bin 占比相近
 * ================================================================ */
static wave_type_t detect_eq(const uint16_t *samples, uint16_t count)
{
    uint16_t bins[HIST_BINS] = {0};
    uint16_t i;
    uint8_t  extreme_pct;

    /* Step 1: 构建 8-bin 直方图 (bin width = 32) */
    for (i = 0; i < count; i++) {
        uint8_t idx = (uint8_t)(samples[i] >> 5);  /* /32 = 8 bins */
        if (idx >= HIST_BINS) idx = HIST_BINS - 1;  /* 安全钳位 */
        bins[idx]++;
    }

    /* Step 2: 计算极端 bin (bin[0] + bin[7]) 占比 */
    extreme_pct = (uint8_t)(((uint32_t)(bins[0] + bins[HIST_BINS - 1]) * 100)
                            / count);

    /* Step 3: 分类 */
    if (extreme_pct > EQ_SQUARE_EXTREME) {
        return WAVE_TYPE_SQUARE;
    }
    if (extreme_pct >= EQ_SINE_EXTREME) {
        return WAVE_TYPE_SINE;
    }
    /* 均匀分布 (三角波) */
    return WAVE_TYPE_TRIANGLE;
}

/* ================================================================
 *  API 实现
 * ================================================================ */

/**
 * @brief  自动检测波形类型
 */
wave_type_t wave_detect(const uint16_t *samples, uint16_t count,
                        wave_detect_mode_t mode)
{
    if (samples == NULL || count < 10) {
        return WAVE_TYPE_UNKNOWN;
    }

    if (mode == WAVE_DETECT_MODE_EQ) {
        return detect_eq(samples, count);
    }
    return detect_rt(samples, count);
}

/**
 * @brief  带迟滞的类型确认
 */
wave_type_t wave_detect_with_hysteresis(wave_type_t detected,
                                        wave_hysteresis_t *hs)
{
    if (hs == NULL) return detected;

    if (detected == hs->candidate) {
        /* 连续同类型: 递增计数 */
        if (hs->count < 2) hs->count++;
        if (hs->count >= 2) {
            hs->output = hs->candidate;
        }
    } else {
        /* 类型变化: 重置计数, 不更新输出 (保持旧值) */
        hs->candidate = detected;
        hs->count = 1;
    }

    return hs->output;
}

/**
 * @brief  自适应滤波 (in-place)
 *
 * 滤波策略 (按波形适配):
 *   正弦波 → 加权移动平均 [1,2,1]/4 (高斯核, 幅值保持优于简单平均)
 *   三角波 → 中值滤波 (保留尖峰角点, 不被平均模糊)
 *   方波   → 中值滤波 (去毛刺不伤边沿)
 */
void wave_apply_filter(uint16_t *samples, uint16_t count, wave_type_t type)
{
    uint16_t i;

    if (samples == NULL || count < 3) return;

    switch (type) {
    case WAVE_TYPE_SINE: {
        /* 3 点加权移动平均: [1,2,1]/4 (>>2 等价于 /4) */
        uint16_t prev = samples[0];
        uint16_t curr = samples[1];
        uint16_t next = samples[2];

        samples[1] = (uint16_t)(((uint32_t)prev + curr * 2 + next) >> 2);

        for (i = 2; i < count - 1; i++) {
            prev = curr;
            curr = next;
            next = samples[i + 1];
            samples[i] = (uint16_t)(((uint32_t)prev + curr * 2 + next) >> 2);
        }
        /* 首尾不滤波 */
        break;
    }

    case WAVE_TYPE_TRIANGLE:
    case WAVE_TYPE_SQUARE: {
        /* 3 点中值滤波 (排序网络, 去毛刺不伤边沿) */
        uint16_t a = samples[0];
        uint16_t b = samples[1];
        uint16_t c;

        for (i = 1; i < count - 1; i++) {
            c = samples[i + 1];
            samples[i] = median_of_3(a, b, c);
            a = b; b = c;
        }
        break;
    }

    default:
        /* WAVE_TYPE_UNKNOWN: 直通 */
        break;
    }
}

/**
 * @brief  频率自适应滤波 (手动挡: 按波形+基频分档)
 *
 * 窗口宽度 (按波形+频率分档):
 *   正弦波 (平滑, 可接受更强滤波):
 *     freq < 500Hz   → 5 点 (强去噪)
 *     500~10kHz      → 3 点 (中等)
 *     ≥ 10kHz        → 不滤波
 *   三角波/方波 (保留尖峰/边沿):
 *     freq < 200Hz   → 5 点
 *     200~2kHz       → 3 点
 *     ≥ 2kHz         → 不滤波
 *
 * 滤波类型 (按波形适配):
 *   正弦波 → 加权移动平均 (高斯核, 幅值保持好)
 *            5 点: [1,4,6,4,1]/16
 *            3 点: [1,2,1]/4
 *   三角波 → 中值滤波 (保留尖峰角点)
 *   方波   → 中值滤波 (去毛刺不伤边沿)
 *   未识别 → 直通
 */
void wave_apply_freq_filter(uint16_t *samples, uint16_t count,
                            wave_type_t type, uint32_t freq_hz)
{
    uint16_t i;
    uint8_t window;

    if (samples == NULL || count < 3) return;

    /* 按波形+频率分档决定窗口宽度 */
    if (type == WAVE_TYPE_SINE) {
        if (freq_hz < 500) {
            window = 5;
        } else if (freq_hz < 10000) {
            window = 3;
        } else {
            return;  /* ≥10kHz 不滤波 */
        }
    } else if (type == WAVE_TYPE_TRIANGLE || type == WAVE_TYPE_SQUARE) {
        if (freq_hz < 200) {
            window = 5;
        } else if (freq_hz < 2000) {
            window = 3;
        } else {
            return;  /* ≥2kHz 不滤波 */
        }
    } else {
        return;  /* UNKNOWN: 直通 */
    }

    if (count < window) return;

    switch (type) {
    case WAVE_TYPE_SINE:
        if (window == 5) {
            /* 5 点加权移动平均: [1,4,6,4,1]/16 */
            uint16_t p2 = samples[0], p1 = samples[1];
            uint16_t c  = samples[2], n1 = samples[3], n2 = samples[4];

            samples[2] = (uint16_t)(
                ((uint32_t)p2 + p1 * 4 + c * 6 + n1 * 4 + n2) >> 4);

            for (i = 3; i < count - 2; i++) {
                p2 = p1; p1 = c; c = n1; n1 = n2;
                n2 = samples[i + 2];
                samples[i] = (uint16_t)(
                    ((uint32_t)p2 + p1 * 4 + c * 6 + n1 * 4 + n2) >> 4);
            }
        } else {
            /* 3 点加权移动平均: [1,2,1]/4 */
            uint16_t prev = samples[0], curr = samples[1];
            uint16_t next = samples[2];

            samples[1] = (uint16_t)(((uint32_t)prev + curr * 2 + next) >> 2);

            for (i = 2; i < count - 1; i++) {
                prev = curr; curr = next;
                next = samples[i + 1];
                samples[i] = (uint16_t)(((uint32_t)prev + curr * 2 + next) >> 2);
            }
        }
        break;

    case WAVE_TYPE_TRIANGLE:
    case WAVE_TYPE_SQUARE:
        if (window == 5) {
            /* 5 点中值滤波 */
            uint16_t a = samples[0], b = samples[1];
            uint16_t c = samples[2], d = samples[3], e;

            for (i = 2; i < count - 2; i++) {
                e = samples[i + 2];
                samples[i] = median_of_5(a, b, c, d, e);
                a = b; b = c; c = d; d = e;
            }
        } else {
            /* 3 点中值滤波 */
            uint16_t a = samples[0], b = samples[1], c;

            for (i = 1; i < count - 1; i++) {
                c = samples[i + 1];
                samples[i] = median_of_3(a, b, c);
                a = b; b = c;
            }
        }
        break;

    default:
        break;
    }
}

/* ================================================================
 *  ADC 折返修复: 信号连续性检测 + 线性插值 (仅三角波)
 *
 *  原理:
 *    ADS805 流水线 ADC 在输入超过 VREF 时, 输出码值会折叠回绕
 *    (而非饱和在 4095)。在 8-bit 域表现为: 波形顶部 (>200) 处
 *    突然出现大幅下跳 (典型 200+ LSB, 从 250→20), 随后恢复。
 *
 *  为何跳过正弦波:
 *    正弦表拟合 (wave_sine_table_fit) 已逐点比对理论值替换,
 *    能正确处理折叠伪影。若在此额外做 foldback 修复,
 *    13-LSB 阈值极易被峰值附近的正常缓降+噪声误触发,
 *    线性插值反而创造出不存在的人工突起。正弦波完全交由
 *    正弦表拟合处理。
 *
 *  为何保留三角波:
 *    三角波无表格拟合, 仍需 foldback 修复。
 *    阈值 100 (真折叠从 >200 掉到 <100, 跳变 ≥100 LSB),
 *    不会误杀三角波的正常斜率变化。
 *
 *  方波: 跳过, 其边沿即是大跳变, 修复会磨平边沿。
 * ================================================================ */
void wave_repair_foldback(uint16_t *samples, uint16_t count,
                          wave_type_t type)
{
    uint16_t i;
    uint16_t last_raw;
    uint16_t jump_thresh;
    uint8_t  folding;
    uint16_t fold_start_idx;
    uint16_t fold_start_val;

    /* 仅对三角波生效 (正弦波由 wave_sine_table_fit 处理) */
    if (type != WAVE_TYPE_TRIANGLE) return;
    if (samples == NULL || count < 3) return;

#define FOLDBACK_HIGH_THRESH  200   /* 高位区阈值 (8-bit) */

    /* 三角波: 100 LSB 阈值 (真折叠 >100, 噪声 <20) */
    jump_thresh = 100;

    last_raw = samples[0];
    folding  = 0;

    for (i = 1; i < count; i++) {
        uint16_t raw = samples[i];   /* 保存原始值, 用于连续性判断 */

        if (folding) {
            /* 折叠修复态: 检测解折叠 (ADC 回到线性区) */
            int16_t rise = (int16_t)raw - (int16_t)last_raw;
            if (rise > (int16_t)jump_thresh) {
                /* 解折叠: 在 [fold_start_idx, i] 之间线性插值 */
                uint16_t span = i - fold_start_idx;
                if (span > 1) {
                    int16_t dv = (int16_t)samples[i] - (int16_t)fold_start_val;
                    uint16_t k;
                    for (k = fold_start_idx + 1; k < i; k++) {
                        uint16_t offset = k - fold_start_idx;
                        samples[k] = (uint16_t)(
                            (int32_t)fold_start_val
                            + (dv * (int32_t)offset) / (int32_t)span);
                    }
                }
                folding = 0;
            }
            /* 仍在折叠中: 暂不修改, 等解折叠后统一插值 */
        } else {
            /* 常态监控: 检测折叠起始 */
            if (last_raw > FOLDBACK_HIGH_THRESH) {
                int16_t drop = (int16_t)last_raw - (int16_t)raw;
                if (drop > (int16_t)jump_thresh) {
                    folding = 1;
                    fold_start_idx = i - 1;
                    fold_start_val = samples[i - 1];
                }
            }
        }

        last_raw = raw;   /* 始终跟踪原始 ADC 值 (替换前) */
    }

    /* 折叠延续到缓冲区末尾 (未检测到解折叠) → 用起始值平替 */
    if (folding) {
        for (i = fold_start_idx + 1; i < count; i++) {
            samples[i] = fold_start_val;
        }
    }
}

/* ================================================================
 *  256 点正弦查找表
 *  幅度 ±127, 一个完整周期 (0 ~ 2π)
 *  sin_table[i] = round(127 * sin(2π * i / 256))
 *  由 Q1 数值计算 + 对称生成 Q2/Q3/Q4
 * ================================================================ */
static const int8_t sin_table[256] = {
      0,   3,   6,   9,  12,  16,  19,  22,
     25,  28,  31,  34,  37,  40,  43,  46,
     49,  51,  54,  57,  60,  63,  65,  68,
     71,  73,  76,  78,  81,  83,  85,  88,
     90,  92,  94,  96,  98, 100, 102, 104,
    106, 107, 109, 111, 112, 114, 115, 116,
    117, 118, 120, 121, 122, 122, 123, 124,
    125, 125, 126, 126, 126, 127, 127, 127,
    127, 127, 127, 127, 126, 126, 125, 125,
    124, 123, 122, 122, 121, 120, 118, 117,
    116, 115, 114, 112, 111, 109, 107, 106,
    104, 102, 100,  98,  96,  94,  92,  90,
     88,  85,  83,  81,  78,  76,  73,  71,
     68,  65,  63,  60,  57,  54,  51,  49,
     46,  43,  40,  37,  34,  31,  28,  25,
     22,  19,  16,  12,   9,   6,   3,   0,
      0,  -3,  -6,  -9, -12, -16, -19, -22,
    -25, -28, -31, -34, -37, -40, -43, -46,
    -49, -51, -54, -57, -60, -63, -65, -68,
    -71, -73, -76, -78, -81, -83, -85, -88,
    -90, -92, -94, -96, -98,-100,-102,-104,
   -106,-107,-109,-111,-112,-114,-115,-116,
   -117,-118,-120,-121,-122,-122,-123,-124,
   -125,-125,-126,-126,-126,-127,-127,-127,
   -127,-127,-127,-127,-126,-126,-125,-125,
   -124,-123,-122,-122,-121,-120,-118,-117,
   -116,-115,-114,-112,-111,-109,-107,-106,
   -104,-102,-100, -98, -96, -94, -92, -90,
    -88, -85, -83, -81, -78, -76, -73, -71,
    -68, -65, -63, -60, -57, -54, -51, -49,
    -46, -43, -40, -37, -34, -31, -28, -25,
    -22, -19, -16, -12,  -9,  -6,  -3,   0,
};

/* ================================================================
 *  正弦表拟合校验 (对滤波后数据)
 *
 *  原理:
 *    对已滤波的正弦波数据, 用 256 点正弦查找表生成理论值,
 *    逐点比对偏差。若 |实际 - 理论| > 幅度*4%, 用理论值替换。
 *    本质是"波形先验纠错": 已知是正弦波, 偏离太远的点就是噪声。
 *
 *  相位对齐:
 *    用第一个正向过零点 (从 <DC 到 ≥DC) 作为相位原点 (phase=0),
 *    用 Bresenham 累加器跟踪分数相位, 确保 1024 点内相位漂移 <1 LUT 步。
 *
 *  参数:
 *    samples:     已滤波的 8-bit 数据 (in-place)
 *    count:       采样点数
 *    type:        波形类型 (非正弦直接返回)
 *    freq_hz:     实测基频
 *    sample_rate: 实时采样率
 * ================================================================ */
void wave_sine_table_fit(uint16_t *samples, uint16_t count,
                         wave_type_t type,
                         uint32_t freq_hz, uint32_t sample_rate)
{
    uint16_t i;
    uint16_t vmin, vmax, dc, amplitude;
    int16_t  first_cross;
    uint32_t phase;        /* 当前 LUT 索引 (0~255), 纯整数部分 */
    uint32_t accum;        /* 分数累加器 */
    uint32_t step_int;     /* 每步整数相位增量 */
    uint32_t step_rem;     /* 每步分数相位增量 (分子) */
    uint16_t threshold;    /* 允许偏差 = amplitude * 4% */

    /* 仅正弦波 */
    if (type != WAVE_TYPE_SINE) return;
    if (samples == NULL || count < 10) return;
    if (freq_hz == 0 || sample_rate == 0) return;

    /* ---- 1. 统计幅度和直流偏移 ---- */
    /* 优先: (vmin+vmax)/2 中位法, 对单侧异常值鲁棒
     *
     * 但若 ADC 过驱导致峰值折叠 (大量高位样点突然跳变到低值),
     * vmax 也会被压低 → 中位法失效。
     * 此时通过检测折叠次数切换到"底半推算"模式:
     *   统计 vmin 和干净底半区的 DC, 假设波形对标中心对称,
     *   从 vmin 推断真实 vmax = DC_est + (DC_est - vmin)
     *
     * 折叠检测: 高位区 (>200) 骤降 >80 LSB 即计为一次折叠,
     *   此阈值远大于正常正弦缓降 (<15/步) 和噪声 (<20),
     *   只有真正的 ADC 流水线折叠 (250→20) 会触发。 */
    vmin = 255; vmax = 0;
    {
        uint16_t foldback_cnt = 0;
        for (i = 0; i < count; i++) {
            if (samples[i] < vmin) vmin = samples[i];
            if (samples[i] > vmax) vmax = samples[i];
        }
        /* 统计折叠次数 (高位骤降) */
        for (i = 1; i < count; i++) {
            if (samples[i - 1] > 200) {
                int16_t drop = (int16_t)samples[i - 1] - (int16_t)samples[i];
                if (drop > 80) foldback_cnt++;
            }
        }
        if (foldback_cnt > 5) {
            /* 严重折叠: vmax 不可信, 从底半推算 */
            /* 以 ADC 满量程中位 (128) 为 DC 假设,
             * 配合 vmin 对称推算 vmax */
            uint16_t est_vmax = vmin + ((128U - vmin) * 2);
            if (est_vmax > 255) est_vmax = 255;
            if (est_vmax <= vmin + 10) goto fit_fail;
            dc        = 128;       /* 假设信号 AC 耦合, 中位在 128 */
            amplitude = (est_vmax - vmin) >> 1;
        } else {
            dc        = ((uint16_t)vmin + (uint16_t)vmax) / 2;
            amplitude = (vmax - vmin) >> 1;   /* /2 */
        }
    }
    if (amplitude < 5) return;        /* 信号太小, 不拟合 */

    /* ---- 2. 找第一个正向过零点作为相位参考 ---- */
    first_cross = -1;
    for (i = 1; i < count; i++) {
        if (samples[i - 1] < dc && samples[i] >= dc) {
            first_cross = (int16_t)i;
            break;
        }
    }
    if (first_cross < 0) return;      /* 无过零点 */

    /* ---- 3. Bresenham 相位累加器初始化 ---- */
    /* 每步相位增量 = freq * 256 / sample_rate (LUT 步/样点) */
    step_int = (freq_hz * 256UL) / sample_rate;
    step_rem = (freq_hz * 256UL) % sample_rate;
    if (step_int == 0 && step_rem == 0) return;  /* 采样率过高 */

    /* 计算起始相位 (使 first_cross 处 phase=0, accum=0) */
    {
        uint64_t total = (uint64_t)first_cross * freq_hz * 256ULL;
        uint32_t total_phase = (uint32_t)(total / sample_rate);
        uint32_t rem1 = (uint32_t)(((uint64_t)first_cross * step_rem)
                                    % sample_rate);

        phase = (256UL - (total_phase % 256)) % 256;
        accum = rem1 ? (sample_rate - rem1) : 0;
    }

    /* ---- 4. 逐点校验: |实际-理论| > 4% 幅度 → 替换 ---- */
    threshold = (amplitude * 4) / 100;
    if (threshold < 2) threshold = 2;

    for (i = 0; i < count; i++) {
        /* 理论值 = DC + amplitude * sin_table[phase] / 128 */
        int8_t  sv  = sin_table[phase];
        int16_t th  = (int16_t)dc + ((int16_t)amplitude * sv) / 128;
        if (th < 0)   th = 0;
        if (th > 255) th = 255;

        int16_t diff = (int16_t)samples[i] - th;
        if (diff < 0) diff = -diff;
        if ((uint16_t)diff > threshold) {
            samples[i] = (uint16_t)th;
        }

        /* 相位步进 (Bresenham) */
        phase += step_int;
        accum += step_rem;
        if (accum >= sample_rate) {
            accum -= sample_rate;
            phase++;
        }
        phase &= 0xFF;   /* %256, 正确处理 step_int>=256 的情况 */
    }

fit_fail:
    return;
}
