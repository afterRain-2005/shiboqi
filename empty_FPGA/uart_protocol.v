// =============================================================================
// uart_protocol.v — UART 协议帧解析与响应组包
// =============================================================================
// 功能：
//   RX 方向：解析 MCU 发送的命令帧，输出 cmd_valid + cmd_code + params
//   TX 方向：根据响应数据组 BB-55 帧，逐字节驱动 uart_tx 发送
//
// 帧格式：
//   MCU → FPGA (命令帧):  0xAA | 0x55 | CMD | LEN | DATA[0..N] | CHECKSUM
//   FPGA → MCU (响应帧):  0xBB | 0x55 | CMD | LEN | DATA[0..N] | CHECKSUM
//
// CHECKSUM = CMD ^ LEN ^ DATA[0] ^ ... ^ DATA[N-1]（异或校验）
//
// 命令字定义（与 Design_Plan 3.2 节一致）：
//   0x01 = 启动频率测量
//   0x02 = 启动采样
//   0x03 = 读取波形数据
//   0x04 = 停止采样
//   0x05 = 设置触发电平
//   0x06 = 读取测量结果
// =============================================================================

module uart_protocol
(
    // 系统时钟与复位（50MHz 域）
    input  wire        clk,
    input  wire        rst_n,

    // UART 接口（复用 uart_rx / uart_tx）
    input  wire [7:0]  rx_data,
    input  wire        rx_valid,
    output reg  [7:0]  tx_data,
    output reg         tx_start,
    input  wire        tx_busy,

    // =====================================================================
    // 命令输出 → 各功能模块
    // =====================================================================
    output reg         cmd_valid,         // 命令有效脉冲
    output reg  [7:0]  cmd_code,          // 命令字
    output reg  [15:0] cmd_param0,        // 参数 [15:0]（取决于命令）
    output reg  [15:0] cmd_param1,        // 参数 [15:0]（取决于命令）

    // =====================================================================
    // 测量数据输入 ← 各功能模块（用于组包响应）
    // =====================================================================
    // 频率测量
    input  wire [31:0] freq_data,
    input  wire        freq_valid,

    // 测量结果（峰值/RMS/周期）
    input  wire [11:0] meas_peak_max,
    input  wire [11:0] meas_peak_min,
    input  wire [23:0] meas_rms,
    input  wire [31:0] meas_period,
    input  wire [1:0]  meas_channel,
    input  wire        meas_overflow,
    input  wire        meas_valid,

    // 波形数据
    input  wire [11:0] wave_rd_data,
    output reg  [9:0]  wave_rd_addr,
    input  wire        buffer_ready,

    // 波形读取完成通知
    output reg         wave_read_done,

    // 调试: 波形突发状态 (供 scope_top 计数)
    output wire        wave_burst_active_out,

    // 实时原始 ADC 码值 (调试读出, 由 scope_top 连续捕获最新 adc_data_raw)
    input  wire [11:0] adc_live
);

    // =========================================================================
    // RX 帧解析状态机
    // =========================================================================
    localparam RX_IDLE    = 3'd0;
    localparam RX_HEADER2 = 3'd1;
    localparam RX_CMD     = 3'd2;
    localparam RX_LEN     = 3'd3;
    localparam RX_DATA    = 3'd4;
    localparam RX_CHK     = 3'd5;

    reg [2:0]  rx_state;
    reg [7:0]  rx_cmd;
    reg [7:0]  rx_len;
    reg [7:0]  rx_data_buf [0:7];   // 最多 8 字节参数
    reg [7:0]  rx_data_cnt;
    reg [7:0]  rx_checksum_calc;
    reg [7:0]  rx_checksum_rcvd;

    // =========================================================================
    // RX 帧解析
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rx_state        <= RX_IDLE;
            rx_cmd          <= 8'd0;
            rx_len          <= 8'd0;
            rx_data_cnt     <= 8'd0;
            rx_checksum_calc <= 8'd0;
            rx_checksum_rcvd <= 8'd0;
            rx_data_buf[0]  <= 8'd0;
            rx_data_buf[1]  <= 8'd0;
            rx_data_buf[2]  <= 8'd0;
            rx_data_buf[3]  <= 8'd0;
            rx_data_buf[4]  <= 8'd0;
            rx_data_buf[5]  <= 8'd0;
            rx_data_buf[6]  <= 8'd0;
            rx_data_buf[7]  <= 8'd0;
            cmd_valid       <= 1'b0;
            cmd_code        <= 8'd0;
            cmd_param0      <= 16'd0;
            cmd_param1      <= 16'd0;
        end else begin
            cmd_valid <= 1'b0;

            if (rx_valid) begin
                case (rx_state)
                        RX_IDLE: begin
                            if (rx_data == 8'hAA) begin
                                rx_state <= RX_HEADER2;
                                rx_checksum_calc <= 8'd0;
                            end
                        end

                        RX_HEADER2: begin
                            if (rx_data == 8'h55) begin
                                rx_state <= RX_CMD;
                            end else begin
                                rx_state <= RX_IDLE;  // 无效帧头
                            end
                        end

                        RX_CMD: begin
                            rx_cmd   <= rx_data;
                            rx_checksum_calc <= rx_data;
                            rx_state <= RX_LEN;
                        end

                        RX_LEN: begin
                            rx_len   <= rx_data;
                            rx_checksum_calc <= rx_checksum_calc ^ rx_data;
                            rx_data_cnt <= 8'd0;
                            if (rx_data == 8'd0) begin
                                rx_state <= RX_CHK;  // 无数据字节
                            end else begin
                                rx_state <= RX_DATA;
                            end
                        end

                        RX_DATA: begin
                            rx_data_buf[rx_data_cnt] <= rx_data;
                            rx_checksum_calc <= rx_checksum_calc ^ rx_data;
                            rx_data_cnt <= rx_data_cnt + 8'd1;
                            if (rx_data_cnt + 8'd1 >= rx_len) begin
                                rx_state <= RX_CHK;
                            end
                        end

                        RX_CHK: begin
                            rx_checksum_rcvd <= rx_data;
                            // 校验通过，输出命令
                            if (rx_data == rx_checksum_calc) begin
                                cmd_valid  <= 1'b1;
                                cmd_code   <= rx_cmd;

                                // 根据数据长度提取参数
                                if (rx_len == 8'd1) begin
                                    cmd_param0 <= {8'd0, rx_data_buf[0]};
                                    cmd_param1 <= 16'd0;
                                end else if (rx_len == 8'd2) begin
                                    cmd_param0 <= {rx_data_buf[1], rx_data_buf[0]};
                                    cmd_param1 <= 16'd0;
                                end else if (rx_len >= 8'd3) begin
                                    cmd_param0 <= {rx_data_buf[1], rx_data_buf[0]};
                                    cmd_param1 <= {rx_data_buf[3], rx_data_buf[2]};
                                end else begin
                                    cmd_param0 <= 16'd0;
                                    cmd_param1 <= 16'd0;
                                end
                            end
                            rx_state <= RX_IDLE;
                        end

                        default: rx_state <= RX_IDLE;
                    endcase
            end
        end
    end

    // =========================================================================
    // TX 响应组包状态机
    //   优先级：波形数据 > 测量结果 > 频率 > 命令确认
    // =========================================================================
    localparam TX_IDLE        = 4'd0;
    localparam TX_HEADER1     = 4'd1;
    localparam TX_HEADER2     = 4'd2;
    localparam TX_CMD_SEND    = 4'd3;
    localparam TX_LEN_SEND    = 4'd4;
    localparam TX_DATA_SEND   = 4'd5;
    localparam TX_CHK_SEND    = 4'd6;
    localparam TX_WAIT_BUSY   = 4'd7;

    reg [3:0]  tx_state;
    reg [7:0]  tx_resp_cmd;
    reg [7:0]  tx_resp_len;
    reg [7:0]  tx_data_buf [0:31];  // 响应数据缓冲区（最大 32 字节）
    reg [4:0]  tx_data_cnt;
    reg [4:0]  tx_data_total;
    reg [7:0]  tx_checksum;
    reg        tx_pending;         // 有待发送的响应
    reg [7:0]  pending_cmd;        // 待响应的命令字
    reg [3:0]  tx_return_state;    // TX_WAIT_BUSY 完成后返回的状态
    reg        tx_was_busy;        // tx_busy 曾变高标志 (发送握手)
    reg [15:0] tx_wait_cnt;        // TX_WAIT_BUSY 超时计数器 (防 tx_busy 永久挂起)
    localparam TX_WAIT_TIMEOUT = 16'd50000;  // 1ms @50MHz (正常 115200bps 字节传输 ~87µs)
    reg [9:0]  wave_burst_rem;     // 波形突发剩余点数
    reg [9:0]  wave_burst_addr;    // 波形突发当前读地址
    reg        wave_burst_active;  // 波形突发传输进行中
    reg        tx_is_wave;         // 当前正在组包的响应帧是否为波形帧(0x03)
    assign wave_burst_active_out = wave_burst_active;

    // 0x03 命令锁存: cmd_valid 仅 1 拍(20ns), 若该拍 TX 正忙则 0x03 被永久跳过,
    // MCU 需等 1s 超时重发。锁存 pending 标志 + 参数, TX 空闲且 buffer_ready 时再处理。
    reg        wave_req_pending;
    reg [9:0]  wave_req_start;
    reg [9:0]  wave_req_count;
    reg        wave_burst_active_d;  // wave_burst_active 延迟1拍, 用于上升沿检测

    // buffer_ready 跨时钟域同步 (100MHz 写域 → 50MHz 读域)
    // data_buffer 在 wr_clk(100MHz) 更新 buffer_ready, 本模块在 clk(50MHz) 读取,
    // 无同步器存在亚稳态风险。2-FF 同步链消除。
    reg buffer_ready_s1, buffer_ready_s2;

    // =========================================================================
    // 跨时钟域同步器 (100MHz → 50MHz)
    //   freq_valid / meas_valid 均来自 100MHz 域, 且已被源端拉伸为 ≥160ns 的
    //   电平。这里用 3-FF 同步链消除亚稳态, 再对同步后的电平做边沿检测,
    //   保证每次有效事件在 50MHz 域恰好触发一次上报。
    // =========================================================================
    reg freq_valid_s1, freq_valid_s2, freq_valid_s3;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) {freq_valid_s1, freq_valid_s2, freq_valid_s3} <= 3'b0;
        else        {freq_valid_s1, freq_valid_s2, freq_valid_s3} <=
                        {freq_valid, freq_valid_s1, freq_valid_s2};
    end
    wire freq_valid_rise = freq_valid_s2 & ~freq_valid_s3;

    reg meas_valid_s1, meas_valid_s2, meas_valid_s3;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) {meas_valid_s1, meas_valid_s2, meas_valid_s3} <= 3'b0;
        else        {meas_valid_s1, meas_valid_s2, meas_valid_s3} <=
                        {meas_valid, meas_valid_s1, meas_valid_s2};
    end
    wire meas_valid_rise = meas_valid_s2 & ~meas_valid_s3;

    // buffer_ready 同步 (100MHz → 50MHz), 消除亚稳态
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            buffer_ready_s1 <= 1'b0;
            buffer_ready_s2 <= 1'b0;
        end else begin
            buffer_ready_s1 <= buffer_ready;
            buffer_ready_s2 <= buffer_ready_s1;
        end
    end
    wire buffer_ready_sync = buffer_ready_s2;

    // =========================================================================
    // 0x03 波形请求锁存 (独立 always 块, 避免多驱动冲突)
    //   cmd_valid 仅 1 拍(20ns), TX 状态机在该拍若非 TX_IDLE 则永久漏掉 0x03。
    //   本独立块始终监视 cmd_valid, 可靠捕获 0x03 并锁存参数;
    //   TX 空闲且 buffer_ready_sync 有效时消费 pending, 消费后由本块清除。
    //   (wave_req_* 三个 reg 只在此块赋值, TX 块只读)
    // =========================================================================
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            wave_req_pending    <= 1'b0;
            wave_req_start      <= 10'd0;
            wave_req_count      <= 10'd0;
            wave_burst_active_d <= 1'b0;
        end else begin
            wave_burst_active_d <= wave_burst_active;

            if (cmd_valid && cmd_code == 8'h03) begin
                // 锁存新请求 (优先级高于清除)
                wave_req_pending <= 1'b1;
                wave_req_start   <= cmd_param0[9:0];
                if (cmd_param1[9:0] == 10'd0)
                    wave_req_count <= 10'd1;
                else if (cmd_param1[9:0] > 10'd1024)
                    wave_req_count <= 10'd1024;
                else
                    wave_req_count <= cmd_param1[9:0];
            end
            // 仅在 wave_burst_active 上升沿(TX 刚消费 pending 启动突发)时清除。
            // 避免突发进行中收到新 0x03 时 pending 被误清(下一周期 wave_burst_active 仍为1)。
            else if (wave_burst_active && !wave_burst_active_d && wave_req_pending) begin
                wave_req_pending <= 1'b0;
            end
        end
    end

    // =========================================================================
    // 0x06 测量结果上报限流
    //   测量结果每 ~0.6ms 产生一次, 而 0x06 帧(19字节)在 115200 UART 上需
    //   ~1.65ms 才能发完 → 若每帧自动上报会淹没链路(2.6倍过载), 挤掉 0x01
    //   频率帧并导致 RX FIFO 溢出/解析失步。这里限流为 最低间隔 0.1s(≈10Hz),
    //   保证测量值持续刷新且链路带宽充裕。
    // =========================================================================
    reg [31:0] meas_report_timer;
    localparam MEAS_REPORT_INTERVAL = 32'd5_000_000;  // 50MHz × 0.1s
    wire       meas_report_ok = (meas_report_timer >= MEAS_REPORT_INTERVAL);

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            meas_report_timer <= 32'd0;
        else if (meas_valid_rise && meas_report_ok)
            meas_report_timer <= 32'd0;              // 发送后重新开始计时
        else if (meas_report_timer < MEAS_REPORT_INTERVAL)
            meas_report_timer <= meas_report_timer + 32'd1;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            tx_state    <= TX_IDLE;
            tx_data     <= 8'd0;
            tx_start    <= 1'b0;
            tx_pending  <= 1'b0;
            pending_cmd <= 8'd0;
            tx_return_state <= 4'd0;
            tx_was_busy     <= 1'b0;
            tx_wait_cnt     <= 16'd0;
            wave_read_done <= 1'b0;
            wave_rd_addr   <= 10'd0;
            wave_burst_rem   <= 10'd0;
            wave_burst_addr  <= 10'd0;
            wave_burst_active<= 1'b0;
            tx_is_wave       <= 1'b0;
        end else begin
            wave_read_done <= 1'b0;

            // tx_start 不再默认清除，交由各状态显式管理：
            //   TX_HEADER1/TX_HEADER2/TX_CMD_SEND/TX_LEN_SEND/TX_DATA_SEND 设置 tx_start=1 发起发送；
            //   TX_WAIT_BUSY 在成功确认 uart_tx 接受字节后清除 tx_start（下降沿后重新上升确认握手）。
            case (tx_state)
                TX_IDLE: begin
                    // 检查是否有待发送的响应
                    // 优先级：手动触发 > 自动数据上报
                    if (tx_pending) begin
                        tx_state <= TX_HEADER1;
                    end
                    // 实时原始 ADC 码值读出 (CMD=0x08): 收到即回传当前 adc_live
                    // 用于诊断 ADC 模拟前端: 拧幅度时该值不随幅度变化 → 前端/输入有问题
                    else if (cmd_valid && cmd_code == 8'h08) begin
                        tx_resp_cmd   <= 8'h08;
                        tx_is_wave    <= 1'b0;
                        tx_resp_len   <= 8'd2;
                        tx_data_buf[0] <= adc_live[7:0];
                        tx_data_buf[1] <= {4'd0, adc_live[11:8]};
                        tx_data_total <= 5'd2;
                        tx_checksum   <= 8'h08 ^ 8'd2 ^ adc_live[7:0] ^ {4'd0, adc_live[11:8]};
                        tx_state      <= TX_HEADER1;
                    end
                    // 频率测量完成，自动上报
                    else if (freq_valid_rise) begin
                        tx_resp_cmd   <= 8'h01;
                        tx_is_wave    <= 1'b0;
                        tx_resp_len   <= 8'd4;
                        tx_data_buf[0] <= freq_data[7:0];
                        tx_data_buf[1] <= freq_data[15:8];
                        tx_data_buf[2] <= freq_data[23:16];
                        tx_data_buf[3] <= freq_data[31:24];
                        tx_data_total <= 5'd4;
                        tx_checksum   <= 8'h01 ^ 8'd4 ^
                                         freq_data[7:0] ^ freq_data[15:8] ^
                                         freq_data[23:16] ^ freq_data[31:24];
                        tx_pending <= 1'b0;
                        tx_state   <= TX_HEADER1;
                    end
                    // 测量结果更新，自动上报（限流: 最低间隔 0.1s, 避免淹没 UART）
                    else if (meas_valid_rise && meas_report_ok) begin
                        tx_resp_cmd   <= 8'h06;
                        tx_is_wave    <= 1'b0;
                        tx_resp_len   <= 8'd15;
                        // 频率 (4B)
                        tx_data_buf[0] <= freq_data[7:0];
                        tx_data_buf[1] <= freq_data[15:8];
                        tx_data_buf[2] <= freq_data[23:16];
                        tx_data_buf[3] <= freq_data[31:24];
                        // 峰值 max (2B)
                        tx_data_buf[4] <= meas_peak_max[7:0];
                        tx_data_buf[5] <= meas_peak_max[11:8];
                        // 峰值 min (2B)
                        tx_data_buf[6] <= meas_peak_min[7:0];
                        tx_data_buf[7] <= meas_peak_min[11:8];
                        // RMS (3B, Q12)
                        tx_data_buf[8]  <= meas_rms[7:0];
                        tx_data_buf[9]  <= meas_rms[15:8];
                        tx_data_buf[10] <= meas_rms[23:16];
                        // 周期 (4B, ns)
                        tx_data_buf[11] <= meas_period[7:0];
                        tx_data_buf[12] <= meas_period[15:8];
                        tx_data_buf[13] <= meas_period[23:16];
                        tx_data_buf[14] <= meas_period[31:24];
                        tx_data_total <= 5'd15;
                        // 计算校验和
                        tx_checksum <= 8'h06 ^ 8'd15 ^
                                       freq_data[7:0] ^ freq_data[15:8] ^
                                       freq_data[23:16] ^ freq_data[31:24] ^
                                       meas_peak_max[7:0] ^ {4'd0, meas_peak_max[11:8]} ^
                                       meas_peak_min[7:0] ^ {4'd0, meas_peak_min[11:8]} ^
                                       meas_rms[7:0] ^ meas_rms[15:8] ^ meas_rms[23:16] ^
                                       meas_period[7:0] ^ meas_period[15:8] ^
                                       meas_period[23:16] ^ meas_period[31:24];
                        tx_state <= TX_HEADER1;
                    end
                    // 波形突发读取请求 (CMD=0x03): 使用 RX_CHK 中锁存的 pending 标志,
                    // 避免 cmd_valid 仅 1 拍且该拍 TX 正忙时 0x03 被永久跳过的问题。
                    // buffer_ready_sync 为 100MHz→50MHz 2-FF 同步后的就绪信号。
                    else if (wave_req_pending && buffer_ready_sync && !wave_burst_active) begin
                        wave_burst_active <= 1'b1;
                        wave_burst_addr   <= wave_req_start;
                        wave_burst_rem    <= wave_req_count;
                        wave_rd_addr      <= wave_req_start;
                    end
                    // 波形突发进行中: 逐个回传采样点 (优先级低于 freq/meas 自动上报)
                    else if (wave_burst_active) begin
                        wave_rd_addr   <= wave_burst_addr;   // 设置本点读地址 (数据 1 周期后稳定)
                        tx_resp_cmd    <= 8'h03;
                        tx_is_wave     <= 1'b1;
                        tx_resp_len    <= 8'd2;
                        tx_data_total  <= 5'd2;
                        tx_state       <= TX_HEADER1;
                    end
                end

                TX_HEADER1: begin
                    tx_data  <= 8'hBB;
                    tx_start <= 1'b1;
                    tx_return_state <= TX_HEADER2;
                    // 注: 波形突发数据不在此捕获 —— 读端口 rd_data 在地址变化后
                    // 延迟 1 个时钟周期才稳定, 故推迟到 TX_HEADER2 捕获 (地址设置后 ≥2 周期)
                    tx_state <= TX_WAIT_BUSY;
                end

                TX_WAIT_BUSY: begin
                    // 两阶段握手保证 uart_tx 可靠接受字节:
                    //   阶段1(tx_was_busy=0): 等待 tx_busy 变低 → uart_tx 将进入 IDLE
                    //   阶段2(tx_was_busy=1): 等待 tx_busy 变高 → uart_tx 确认接受本字节
                    // tx_start 全程保持高电平, 直到阶段2确认后清除。
                    if (!tx_busy && !tx_was_busy) begin
                        tx_was_busy <= 1'b1;  // 进入阶段2: 等待 tx_busy 上升沿
                        tx_wait_cnt <= 16'd0;
                    end else if (tx_busy && tx_was_busy) begin
                        // 上升沿确认: uart_tx 接受了字节, 清除 tx_start 并前进
                        tx_was_busy <= 1'b0;
                        tx_start    <= 1'b0;
                        tx_wait_cnt <= 16'd0;
                        tx_state    <= tx_return_state;
                    end else begin
                        // 超时保护: tx_busy 长时间无响应 → 强制退出
                        if (tx_wait_cnt < TX_WAIT_TIMEOUT)
                            tx_wait_cnt <= tx_wait_cnt + 16'd1;
                        else begin
                            // 超时! 丢弃当前帧, 回到 IDLE; 清除波形突发防止卡死
                            tx_was_busy      <= 1'b0;
                            tx_start         <= 1'b0;
                            tx_wait_cnt      <= 16'd0;
                            tx_is_wave       <= 1'b0;
                            wave_burst_active <= 1'b0;
                            wave_read_done    <= 1'b0;
                            tx_state         <= TX_IDLE;
                        end
                    end
                end

                TX_HEADER2: begin
                    tx_data  <= 8'h55;
                    tx_start <= 1'b1;
                    tx_return_state <= TX_CMD_SEND;
                    // 波形突发: 地址已设置 ≥2 周期 (TX_IDLE→TX_HEADER1→TX_HEADER2),
                    //   此处 rd_data 已稳定, 捕获并组包 (校验/数据均用捕获值)
                    //   仅当本帧确为波形帧(tx_is_wave)时才捕获, 避免 freq/meas 帧
                    //   在突发过程中插入时被误写数据缓冲与校验和。
                    if (tx_is_wave) begin
                        tx_data_buf[0]    <= wave_rd_data[7:0];
                        tx_data_buf[1]    <= {4'd0, wave_rd_data[11:8]};
                        tx_checksum       <= 8'h03 ^ 8'd2 ^ wave_rd_data[7:0] ^ {4'd0, wave_rd_data[11:8]};
                    end
                    tx_state <= TX_WAIT_BUSY;
                end

                TX_CMD_SEND: begin
                    tx_data  <= tx_resp_cmd;
                    tx_start <= 1'b1;
                    tx_return_state <= TX_LEN_SEND;
                    tx_state <= TX_WAIT_BUSY;
                end

                TX_LEN_SEND: begin
                    tx_data  <= tx_resp_len;
                    tx_start <= 1'b1;
                    tx_data_cnt <= 5'd0;
                    tx_return_state <= TX_DATA_SEND;
                    tx_state <= TX_WAIT_BUSY;
                end

                TX_DATA_SEND: begin
                    if (tx_data_cnt < tx_data_total) begin
                        tx_data     <= tx_data_buf[tx_data_cnt];
                        tx_start    <= 1'b1;
                        tx_data_cnt <= tx_data_cnt + 5'd1;
                        tx_return_state <= TX_DATA_SEND;
                        tx_state <= TX_WAIT_BUSY;
                    end else begin
                        tx_data  <= tx_checksum;
                        tx_start <= 1'b1;
                        tx_return_state <= TX_IDLE;
                        tx_state <= TX_WAIT_BUSY;
                        // 波形突发: 本点帧发送完毕, 推进地址/剩余计数
                        //   仅当本帧为波形帧(tx_is_wave)时推进, 避免 freq/meas 帧
                        //   插入突发时被误推进计数/误触发 wave_read_done。
                        if (tx_is_wave) begin
                            if (wave_burst_rem == 10'd1) begin
                                // 最后一点: 结束突发并通知 MCU 读取完成 (触发 buffer 重新采集)
                                wave_burst_active <= 1'b0;
                                wave_read_done    <= 1'b1;
                            end else begin
                                wave_burst_rem  <= wave_burst_rem - 10'd1;
                                wave_burst_addr <= (wave_burst_addr == 10'd1023) ? 10'd0 : wave_burst_addr + 10'd1;
                            end
                        end
                    end
                end

                default: tx_state <= TX_IDLE;
            endcase
        end
    end

endmodule
