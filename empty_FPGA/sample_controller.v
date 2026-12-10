// =============================================================================
// sample_controller.v — ADC 采样时序控制器（纯软件，无模拟开关）
// =============================================================================
// 功能：生成 ADS805 采样时钟 + 通道选择
//
// 设计说明：
//   ADS805 为流水线 ADC，内部自带采样保持，无需外部模拟开关 (TS12A4514)。
//   纯靠 FPGA 控制 ADC_CLK 时序即可实现采样。
//
// 工作模式：
//   continuous=1 (实时)：ADC_CLK 连续运行，每周期输出有效数据
//   continuous=0 (等效)：start 脉冲触发一次采样序列，完成后回到空闲
//
// 时序设计（每采样周期）：
//   1. S_CLK_GEN:   分频计数推进，启动一次采样序列
//   2. S_WAIT_PIPE: 持续分频计数，等待 ADS805 流水线延迟 (5 个周期)
//   3. S_DONE:      锁存数据，输出 valid
//      - continuous=1: 回到 S_CLK_GEN（连续采集）
//      - continuous=0: 回到 S_IDLE（等待下次 start，等效模式）
//
// 说明：ADC_CLK 不再由状态机脉冲拼凑，而由独立的自由运行分频器产生
//      （复位释放后即自由运行），50% 占空比，无断点/无抖动。
//
// 采样率控制：100MHz 系统时钟分频得到目标采样率
//   f_adc = 100MHz / clk_div_target，50% 占空比
//   20MSPS(20MHz, ADS805 max) / 10MSPS(10MHz) / 1MSPS(1MHz) / 100kSPS / 10kSPS / 1kSPS
//   默认 20MSPS（分频比 5，ADS805 最高时钟）
//
// 参数：
//   ADC_PIPE_DELAY = 5 : ADS805 流水线延迟（ADC_CLK 周期数）
// =============================================================================

