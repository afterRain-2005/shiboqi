/**
 * @file  ext_adc.c
 * @brief 外部 ADC (ADS805) 12-bit 并行读取 — 帧缓冲双模式实现
 *
 * 双模式:
 *   - 实时采样 (RT): 按时基自适应 4kSPS~2MSPS, 适合低频信号
 *   - 等效采样 (EQ): Δt=12.5ns 相位步进, 80MSPS 有效, 适合 >50kHz 信号
 *
 * 硬件连接:
 *   ADS805 D[0..11] → MCU Port A 引脚 (见 ext_adc.h 引脚分配表)
 *   ADS805 CLK      ← FPGA A7 (FPGA 驱动, MCU 不接钟脚)
 *   MCU TIMG0       → 内部定时中断 → ISR 读 GPIOA->DIN31_0
 *
 * 帧缓冲设计:
 *   - 单帧 1024 点, ISR 填充 / main 读取, 无锁 (单写单读)
 *   - ISR 填满后置 frame_ready, 停止定时器, 等待 main 取走
 *   - main 取帧后重置 frame_ready, 重新启动定时器
 */

#include "ext_adc.h"
#include <ti/driverlib/dl_gpio.h>
#include <ti/driverlib/dl_timerg.h>
#include <ti/devices/msp/m0p/mspm0g351x.h>

/* ================================================================
 *  帧缓冲 (ISR 单写 / main 单读, 无锁)
 * ================================================================ */
static uint16_t frame_buf[EXT_ADC_FRAME_SIZE];
static volatile uint16_t g_frame_idx   = 0;   /* ISR 写入位置 */
static volatile uint8_t  g_frame_ready  = 0;   /* 一帧就绪标志: 1=可读取 */
static volatile uint8_t  g_timer_running = 0;  /* TIMG0 运行标志 */
static volatile uint32_t g_timer_load   = 79;  /* TIMG0 重载值 (初始 1MSPS) */

/* ---- 全局调试/状态变量 (ext_adc.h 中声明) ---- */
volatile uint32_t g_ext_isr_cnt  = 0;   /* ISR 触发总次数 */
volatile uint32_t g_ext_overflow = 0;   /* 保留 (帧模式下不使用环缓冲) */
volatile uint8_t  g_ext_adc_mode = 0;   /* 0=RT, 1=EQ (供 UI 显示) */

/* ================================================================
 *  12 位 GPIO 提取 (从 GPIOA->DIN31_0 中提取散列位)
 *
 *  引脚映射: D0=PA7, D1=PA8, D2=PA9, D3=PA12, D4=PA13,
 *             D5=PA15, D6=PA16, D7=PA22, D8=PA24, D9=PA25,
 *             D10=PA26, D11=PA31
 *
 *  !!! 注意: 请通过 SysConfig GUI 配置这些引脚为数字输入并启用内部下拉。
 *      若不通过 SysConfig 配置, MSPM0 复位后默认为数字输入,
 *      GPIOA->DIN31_0 可直接读取, 仅无内部下拉 (浮空时读值不确定)。
 * ================================================================ */
static inline uint16_t ext_read_adc(void)
{
    uint32_t raw = GPIOA->DIN31_0;
    uint16_t val = 0;
    if (raw & EXT_ADC_PIN_MASK_D0)  val |= (1u << 0);
    if (raw & EXT_ADC_PIN_MASK_D1)  val |= (1u << 1);
    if (raw & EXT_ADC_PIN_MASK_D2)  val |= (1u << 2);
    if (raw & EXT_ADC_PIN_MASK_D3)  val |= (1u << 3);
    if (raw & EXT_ADC_PIN_MASK_D4)  val |= (1u << 4);
    if (raw & EXT_ADC_PIN_MASK_D5)  val |= (1u << 5);
    if (raw & EXT_ADC_PIN_MASK_D6)  val |= (1u << 6);
    if (raw & EXT_ADC_PIN_MASK_D7)  val |= (1u << 7);
    if (raw & EXT_ADC_PIN_MASK_D8)  val |= (1u << 8);
    if (raw & EXT_ADC_PIN_MASK_D9)  val |= (1u << 9);
    if (raw & EXT_ADC_PIN_MASK_D10) val |= (1u << 10);
    if (raw & EXT_ADC_PIN_MASK_D11) val |= (1u << 11);
    return val;
}

