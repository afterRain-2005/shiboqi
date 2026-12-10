/**
 * @file    fpga_comm.c
 * @brief   FPGA UART 通信协议栈实现
 * @note    UART0 (PA10=TX, PA11=RX), 115200 bps 8N1
 *          使用中断接收 + 环形缓冲区, 主循环轮询解析
 */

#include "fpga_comm.h"
#include "ti/driverlib/dl_uart.h"
#include "ti/driverlib/dl_uart_main.h"
#include <string.h>

/* =========================================================================
 * 接收环形缓冲区
 * ========================================================================= */
static uint8_t  rx_buf[FPGA_RX_BUF_SIZE];
static volatile uint16_t rx_head = 0;  /* 中断写入位置 (ISR 只写此变量) */
static uint16_t rx_tail = 0;           /* 主循环读取位置 (主循环只写此变量) */
/* 无 rx_count: 单生产者-单消费者环形缓冲区直接用 head != tail 判断,
 * 消除 ISR 中 rx_count++ 与主循环 rx_count-- 的读-改-写竞态 */

/* =========================================================================
 * 帧解析状态机
 * ========================================================================= */
typedef enum {
    PARSE_IDLE = 0,
    PARSE_HEADER2,
    PARSE_CMD,
    PARSE_LEN,
    PARSE_DATA,
    PARSE_CHK
} frame_parse_state_t;

static frame_parse_state_t parse_state = PARSE_IDLE;
static uint8_t  parse_cmd;
static uint8_t  parse_len;
static uint8_t  parse_data_buf[FPGA_MAX_DATA_LEN];
static uint8_t  parse_data_idx;
static uint8_t  parse_checksum;
static uint32_t frame_count = 0;       /* 收到有效帧计数 */

/* 通信统计 (跨主循环/中断访问, 用 volatile) */
static volatile uint32_t g_tx_bytes       = 0;  /* MCU→FPGA 累计发送字节 */
static volatile uint32_t g_rx_bytes       = 0;  /* FPGA→MCU 累计接收字节 */
static volatile uint32_t g_chk_failures   = 0;  /* 校验失败次数 */
static volatile uint8_t  g_last_cmd       = 0;  /* 最近有效帧命令字 */

/* =========================================================================
 * 当前测量结果缓存
 * ========================================================================= */
static fpga_measure_result_t g_last_measure;

/* =========================================================================
 * 回调函数指针
 * ========================================================================= */
static fpga_on_freq_t       pf_on_freq    = NULL;
static fpga_on_measure_t    pf_on_measure = NULL;
static fpga_on_wave_point_t pf_on_wave    = NULL;
static fpga_on_error_t      pf_on_error   = NULL;

/* 实时原始 ADC 码值历史缓冲 (调试滚动显示用) */
static uint16_t g_adc_live_hist[ADC_LIVE_HIST_LEN];
static uint8_t  g_adc_live_hist_head = 0;   /* 下一个写入位置 */
static uint8_t  g_adc_live_hist_cnt  = 0;   /* 已存样本数 */
static uint16_t g_adc_live_latest    = 0;   /* 最新一次码值 */

/* =========================================================================
 * UART0 RX 中断回调
 * ========================================================================= */
void UART_0_INST_IRQHandler(void)
{
    /* FIFO 非空则持续读取 (中断触发后 FIFO 中可能已有多字节数据) */
    while (!DL_UART_isRXFIFOEmpty(UART_0_INST)) {
        uint8_t byte = DL_UART_Main_receiveDataBlocking(UART_0_INST);

        /* 写入环形缓冲区 (不用 rx_count, 直接用 head != tail 判断满)
         * 注意: volatile 读取 rx_tail, ISR 中读 tail 可能读到撕裂值;
         * 但最坏情况只是当前字节被丢弃(满时), 这是可接受的。 */
        uint16_t next = (rx_head + 1) % FPGA_RX_BUF_SIZE;
        if (next != rx_tail) {  /* 缓冲区未满 */
            rx_buf[rx_head] = byte;
            rx_head = next;
        }
        /* 缓冲区满则丢弃（不应经常发生） */
        g_rx_bytes++;   /* RX 字节计数 (含被丢弃的字节) */
    }
}