module sample_controller
(
    input  wire        clk,           // 100MHz 系统时钟
    input  wire        rst_n,         // 异步复位（低有效）
    input  wire        start,         // 启动采样（上升沿有效）
    input  wire [15:0] sample_rate,   // 目标采样率 (Hz)，0=自动
    input  wire [1:0]  channel_sel,   // 通道选择 (0/1/2)
    input  wire        continuous,    // 1=连续采样(实时模式), 0=单次采样(等效模式)
    input  wire [11:0] adc_data_in,   // ADS805 并行数据输入 D[11:0]
    input  wire        adc_otr,       // ADS805 溢出标志

    output reg         adc_clk,       // ADS805 采样时钟
    output reg  [1:0]  ch_sel,        // 通道选择输出（控制外部模拟开关阵列）
    output reg  [11:0] adc_data_out,  // 锁存后的 ADC 数据
    output reg         adc_valid,     // ADC 数据有效（单周期脉冲）
    output reg         adc_overflow   // ADC 溢出标志输出
);

    // =========================================================================
    // 状态机定义
    // =========================================================================
    localparam S_IDLE      = 2'd0;    // 空闲，等待 start
    localparam S_CLK_GEN   = 2'd1;    // 生成 ADC_CLK 脉冲
    localparam S_WAIT_PIPE = 2'd2;    // 等待 ADS805 流水线延迟
    localparam S_DONE      = 2'd3;    // 数据有效输出

    reg [1:0]  state, next_state;
    reg [16:0] clk_div;               // 分频计数器（最大 100k 需要 17-bit）
    reg [16:0] clk_div_target;        // 目标分频值
    reg [3:0]  pipe_cnt;              // 流水线延迟计数器
    reg [16:0] clk_div2;              // ADC_CLK 独立分频计数器（上电即自由运行）
    reg [11:0] adc_data_sampled;      // ADC 数据在时钟周期中点锁存（稳定采样）

    // =========================================================================
    // 采样率 → 分频比（查找表代替除法，节省LE）
    //   f_adc = 100MHz / clk_div_target
    //   常用采样率对应分频比用比较+选择实现，无需除法器
    // =========================================================================
    wire [16:0] div_from_rate;
    assign div_from_rate = (sample_rate >= 16'd20000000)    ? 17'd5     :  // 20MSPS → 20MHz (ADS805 max, v1.2)
                           (sample_rate >= 16'd10000000)    ? 17'd10    :  // 10MSPS → 10MHz
                           (sample_rate >= 16'd1000000)     ? 17'd100   :  // 1MSPS
                           (sample_rate >= 16'd100000)      ? 17'd1000  :  // 100kSPS
                           (sample_rate >= 16'd10000)       ? 17'd10000 :  // 10kSPS
                           (sample_rate >= 16'd1000)        ? 17'd100000:  // 1kSPS
                           17'd5;                                          // 默认 20MHz

    // =========================================================================
    // 主状态机：时序状态转换
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= S_IDLE;
        end else begin
            state <= next_state;
        end
    end

    always @(*) begin
        next_state = state;
        case (state)
            S_IDLE: begin
                if (start)
                    next_state = S_CLK_GEN;
            end

            S_CLK_GEN: begin
                // 1 个 ADC_CLK 周期完成
                if (clk_div == clk_div_target - 1)
                    next_state = S_WAIT_PIPE;
            end

            S_WAIT_PIPE: begin
                // 等待 ADS805 流水线延迟（5 个 ADC_CLK 周期）
                if (pipe_cnt == 4'd4)
                    next_state = S_DONE;
            end

            S_DONE: begin
                // continuous=1: 连续采集(实时模式); =0: 回到空闲等待下次触发(等效模式)
                next_state = continuous ? S_CLK_GEN : S_IDLE;
            end

            default: next_state = S_IDLE;
        endcase
    end

    // =========================================================================
    // 时序生成逻辑
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            ch_sel         <= 2'b00;
            adc_data_out   <= 12'd0;
            adc_valid      <= 1'b0;
            adc_overflow   <= 1'b0;
            clk_div        <= 17'd0;
            clk_div_target <= 17'd5;   // 默认 100MHz/5 = 20MHz ADC_CLK
            pipe_cnt       <= 4'd0;
        end else begin
            adc_valid <= 1'b0;  // 默认脉冲为低

            case (state)
                S_IDLE: begin
                    clk_div        <= 17'd0;
                    pipe_cnt       <= 4'd0;
                    clk_div_target <= div_from_rate;
                    ch_sel         <= channel_sel;
                end

                S_CLK_GEN: begin
                    // 分频计数（驱动状态机推进；ADC_CLK 由独立生成器产生）
                    if (clk_div < clk_div_target - 1)
                        clk_div <= clk_div + 17'd1;
                    else
                        clk_div <= 17'd0;
                end

                S_WAIT_PIPE: begin
                    // 持续分频，等待 ADS805 流水线延迟填满（ADC_CLK 由独立生成器产生）
                    if (clk_div < clk_div_target - 1)
                        clk_div <= clk_div + 17'd1;
                    else begin
                        clk_div  <= 17'd0;
                        pipe_cnt <= pipe_cnt + 4'd1;
                    end
                end

                S_DONE: begin
                    // 流水线延迟结束，锁存 ADC 数据（取自时钟周期中点稳定采样）
                    adc_data_out <= adc_data_sampled;
                    adc_overflow  <= adc_otr;
                    adc_valid     <= 1'b1;
                    pipe_cnt      <= 4'd0;
                    clk_div       <= 17'd0;
                end

                default: begin
                    // 无操作（ADC_CLK 由独立生成器处理）
                end
            endcase
        end
    end

    // =========================================================================
    // 独立 ADC_CLK 生成：上电自动启动、自由运行、~50% 占空比
    //   f_adc = 100MHz / clk_div_target
    //   Toggle 方式: count==0 时置高, count==(div>>1) 时置低
    //   偶数分频→精确 50% 占空比; 奇数分频→≈50%(偏差 < 1 个 100MHz 周期)
    //   复位释放后即持续输出，无需等待 start 命令
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            clk_div2 <= 17'd0;
            adc_clk  <= 1'b0;
            adc_data_sampled <= 12'd0;
        end else begin
            if (clk_div2 == clk_div_target - 1)
                clk_div2 <= 17'd0;
            else
                clk_div2 <= clk_div2 + 17'd1;

            // Toggle 方式生成 ADC_CLK: 在 count=0 置高, count=div/2 置低
            if (clk_div2 == 0)
                adc_clk <= 1'b1;
            else if (clk_div2 == (clk_div_target >> 1))
                adc_clk <= 1'b0;

            // 在 ADC_CLK 下降沿锁存 ADC 数据：ADS805 在 CLK 上升沿更新输出数据，
            // 下降沿时数据已稳定，确保可靠采样。
            if (clk_div2 == (clk_div_target >> 1))
                adc_data_sampled <= adc_data_in;
        end
    end

endmodule