/* ================================================================
 *  GPIO 初始化
 * ================================================================ */
static void ext_gpio_init(void)
{
    /*
     * GPIOA 电源已在 ti_msp_dl_config.c 中启用 (DL_GPIO_enablePower(GPIOA))
     * 引脚配置依赖 SysConfig 一键生成正确的 IOMUX PINCM 值。
     * 此处无需额外代码，保留函数占位以便后续扩展。
     */
    (void)0;
}

/* ================================================================
 *  TIMG0 基础初始化 (不启动)
 *  MCLK = 80 MHz BUSCLK, 不分频, 1 tick = 12.5ns
 * ================================================================ */
static void ext_timer_init(void)
{
    DL_TimerG_enablePower(TIMG0);

    DL_TimerG_ClockConfig clkCfg;
    clkCfg.clockSel    = DL_TIMER_CLOCK_BUSCLK;
    clkCfg.divideRatio = DL_TIMER_CLOCK_DIVIDE_1;

    DL_TimerG_initTimerMode(TIMG0, &clkCfg);

    /* 默认重载值: 1MSPS (80-1=79) */
    DL_TimerG_setLoadValue(TIMG0, g_timer_load);

    /* 启用零事件中断 */
    DL_TimerG_clearInterruptStatus(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);
    DL_TimerG_enableInterrupt(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);

    NVIC_SetPriority(TIMG0_INT_IRQn, 3);
    NVIC_EnableIRQ(TIMG0_INT_IRQn);
}

/* ================================================================
 *  内部: 设置定时器周期并启动
 *
 *  @param load_val  TIMG0 重载值 (0=计数器禁用时使用; 不计零)
 *                   实际周期 = (load_val + 1) / 80MHz
 *  @param mode      0=RT, 1=EQ (仅记录到 g_ext_adc_mode)
 *  @note  修改 load 前先停计数器, 修改后重启
 * ================================================================ */
static void ext_timer_set_period(uint32_t load_val, uint8_t mode)
{
    /* 停计数器 */
    if (g_timer_running) {
        DL_TimerG_stopCounter(TIMG0);
        g_timer_running = 0;
    }

    /* 更新重载值 */
    g_timer_load = load_val;
    DL_TimerG_setLoadValue(TIMG0, load_val);

    /* 复位帧缓冲 */
    g_frame_idx   = 0;
    g_frame_ready = 0;
    g_ext_adc_mode = mode;

    /* 清中断标志后启动 */
    DL_TimerG_clearInterruptStatus(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);
    DL_TimerG_startCounter(TIMG0);
    g_timer_running = 1;
}

/* ================================================================
 *  TIMG0 统一中断处理 — RT 和 EQ 共用
 *
 *  实时采样: 每次中断读 1 个 ADC 值写入帧缓冲
 *  等效采样: 每次中断读 1 个 ADC 值写入帧缓冲
 *            (定时器周期 = T_signal + 12.5ns, 相位自然步进)
 *
 *  1024 点填满后:
 *    置 frame_ready, 停定时器, 等待 main 取帧后重启
 * ================================================================ */
void TIMG0_IRQHandler(void)
{
    DL_TimerG_clearInterruptStatus(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);

    g_ext_isr_cnt++;

    /* 读取 12-bit ADC 值 */
    uint16_t val = ext_read_adc();

    /* 写入帧缓冲 */
    if (g_frame_idx < EXT_ADC_FRAME_SIZE) {
        frame_buf[g_frame_idx] = val;
        g_frame_idx++;

        if (g_frame_idx >= EXT_ADC_FRAME_SIZE) {
            /* 一帧完成: 置标志, 停定时器 */
            g_frame_ready = 1;
            DL_TimerG_stopCounter(TIMG0);
            g_timer_running = 0;
        }
    }
}

/* ================================================================
 *  公共接口
 * ================================================================ */

void ext_adc_init(void)
{
    ext_gpio_init();
    ext_timer_init();   /* 仅初始化, 不启动 */
    g_frame_idx   = 0;
    g_frame_ready = 0;
    g_ext_isr_cnt = 0;
    g_ext_overflow = 0;
    g_ext_adc_mode = EXT_ADC_MODE_REALTIME;
}

