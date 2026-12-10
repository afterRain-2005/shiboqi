// =============================================================================
// data_processor.v — 实时数据处理流水线
// =============================================================================
// 功能：对 ADS805 采样数据进行流水线实时处理
//
// 子功能：
//   1. 峰值检测：记录一帧内的最大值和最小值（实时比较法）
//   2. RMS 计算：平方 → 累加 → 查表开方（Q12 定点格式）
//   3. 周期测量：过零检测法，检测相邻上升沿间的时间间隔
//   4. 数据直通：将经过处理的 adc_data 直通到 data_buffer
//
// 流水线结构（每级 1 cycle @ 100MHz）：
//   Stage 0: 输入锁存
//   Stage 1: 峰值比较 + 平方计算
//   Stage 2: RMS 累加 + 过零检测
//
// 输出帧：
//   每 1024 个采样点输出一帧完整的测量结果
// =============================================================================

module data_processor
(
    input  wire        clk,            // 100MHz 系统时钟
    input  wire        rst_n,          // 异步复位（低有效）
    input  wire [11:0] adc_data,       // ADS805 采样数据
    input  wire        adc_valid,      // ADC 数据有效
    input  wire [1:0]  channel_sel,    // 通道选择

    // 测量结果输出（每帧更新一次）
    output reg  [11:0] peak_max,       // 峰值最大值
    output reg  [11:0] peak_min,       // 峰值最小值
    output reg  [23:0] rms_result,     // RMS 结果 (Q12 定点格式)
    output reg  [31:0] period_result,  // 周期 (ns)
    output reg         meas_valid,     // 测量结果有效（单周期脉冲）

    // 波形数据直通 → data_buffer
    output reg  [11:0] wave_data,      // 直通波形数据
    output reg         wave_valid,     // 波形数据有效
    output reg         wave_overflow   // 溢出标志
);

    // =========================================================================
    // 帧控制：每 1024 个采样点为一帧
    // =========================================================================
    reg [9:0] frame_cnt;
    reg       frame_start;
    reg       frame_end;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            frame_cnt   <= 10'd0;
            frame_start <= 1'b0;
            frame_end   <= 1'b0;
        end else begin
            frame_start <= 1'b0;
            frame_end   <= 1'b0;

            if (adc_valid) begin
                if (frame_cnt == 10'd0)
                    frame_start <= 1'b1;

                frame_cnt <= frame_cnt + 10'd1;

                if (frame_cnt == 10'd1023)
                    frame_end <= 1'b1;
            end
        end
    end

    // =========================================================================
    // Stage 1: 峰值比较 + 平方计算
    // =========================================================================
    reg        s1_valid;
    reg [11:0] s1_data;
    reg [23:0] s1_square;    // 12-bit × 12-bit → 24-bit

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            s1_valid  <= 1'b0;
            s1_data   <= 12'd0;
            s1_square <= 24'd0;
        end else begin
            s1_valid <= adc_valid;
            if (adc_valid) begin
                s1_data   <= adc_data;
                s1_square <= adc_data * adc_data;  // 12×12=24 bit
            end
        end
    end

    // =========================================================================
    // Stage 2: 峰值更新 + RMS 累加 + 过零检测
    // =========================================================================
    reg        s2_valid;
    reg [11:0] s2_data;
    reg [11:0] peak_max_r;
    reg [11:0] peak_min_r;
    reg [47:0] rms_acc;          // 24-bit 平方值累加 → 最大需 24+10=34 bit
    reg [31:0] period_cnt;       // 周期计数（以 100MHz 时钟周期 = 10ns 为单位）
    reg        prev_sign;        // 上一采样值的符号（以触发电平为基准）
    reg        rising_detected;  // 本次帧内是否已检测到上升沿

    // 过零检测组合逻辑（必须在 always 块外声明，Verilog 不允许块内声明 wire）
    wire current_sign = (s1_data >= 12'd2048);
    wire zero_rising  = (!prev_sign) && current_sign;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            s2_valid        <= 1'b0;
            s2_data         <= 12'd0;
            peak_max_r      <= 12'd0;
            peak_min_r      <= 12'd4095;
            rms_acc         <= 48'd0;
            period_cnt      <= 32'd0;
            prev_sign       <= 1'b0;
            rising_detected <= 1'b0;
        end else begin
            s2_valid <= s1_valid;

            if (frame_start) begin
                // 新帧开始，重置累加器
                peak_max_r      <= 12'd0;
                peak_min_r      <= 12'd4095;
                rms_acc         <= 48'd0;
                period_cnt      <= 32'd0;
                prev_sign       <= 1'b0;
                rising_detected <= 1'b0;
            end else if (s1_valid) begin
                s2_data <= s1_data;

                // 峰值更新
                if (s1_data > peak_max_r)
                    peak_max_r <= s1_data;
                if (s1_data < peak_min_r)
                    peak_min_r <= s1_data;

                // RMS 累加
                rms_acc <= rms_acc + {24'd0, s1_square};

                // 过零检测（以 ADC 中值 2048 为基准）
                // 上升沿：prev < 2048 && current >= 2048
                // 用于测量相邻上升沿之间的周期
                if (zero_rising) begin
                    if (!rising_detected) begin
                        // 第一个上升沿：记录并开始计数
                        rising_detected <= 1'b1;
                        period_cnt      <= 32'd0;
                    end else begin
                        // 第二个上升沿：周期测量完成
                        // period_cnt 以 10ns 为单位
                        // 不在这里清零，保持到帧结束
                    end
                    prev_sign <= current_sign;
                end else begin
                    prev_sign <= current_sign;
                    if (rising_detected)
                        period_cnt <= period_cnt + 32'd1;
                end
            end
        end
    end

    // =========================================================================
    // 帧结束：锁存最终测量结果
    // =========================================================================
    reg [11:0] peak_max_saved;
    reg [11:0] peak_min_saved;

    // RMS 查表开方（简化：用 Q12 定点近似）
    // sqrt(rms_acc / 1024) → 乘以 4096（Q12）
    wire [47:0] mean_square;
    assign mean_square = rms_acc / 48'd1024;  // 均值 = 累加和 / 点数

    // 简单整数开方（逐次逼近法，24 次迭代）
    function [23:0] int_sqrt;
        input [47:0] x;
        reg [47:0] remainder;
        reg [23:0] result;
        integer i;
        begin
            remainder = x;
            result = 24'd0;
            for (i = 23; i >= 0; i = i - 1) begin
                if (remainder >= ({result, 1'b1} << i)) begin
                    remainder = remainder - ({result, 1'b1} << i);
                    result = result | (24'd1 << i);
                end
            end
            int_sqrt = result;
        end
    endfunction

    wire [23:0] rms_raw;
    assign rms_raw = int_sqrt(mean_square);

    // =========================================================================
    // meas_valid 跨时钟域处理
    //   uart_protocol 运行在 50MHz 域, 若 meas_valid 仅为单周期脉冲(10ns),
    //   50MHz 同步器大概率漏采。这里将 meas_valid 拉伸为 ≥16 个 clk 周期
    //   (160ns ≈ 8 个 50MHz 周期), 确保 50MHz 域同步器稳定采样到高电平。
    // =========================================================================
    reg [4:0] mv_stretch;   // 拉伸计数 (0..16)

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            peak_max      <= 12'd0;
            peak_min      <= 12'd0;
            rms_result    <= 24'd0;
            period_result <= 32'd0;
            meas_valid    <= 1'b0;
            peak_max_saved <= 12'd0;
            peak_min_saved <= 12'd0;
            mv_stretch    <= 5'd0;
        end else begin
            if (frame_end) begin
                // 帧结束，锁存测量结果
                peak_max      <= peak_max_r;
                peak_min      <= peak_min_r;
                rms_result    <= rms_raw;          // Q12 格式
                period_result <= period_cnt * 32'd10;  // 转换为 ns (10ns × 计数)
                meas_valid    <= 1'b1;
                peak_max_saved <= peak_max_r;
                peak_min_saved <= peak_min_r;
                mv_stretch    <= 5'd16;            // 启动拉伸
            end else if (mv_stretch != 5'd0) begin
                mv_stretch <= mv_stretch - 5'd1;
                meas_valid <= 1'b1;                // 保持高
            end else begin
                meas_valid <= 1'b0;
            end
        end
    end

    // =========================================================================
    // 波形数据直通输出（延迟 2 周期，与流水线对齐）
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            wave_data     <= 12'd0;
            wave_valid    <= 1'b0;
            wave_overflow <= 1'b0;
        end else begin
            wave_valid <= s2_valid;
            if (s2_valid) begin
                wave_data <= s2_data;
            end
        end
    end

endmodule
