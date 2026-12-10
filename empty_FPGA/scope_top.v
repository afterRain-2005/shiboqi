// =============================================================================
// scope_top.v — 数字示波器 FPGA 顶层模块
// =============================================================================
// 功能：集成所有示波器子模块，实现完整的信号采集/处理/通信链路
//
// v1.1 架构变更 (2026-07):
//   新增 pll_200m (200MHz) 专供 equivalent_sample, 实现 5ns Δt 步进 → 200MSa/s 等效采样率
//   equivalent_sample 时钟从 clk_100m 改为 clk_200m
//   复用 TRIG_OUT 引脚: eq_sample_req 与 MEAS_CLK 直通共用一个输出
//   保留原有 ADS805 路径 (sample_controller) 用于实时采样, 等效采样改为触发 MCU ADC
//
// v1.2 ADC 时钟升级 (2026-07):
//   ADC_CLK 从默认 10MHz 升级到 20MHz (ADS805 规格上限)
//   sample_controller 分频比: 100MHz/5=20MHz, 50% 占空比 (Toggle 方式)
//
// v1.3 采样点数升级 (2026-07):
//   采样点数从 400 升级到 1024, 提升波形分辨率
//   equivalent_sample 位宽: 9-bit → 10-bit (支持 0~1023)
//
// 子模块清单：
//   PLL (pll_160m)            : 50MHz → 100MHz 时钟 (实时采样/数据处理/UART)
//   PLL (pll_200m)            : 50MHz → 200MHz 时钟 (等效采样 Δt 步进, v1.1 新增)
//   uart_rx                   : UART 接收 (115200 bps)
//   uart_tx                   : UART 发送 (115200 bps)
//   uart_protocol             : 示波器协议帧解析/组包
//   freq_counter              : 等精度频率测量
//   sample_controller         : ADC 采样时序 + 模拟开关控制 (实时模式)
//   equivalent_sample         : 顺序等效采样控制器 (200MHz, 1024点, v1.3)
//   trigger_logic             : 边沿触发检测
//   data_processor            : 峰值/RMS/周期 实时计算
//   data_buffer               : 1024 点波形双端口缓冲
//
// 时钟域：
//   50MHz 域 (CLK)      : UART 通信、命令解析
//   100MHz 域 (clk_100m): 实时 ADC 采样控制、数据处理、波形缓冲
//   200MHz 域 (clk_200m): 等效采样 Δt 步进 (v1.1 新增)
//
// 复位拓扑：
//   100MHz/200MHz 域: 异步断言 (pll_locked | RSTn)，同步释放
//   50MHz 域: 异步复位 (RSTn)
// =============================================================================

