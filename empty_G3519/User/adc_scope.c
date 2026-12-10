/**
 * @file    adc_scope.c
 * @brief   MCU 板载 ADC12 波形采样
 *
 * Step0: SCOMP=128 (原2560), delay_cycles=50 (原550) 加速采样
 * Step1: PA28 配置 GPIO 输入(下拉) 为 Event Fabric 准备
 */

#include "adc_scope.h"
#include <ti/driverlib/dl_adc12.h>
#include <ti/driverlib/dl_gpio.h>
#include <ti/driverlib/dl_timerg.h>
#include <ti/driverlib/m0p/dl_core.h>
#include <ti/devices/msp/peripherals/hw_gptimer.h>
#include <ti/devices/msp/peripherals/hw_adc12.h>

/* ADC 实例 (与 Software_Marathon 一致) */
#ifndef ADC12_0_INST
#define ADC12_0_INST                        ADC0
#endif

#define ADC_SAMPLE_COUNT                    1024

/* ADC 原始缓冲 */
static volatile uint16_t    s_adc_buf[ADC_SAMPLE_COUNT];

/* 帧就绪标志 */
static volatile uint8_t     s_frame_ready = 0;

/* 上一帧触发模式: 0=SOFTWARE(回退), 1=EVENT(外部PA28触发) */
static volatile uint8_t     s_last_trigger_mode = 0;

/* ========================================================================
 * ADC12 初始化 (照抄 Software_Marathon SYSCFG_DL_ADC12_0_init)
 * ======================================================================== */
