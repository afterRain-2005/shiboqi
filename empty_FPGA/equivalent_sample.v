// =============================================================================
// equivalent_sample.v — 顺序等效采样控制器 (v1.1: FPGA触发 + MCU ADC12)
// =============================================================================
// 适用场景：信号频率 > 50kHz 时, MCU ADC12 实时采样不满足奈奎斯特定理,
//           需用顺序等效采样重建波形.
//
// v1.1 架构变更 (2026-07):
//   原设计: FPGA 控制 ADS805 ADC 做顺序等效采样
//   新设计: FPGA 仅做触发检测 + Δt 步进控制, 输出 sample_req 到 GPIO → MCU PA28
//           MCU ADC12 收到触发后采 1 点, 1024 次触发后重建完整波形
//
// 原理：
//   对于周期性信号，每个信号周期只采样 1 个点，但每次采样的相位逐次步进。
//   第 0 次触发：在周期起点采样        (延时 0)
//   第 1 次触发：延时 T/1024 后采样
//   第 2 次触发：延时 2T/1024 后采样
//   ...
//   第 n 次触发：延时 nT/1024 后采样
//   采集 1024 个点后，按顺序排列即等效于以 1024×f_signal 的采样率
//   采集了一个完整周期。
//
// 步进延时实现（避免除法器）：
//   设信号周期 T（时钟周期数），步进 Δt = T/1024（可能非整数）。
//   用"定点放大"法：将延时目标放大 1024 倍（整数），计数器每周期 +1024。
//   delay_target = point_idx × T           （整数乘法，无除法）
//   delay_counter 每周期 +1024
//   当 delay_counter ≥ delay_target 时触发采样
//   → 实际延时 = delay_target / 1024 = point_idx × T / 1024 = point_idx × Δt
//
// 触发源：TLV3501 比较器整形后的方波上升沿（hw_trigger），不依赖 ADC 采样，
//         因此即使 MCU ADC12 采样率很低也能精确同步。
//
// 时钟：200MHz PLL (pll_200m.v)，步进精度 5ns → 等效采样率 200MSa/s
// 采样点数：1024 (与 MCU ADC_SAMPLE_COUNT 一致)
//
// 输出：sample_req 脉冲 → FPGA GPIO → MCU PA28 (GPIOC12) → Event Fabric → ADC12 触发
// =============================================================================

module equivalent_sample
(
    input  wire        clk,           // 200MHz PLL 时钟 (5ns 分辨率)
    input  wire        rst_n,         // 异步复位（低有效）
    input  wire        enable,        // 等效采样使能 (1=等效采样, 0=实时采样)
    input  wire        hw_trigger,    // 硬件触发 (TLV3501 整形信号，已同步到 clk 域)
    input  wire        adc_busy,      // MCU ADC 正在转换 (避免重入, 可选)

    output reg         sample_req,    // 采样请求脉冲 → FPGA GPIO → MCU PA28
    output reg  [9:0]  sample_addr,   // 当前采样点地址 (0~1023)
    output reg         frame_done,    // 一帧 (1024点) 采集完成
    output reg         busy           // 等效采样进行中
);

    localparam [9:0] SAMPLE_POINTS = 10'd1024;

    // =========================================================================
    // 信号周期自动测量（两次 hw_trigger 之间的时钟周期数 = T）
    // =========================================================================
    reg [31:0] period_cnt;        // 触发间时钟计数器
    reg [31:0] period_meas;       // 测得的信号周期 (时钟周期数)
    reg        trig_d1, trig_d2;  // 触发信号同步 + 边沿检测
    wire       trig_rise;         // 触发上升沿 (单周期脉冲)
    reg        period_valid;      // 周期测量有效 (至少测过 1 次)

    assign trig_rise = trig_d1 & ~trig_d2;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            period_cnt    <= 32'd0;
            period_meas   <= 32'd0;
            trig_d1       <= 1'b0;
            trig_d2       <= 1'b0;
            period_valid  <= 1'b0;
        end else begin
            trig_d1    <= hw_trigger;
            trig_d2    <= trig_d1;
            period_cnt <= period_cnt + 32'd1;

            if (trig_rise) begin
                period_meas  <= period_cnt;  // 锁存本次周期
                period_cnt   <= 32'd0;       // 重新计数
                period_valid <= 1'b1;         // 至少测到1次
            end
        end
    end

    // =========================================================================
    // 等效采样控制：步进延时 + 逐点采样
    // =========================================================================
    reg  [9:0]  point_idx;        // 当前采样点索引 (0~1023)
    reg  [31:0] delay_target;     // 目标延时 (放大1024倍: 实际延时 = target/1024)
    reg  [31:0] delay_counter;    // 延时计数器 (每周期 +1024)
    reg         sampled;          // 本次触发周期内已采样 (防重入)

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            sample_req    <= 1'b0;
            sample_addr   <= 10'd0;
            point_idx     <= 10'd0;
            delay_target  <= 32'd0;
            delay_counter <= 32'd0;
            sampled       <= 1'b0;
            frame_done    <= 1'b0;
            busy          <= 1'b0;
        end else begin
            // 默认脉冲
            sample_req <= 1'b0;
            frame_done <= 1'b0;

            if (!enable) begin
                // 非等效模式：复位状态机
                point_idx     <= 10'd0;
                delay_target  <= 32'd0;
                delay_counter <= 32'd0;
                sampled       <= 1'b0;
                busy          <= 1'b0;
            end else if (period_valid) begin
                busy <= 1'b1;

                if (trig_rise) begin
                    // 新的信号周期触发：设置本次采样的目标延时
                    // delay_target = point_idx × T (放大1024倍后为整数)
                    delay_target  <= point_idx * period_meas;
                    delay_counter <= 32'd0;
                    sampled        <= 1'b0;
                end else begin
                    // 延时等待：计数器每周期 +1024 (等效每周期 +1.0 个"采样周期单位")
                    delay_counter <= delay_counter + 32'd1024;

                    // 延时到达且 ADC 空闲 → 触发采样
                    if (!sampled && !adc_busy &&
                        delay_counter >= delay_target) begin
                        sample_req  <= 1'b1;
                        sample_addr <= point_idx;
                        sampled     <= 1'b1;

                        if (point_idx == SAMPLE_POINTS - 1) begin
                            // 1024 点采集完成
                            frame_done <= 1'b1;
                            point_idx  <= 10'd0;
                            busy       <= 1'b0;
                        end else begin
                            point_idx <= point_idx + 10'd1;
                        end
                    end
                end
            end
        end
    end

endmodule
