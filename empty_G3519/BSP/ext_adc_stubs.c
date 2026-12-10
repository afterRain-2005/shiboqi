/**
 * @file  ext_adc_stubs.c
 * @brief 外部 ADC (ADS805) 12-bit 并行读取 — 帧缓冲双模式实现
 *
 * 双模式:
 *   - 实时采样 (RT): 按时基自适应 4kSPS~2MSPS, 适合低频信号
 *   - 等效采样 (EQ): Δt=12.5ns 相位步进, 80MSPS 有效, 适合 >50kHz 信号
 *
 * ADC 时钟:
 *   ADS805 CLK 由 FPGA 提供 20MHz (v1.2 从 10MHz 升级)
 *   MCU 通过 TIMG0 ISR 逐点读取 GPIO 捕获, 吞吐 ~1~1.5MSPS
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
volatile uint16_t g_frame_idx   = 0;   /* ISR 写入位置 (非static, 供调试) */
static volatile uint8_t  g_frame_ready  = 0;   /* 一帧就绪标志: 1=可读取 */
volatile uint8_t  g_timer_running = 0;  /* TIMG0 运行标志 (非static, 供调试) */
volatile uint32_t g_timer_load   = 79;  /* TIMG0 重载值 (非static, 供调试) */
volatile uint16_t g_frame_min    = 4095; /* 当前帧 ADC 最小值 (供调试) */
volatile uint16_t g_frame_max    = 0;    /* 当前帧 ADC 最大值 (供调试) */
volatile uint32_t g_eq_step_ticks = 0;   /* EQ 相位步进 (tick, 供调试) */
static volatile uint16_t g_last_raw = 0; /* 最近一次 GPIOA 读取值 */

/* ---- 全局调试/状态变量 (ext_adc.h 中声明) ---- */
volatile uint32_t g_ext_isr_cnt  = 0;   /* ISR 触发总次数 */
volatile uint32_t g_ext_overflow = 0;   /* 保留 (帧模式下不使用环缓冲) */
volatile uint8_t  g_ext_adc_mode = 0;   /* 0=RT, 1=EQ (供 UI 显示) */

/* ================================================================
 *  12 位 GPIO 提取 (从 GPIOA->DIN31_0 中提取散列位)
 *
 *  引脚映射: D0=PA7, D1=PA8, D2=PA9, D3=PA12, D4=PA13,
 *             D5=PB26, D6=PA16, D7=PA22, D8=PA24, D9=PA25,
 *             D10=PA26, D11=PA31
 *
 *  优化 (v1.2): 使用分组移位+掩码代替逐位 if-check,
 *    将 12 次条件判断减为 7 次位操作, ISR 执行时间缩短 ~30%。
 *    连续引脚分组: PA[9:7]→D[2:0], PA[13:12]→D[4:3], PA[26:24]→D[10:8]
 *    v2.3: D5 从 PA15 迁至 PB26, 增加一次 GPIOB->DIN31_0 读取 (+~2 cycle)
 *
 *  ADC_CLK 由 FPGA 提供 20MHz (ADS805 最高时钟)。
 *  MCU 通过 TIMG0 ISR 读取 GPIO 捕获, 实际吞吐约 1~1.5MSPS
 *  (Cortex-M0+ ISR 开销限制, 非 ADC 速度限制).
 * ================================================================ */
static inline uint16_t ext_read_adc(void)
{
    uint32_t raw = GPIOA->DIN31_0;
    uint16_t val = 0;

    /* 连续引脚分组提取, 减少分支 */
    val |= (uint16_t)((raw >> 7)  & 0x7) << 0;   /* D[2:0] ← PA[9:7] */
    val |= (uint16_t)((raw >> 12) & 0x3) << 3;   /* D[4:3] ← PA[13:12] */
    /* D5 ← PB26 (v2.3: 跨 Port B 独立读取) */
    val |= (uint16_t)((GPIOB->DIN31_0 >> 26) & 0x1) << 5;
    val |= (uint16_t)((raw >> 16) & 0x1) << 6;   /* D6    ← PA16 */
    val |= (uint16_t)((raw >> 22) & 0x1) << 7;   /* D7    ← PA22 */
    val |= (uint16_t)((raw >> 24) & 0x7) << 8;   /* D[10:8] ← PA[26:24] */
    val |= (uint16_t)((raw >> 31) & 0x1) << 11;  /* D11   ← PA31 */

    return val;
}

/* ================================================================
 *  GPIO 初始化
 * ================================================================ */
