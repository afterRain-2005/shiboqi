/**
 * @file    fpga_comm.h
 * @brief   FPGA UART 通信协议栈接口定义
 * @note    基于 Design_Plan 3.2 节定义的帧协议:
 *          MCU→FPGA: AA-55-CMD-LEN-DATA-CHK
 *          FPGA→MCU: BB-55-CMD-LEN-DATA-CHK
 *          物理层: UART0 115200bps 8N1 (PA10=TX, PA11=RX)
 */

#ifndef __FPGA_COMM_H
#define __FPGA_COMM_H

#include <stdint.h>
#include "ti_msp_dl_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 帧常量
 * ========================================================================= */
#define FPGA_FRAME_HEADER1      0xAA    /* MCU→FPGA 帧头1 */
#define FPGA_FRAME_HEADER2      0x55    /* MCU→FPGA 帧头2 */
#define FPGA_RESP_HEADER1       0xBB    /* FPGA→MCU 响应帧头1 */
#define FPGA_RESP_HEADER2       0x55    /* FPGA→MCU 响应帧头2 */

#define FPGA_RX_BUF_SIZE        2048    /* 接收环形缓冲区大小 (需 > LCD清屏耗时×波特率, 2048≈178ms) */
#define FPGA_TX_BUF_SIZE        64      /* 发送缓冲区大小 */
#define FPGA_MAX_DATA_LEN       32      /* 单帧最大数据长度 */
#define ADC_LIVE_HIST_LEN       120     /* 实时原始 ADC 码值历史缓冲深度 */

/* =========================================================================
 * 命令字定义
 * ========================================================================= */
typedef enum {
    FPGA_CMD_FREQ_START     = 0x01,  /* 启动频率测量 */
    FPGA_CMD_SAMPLE_START   = 0x02,  /* 启动采样 */
    FPGA_CMD_READ_WAVE      = 0x03,  /* 读取波形数据 */
    FPGA_CMD_SAMPLE_STOP    = 0x04,  /* 停止采样 */
    FPGA_CMD_SET_TRIG_LEVEL = 0x05,  /* 设置触发电平 */
    FPGA_CMD_READ_MEASURE   = 0x06,  /* 读取测量结果 */
    FPGA_CMD_EQ_SAMPLE_START= 0x07,  /* 启动等效采样 (高频信号) */
    FPGA_CMD_READ_ADC_LIVE = 0x08,  /* 读取实时原始 ADC 码值 (调试诊断) */
} fpga_cmd_t;

/* =========================================================================
 * 响应帧解析后的数据结构
 * ========================================================================= */

/* 测量结果 (CMD=0x06 响应, 15字节数据) */
typedef struct {
    uint32_t frequency;      /* 频率 Hz */
    uint16_t peak_max;       /* ADC 峰值最大值 */
    uint16_t peak_min;       /* ADC 峰值最小值 */
    uint32_t rms;            /* RMS 值 (Q12 定点格式) */
    uint32_t period_ns;      /* 周期 ns */
    uint8_t  channel;        /* 通道号 */
    uint8_t  overflow;       /* 溢出标志 */
} fpga_measure_result_t;

/* =========================================================================
 * 回调函数类型
 * ========================================================================= */

/* 频率测量完成回调 */
typedef void (*fpga_on_freq_t)(uint32_t freq_hz);

/* 测量结果更新回调 */
typedef void (*fpga_on_measure_t)(const fpga_measure_result_t *result);

/* 波形数据接收回调 (每点) */
typedef void (*fpga_on_wave_point_t)(uint16_t value, uint16_t index);

/* 通信错误回调 */
typedef void (*fpga_on_error_t)(uint8_t error_code);

/* =========================================================================
 * API 函数
 * ========================================================================= */

/**
 * @brief  初始化 FPGA 通信协议栈
 * @note   注册 UART0 中断接收, 配置环形缓冲区
 *         调用前需确保 SYSCFG_DL_init() 已完成
 */
void fpga_comm_init(void);

/**
 * @brief  注册回调函数
 * @param  on_freq     频率测量回调
 * @param  on_measure  测量结果回调
 * @param  on_wave     波形数据回调
 * @param  on_error    错误回调
 */
