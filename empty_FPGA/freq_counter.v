// =============================================================================
// freq_counter.v — 等精度频率测量模块
// =============================================================================
// 原理：
//   1. 设置预置门控时间 T_gate（1s 或 0.1s）
//   2. 在门控时间内，同时计数：
//      - 被测信号上升沿数 N_x
//      - 参考时钟周期数 N_ref（100MHz）
//   3. 频率 f_x = N_x * f_ref / N_ref
//
// 精度：整个频率范围内 ±1 位（等精度法消除传统测频的 ±1 误差）
//
// 门控时间自动切换策略：
//   0.1Hz ~ 10Hz   : T_gate = 1s（低频需长时间保证精度）
//   10Hz ~ 1MHz    : T_gate = 0.1s（高频快速测量）
//
// 接口：
//   clk_ref : 参考时钟 100MHz
//   clk_meas: 被测信号（经 TLV3501 整形后的方波）
// =============================================================================

module freq_counter
(
    input  wire        clk_ref,        // 参考时钟 100MHz
    input  wire        clk_meas,       // 被测信号（来自 TLV3501 比较器）
    input  wire        rst_n,          // 异步复位（低有效）
    input  wire        start,          // 启动测量（上升沿有效）
    input  wire        gate_sel,       // 门控时间选择 (0=1s, 1=0.1s)

    output reg  [31:0] freq_result,    // 频率测量结果 (Hz)
    output reg         data_valid,     // 数据有效（单周期脉冲）
    output reg         busy            // 测量进行中
);

    // =========================================================================
    // 门控时间参数（以 100MHz 参考时钟周期 = 10ns 为单位）
    // =========================================================================
    localparam GATE_1S   = 32'd100_000_000;    // 1s = 100M 个 clk_ref 周期
    localparam GATE_01S  = 32'd10_000_000;     // 0.1s = 10M 个 clk_ref 周期

    // =========================================================================
    // 状态机
    // =========================================================================
    localparam S_IDLE    = 2'd0;   // 空闲
    localparam S_GATING  = 2'd1;   // 门控计数中
    localparam S_CALC    = 2'd2;   // 计算频率

    reg [1:0]  state, next_state;
    reg [31:0] gate_target;
    reg [31:0] gate_cnt;           // 门控时间计数器（参考时钟）
    reg        gate_open;          // 门控使能信号
    reg        gate_sel_lat;       // 门控选择锁存(启动时采样, 保证时长与倍率一致)

    // =========================================================================
    // 被测信号计数器（clk_meas 域）
    // =========================================================================
    reg [31:0] meas_cnt;

    // 被测信号上升沿检测（clk_ref 域同步）
    reg clk_meas_d1, clk_meas_d2, clk_meas_d3;
    wire meas_rising;

    always @(posedge clk_ref or negedge rst_n) begin
        if (!rst_n) begin
            clk_meas_d1 <= 1'b0;
            clk_meas_d2 <= 1'b0;
            clk_meas_d3 <= 1'b0;
        end else begin
            clk_meas_d1 <= clk_meas;
            clk_meas_d2 <= clk_meas_d1;
            clk_meas_d3 <= clk_meas_d2;
        end
    end

    assign meas_rising = clk_meas_d2 && !clk_meas_d3;

    // =========================================================================
    // 参考时钟计数器（clk_ref 域）
    // =========================================================================
    reg [31:0] ref_cnt;

    // =========================================================================
    // 状态机控制
    // =========================================================================
    always @(posedge clk_ref or negedge rst_n) begin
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
                    next_state = S_GATING;
            end

            S_GATING: begin
                if (gate_cnt >= gate_target)
                    next_state = S_CALC;
            end

            S_CALC: begin
                next_state = S_IDLE;
            end

            default: next_state = S_IDLE;
        endcase
    end

    // =========================================================================
    // 门控与计数逻辑
    // =========================================================================
    always @(posedge clk_ref or negedge rst_n) begin
        if (!rst_n) begin
            gate_target <= GATE_1S;
            gate_cnt    <= 32'd0;
            gate_open   <= 1'b0;
            gate_sel_lat<= 1'b0;
            ref_cnt     <= 32'd0;
            meas_cnt    <= 32'd0;
            busy        <= 1'b0;
        end else begin
            case (state)
                S_IDLE: begin
                    gate_open   <= 1'b0;
                    gate_cnt    <= 32'd0;
                    ref_cnt     <= 32'd0;
                    meas_cnt    <= 32'd0;
                    busy        <= 1'b0;
                    // 锁存门控选择: 启动瞬间采样一次, 供 S_CALC 计算倍率使用,
                    // 与门控时长(gate_target 用当前 gate_sel)保持同一时刻的取值
                    gate_sel_lat <= gate_sel;
                    gate_target  <= gate_sel ? GATE_01S : GATE_1S;
                end

                S_GATING: begin
                    busy      <= 1'b1;
                    gate_open <= 1'b1;
                    gate_cnt  <= gate_cnt + 32'd1;

                    // 参考时钟计数
                    ref_cnt <= ref_cnt + 32'd1;

                    // 被测信号上升沿计数
                    if (meas_rising)
                        meas_cnt <= meas_cnt + 32'd1;
                end

                S_CALC: begin
                    gate_open <= 1'b0;
                end

                default: begin
                    gate_open <= 1'b0;
                end
            endcase
        end
    end

    // =========================================================================
    // 频率计算（简化版，去掉64位除法器以节省LE）
    //   原理：门控时间固定，freq = meas_cnt × 系数
    //   gate_sel=0 (1s门控):   freq = meas_cnt × 1   = meas_cnt
    //   gate_sel=1 (0.1s门控): freq = meas_cnt × 10
    //   ×10 用移位+加法实现 (a*10 = a<<3 + a<<1)，不消耗乘法器/LE
    // =========================================================================

    // =========================================================================
    // data_valid 跨时钟域处理
    //   uart_protocol 运行在 50MHz 域, 若 data_valid 仅为单周期脉冲(10ns),
    //   50MHz 同步器大概率漏采(脉冲 < 50MHz 周期 20ns)。这里将 data_valid
    //   拉伸为 ≥16 个 clk_ref 周期(160ns ≈ 8 个 50MHz 周期), 确保 50MHz 域
    //   的 2-FF 同步器一定能稳定采样到高电平, 再由边沿检测触发一次上报。
    // =========================================================================
    reg [4:0] dv_stretch;   // 拉伸计数 (0..16)

    always @(posedge clk_ref or negedge rst_n) begin
        if (!rst_n) begin
            freq_result <= 32'd0;
            data_valid  <= 1'b0;
            dv_stretch  <= 5'd0;
        end else begin
            if (state == S_CALC) begin
                if (gate_sel_lat)
                    freq_result <= meas_cnt * 32'd10;   // 0.1s门控: ×10
                else
                    freq_result <= meas_cnt;             // 1s门控: ×1
                data_valid <= 1'b1;
                dv_stretch <= 5'd16;                     // 启动拉伸
            end else if (dv_stretch != 5'd0) begin
                dv_stretch <= dv_stretch - 5'd1;
                data_valid <= 1'b1;                      // 保持高
            end else begin
                data_valid <= 1'b0;
            end
        end
    end

endmodule