void adc_scope_init(void)
{
    /* 配置 PA27 为模拟模式 */
    DL_GPIO_initPeripheralAnalogFunction(IOMUX_PINCM60);

    /* Step1: PA28 配置为 GPIO 输入(下拉), 为后续 Event Fabric 做准备 */
    DL_GPIO_initDigitalInputFeatures(IOMUX_PINCM61,
        DL_GPIO_INVERSION_DISABLE, DL_GPIO_RESISTOR_PULL_DOWN,
        DL_GPIO_HYSTERESIS_DISABLE, DL_GPIO_WAKEUP_DISABLE);

    /* Step2: GPIOC12(PA28) 边沿事件 → Event ch1 发布
     *   沿类型: 双边沿 (默认), 即任何 PA28 跳变都在 ch1 上产生事件脉冲
     *   无外设订阅 ch1, 事件仅"发布"不产生任何中断/动作 */
    DL_GPIO_enableEvents(GPIOC, DL_GPIO_EVENT_ROUTE_1, DL_GPIO_PIN_12);
    DL_GPIO_setPublisherChanID(GPIOC, DL_GPIO_PUBLISHER_INDEX_0, 1);

    /* Step3: TIMG12 定时器初始化 — 仅配置, 不连事件链, 不启动
     *   CLK: BUSCLK(80MHz)/1 = 80MHz, period=799 → 10µs 周期 (100kHz)
     *   Mode: 周期模式, 不启动, 不产生中断 */
    DL_TimerG_enablePower(TIMG12);
    DL_TimerG_reset(TIMG12);
    DL_Timer_setClockConfig(TIMG12, (DL_Timer_ClockConfig *)&(DL_Timer_ClockConfig){
        .clockSel    = DL_TIMER_CLOCK_BUSCLK,
        .divideRatio = DL_TIMER_CLOCK_DIVIDE_1,
        .prescale    = 0,
    });
    DL_TimerG_enableClock(TIMG12);
    DL_TimerG_initTimerMode(TIMG12, (DL_Timer_TimerConfig *)&(DL_Timer_TimerConfig){
        .timerMode    = DL_TIMER_TIMER_MODE_PERIODIC,
        .period       = 799,       /* (799+1)×12.5ns = 10µs @80MHz BUSCLK */
        .startTimer   = DL_TIMER_STOP,
        .genIntermInt = DL_TIMER_INTERM_INT_DISABLED,
        .counterVal   = 0,
    });

    /* Step4: 事件链连接 (二分隔离: 启用 TIMG12 三线, ADC12 订阅仍禁用)
     *   GPIOC12(PA28) → Event ch1 → TIMG12(FSUB_0)     — 订阅, 无事件流入(无发布者)
     *   TIMG12 zero    → Event ch2                       — 发布, TIMG12停止, 无事件
     *   ADC12 FSUB_0 仍禁用 */
    DL_TimerG_setSubscriberChanID(TIMG12, DL_TIMER_SUBSCRIBER_INDEX_0, 1);
    DL_TimerG_setPublisherChanID(TIMG12, DL_TIMER_PUBLISHER_INDEX_0, 2);
    TIMG12->EVT_MODE = GPTIMER_EVT_MODE_EVT1_CFG_HARDWARE;
    // DL_ADC12_setSubscriberChanID(ADC12_0_INST, 2);   /* 禁用: 待确认 TIMG12 侧无误 */
    /* TIMG12 暂不启动 — Step 5 切换 EVENT 触发时再启动 */

    /* ADC12 电源使能 */
    DL_ADC12_reset(ADC12_0_INST);
    DL_ADC12_enablePower(ADC12_0_INST);
    delay_cycles(16);

    /* ADC12 时钟: SYSOSC/1, 24~32MHz */
    DL_ADC12_setClockConfig(ADC12_0_INST, (DL_ADC12_ClockConfig *)&(DL_ADC12_ClockConfig){
        .clockSel       = DL_ADC12_CLOCK_SYSOSC,
        .divideRatio    = DL_ADC12_CLOCK_DIVIDE_1,
        .freqRange      = DL_ADC12_CLOCK_FREQ_RANGE_24_TO_32,
    });

    /* Repeat Mode, 软件触发, 12-bit, 无符号 */
    DL_ADC12_initSingleSample(ADC12_0_INST,
        DL_ADC12_REPEAT_MODE_ENABLED,
        DL_ADC12_SAMPLING_SOURCE_AUTO,
        DL_ADC12_TRIG_SRC_SOFTWARE,
        DL_ADC12_SAMP_CONV_RES_12_BIT,
        DL_ADC12_SAMP_CONV_DATA_FORMAT_UNSIGNED);

    /* 通道0, VDDA参考, SCOMP0 采样时间 (与 Software_Marathon 一致) */
    DL_ADC12_configConversionMem(ADC12_0_INST,
        DL_ADC12_MEM_IDX_0,
        DL_ADC12_INPUT_CHAN_0,
        DL_ADC12_REFERENCE_VOLTAGE_VDDA_VSSA,
        DL_ADC12_SAMPLE_TIMER_SOURCE_SCOMP0,
        DL_ADC12_AVERAGING_MODE_DISABLED,
        DL_ADC12_BURN_OUT_SOURCE_DISABLED,
        DL_ADC12_TRIGGER_MODE_AUTO_NEXT,
        DL_ADC12_WINDOWS_COMP_MODE_DISABLED);

    /* Step0: SCOMP=128 → (128+14)/32MHz ≈ 4.44µs/sample ≈ 225kSPS */
    DL_ADC12_setSampleTime0(ADC12_0_INST, 128);
    DL_ADC12_setSampleTime1(ADC12_0_INST, 128);

    /* 使能 ADC 中断 (照抄 Software_Marathon, 虽然轮询模式不需要) */
    DL_ADC12_clearInterruptStatus(ADC12_0_INST, DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);
    DL_ADC12_enableInterrupt(ADC12_0_INST, DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);

    /* 使能 ADC 转换 */
    DL_ADC12_enableConversions(ADC12_0_INST);
}

/* ========================================================================
 * 采集一帧数据 (照抄 Software_Marathon adc_collect)
 * ======================================================================== */
