// =============================================================================
// DDS_FPGA.v — DDS 信号发生器 顶层模块
// =============================================================================
// 修改说明（相对原文件）：
//   1. 【复位拓扑优化】
//        - 100MHz 域：异步断言+同步释放（保持原设计）
//        - 50MHz 域：使用异步复位（PLL未锁定时UART/cmdl_parser不工作）
//        - phase_acc_wave 改为 negedge RSTn（修复子模块复位极性Bug）
//   2. 【CDC安全】
//        - cmd_valid 从 50MHz → 100MHz 经3级同步 + 边沿检测
//        - KW[27:0]/WAVE_TYPE[1:0] 多比特信号仅在 cmd_valid_100m 脉冲时锁存
//          （此时已稳定 ≥2个100MHz周期，满足建立时间）
//   3. 【DAC模块】dac_module 移除 RSTn 端口（下降沿寄存不需要复位）
//   4. 【UART TX 回发"00"】保持原逻辑，收到完整命令后回发 ASCII "00"
// =============================================================================

module DDS_FPGA
(
    CLK, RSTn, UART_RX, UART_TX, DA_CLK, DA_DATA, Digitron_Out, DigitronCS_Out
);

    input  CLK;
    input  RSTn;
    input  UART_RX;
    output UART_TX;
    output DA_CLK;
    output [13:0] DA_DATA;
    output [7:0]  Digitron_Out;
    output [5:0]  DigitronCS_Out;

    // =========================================================================
    // PLL: 50MHz → 100MHz
    // =========================================================================
    wire        clk_100m;
    wire        pll_locked;

    pll_160m u_pll_160m
    (
        .inclk0 (CLK),
        .c0     (clk_100m),
        .locked (pll_locked)
    );

    // =========================================================================
    // 100MHz 域同步复位：异步断言，同步释放
    // =========================================================================
    wire rst_100m_async = ~pll_locked | ~RSTn;
    reg  rst_100m_d1, rst_100m_d2;

    always @(posedge clk_100m or posedge rst_100m_async) begin
        if (rst_100m_async) begin
            rst_100m_d1 <= 1'b1;
            rst_100m_d2 <= 1'b1;
        end else begin
            rst_100m_d1 <= 1'b0;
            rst_100m_d2 <= rst_100m_d1;
        end
    end
    wire rst_100m_sync = rst_100m_d2;   // 高有效

    // =========================================================================
    // UART RX（50MHz 域）
    // =========================================================================
    wire [7:0] rx_data;
    wire       rx_valid;

    uart_rx u_uart_rx
    (
        .CLK      (CLK),
        .RSTn     (RSTn),
        .UART_RX  (UART_RX),
        .RX_DATA  (rx_data),
        .RX_VALID (rx_valid)
    );

    // =========================================================================
    // 命令解析（50MHz 域）
    // =========================================================================
    wire [27:0] kw;
    wire [1:0]  wave_type;
    wire        cmd_valid;

    cmd_parser u_cmd_parser
    (
        .CLK       (CLK),
        .RSTn      (RSTn),
        .RX_DATA   (rx_data),
        .RX_VALID  (rx_valid),
        .KW        (kw),
        .WAVE_TYPE (wave_type),
        .CMD_VALID (cmd_valid)
    );

    // =========================================================================
    // CDC: cmd_valid 50MHz → 100MHz（3级同步 + 上升沿检测）
    //   - 3级同步确保亚稳态消除（>2级即可）
    //   - 边沿检测生成单周期脉冲
    // =========================================================================
    reg cmd_valid_d1, cmd_valid_d2, cmd_valid_d3;

    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            cmd_valid_d1 <= 1'b0;
            cmd_valid_d2 <= 1'b0;
            cmd_valid_d3 <= 1'b0;
        end else begin
            cmd_valid_d1 <= cmd_valid;
            cmd_valid_d2 <= cmd_valid_d1;
            cmd_valid_d3 <= cmd_valid_d2;
        end
    end
    wire cmd_valid_100m = cmd_valid_d2 & ~cmd_valid_d3;

    // =========================================================================
    // UART TX 回发 "00"（50MHz 域）
    //   收到完整命令后，回发 ASCII '0'(0x30) '0'(0x30) 作为应答
    // =========================================================================
    reg        tx_start_r;
    reg [7:0]  tx_data_r;
    reg [1:0]  ack_state;
    wire       tx_busy;

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            tx_start_r <= 1'b0;
            tx_data_r  <= 8'd0;
            ack_state  <= 2'd0;
        end else begin
            tx_start_r <= 1'b0;
            case (ack_state)
                2'd0: begin
                    if (cmd_valid) begin
                        tx_data_r  <= 8'h30;   // '0'
                        tx_start_r <= 1'b1;
                        ack_state  <= 2'd1;
                    end
                end
                2'd1: begin
                    if (!tx_busy) begin
                        tx_data_r  <= 8'h30;   // '0'
                        tx_start_r <= 1'b1;
                        ack_state  <= 2'd2;
                    end
                end
                2'd2: begin
                    ack_state <= 2'd0;
                end
                default: ack_state <= 2'd0;
            endcase
        end
    end

    uart_tx u_uart_tx
    (
        .CLK      (CLK),
        .RSTn     (RSTn),
        .TX_DATA  (tx_data_r),
        .TX_START (tx_start_r),
        .UART_TX  (UART_TX),
        .TX_BUSY  (tx_busy)
    );

    // =========================================================================
    // 波形生成（100MHz 域）
    //   RSTn 传入 ~rst_100m_sync（100MHz域低有效复位）
    // =========================================================================
    wire [13:0] wave_data;

    phase_acc_wave u_phase_acc_wave
    (
        .CLK       (clk_100m),
        .RSTn      (~rst_100m_sync),
        .KW        (kw),
        .WAVE_TYPE (wave_type),
        .KW_VALID  (cmd_valid_100m),
        .DAC_DATA  (wave_data)
    );

    // =========================================================================
    // DAC 输出（100MHz 域，下降沿寄存数据）
    // =========================================================================
    dac_module u_dac_module
    (
        .CLK_100M  (clk_100m),
        .WAVE_DATA (wave_data),
        .DA_CLK    (DA_CLK),
        .DA_DATA   (DA_DATA)
    );

    // =========================================================================
    // 数码管调试显示（50MHz 域）
    //   位5(最左): 收到的UART字节数 (0-15)
    //   位4~1: KW 高20位十六进制
    //   位0(最右): 波形类型 (1-4)
    // =========================================================================
    wire [29:0] digitron_display;

    reg [3:0] rx_count;
    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn)
            rx_count <= 4'd0;
        else if (rx_valid)
            rx_count <= rx_count + 4'd1;
    end

    assign digitron_display = {
        {1'b0, rx_count},            // 位5: UART字节计数
        {1'b0, kw[27:24]},           // 位4: KW最高hex位
        {1'b0, kw[23:20]},           // 位3
        {1'b0, kw[19:16]},           // 位2
        {1'b0, kw[15:12]},           // 位1
        {3'b000, wave_type + 1'd1}   // 位0: 波形类型(1-4)
    };

    Digitron_NumDisplay u_digitron_display
    (
        .CLK           (CLK),
        .RSTn          (RSTn),
        .Hex_SixNum    (digitron_display),
        .Digitron_Out  (Digitron_Out),
        .DigitronCS_Out(DigitronCS_Out)
    );

endmodule
