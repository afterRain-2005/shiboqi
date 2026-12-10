// =============================================================================
// uart_rx.v — UART 接收模块 (115200 bps, 8N1, 50MHz)
// =============================================================================
// 修改说明（相对原文件）：
//   1. 【停止位时序优化】原 STOP 状态等待完整 BIT_PERIOD，会延迟到停止位末尾
//      才返回 IDLE，可能导致下一字节起始位丢失。改为在停止位中点采样后即返回
//      IDLE，留出半位周期的余量。
//   2. 【采样策略保持】半位中点采样 + 8数据位 + 停止位
//   3. 【同步器保持】2级寄存器消除亚稳态
// =============================================================================

module uart_rx
(
    CLK, RSTn, UART_RX, RX_DATA, RX_VALID
);

    input        CLK;
    input        RSTn;
    input        UART_RX;
    output reg [7:0] RX_DATA;
    output reg       RX_VALID;

    parameter CLK_FREQ  = 50000000;
    parameter BAUD_RATE = 115200;
    parameter BIT_PERIOD = CLK_FREQ / BAUD_RATE;   // 434
    parameter HALF_BIT  = BIT_PERIOD / 2;          // 217

    localparam IDLE  = 3'd0;
    localparam START = 3'd1;
    localparam DATA  = 3'd2;
    localparam STOP  = 3'd3;

    reg [2:0]  state;
    reg [15:0] cnt;
    reg [2:0]  bit_idx;
    reg [7:0]  rx_data_r;

    // 2级同步消除亚稳态
    reg uart_rx_d1, uart_rx_d2;

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            uart_rx_d1 <= 1'b1;
            uart_rx_d2 <= 1'b1;
        end else begin
            uart_rx_d1 <= UART_RX;
            uart_rx_d2 <= uart_rx_d1;
        end
    end

    // 下降沿检测（起始位）
    wire rx_negedge = uart_rx_d2 & ~uart_rx_d1;

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            state     <= IDLE;
            cnt       <= 16'd0;
            bit_idx   <= 3'd0;
            rx_data_r <= 8'd0;
            RX_DATA   <= 8'd0;
            RX_VALID  <= 1'b0;
        end else begin
            RX_VALID <= 1'b0;   // 默认拉低，仅在DONE时拉高1周期

            case (state)
                // ---------------------------------------------------------
                IDLE: begin
                    cnt     <= 16'd0;
                    bit_idx <= 3'd0;
                    if (rx_negedge) begin
                        state <= START;
                        cnt   <= 16'd0;
                    end
                end

                // ---------------------------------------------------------
                // 起始位：等待完整位周期到达起始位末尾
                //   修复: 原代码等待 HALF_BIT(到起始位中点), 导致后续 DATA 状态
                //   在 BIT_PERIOD(起始位末尾/bit0开头) 采样 bit0 而非 bit0 中点。
                //   现改为等待 BIT_PERIOD(到起始位末尾), 确保每个数据位都在中点采样。
                START: begin
                    cnt <= cnt + 16'd1;
                    if (cnt == BIT_PERIOD - 1) begin
                        state   <= DATA;
                        cnt     <= 16'd0;
                        bit_idx <= 3'd0;
                    end
                end

                // ---------------------------------------------------------
                // 数据位：每位在中点采样 (HALF_BIT)
                //   起始位末尾 + HALF_BIT = bit0 中点 ✓
                //   每 BIT_PERIOD 后采样下一位的中点 ✓
                DATA: begin
                    cnt <= cnt + 16'd1;
                    if (cnt == HALF_BIT) begin
                        rx_data_r[bit_idx] <= uart_rx_d1;   // 中点采样
                    end else if (cnt >= BIT_PERIOD - 1) begin
                        cnt <= 16'd0;
                        if (bit_idx == 3'd7) begin
                            state <= STOP;
                        end else begin
                            bit_idx <= bit_idx + 3'd1;
                        end
                    end
                end

                // ---------------------------------------------------------
                // 停止位：等待半位周期到中点即返回IDLE
                //   留出半位余量，避免下一字节起始位丢失
                STOP: begin
                    cnt <= cnt + 16'd1;
                    if (cnt == HALF_BIT) begin
                        RX_DATA  <= rx_data_r;
                        RX_VALID <= 1'b1;
                        state    <= IDLE;
                    end
                end

                default: state <= IDLE;
            endcase
        end
    end

endmodule