/* =========================================================================
 * API 实现
 * ========================================================================= */

void fpga_comm_init(void)
{
    /* UART0 已由 SYSCFG_DL_init() 初始化, 此处仅启用中断 */
    rx_head = 0;
    rx_tail = 0;
    parse_state = PARSE_IDLE;
    frame_count = 0;

    /* 启用 UART0 RX 中断 */
    DL_UART_Main_enableInterrupt(UART_0_INST, DL_UART_MAIN_INTERRUPT_RX);
    NVIC_EnableIRQ(UART_0_INST_INT_IRQN);

    /* 启用 UART0 FIFO, RX 阈值设为 1 字节立即触发
     * 修复: 原 DL_UART_RX_FIFO_LEVEL_1_2_FULL 要求 FIFO 中 ≥2 字节才中断,
     *       FPGA 逐字节发送响应帧 (87μs 间隔), 若 FPGA 只发 1 字节后暂停,
     *       ISR 永远不会触发, rx_bytes/valid_frames 始终为 0。
     *       DL_UART_RX_FIFO_LEVEL_ONE_ENTRY (FIFO 非空即触发, 每字节立即中断)
     *       确保每个到达的字节都能被及时接收。 */
    DL_UART_Main_enableFIFOs(UART_0_INST);
    DL_UART_Main_setRXFIFOThreshold(UART_0_INST, DL_UART_RX_FIFO_LEVEL_ONE_ENTRY);
}

void fpga_comm_set_callback(fpga_on_freq_t       on_freq,
                             fpga_on_measure_t    on_measure,
                             fpga_on_wave_point_t on_wave,
                             fpga_on_error_t      on_error)
{
    pf_on_freq    = on_freq;
    pf_on_measure = on_measure;
    pf_on_wave    = on_wave;
    pf_on_error   = on_error;
}

int fpga_comm_send_cmd(fpga_cmd_t cmd, uint8_t data_len, const uint8_t *data)
{
    uint8_t chk;
    int i;

    /* 组包: AA 55 CMD LEN DATA[0..N] CHK */
    DL_UART_Main_transmitDataBlocking(UART_0_INST, FPGA_FRAME_HEADER1);
    DL_UART_Main_transmitDataBlocking(UART_0_INST, FPGA_FRAME_HEADER2);
    DL_UART_Main_transmitDataBlocking(UART_0_INST, cmd);
    DL_UART_Main_transmitDataBlocking(UART_0_INST, data_len);

    chk = cmd ^ data_len;
    for (i = 0; i < data_len; i++) {
        DL_UART_Main_transmitDataBlocking(UART_0_INST, data[i]);
        chk ^= data[i];
    }
    DL_UART_Main_transmitDataBlocking(UART_0_INST, chk);

    /* TX 字节计数: 帧头2 + CMD + LEN + DATA + CHK */
    g_tx_bytes += (uint32_t)(2 + 1 + 1 + data_len + 1);

    return 0;
}

