/**
 * @file  ext_adc.h
 * @brief 外部 ADC (ADS805) 并行读取接口 — 实时采样 + 等效采样
 *
 * 通过 12 根 Port A GPIO 引脚直接读取 ADS805 的 12-bit 并行数据，
 * 使用 TIMG0 定时器触发采样。支持两种模式:
 *   - 实时采样 (freq ≤ 50kHz): 按时基自适应采样率 4kSPS~2MSPS
 *   - 等效采样 (freq > 50kHz): Δt=12.5ns 相位步进, 80MSPS 有效
 *
 * 采样点数 v2.0: 从 400 升级到 1024, 提升波形分辨率
 *
 * ADC CLK 由 FPGA 提供 20MHz (A7 引脚), MCU 不接钟脚。
 * MCU 通过 TIMG0 ISR 读取 GPIO 捕获 ADC 数据。
 * 实际 MCU 捕获吞吐约 1~1.5MSPS (Cortex-M0+ ISR 开销限制),
 * 低于 FPGA 侧的 20MHz ADC 采样率。
 * 频率测量由 FPGA 通过 UART 持续上报（独立于采样模式）。
 *
 * 引脚分配 (均引出至核心板 J1/J2 排针, 见 核心板MSPM0G3519_V1_2_AI解读.md):
 *   D0 → PA7  (J1-21)   D1 → PA8  (J1-23)
 *   D2 → PA9  (J1-25)   D3 → PA12 (J1-5)
 *   D4 → PA13 (J1-7)    D5 → PB26 (J1-26)  ← Port B, 跨端口读取
 *   D6 → PA16 (J1-31)   D7 → PA22 (J1-33)
 *   D8 → PA24 (J2-28)   D9 → PA25 (J2-26)
 *   D10→ PA26 (J2-24)   D11→ PA31 (J2-20)
 */

#ifndef EXT_ADC_H
#define EXT_ADC_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 *  采样模式
 * ================================================================ */
typedef enum {
    EXT_ADC_MODE_REALTIME = 0,  /* 实时采样 (按时基自适应率) */
    EXT_ADC_MODE_EQUIV    = 1   /* 等效采样 (Δt=12.5ns 相位步进) */
} ext_adc_mode_t;

/* 一帧波形点数 */
#define EXT_ADC_FRAME_SIZE  1024  /* 一帧波形点数 (v2.0: 从 400 升级) */

/* 等效采样频率上限: 10MHz (v2.2: 阈值降至 5kHz, RT 2MSPS 上限无法覆盖 >5kHz)
 * 原理: T_signal < 1024 tick 时 step 钳位为 1 tick (12.5ns)
 *       ISR 跟不上 timer 时自然丢失中断, 但每次捕获相位正确
 *       帧耗时 ≈ 1024/1.33M ≈ 770µs 不随频率增加 (ISR 饱和)
 *       低频 EQ 帧耗时较长 (例: 5kHz→~205ms), 但波形清晰 (约 1 周期) */
#define EXT_ADC_EQ_MAX_FREQ_HZ  10000000UL

/* ================================================================
 *  引脚位掩码 (Port A, 对应 ADS805 D[0..11], 全部在 J1/J2 排针上)
 * ================================================================ */
#define EXT_ADC_PIN_MASK_D0  (1u << 7)   /* PA7  J1-21 */
#define EXT_ADC_PIN_MASK_D1  (1u << 8)   /* PA8  J1-23 */
#define EXT_ADC_PIN_MASK_D2  (1u << 9)   /* PA9  J1-25 */
#define EXT_ADC_PIN_MASK_D3  (1u << 12)  /* PA12 J1-5  */
#define EXT_ADC_PIN_MASK_D4  (1u << 13)  /* PA13 J1-7  */
#define EXT_ADC_PIN_MASK_D5  0              /* PB26 J1-26 (v2.3: 从 PA15 迁至 Port B, 不在 A 端口掩码内) */
#define EXT_ADC_PIN_MASK_D6  (1u << 16)  /* PA16 J1-31 */
#define EXT_ADC_PIN_MASK_D7  (1u << 22)  /* PA22 J1-33 */
#define EXT_ADC_PIN_MASK_D8  (1u << 24)  /* PA24 J2-28 */
#define EXT_ADC_PIN_MASK_D9  (1u << 25)  /* PA25 J2-26 */
#define EXT_ADC_PIN_MASK_D10 (1u << 26)  /* PA26 J2-24 */
#define EXT_ADC_PIN_MASK_D11 (1u << 31)  /* PA31 J2-20 */