void adc_scope_start_frame(scope_timebase_t tb)
{
    (void)tb;

    s_frame_ready = 0;

    /* Step5: 切换到 EVENT 触发模式
     *   PA28(GPIOC12) 边沿 → Event ch1 → ADC12 FSUB_0 → 触发一次转换
     *   外部触发源: 信号发生器 TTL 输出 → PA28 引脚 */
    ADC0->ULLMEM.CTL1 = (ADC0->ULLMEM.CTL1 & ~ADC12_CTL1_TRIGSRC_MASK)
                       | DL_ADC12_TRIG_SRC_EVENT;
    DL_ADC12_setSubscriberChanID(ADC0, 1);  /* 订阅 ch1 (= PA28 事件) */
    DL_ADC12_enableConversions(ADC0);       /* ENC=1, 等待事件触发 */

    DL_ADC12_clearInterruptStatus(ADC0, DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);

    for (int i = 0; i < ADC_SAMPLE_COUNT; i++) {
        /* 等待外部触发 (PA28 上升/下降沿) + ADC 转换完成
         * 超时 ~100ms → 回退到软件触发 (无外部触发源时不会卡死) */
        uint32_t timeout = 8000000; /* ~100ms @80MHz */
        while (DL_ADC12_getRawInterruptStatus(ADC0,
               DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED) == 0) {
            if (--timeout == 0) goto fallback_software;
        }

        s_adc_buf[i] = DL_ADC12_getMemResult(ADC0, DL_ADC12_MEM_IDX_0);
        DL_ADC12_clearInterruptStatus(ADC0,
            DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);
        /* 无 delay — 硬件触控节奏 */
    }

    DL_ADC12_stopConversion(ADC0);

    /* 恢复 SOFTWARE 触发 (断开事件订阅, 避免影响其他模式) */
    ADC0->ULLMEM.CTL1 = (ADC0->ULLMEM.CTL1 & ~ADC12_CTL1_TRIGSRC_MASK)
                       | DL_ADC12_TRIG_SRC_SOFTWARE;
    DL_ADC12_setSubscriberChanID(ADC0, 0);  /* 断开 ch1 订阅 */

    s_last_trigger_mode = 1;  /* EVENT 触发成功 */
    s_frame_ready = 1;
    return;

fallback_software:
    /* 外部触发超时 → 回退到软件触发 (兼容无外部触发源场景) */
    DL_ADC12_stopConversion(ADC0);
    ADC0->ULLMEM.CTL1 = (ADC0->ULLMEM.CTL1 & ~ADC12_CTL1_TRIGSRC_MASK)
                       | DL_ADC12_TRIG_SRC_SOFTWARE;
    DL_ADC12_setSubscriberChanID(ADC0, 0);

    DL_ADC12_clearInterruptStatus(ADC0, DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);
    DL_ADC12_startConversion(ADC0);

    for (int i = 0; i < ADC_SAMPLE_COUNT; i++) {
        while (DL_ADC12_getRawInterruptStatus(ADC0,
               DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED) == 0);
        s_adc_buf[i] = DL_ADC12_getMemResult(ADC0, DL_ADC12_MEM_IDX_0);
        DL_ADC12_clearInterruptStatus(ADC0,
            DL_ADC12_INTERRUPT_MEM0_RESULT_LOADED);
        delay_cycles(50);
    }

    DL_ADC12_stopConversion(ADC0);
    s_last_trigger_mode = 0;  /* SOFTWARE 回退 */
    s_frame_ready = 1;
}

/* ======================================================================== */
uint8_t adc_scope_is_frame_ready(void)
{
    return s_frame_ready;
}

void adc_scope_get_frame(uint16_t *buffer, scope_measure_t *measure)
{
    uint32_t sum  = 0;
    uint32_t sum2 = 0;
    uint16_t vmax = 0;
    uint16_t vmin = 4095;

    for (int i = 0; i < ADC_SAMPLE_COUNT; i++) {
        uint16_t val = s_adc_buf[i];

        /* buffer 给 scope_ui_draw_waveform 用, 它期望 8-bit (0~255),
         * 所以 12-bit ADC 值右移 4 位 */
        buffer[i] = (val >> 4);

        if (val > vmax) vmax = val;
        if (val < vmin) vmin = val;
        sum  += val;
        sum2 += (uint32_t)val * val;
    }

    uint32_t avg = sum / ADC_SAMPLE_COUNT;

    measure->vpp     = (float)(vmax - vmin);
    measure->vmax    = (float)vmax;
    measure->vmin    = (float)vmin;
    measure->vavg    = (float)avg;
    measure->vrms    = (float)sum2 / ADC_SAMPLE_COUNT;

    /* 过零检测法估算频率 (用于自适应时基)
     * fs ≈ 197kHz (@ SCOMP=128), 1024 点/帧 → 帧时长 ≈ 5.2ms */
    {
        int crossings = 0;
        int prev_sign = (s_adc_buf[0] >= avg) ? 1 : -1;
        for (int i = 1; i < ADC_SAMPLE_COUNT; i++) {
            int sign = (s_adc_buf[i] >= avg) ? 1 : -1;
            if (sign != prev_sign) {
                crossings++;
                prev_sign = sign;
            }
        }
        /* 每 2 次过零 = 1 周期; fs≈197000 */
        measure->freq = (float)crossings * 197000.0f / (2.0f * ADC_SAMPLE_COUNT);
    }

    s_frame_ready = 0;
}

void adc_scope_stop_frame(void)
{
    DL_ADC12_stopConversion(ADC12_0_INST);
    s_frame_ready = 0;
}

uint32_t adc_scope_timebase_to_rate(scope_timebase_t tb)
{
    (void)tb;
    return 2000000;
}

uint8_t adc_scope_get_trigger_mode(void)
{
    return s_last_trigger_mode;
}