static void ext_gpio_init(void)
{
    /*
     * 将 ADS805 的 12 个数据引脚初始化为数字输入。
     * 其中 PA7/8/9/12/13/16/22 在 SysConfig 中被配置为 switch 功能,
     * 必须先关闭输出驱动再重配为输入。
     *
     * GPIOA 电源已在 SYSCFG_DL_initPower() 中启用。
     */

    /* 0) 关闭 PB26 LED_L3 输出驱动, 释放给 ADS805 D5 使用 */
    DL_GPIO_disableOutput(GPIOB, (1u << 26));

    /* 1) 先关闭冲突引脚的输出驱动 (switch_sw3~sw7 被设为输出) */
    DL_GPIO_disableOutput(GPIOA,
        (1u << 9)   /* PA9  = D2, ex-switch_sw3 */
      | (1u << 12)  /* PA12 = D3, ex-switch_sw4 */
      | (1u << 13)  /* PA13 = D4, ex-switch_sw5 */
      | (1u << 16)  /* PA16 = D6, ex-switch_sw6 */
      | (1u << 22)  /* PA22 = D7, ex-switch_sw7 */
    );

    /*
     * 2) 全部 12 个引脚初始化为数字输入 (PF=1, PC_CONNECTED)
     *    ADS805 输出驱动能力强, 无需内部上下拉
     */
    DL_GPIO_initDigitalInput(IOMUX_PINCM14);  /* PA7  D0 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM19);  /* PA8  D1 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM20);  /* PA9  D2 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM34);  /* PA12 D3 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM35);  /* PA13 D4 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM57);  /* PB26 D5 (v2.3: 从 PA15 迁至 Port B) */
    DL_GPIO_initDigitalInput(IOMUX_PINCM38);  /* PA16 D6 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM47);  /* PA22 D7 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM54);  /* PA24 D8 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM55);  /* PA25 D9 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM59);  /* PA26 D10 */
    DL_GPIO_initDigitalInput(IOMUX_PINCM6);   /* PA31 D11 */
}

/* ================================================================
 *  TIMG0 基础初始化 (不启动)
 *  MCLK = 80 MHz BUSCLK, 不分频, 1 tick = 12.5ns
 *
 *  !!! 注意: 不使用 DL_TimerG_initTimerMode(), 因为它需要
 *      DL_Timer_TimerConfig 结构体但我们只能用 DL_TimerG_ClockConfig,
 *      结构体不匹配导致 CTRCTL CM/EN 位被写入随机值。
 *      改用寄存器直写确保计数器工作在 periodic-down 模式。
 * ================================================================ */
static void ext_timer_init(void)
{
    DL_TimerG_enablePower(TIMG0);

    /* 等待电源稳定 */
    for (volatile int i = 0; i < 100; i++) { __NOP(); }

    /* 时钟源: BUSCLK (bit3=1), 不分频 */
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;

    /* 使能计数器模块时钟 (CCLKCTL bit 0 = 1) */
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;

    /*
     * 计数器控制寄存器 (CTRCTL @ COUNTERREGS):
     *   EN     = 0    → Stopped (由 ext_timer_set_period 启动)
     *   REPEAT = 2    → Continuous (REPEAT_1: zero 后自动重载)
     *   CM     = 0    → Periodic Down Counting
     *   CVAE   = 0    → 启动时从 LOAD 加载
     */
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_REPEAT_REPEAT_1
                              | GPTIMER_CTRCTL_CM_DOWN
                              | GPTIMER_CTRCTL_CVAE_LDVAL;

    /* 加载值: 默认 1MSPS (80MHz/1MHz - 1 = 79) */
    TIMG0->COUNTERREGS.LOAD = g_timer_load;

    /* 计数器清零 (COUNTERREGS.CTR, 非 .COUNT) */
    TIMG0->COUNTERREGS.CTR = 0;

    /* 启用零事件中断 (IMASK bit 0 = ZERO_EVENT) */
    TIMG0->CPU_INT.IMASK = 0x01;

    /* 清除任何挂起的中断 (IIDX 只读, 用 ICLR 清除) */
    TIMG0->CPU_INT.ICLR = 0x01;

    NVIC_SetPriority(TIMG0_INT_IRQn, 3);
    NVIC_EnableIRQ(TIMG0_INT_IRQn);
}

/* ================================================================
 *  内部: 设置定时器周期并启动
 *
 *  @param load_val  TIMG0 重载值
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
    g_frame_min   = 4095;
    g_frame_max   = 0;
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
    g_last_raw = val;

    /* 追踪帧内 min/max */
    if (val < g_frame_min) g_frame_min = val;
    if (val > g_frame_max) g_frame_max = val;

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
    g_frame_min   = 4095;
    g_frame_max   = 0;
    g_ext_isr_cnt = 0;
    g_ext_overflow = 0;
    g_ext_adc_mode = EXT_ADC_MODE_REALTIME;
}

/**
 * @brief 启动实时采样
 * @param rate_hz 采样率 Hz (由时基计算, 范围 4000~2000000)
 *
 * TIMG0 周期 = 1/rate_hz 秒
 * load = 80MHz / rate_hz - 1
 *
 * 注: FPGA 侧 ADC_CLK = 20MHz (ADS805 最高时钟),
 *     MCU 捕获率上限~1.5MSPS (受 ISR 执行时间限制).
 *     2MSPS 为软件上限, 实际吞吐由 ISR 速度决定.
 */