void fpga_comm_poll(void)
{
    uint8_t byte;
    uint16_t head;

    /* 原子获取当前 head 快照 (关中断防撕裂) */
    __disable_irq();
    head = rx_head;
    __enable_irq();

    /* 处理环形缓冲区中所有已到达字节 (head 快照 vs tail)
     * 处理完毕后若 ISR 追加了新数据, 重新获取 head 继续处理 */
    while (rx_tail != head) {
        byte = rx_buf[rx_tail];
        rx_tail = (rx_tail + 1) % FPGA_RX_BUF_SIZE;

        switch (parse_state) {
            case PARSE_IDLE:
                if (byte == FPGA_RESP_HEADER1) {
                    parse_state = PARSE_HEADER2;
                }
                break;

            case PARSE_HEADER2:
                if (byte == FPGA_RESP_HEADER2) {
                    parse_state = PARSE_CMD;
                } else {
                    parse_state = PARSE_IDLE;
                }
                break;

            case PARSE_CMD:
                parse_cmd = byte;
                parse_checksum = byte;
                parse_state = PARSE_LEN;
                break;

            case PARSE_LEN:
                parse_len = byte;
                parse_checksum ^= byte;
                parse_data_idx = 0;
                if (byte == 0) {
                    parse_state = PARSE_CHK;
                } else if (byte <= FPGA_MAX_DATA_LEN) {
                    parse_state = PARSE_DATA;
                } else {
                    /* 长度超限，丢弃 */
                    parse_state = PARSE_IDLE;
                }
                break;

            case PARSE_DATA:
                parse_data_buf[parse_data_idx] = byte;
                parse_checksum ^= byte;
                parse_data_idx++;
                if (parse_data_idx >= parse_len) {
                    parse_state = PARSE_CHK;
                }
                break;

            case PARSE_CHK:
                if (byte == parse_checksum) {
                    /* 校验通过, 触发回调 */
                    frame_count++;
                    g_last_cmd = parse_cmd;   /* 记录最近有效命令字 */

                    switch (parse_cmd) {
                        case 0x01:  /* 频率测量 */
                            if (parse_len >= 4 && pf_on_freq) {
                                uint32_t freq = parse_data_buf[0] |
                                               ((uint32_t)parse_data_buf[1] << 8) |
                                               ((uint32_t)parse_data_buf[2] << 16) |
                                               ((uint32_t)parse_data_buf[3] << 24);
                                pf_on_freq(freq);
                            }
                            break;

                        case 0x06:  /* 测量结果 */
                            if (parse_len >= 15 && pf_on_measure) {
                                g_last_measure.frequency = parse_data_buf[0] |
                                    ((uint32_t)parse_data_buf[1] << 8) |
                                    ((uint32_t)parse_data_buf[2] << 16) |
                                    ((uint32_t)parse_data_buf[3] << 24);
                                g_last_measure.peak_max = parse_data_buf[4] |
                                    ((uint16_t)parse_data_buf[5] << 8);
                                g_last_measure.peak_min = parse_data_buf[6] |
                                    ((uint16_t)parse_data_buf[7] << 8);
                                g_last_measure.rms = parse_data_buf[8] |
                                    ((uint32_t)parse_data_buf[9] << 8) |
                                    ((uint32_t)parse_data_buf[10] << 16);
                                g_last_measure.period_ns = parse_data_buf[11] |
                                    ((uint32_t)parse_data_buf[12] << 8) |
                                    ((uint32_t)parse_data_buf[13] << 16) |
                                    ((uint32_t)parse_data_buf[14] << 24);
                                g_last_measure.channel = 0;
                                g_last_measure.overflow = 0;
                                pf_on_measure(&g_last_measure);
                            }
                            break;

                        case 0x03:  /* 波形数据 (单点) */
                            if (parse_len >= 2 && pf_on_wave) {
                                uint16_t value = parse_data_buf[0] |
                                    ((uint16_t)parse_data_buf[1] << 8);
                                pf_on_wave(value, 0);  /* index 由调用侧维护 */
                            }
                            break;

                        case 0x08:  /* 实时原始 ADC 码值 (调试) */
                            if (parse_len >= 2) {
                                uint16_t v = parse_data_buf[0] |
                                    ((uint16_t)parse_data_buf[1] << 8);
                                g_adc_live_latest = v;
                                g_adc_live_hist[g_adc_live_hist_head] = v;
                                g_adc_live_hist_head =
                                    (g_adc_live_hist_head + 1) % ADC_LIVE_HIST_LEN;
                                if (g_adc_live_hist_cnt < ADC_LIVE_HIST_LEN)
                                    g_adc_live_hist_cnt++;
                            }
                            break;

                        default:
                            break;
                    }
                } else {
                    /* 校验失败 */
                    g_chk_failures++;
                    if (pf_on_error) {
                        pf_on_error(1);
                    }
                }
                parse_state = PARSE_IDLE;
                break;

            default:
                parse_state = PARSE_IDLE;
                break;
        }

        /* 处理完本轮数据后, 检查 ISR 是否追加了新字节
         * 若追加则更新 head 快照, 继续处理 (不等到下次 poll) */
        if (rx_tail == head) {
            __disable_irq();
            head = rx_head;
            __enable_irq();
        }
    }
}

/* =========================================================================
 * 便捷函数
 * ========================================================================= */

void fpga_comm_start_freq(uint8_t gate_sel)
{
    uint8_t data = gate_sel;
    fpga_comm_send_cmd(FPGA_CMD_FREQ_START, 1, &data);
}