/* 全部引脚合并掩码 (用于批量 GPIO 操作) */
#define EXT_ADC_PIN_MASK_ALL \
    (EXT_ADC_PIN_MASK_D0  | EXT_ADC_PIN_MASK_D1  | \
     EXT_ADC_PIN_MASK_D2  | EXT_ADC_PIN_MASK_D3  | \
     EXT_ADC_PIN_MASK_D4  | EXT_ADC_PIN_MASK_D5  | \
     EXT_ADC_PIN_MASK_D6  | EXT_ADC_PIN_MASK_D7  | \
     EXT_ADC_PIN_MASK_D8  | EXT_ADC_PIN_MASK_D9  | \
     EXT_ADC_PIN_MASK_D10 | EXT_ADC_PIN_MASK_D11)

/* ================================================================
 *  公共接口
 * ================================================================ */

/** @brief 初始化外部 ADC 模块 (GPIO + TIMG0 基础配置，不启动采样) */
void ext_adc_init(void);

/** @brief 启动实时采样
 *  @param rate_hz 采样率 (Hz), 由时基计算: rate = SCOPE_SAMPLE_COUNT / (10 × tdiv)
 *                有效范围: 4000 ~ 2000000 Hz
 */
void ext_adc_rt_start(uint32_t rate_hz);

/** @brief 启动顺序等效采样
 *  @param freq_hz 信号频率 (Hz), 来自 FPGA 测频
 *                 自动模式: scope_main.c 保证 >55kHz 时进入 EQ
 *
 *  原理: 每个信号周期采 1 点, 相位步进 Δt = max(1, T_signal/1024) tick
 *   定时器周期 = T_signal + step, 1024 点遍历 ~1 周期 (低频)
 *   或遍历多周期 (高频 step 钳位 1 tick)
 *
 *  高频段 (ISR 饱和): 中断丢失但相位正确, 帧耗时 ~770µs
 *  适用频率由 EXT_ADC_EQ_MAX_FREQ_HZ 限定 (10MHz)
 */
void ext_adc_eq_start(uint32_t freq_hz);

/** @brief 停止采样 (关闭 TIMG0) */
void ext_adc_stop(void);

/** @brief 检查一帧 (1024 点) 是否收集完成
 *  @return true 帧缓冲满, 可调用 ext_adc_get_frame 取出
 */
bool ext_adc_frame_ready(void);

/** @brief 获取一帧波形数据 (12-bit → 8-bit 缩放)
 *  @param buf       输出缓冲区 (至少 max_count 个 uint16_t, 每元素 0~255)
 *  @param max_count 最大读取点数 (通常 SCOPE_SAMPLE_COUNT = 1024)
 *  @return 实际读取点数
 *
 *  读取后自动重置缓冲区并开始下一帧采集。
 *  每次采样值为 0~4095, 右移 4 位后输出 0~255 给 UI 使用。
 */
uint16_t ext_adc_get_frame(uint16_t *buf, uint16_t max_count);

/** @brief 获取当前采样模式
 *  @return EXT_ADC_MODE_REALTIME (0) 或 EXT_ADC_MODE_EQUIV (1)
 */
ext_adc_mode_t ext_adc_get_mode(void);

/** @brief TIMG0 中断处理函数 (由 startup 向量表调用) */
void TIMG0_IRQHandler(void);

/* ---- 全局调试/状态变量 ---- */
extern volatile uint32_t g_ext_isr_cnt;    /* ISR 触发总次数 */
extern volatile uint32_t g_ext_overflow;   /* 保留 (帧模式下暂不使用) */
extern volatile uint8_t  g_ext_adc_mode;   /* 当前模式: 0=RT, 1=EQ, 供 UI 显示 */
extern volatile uint16_t g_frame_idx;      /* 帧缓冲写入位置 (0~400) */
extern volatile uint8_t  g_timer_running;  /* TIMG0 运行标志 */
extern volatile uint32_t g_timer_load;     /* TIMG0 重载值 */
extern volatile uint16_t g_frame_min;      /* 当前帧内 ADC 最小值 */
extern volatile uint16_t g_frame_max;      /* 当前帧内 ADC 最大值 */
extern volatile uint32_t g_eq_step_ticks;  /* EQ 相位步进 (tick) */

/** @brief 读取最近一次 GPIOA 捕获的 ADC 原始值 (12-bit, 0~4095) */
uint16_t ext_adc_get_last_raw(void);

#ifdef __cplusplus
}
#endif
#endif /* EXT_ADC_H */