void ext_adc_rt_start(uint32_t rate_hz)
{
    if (rate_hz == 0) rate_hz = 1000000;  /* 默认 1MSPS */

    /* 限幅: 最低 4kSPS (load=19999), 最高 2MSPS (load=39) */
    if (rate_hz > 2000000) rate_hz = 2000000;
    if (rate_hz < 4000)    rate_hz = 4000;

    uint32_t load = (80000000UL / rate_hz) - 1;
    if (load < 39)   load = 39;    /* 2MSPS, load+1 >= 40 ticks */
    if (load > 19999) load = 19999; /* ~4kSPS */

    ext_timer_set_period(load, EXT_ADC_MODE_REALTIME);
}

/**
 * @brief 启动顺序等效采样
 * @param freq_hz 信号频率 Hz (来自 FPGA 测频)
 *
 * 原理: 每个信号周期采 1 点, 相位步进 Δt = max(1, T_signal/1024) tick
 *   定时器周期 = T_signal + step
 *   1024 点累积相位: 1024 × step/T_signal × 360°
 *
 *   低频段 (T ≥ 1024 tick): step = T/1024, 遍历约 1 个信号周期
 *   高频段 (T < 1024 tick): step 钳位 1 tick (12.5ns), 遍历多周期
 *   超高频 (ISR 饱和): 定时器周期 < ISR 执行时间, 中断丢失
 *     - 丢失的 ISR 不影响已捕获点的相位正确性
 *     - 帧耗时稳定在 ~770µs (1024 / 1.33MHz ISR 上限)
 *     - 每周期有效点数 = T_ticks (10MHz → 8点, 5MHz → 16点...)
 *
 *   适用频率: 10Hz ~ 10MHz
 */
void ext_adc_eq_start(uint32_t freq_hz)
{
    if (freq_hz == 0) freq_hz = 50000;  /* 默认 50kHz */

    /* 限幅: 最高 EXT_ADC_EQ_MAX_FREQ_HZ (10MHz)
     * 下限不设限: scope_main.c 切换逻辑保证 freq >55kHz 才进入 EQ,
     *            EQ 算法在 freq 极低时 load 自动限幅到 65535 (16-bit) */
    if (freq_hz > EXT_ADC_EQ_MAX_FREQ_HZ) freq_hz = EXT_ADC_EQ_MAX_FREQ_HZ;

    /* T_signal = 80MHz / freq (tick), 最低保证 ≥1 避免除零 */
    uint32_t T_ticks = 80000000UL / freq_hz;
    if (T_ticks < 1) T_ticks = 1;

    /* 步进 step = T_signal / 1024 (tick), 四舍五入减少截断误差
     * 例: T_ticks=1600 (50kHz), 旧 trunc(1600/1024)=1, 新 round(1600/1024)=2
     *     1024点累积: 旧偏移 576 tick (36%周期), 新偏移 448 tick (28%周期) */
    uint32_t step = (T_ticks + EXT_ADC_FRAME_SIZE / 2) / EXT_ADC_FRAME_SIZE;
    if (step < 1) step = 1;   /* 亚 tick 步进 → 兜底 1 tick */

    g_eq_step_ticks = step;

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
    g_frame_min   = 4095;
    g_frame_max   = 0;
}

bool ext_adc_frame_ready(void)
{
    return (g_frame_ready != 0);
}

/**
 * @brief 获取一帧波形数据 (12-bit → 8-bit 缩放)
 * @param buf       输出缓冲区 (uint8_t)
 * @param max_count 最大点数
 * @return 实际读取点数
 *
 * 读取后自动复位帧缓冲并重启定时器 (启动下一帧采集).
 */
uint16_t ext_adc_get_frame(uint16_t *buf, uint16_t max_count)
{
    if (!g_frame_ready || max_count == 0) return 0;

    uint16_t n = (max_count < EXT_ADC_FRAME_SIZE) ? max_count : EXT_ADC_FRAME_SIZE;

    for (uint16_t i = 0; i < n; i++) {
        buf[i] = (uint16_t)(frame_buf[i] >> 4);   /* 12-bit (0~4095) → 8-bit (0~255) */
    }

    /* 复位帧缓冲并立即启动下一帧 */
    g_frame_ready = 0;
    g_frame_idx   = 0;
    g_frame_min   = 4095;
    g_frame_max   = 0;
    DL_TimerG_clearInterruptStatus(TIMG0, DL_TIMERG_INTERRUPT_ZERO_EVENT);
    DL_TimerG_startCounter(TIMG0);
    g_timer_running = 1;

    return n;
}

ext_adc_mode_t ext_adc_get_mode(void)
{
    return (ext_adc_mode_t)g_ext_adc_mode;
}

uint16_t ext_adc_get_last_raw(void)
{
    return (uint16_t)g_last_raw;
}