void fpga_comm_start_sample(uint16_t sample_rate, uint8_t channel,
                             uint8_t trig_edge, uint8_t trig_mode)
{
    uint8_t data[3];
    data[0] = sample_rate & 0xFF;
    data[1] = (sample_rate >> 8) & 0xFF;
    data[2] = (channel & 0x03) | ((trig_mode & 0x03) << 2);
    (void)trig_edge; /* trig_edge 由后续 SET_TRIG_LEVEL 命令设置 */
    fpga_comm_send_cmd(FPGA_CMD_SAMPLE_START, 3, data);
}

void fpga_comm_stop_sample(void)
{
    fpga_comm_send_cmd(FPGA_CMD_SAMPLE_STOP, 0, NULL);
}

void fpga_comm_start_eq_sample(void)
{
    fpga_comm_send_cmd(FPGA_CMD_EQ_SAMPLE_START, 0, NULL);
}

void fpga_comm_set_trigger_level(uint16_t level)
{
    uint8_t data[2];
    data[0] = level & 0xFF;
    data[1] = (level >> 8) & 0xFF;
    fpga_comm_send_cmd(FPGA_CMD_SET_TRIG_LEVEL, 2, data);
}

void fpga_comm_request_measure(void)
{
    fpga_comm_send_cmd(FPGA_CMD_READ_MEASURE, 0, NULL);
}

void fpga_comm_request_waveform(uint16_t start_addr, uint16_t count)
{
    /* 协议升级: CMD=0x03 数据域为 [start_lo, start_hi, count_lo, count_hi]
     * FPGA 收到后连续回传 count 个点 (每点一帧), 结束置 wave_read_done */
    uint8_t data[4];
    data[0] = start_addr & 0xFF;
    data[1] = (start_addr >> 8) & 0xFF;
    data[2] = count & 0xFF;
    data[3] = (count >> 8) & 0xFF;
    fpga_comm_send_cmd(FPGA_CMD_READ_WAVE, 4, data);
}

void fpga_comm_request_adc_live(void)
{
    /* 0x08: 无数据域, FPGA 收到即回传当前实时原始 ADC 码值 */
    fpga_comm_send_cmd(FPGA_CMD_READ_ADC_LIVE, 0, NULL);
}

uint16_t fpga_comm_get_adc_live_latest(void)
{
    return g_adc_live_latest;
}

uint8_t fpga_comm_get_adc_live_hist(uint16_t *out, uint8_t maxlen)
{
    if (out == NULL) return 0;
    uint8_t n = (g_adc_live_hist_cnt < maxlen) ? g_adc_live_hist_cnt : maxlen;
    /* 最旧样本位置 (环形缓冲, 旧→新) */
    uint8_t start = (g_adc_live_hist_cnt < ADC_LIVE_HIST_LEN)
        ? (ADC_LIVE_HIST_LEN + g_adc_live_hist_head - g_adc_live_hist_cnt) % ADC_LIVE_HIST_LEN
        : g_adc_live_hist_head;
    for (uint8_t i = 0; i < n; i++) {
        out[i] = g_adc_live_hist[(start + i) % ADC_LIVE_HIST_LEN];
    }
    return n;
}

uint8_t fpga_comm_is_connected(void)
{
    return (frame_count > 0) ? 1 : 0;
}

void fpga_comm_get_stats(fpga_comm_stats_t *out)
{
    if (out == NULL) return;

    /* 关中断原子读取, 避免 32-bit 计数被中断撕裂 */
    __disable_irq();
    out->tx_bytes      = g_tx_bytes;
    out->rx_bytes      = g_rx_bytes;
    out->valid_frames  = frame_count;
    out->chk_failures  = g_chk_failures;
    /* buf_used = head - tail (环形差), 此时已关中断, head 不会被 ISR 修改 */
    out->buf_used      = (rx_head >= rx_tail) ?
                         (rx_head - rx_tail) :
                         (FPGA_RX_BUF_SIZE - (rx_tail - rx_head));
    out->parse_state   = (uint8_t)parse_state;
    out->connected     = (frame_count > 0) ? 1 : 0;
    out->last_cmd      = g_last_cmd;
    __enable_irq();
}