/**
 * @brief 启动实时采样
 * @param rate_hz 采样率 Hz (由时基计算, 范围 1221~2000000)
 *
 * TIMG0 周期 = 1/rate_hz 秒
 * load = 80MHz / rate_hz - 1
 */
void ext_adc_rt_start(uint32_t rate_hz)
{
    if (rate_hz == 0) rate_hz = 1000000;  /* 默认 1MSPS */

    /* 限幅: 最低 ~4kSPS (load=19999), 最高 2MSPS (load=39) */
    if (rate_hz > 2000000) rate_hz = 2000000;
    if (rate_hz < 4000)    rate_hz = 4000;

    uint32_t load = (80000000UL / rate_hz) - 1;
    if (load < 39)  load = 39;    /* 2MSPS, load + 1 >= 40 ticks */
    if (load > 19999) load = 19999; /* ~4kSPS */

    ext_timer_set_period(load, EXT_ADC_MODE_REALTIME);
}

/**
 * @brief 启动顺序等效采样 (v2.2: 修复缺失相位步进的 Bug)
 * @param freq_hz 信号频率 Hz (来自 FPGA 测频)
 *
 * 原理: 每个信号周期采 1 点, 相位步进 Δt = max(1, T_signal/1024) tick
 *   定时器周期 = T_signal + step, 1024 点遍历完整波形周期
 *
 *   step 计算使用四舍五入 (T_ticks + 512) / 1024, 避免整數截斷導致相位偏移
 *
 * 适用频率范围: 10Hz ~ EXT_ADC_EQ_MAX_FREQ_HZ
 * 此文件已弃用, 实际构建使用 ext_adc_stubs.c
 */
void ext_adc_eq_start(uint32_t freq_hz)
{
    if (freq_hz == 0) freq_hz = 50000;  /* 默认 50kHz */

    /* 限幅: 最高 EXT_ADC_EQ_MAX_FREQ_HZ (10MHz) */
    if (freq_hz > EXT_ADC_EQ_MAX_FREQ_HZ) freq_hz = EXT_ADC_EQ_MAX_FREQ_HZ;

    /* T_signal = 80MHz / freq (tick), 最低保证 ≥1 避免除零 */
    uint32_t T_ticks = 80000000UL / freq_hz;
    if (T_ticks < 1) T_ticks = 1;

    /* 步进 step = T_signal / 1024 (tick), 四舍五入减少相位偏移 */
    uint32_t step = (T_ticks + EXT_ADC_FRAME_SIZE / 2) / EXT_ADC_FRAME_SIZE;
    if (step < 1) step = 1;

    /* 定时器周期 = T_signal + step, load = period - 1 */
    uint32_t period = T_ticks + step;
    uint32_t load   = period - 1;
    if (load > 65535) load = 65535;  /* 16-bit max */
    if (load < 2)     load = 2;

    ext_timer_set_period(load, EXT_ADC_MODE_EQUIV);
}

void ext_adc_stop(void)
{
    if (g_timer_running) {
        DL_TimerG_stopCounter(TIMG0);
        g_timer_running = 0;
    }
    g_frame_ready = 0;
    g_frame_idx   = 0;
}

bool ext_adc_frame_ready(void)
{
    return (g_frame_ready != 0);
}

/**
 * @brief 获取一帧波形数据 (12-bit → 8-bit 缩放)
 * @param buf       输出缓冲区
 * @param max_count 最大点数
 * @return 实际读取点数
 *
 * 读取后自动复位帧缓冲并重启定时器 (启动下一帧采集)。
 */
uint16_t ext_adc_get_frame(uint16_t *buf, uint16_t max_count)
{
    if (!g_frame_ready || max_count == 0) return 0;

    uint16_t n = (max_count < EXT_ADC_FRAME_SIZE) ? max_count : EXT_ADC_FRAME_SIZE;

    for (uint16_t i = 0; i < n; i++) {
        buf[i] = (uint16_t)(frame_buf[i] >> 4);  /* 12-bit (0~4095) → 8-bit (0~255) */
    }

    /* 复位帧缓冲并立即启动下一帧 */
    g_frame_ready = 0;
    g_frame_idx   = 0;
    DL_TimerG_clearInterruptStatus(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);
    DL_TimerG_startCounter(TIMG0);
    g_timer_running = 1;

    return n;
}

ext_adc_mode_t ext_adc_get_mode(void)
{
    return (ext_adc_mode_t)g_ext_adc_mode;
}