void fpga_comm_set_callback(fpga_on_freq_t      on_freq,
                             fpga_on_measure_t   on_measure,
                             fpga_on_wave_point_t on_wave,
                             fpga_on_error_t     on_error);

/**
 * @brief  发送命令帧（阻塞发送）
 * @param  cmd       命令字
 * @param  data_len  数据长度
 * @param  data      数据指针
 * @return 0=成功, 非0=错误码
 */
int fpga_comm_send_cmd(fpga_cmd_t cmd, uint8_t data_len, const uint8_t *data);

/**
 * @brief  轮询处理（在主循环中调用, 非阻塞）
 * @note   解析接收缓冲区的完整帧, 触发回调
 */
void fpga_comm_poll(void);

/**
 * @brief  启动频率测量
 * @param  gate_sel 门控时间 (0=1s, 1=0.1s)
 */
void fpga_comm_start_freq(uint8_t gate_sel);

/**
 * @brief  启动采样
 * @param  sample_rate 采样率 Hz
 * @param  channel     通道 0/1/2
 * @param  trig_edge   触发边沿 (0=上升沿, 1=下降沿)
 * @param  trig_mode   触发模式 (0=自动, 1=普通, 2=单次)
 */
void fpga_comm_start_sample(uint16_t sample_rate, uint8_t channel,
                             uint8_t trig_edge, uint8_t trig_mode);

/**
 * @brief  停止采样
 */
void fpga_comm_stop_sample(void);

/**
 * @brief  启动等效采样 (高频信号 > 50kHz 时使用)
 * @note   等效模式下 FPGA 每信号周期采1点, 步进延时重建波形
 */
void fpga_comm_start_eq_sample(void);

/**
 * @brief  设置触发电平
 * @param  level ADC 原始值 (0~4095)
 */
void fpga_comm_set_trigger_level(uint16_t level);

/**
 * @brief  请求测量结果 (FPGA 自动上报, 此函数仅做命令确认)
 */
void fpga_comm_request_measure(void);

/**
 * @brief  请求波形数据点
 * @param  start_addr 起始地址 (0~1023)
 * @param  count      点数 (1~1024)
 */
void fpga_comm_request_waveform(uint16_t start_addr, uint16_t count);

/**
 * @brief  请求实时原始 ADC 码值 (CMD=0x08)
 * @note   FPGA 收到即回传当前 12-bit 原始码值; MCU 高频轮询以绘制滚动曲线
 */
void fpga_comm_request_adc_live(void);

/**
 * @brief  获取最新一次实时原始 ADC 码值
 * @return 12-bit 原始码值 (0~4095)
 */
uint16_t fpga_comm_get_adc_live_latest(void);

/**
 * @brief  获取实时原始 ADC 码值历史 (旧→新)
 * @param  out     输出缓冲区
 * @param  maxlen  缓冲区最大长度
 * @return 实际拷贝的样本数
 */
uint8_t fpga_comm_get_adc_live_hist(uint16_t *out, uint8_t maxlen);

/**
 * @brief  检查 FPGA 是否连接（收到过有效帧）
 * @return 0=未连接, 1=已连接
 */
uint8_t fpga_comm_is_connected(void);

/* =========================================================================
 * 通信统计 (用于 LCD 调试页面)
 * ========================================================================= */
typedef struct {
    uint32_t tx_bytes;        /* MCU→FPGA 累计发送字节数 */
    uint32_t rx_bytes;        /* FPGA→MCU 累计接收字节数 */
    uint32_t valid_frames;    /* 校验通过的有效帧数 */
    uint32_t chk_failures;    /* 校验失败次数 */
    uint16_t buf_used;        /* 环形缓冲区当前使用量 (字节) */
    uint8_t  parse_state;     /* 当前解析状态 (0=IDLE,1=HDR2,2=CMD,3=LEN,4=DATA,5=CHK) */
    uint8_t  connected;       /* 连接状态 (收到过有效帧) */
    uint8_t  last_cmd;        /* 最近一次有效帧的命令字 */
} fpga_comm_stats_t;

/**
 * @brief  获取通信统计快照 (原子读取, 关中断拷贝)
 */
void fpga_comm_get_stats(fpga_comm_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* __FPGA_COMM_H */