module scope_top
(
    // 系统时钟与复位
    input  wire        CLK,            // 50MHz 系统时钟
    input  wire        RSTn,           // 系统复位（低有效）

    // UART 通信
    input  wire        UART_RX,        // UART 接收 ← MCU TX
    output wire        UART_TX,        // UART 发送 → MCU RX

    // 频率测量
    input  wire        MEAS_CLK,       // 被测信号整形方波 ← TLV3501

    // ADC 接口 (ADS805, 实时模式保留)
    input  wire [11:0] ADC_D,          // ADC 数据总线 D[11:0] ← ADS805
    output wire        ADC_CLK,        // ADC 采样时钟 → ADS805 CLK

    // MCU 硬件触发输出
    output wire        TRIG_OUT,       // 等效模式=eq_sample_req, 实时模式=MEAS_CLK直通 → MCU PA28 (PIN_R8)

    // 数码管调试显示（保留）
    output wire [7:0]  Digitron_Out,
    output wire [5:0]  DigitronCS_Out
);

    // =========================================================================
    // PLL: 50MHz → 100MHz (实时采样/数据处理/UART)
    // =========================================================================
    wire clk_100m;
    wire pll_locked;

    pll_160m u_pll_160m
    (
        .inclk0 (CLK),
        .c0     (clk_100m),
        .locked (pll_locked)
    );

    // =========================================================================
    // PLL: 50MHz → 200MHz (等效采样 Δt 步进, v1.1 新增)
    //   VCO = 50MHz × 8 = 400MHz (Cyclone IV E VCO 范围 300~800MHz)
    //   输出 = 400MHz / 2 = 200MHz → 5ns 分辨率 → 200MSa/s 等效采样率
    // =========================================================================
    wire clk_200m;
    wire pll_200m_locked;

    pll_200m u_pll_200m
    (
        .inclk0 (CLK),
        .c0     (clk_200m),
        .locked (pll_200m_locked)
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
    wire rst_100m_sync = rst_100m_d2;   // 高有效，100MHz 域

    // =========================================================================
    // 200MHz 域同步复位：异步断言，同步释放 (v1.1 新增)
    // =========================================================================
    wire rst_200m_async = ~pll_200m_locked | ~RSTn;
    reg  rst_200m_d1, rst_200m_d2;

    always @(posedge clk_200m or posedge rst_200m_async) begin
        if (rst_200m_async) begin
            rst_200m_d1 <= 1'b1;
            rst_200m_d2 <= 1'b1;
        end else begin
            rst_200m_d1 <= 1'b0;
            rst_200m_d2 <= rst_200m_d1;
        end
    end
    wire rst_200m_sync = rst_200m_d2;   // 高有效，200MHz 域

    // =========================================================================
    // MEAS_CLK 同步到 100MHz 域（供等效采样触发使用）

    // =========================================================================
    // MEAS_CLK 同步到 100MHz 域 (供实时采样触发)
    // =========================================================================
    reg meas_clk_d1, meas_clk_d2;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            meas_clk_d1 <= 1'b0;
            meas_clk_d2 <= 1'b0;
        end else begin
            meas_clk_d1 <= MEAS_CLK;
            meas_clk_d2 <= meas_clk_d1;
        end
    end
    wire hw_trigger_sync = meas_clk_d2;  // 已同步的整形信号

    // =========================================================================
    // MEAS_CLK 同步到 200MHz 域 (供等效采样触发, v1.1 修复)
    // =========================================================================
    reg meas_clk_200m_d1, meas_clk_200m_d2;
    always @(posedge clk_200m or posedge rst_200m_sync) begin
        if (rst_200m_sync) begin
            meas_clk_200m_d1 <= 1'b0;
            meas_clk_200m_d2 <= 1'b0;
        end else begin
            meas_clk_200m_d1 <= MEAS_CLK;
            meas_clk_200m_d2 <= meas_clk_200m_d1;
        end
    end
    wire hw_trigger_200m = meas_clk_200m_d2;

    // TRIG_OUT: 等效采样模式输出 eq_sample_req, 否则直通 MEAS_CLK (v1.1 修复)
    assign TRIG_OUT = eq_sample_enable_r ? eq_sample_req : MEAS_CLK;

    // =========================================================================
    // UART RX (50MHz 域)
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
    // UART TX (50MHz 域)
    // =========================================================================
    wire [7:0] tx_data_in;
    wire       tx_start_in;
    wire       tx_busy;

    uart_tx u_uart_tx
    (
        .CLK      (CLK),
        .RSTn     (RSTn),
        .TX_DATA  (tx_data_in),
        .TX_START (tx_start_in),
        .UART_TX  (UART_TX),
        .TX_BUSY  (tx_busy)
    );

    // =========================================================================
    // UART 协议层 (50MHz 域)
    // =========================================================================
    wire        cmd_valid;
    wire [7:0]  cmd_code;
    wire [15:0] cmd_param0;
    wire [15:0] cmd_param1;

    // 内部总线：各模块 → uart_protocol 的测量数据
    wire [31:0] freq_result_int;
    wire        freq_valid_int;
    wire [11:0] meas_peak_max_int;
    wire [11:0] meas_peak_min_int;
    wire [23:0] meas_rms_int;
    wire [31:0] meas_period_int;
    wire [1:0]  meas_channel_int;
    wire        meas_overflow_int;
    wire        meas_valid_int;
    wire [11:0] wave_rd_data_int;
    wire [9:0]  wave_rd_addr_int;
    wire        buffer_ready_int;
    wire        wave_read_done_int;   // 波形整帧读取完成 (来自 uart_protocol)
    wire        wave_burst_active_w;  // 调试: 波形突发状态 (来自 uart_protocol)

    uart_protocol u_uart_protocol
    (
        .clk           (CLK),
        .rst_n         (RSTn),
        .rx_data       (rx_data),
        .rx_valid      (rx_valid),
        .tx_data       (tx_data_in),
        .tx_start      (tx_start_in),
        .tx_busy       (tx_busy),

        .cmd_valid     (cmd_valid),
        .cmd_code      (cmd_code),
        .cmd_param0    (cmd_param0),
        .cmd_param1    (cmd_param1),

        .freq_data     (freq_result_int),
        .freq_valid    (freq_valid_int),

        .meas_peak_max (meas_peak_max_int),
        .meas_peak_min (meas_peak_min_int),
        .meas_rms      (meas_rms_int),
        .meas_period   (meas_period_int),
        .meas_channel  (meas_channel_int),
        .meas_overflow (meas_overflow_int),
        .meas_valid    (meas_valid_int),

        .wave_rd_data  (wave_rd_data_int),
        .wave_rd_addr  (wave_rd_addr_int),
        .buffer_ready  (buffer_ready_int),
        .wave_read_done(wave_read_done_int),
        .wave_burst_active_out(wave_burst_active_w),
        .adc_live      (adc_live)
    );

    // =========================================================================
    // 命令解码与模块控制
    // =========================================================================
    // 命令 0x01: 启动频率测量 → freq_start, gate_sel
    // 命令 0x02: 启动采样 → samp_start, sample_rate, ch_sel
    // 命令 0x04: 停止采样 → samp_stop
    // 命令 0x05: 设置触发电平 → trig_level

    reg freq_start_r;
    reg gate_sel_r;
    reg samp_start_r;
    reg samp_stop_r;
    reg [15:0] sample_rate_r;
    reg [1:0]  channel_sel_r;
    reg [11:0] trig_level_r;
    reg        trig_edge_r;
    reg        eq_sample_enable_r;   // 等效采样使能 (1=等效, 0=实时)

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            freq_start_r  <= 1'b0;
            gate_sel_r    <= 1'b0;
            samp_start_r  <= 1'b0;
            samp_stop_r   <= 1'b0;
            sample_rate_r <= 16'd20000000;  // 默认 20MSPS → ADC_CLK 20MHz (ADS805 max)
            channel_sel_r <= 2'b00;          // 默认通道0
            trig_level_r  <= 12'd2048;       // 默认中点
            trig_edge_r   <= 1'b0;           // 默认上升沿触发
            eq_sample_enable_r <= 1'b0;      // 默认实时采样
        end else begin
            // 脉冲信号默认为低
            freq_start_r <= 1'b0;
            samp_start_r <= 1'b0;
            samp_stop_r  <= 1'b0;

            if (cmd_valid) begin
                case (cmd_code)
                    8'h01: begin
                        // 启动频率测量
                        freq_start_r <= 1'b1;
                        gate_sel_r   <= cmd_param0[0];
                    end

                    8'h02: begin
                        // 启动采样: param0[15:0]=采样率, param1[1:0]=通道, param1[3:2]=触发模式
                        samp_start_r  <= 1'b1;
                        sample_rate_r <= cmd_param0;
                        channel_sel_r <= cmd_param1[1:0];
                        trig_edge_r   <= cmd_param1[3:2];  // 0=上升沿, 1=下降沿
                    end

                    8'h04: begin
                        // 停止采样（含等效采样）
                        samp_stop_r <= 1'b1;
                        eq_sample_enable_r <= 1'b0;
                    end

                    8'h07: begin
                        // 启动等效采样：使能等效模式 + 激活 samp_active
                        eq_sample_enable_r <= 1'b1;
                        samp_start_r       <= 1'b1;
                        sample_rate_r     <= 16'd20000000;  // 20MHz ADC_CLK 保证单次转换 < 300ns
                    end

                    8'h05: begin
                        // 设置触发电平
                        trig_level_r <= cmd_param0[11:0];
                    end

                    default: begin
                        // 未知命令，忽略
                    end
                endcase
            end
        end
    end

    // =========================================================================
    // 频率测量模块 (100MHz 域)
    //   自动循环：上电后自动启动，测量完成后自动重启（不依赖 MCU 命令）
    // =========================================================================
    wire freq_busy_int;

    reg  auto_freq_start;
    reg  auto_freq_pending;

    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            auto_freq_start   <= 1'b0;
            auto_freq_pending <= 1'b1;   // 上电后自动启动第一次测量
        end else begin
            auto_freq_start <= 1'b0;
            if (freq_valid_int) begin
                auto_freq_pending <= 1'b1;  // 测量完成，准备下一次
            end else if (auto_freq_pending && !freq_busy_int) begin
                auto_freq_start   <= 1'b1;  // 启动测量
                auto_freq_pending <= 1'b0;
            end
        end
    end

    // start: MCU 命令(手动) | 自动循环；gate_sel: 自动模式用 0.1s 门控(快速更新)
    wire freq_start_mux = freq_start_r | auto_freq_start;
    wire gate_sel_mux   = auto_freq_start ? 1'b1 : gate_sel_r;

    freq_counter u_freq_counter
    (
        .clk_ref     (clk_100m),
        .clk_meas    (MEAS_CLK),
        .rst_n       (~rst_100m_sync),
        .start       (freq_start_mux),
        .gate_sel    (gate_sel_mux),
        .freq_result (freq_result_int),
        .data_valid  (freq_valid_int),
        .busy        (freq_busy_int)
    );

    // =========================================================================
    // ADC 采样控制器 (100MHz 域)
    // =========================================================================
    wire        samp_running;     // 采样运行标志（start→stop区间）
    wire [11:0] adc_data_raw;     // ADC 原始数据（sample_controller 输出）
    wire        adc_data_valid;   // ADC 数据有效
    wire        adc_overflow_raw;

    // =========================================================================
    // 命令脉冲跨时钟域同步 (50MHz → 100MHz)
    //   samp_start_r / samp_stop_r 在 50MHz(CLK) 域产生、单周期脉冲, 直接进入
    //   100MHz 域会被亚稳态/漏采 → 采样状态机卡在 S_IDLE, 永远不报 0x06。
    //   用 2-FF 同步链搬移到 100MHz 域。
    // =========================================================================
    reg samp_start_sync1, samp_start_sync2;
    reg samp_stop_sync1,  samp_stop_sync2;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            samp_start_sync1 <= 1'b0; samp_start_sync2 <= 1'b0;
            samp_stop_sync1  <= 1'b0; samp_stop_sync2  <= 1'b0;
        end else begin
            samp_start_sync1 <= samp_start_r;
            samp_start_sync2 <= samp_start_sync1;
            samp_stop_sync1  <= samp_stop_r;
            samp_stop_sync2  <= samp_stop_sync1;
        end
    end
    wire samp_start_100m = samp_start_sync2;
    wire samp_stop_100m  = samp_stop_sync2;

    // =========================================================================
    // 采样运行状态 + 上电自动启动
    //   示波器默认可视化连续采集: 上电即开始采样(与 freq 自动循环一致),
    //   不再依赖 MCU 必须成功发送 0x02 且脉冲被 100MHz 域捕获。
    //   0x02 可重新启动, 0x04 可停止。
    // =========================================================================
    reg  auto_samp_start;   // 上电一次性启动脉冲 (100MHz 域, 复位释放后 1 拍)
    reg  auto_samp_done;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            auto_samp_done  <= 1'b0;
            auto_samp_start <= 1'b0;
        end else begin
            if (!auto_samp_done) begin
                auto_samp_start <= 1'b1;   // 踢出 S_IDLE
                auto_samp_done  <= 1'b1;
            end else begin
                auto_samp_start <= 1'b0;
            end
        end
    end

    reg samp_active;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            samp_active <= 1'b1;           // 上电自动进入采样运行
        end else begin
            if (samp_stop_100m)
                samp_active <= 1'b0;
            else if (samp_start_100m)
                samp_active <= 1'b1;
        end
    end

    // =========================================================================
    // 等效采样控制器 (200MHz 域, v1.1 修复: 原 clk_100m→clk_200m)
    //   实时模式 (enable=0): sample_controller 连续循环采样
    //   等效模式 (enable=1): 每信号周期触发1次采样, 步进延时重建波形
    // =========================================================================
    wire        eq_sample_req;
    wire [9:0]  eq_sample_addr;
    wire        eq_frame_done;
    wire        eq_sample_busy;

    equivalent_sample u_eq_sample
    (
        .clk          (clk_200m),
        .rst_n        (~rst_200m_sync),
        .enable       (eq_sample_enable_r),
        .hw_trigger   (hw_trigger_200m),
        .adc_busy     (1'b0),               // 等效采样间隔远大于转换时间
        .sample_req   (eq_sample_req),
        .sample_addr  (eq_sample_addr),
        .frame_done   (eq_frame_done),
        .busy         (eq_sample_busy)
    );

    // =========================================================================
    // 实时采样 "看门狗" 重复启动脉冲 (100MHz 域)
    //   目的: 彻底消除"单脉冲因任何时序/综合原因被吞掉 → 采样永远停在
    //   S_IDLE → 0x06 永远不发" 的风险。
    //   机制: 只要 samp_active 且非等效模式, 每 1024 个 clk_100m 周期产生一个
    //   1-cycle 的 start 脉冲。sample_controller 仅在 S_IDLE 响应 start, 连续
    //   模式不会回到 S_IDLE, 故重复脉冲完全无害; 其唯一作用就是保证上电/重启
    //   后一定会被"踢出" S_IDLE, 进入连续采样循环。
    // =========================================================================
    reg [9:0] auto_kick_cnt;
    reg        auto_kick_pulse;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) begin
            auto_kick_cnt   <= 10'd0;
            auto_kick_pulse <= 1'b0;
        end else begin
            auto_kick_pulse <= 1'b0;
            if (samp_active && !eq_sample_enable_r) begin
                if (auto_kick_cnt == 10'd1023) begin
                    auto_kick_pulse <= 1'b1;
                    auto_kick_cnt   <= 10'd0;
                end else begin
                    auto_kick_cnt <= auto_kick_cnt + 10'd1;
                end
            end else begin
                auto_kick_cnt <= 10'd0;
            end
        end
    end

    // start 信号选择:
    //   实时模式 = samp_start(同步后) | 上电单次启动 | 看门狗重复启动
    //   等效模式 = eq_sample_req
    wire samp_start_mux = eq_sample_enable_r ? eq_sample_req
                                            : (samp_start_100m | auto_samp_start | auto_kick_pulse);

    sample_controller u_sample_controller
    (
        .clk           (clk_100m),
        .rst_n         (~rst_100m_sync),
        .start         (samp_start_mux),
        .continuous    (~eq_sample_enable_r),
        .sample_rate   (sample_rate_r),
        .channel_sel   (channel_sel_r),
        .adc_data_in   (ADC_D),
        .adc_otr       (1'b0),            // ADS805 OTR 未连接板载引脚

        .adc_clk       (ADC_CLK),
        .ch_sel        (),                // 单通道，不输出通道选择
        .adc_data_out  (adc_data_raw),
        .adc_valid     (adc_data_valid),
        .adc_overflow  (adc_overflow_raw)
    );

    // =========================================================================
    // 触发检测模块 (100MHz 域)
    // =========================================================================
    wire        trigger_fired;
    wire [9:0]  trigger_pos;
    wire [9:0]  pre_trig_cnt;

    trigger_logic u_trigger_logic
    (
        .clk               (clk_100m),
        .rst_n             (~rst_100m_sync),
        .adc_data          (adc_data_raw),
        .adc_valid         (adc_data_valid),
        .trigger_edge      (trig_edge_r),
        .trigger_level     (trig_level_r),
        .pre_trigger_depth (10'd512),

        .trigger_fired     (trigger_fired),
        .trigger_pos       (trigger_pos),
        .pre_trigger_cnt   (pre_trig_cnt),
        .trig_reset        (buffer_reset_100m)
    );

    // =========================================================================
    // 数据处理模块 (100MHz 域)
    // =========================================================================
    wire [11:0] wave_data_processed;
    wire        wave_valid_processed;
    wire        wave_overflow_processed;

    data_processor u_data_processor
    (
        .clk           (clk_100m),
        .rst_n         (~rst_100m_sync),
        .adc_data      (adc_data_raw),
        .adc_valid     (adc_data_valid),
        .channel_sel   (channel_sel_r),

        .peak_max      (meas_peak_max_int),
        .peak_min      (meas_peak_min_int),
        .rms_result    (meas_rms_int),
        .period_result (meas_period_int),
        .meas_valid    (meas_valid_int),

        .wave_data     (wave_data_processed),
        .wave_valid    (wave_valid_processed),
        .wave_overflow (wave_overflow_processed)
    );

    assign meas_channel_int  = channel_sel_r;
    assign meas_overflow_int = (adc_overflow_raw | wave_overflow_processed) ? 1'b1 : 1'b0;

    // =========================================================================
    // 实时原始 ADC 码值 (调试读出)
    //   连续捕获最新 adc_data_raw, 同步到 50MHz 域供 0x08 命令读出。
    //   诊断用途: 拧信号幅度时若该值不随幅度变化, 说明 ADC 模拟前端/输入有问题。
    // =========================================================================
    reg [11:0] adc_live_100m;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) adc_live_100m <= 12'd0;
        else               adc_live_100m <= adc_data_raw;
    end

    reg [11:0] adc_live_s1, adc_live_s2;
    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) {adc_live_s1, adc_live_s2} <= 24'd0;
        else       {adc_live_s1, adc_live_s2} <= {adc_live_100m, adc_live_s1};
    end
    wire [11:0] adc_live = adc_live_s2;

    // =========================================================================
    // 波形数据缓冲 (100MHz 域写, 50MHz 域读)
    // =========================================================================
    wire buffer_reset;

    data_buffer u_data_buffer
    (
        .wr_clk        (clk_100m),
        .wr_rst_n      (~rst_100m_sync),
        .wr_data       (wave_data_processed),
        .wr_en         (wave_valid_processed & samp_active),
        .trigger_fired (trigger_fired),
        .trigger_pos   (trigger_pos),

        .rd_clk        (CLK),
        .rd_rst_n      (RSTn),
        .rd_addr       (wave_rd_addr_int),
        .rd_data       (wave_rd_data_int),

        .buffer_ready  (buffer_ready_int),
        .buffer_full   (),
        .buffer_reset  (buffer_reset_100m)
    );

    // buffer_reset: 当 MCU 读完波形(wave_read_done) 或停止采样(samp_stop) 时释放缓冲区,
    //   释放后 data_buffer 重新武装、trigger_logic 重新触发, 实现波形连续刷新
    assign buffer_reset = samp_stop_r | wave_read_done_int;

    // 跨时钟域同步: buffer_reset 来自 50MHz(UART) 域, data_buffer/trigger_logic 在 100MHz 域,
    //   用 2-FF 同步链消除亚稳态
    reg buf_reset_s1, buf_reset_s2;
    always @(posedge clk_100m or posedge rst_100m_sync) begin
        if (rst_100m_sync) {buf_reset_s1, buf_reset_s2} <= 2'b0;
        else               {buf_reset_s1, buf_reset_s2} <= {buffer_reset, buf_reset_s1};
    end
    wire buffer_reset_100m = buf_reset_s2;

    // =========================================================================
    // 数码管调试显示（保留）
    //   显示 UART 接收字节计数 + 当前状态
    // =========================================================================
    reg [3:0] rx_byte_cnt;
    reg [3:0] scope_state_code;
    reg [3:0] cmd_any_cnt;     // 调试: 任意命令接收计数 (饱和于15)
    reg [3:0] cmd03_cnt;       // 调试: 0x03 命令接收计数 (饱和于15)
    reg [3:0] wave_burst_cnt;  // 调试: 波形突发启动计数 (饱和于15)
    reg        wave_burst_w_d;  // wave_burst_active_w 延迟1拍 (边沿检测)

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            rx_byte_cnt <= 4'd0;
            scope_state_code <= 4'd0;
            cmd_any_cnt <= 4'd0;
            cmd03_cnt <= 4'd0;
            wave_burst_cnt <= 4'd0;
            wave_burst_w_d <= 1'b0;
        end else begin
            if (rx_valid)
                rx_byte_cnt <= rx_byte_cnt + 4'd1;

            // 调试: 任意命令接收计数 (cmd_valid 是单周期脉冲)
            if (cmd_valid && cmd_any_cnt < 4'd15)
                cmd_any_cnt <= cmd_any_cnt + 4'd1;

            // 调试: 0x03 命令接收计数
            if (cmd_valid && cmd_code == 8'h03 && cmd03_cnt < 4'd15)
                cmd03_cnt <= cmd03_cnt + 4'd1;

            // 调试: 波形突发启动计数 (wave_burst_active_w 上升沿)
            wave_burst_w_d <= wave_burst_active_w;
            if (wave_burst_active_w && !wave_burst_w_d && wave_burst_cnt < 4'd15)
                wave_burst_cnt <= wave_burst_cnt + 4'd1;

            // 状态码: 0=空闲, 1=测频中, 2=采集中, 3=触发等待, 4=缓冲就绪
            if (buffer_ready_int)
                scope_state_code <= 4'd4;
            else if (trigger_fired)
                scope_state_code <= 4'd3;
            else if (samp_active)
                scope_state_code <= 4'd2;
            else if (freq_start_r)
                scope_state_code <= 4'd1;
            else
                scope_state_code <= 4'd0;
        end
    end

    wire [29:0] digitron_display;
    assign digitron_display = {
        {1'b0, cmd03_cnt},                                      // 位5 (最右): 0x03接收计数
        {1'b0, wave_burst_cnt},                                 // 位4: 波形突发启动计数← 诊断!
        5'd0,                                                   // 位3: 空白
        5'd0,                                                   // 位2: 空白
        5'd0,                                                   // 位1: 空白
        {1'b0, scope_state_code}                                // 位0 (最左): 状态码
    };

    Digitron_NumDisplay u_digitron_display
    (
        .CLK            (CLK),
        .RSTn           (RSTn),
        .Hex_SixNum     (digitron_display),
        .Digitron_Out   (Digitron_Out),
        .DigitronCS_Out (DigitronCS_Out)
    );

endmodule
