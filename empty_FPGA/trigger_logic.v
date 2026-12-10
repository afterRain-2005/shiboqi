// =============================================================================
// trigger_logic.v — 边沿触发检测模块
// =============================================================================
// 功能：检测 ADC 采样数据是否满足触发条件
//
// 触发模式：
//   trigger_edge = 0 : 上升沿触发（前一采样 < 触发电平 ≤ 当前采样）
//   trigger_edge = 1 : 下降沿触发（前一采样 > 触发电平 ≥ 当前采样）
//
// 输出：
//   trigger_fired : 触发事件（单周期脉冲）
//   trigger_pos   : 触发点在缓冲中的位置（相对于触发前的偏移）
//   pre_trigger_cnt : 触发前已采集点数（供 data_buffer 使用）
// =============================================================================

module trigger_logic
(
    input  wire        clk,            // 100MHz 系统时钟
    input  wire        rst_n,          // 异步复位（低有效）
    input  wire [11:0] adc_data,       // 当前 ADC 采样值
    input  wire        adc_valid,      // ADC 数据有效
    input  wire        trigger_edge,   // 0=上升沿, 1=下降沿
    input  wire [11:0] trigger_level,  // 触发电平（ADC 原始值）
    input  wire [9:0]  pre_trigger_depth, // 预触发深度（默认 512）
    input  wire        trig_reset,        // 重新武装（MCU 读完波形/停止采样时拉高）

    output reg         trigger_fired,  // 触发事件（单周期脉冲）
    output reg  [9:0]  trigger_pos,    // 触发点在缓冲中的位置
    output reg  [9:0]  pre_trigger_cnt // 触发前已采集点数
);

    // =========================================================================
    // 上一采样值寄存器
    // =========================================================================
    reg [11:0] prev_data;

    // =========================================================================
    // 采样计数器（跟踪当前缓冲写入位置）
    // =========================================================================
    reg [9:0] sample_cnt;

    // =========================================================================
    // 触发状态
    // =========================================================================
    reg triggered;     // 是否已触发
    reg armed;         // 是否已满足预触发条件（收集了足够的前触发数据）
    reg [11:0] auto_trig_cnt;  // 自动触发超时计数（采样数）

    // =========================================================================
    // 边沿检测逻辑
    // =========================================================================
    wire rising_edge_det;
    wire falling_edge_det;

    assign rising_edge_det  = (prev_data < trigger_level) && (adc_data >= trigger_level);
    assign falling_edge_det = (prev_data > trigger_level) && (adc_data <= trigger_level);

    wire edge_detected;
    assign edge_detected = (trigger_edge == 1'b0) ? rising_edge_det : falling_edge_det;

    // =========================================================================
    // 主逻辑
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            prev_data       <= 12'd0;
            sample_cnt      <= 10'd0;
            triggered       <= 1'b0;
            armed           <= 1'b0;
            trigger_fired   <= 1'b0;
            trigger_pos     <= 10'd0;
            pre_trigger_cnt <= 10'd0;
            auto_trig_cnt   <= 12'd0;
        end else begin
            trigger_fired <= 1'b0;  // 默认脉冲为低

            // 重新武装：MCU 读完一帧或停止采样时，清空触发状态以进入下一轮采集
            if (trig_reset) begin
                triggered     <= 1'b0;
                armed         <= 1'b0;
                sample_cnt    <= 10'd0;
                auto_trig_cnt <= 12'd0;
            end else if (adc_valid) begin
                // 更新上一采样值
                prev_data <= adc_data;

                if (!triggered) begin
                    // 采样计数（环形，0~1023）
                    sample_cnt <= sample_cnt + 10'd1;

                    // 检查是否收集了足够的预触发数据
                    if (sample_cnt >= pre_trigger_depth - 10'd1)
                        armed <= 1'b1;

                    // 自动触发超时计数（仅在已武装后累加）
                    if (!armed)
                        auto_trig_cnt <= 12'd0;
                    else
                        auto_trig_cnt <= auto_trig_cnt + 12'd1;

                    // 优先真实边沿触发；armed 后长时间无有效边沿则强制触发，
                    // 避免直流/极弱信号导致 buffer 永远不就绪（波形无法显示）
                    if (armed && edge_detected) begin
                        triggered     <= 1'b1;
                        trigger_fired <= 1'b1;
                        trigger_pos   <= sample_cnt;
                        pre_trigger_cnt <= sample_cnt + 10'd1;  // 触发点位置
                        auto_trig_cnt <= 12'd0;
                    end else if (armed && auto_trig_cnt >= 12'd2048) begin
                        triggered     <= 1'b1;
                        trigger_fired <= 1'b1;
                        trigger_pos   <= sample_cnt;
                        pre_trigger_cnt <= sample_cnt + 10'd1;
                        auto_trig_cnt <= 12'd0;
                    end
                end
            end
        end
    end

endmodule
