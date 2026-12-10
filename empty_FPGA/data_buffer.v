// =============================================================================
// data_buffer.v — 波形数据双端口缓冲器
// =============================================================================
// 功能：使用 FPGA M9K 块 RAM 实现 1024 点 × 12-bit 双端口波形缓冲
//
// 工作模式：
//   1. 连续写入模式：触发前，环形填充缓冲区（写指针循环 0→1023）
//   2. 触发锁定模式：外部触发后继续写入 512 点，然后锁定缓冲区
//   3. 自触发(Auto)模式：武装后超过 AUTO_TRIG_TIMEOUT 点仍无外部触发，
//      强制锁定缓冲区，保证无信号/弱信号时示波器页始终有波形可显示
//   4. 读取模式：MCU 通过读端口按地址读取波形数据
//
// 端口：
//   写端口（100MHz 域）：wr_clk, wr_data, wr_en, trigger_fired
//   读端口（50MHz 域）：rd_clk, rd_addr, rd_data
//
// 状态输出：
//   buffer_ready : 缓冲区已锁定，MCU 可读取
//   buffer_full  : 缓冲区已满（1024 点全部写入）
//
// 实现：
//   使用 Verilog 行为级描述，综合工具自动推断为 M9K 块 RAM
//   如需使用 Quartus IP，可在 IP Catalog 中生成 altsyncram 替换
// =============================================================================

module data_buffer
(
    // 写端口（100MHz 采集域）
    input  wire        wr_clk,         // 写时钟 100MHz
    input  wire        wr_rst_n,       // 写域复位（低有效）
    input  wire [11:0] wr_data,        // 写入数据（ADC 12-bit）
    input  wire        wr_en,          // 写使能
    input  wire        trigger_fired,  // 触发事件（来自 trigger_logic）
    input  wire [9:0]  trigger_pos,    // 触发点位置

    // 读端口（50MHz UART 域）
    input  wire        rd_clk,         // 读时钟 50MHz
    input  wire        rd_rst_n,       // 读域复位（低有效）
    input  wire [9:0]  rd_addr,        // 读地址 (0~1023)
    output wire [11:0] rd_data,        // 读出数据

    // 状态输出（写域）
    output reg         buffer_ready,   // 缓冲区就绪（可读取）
    output reg         buffer_full,    // 缓冲区满

    // 控制输入（写域）
    input  wire        buffer_reset    // 复位缓冲区（MCU 读取完成后释放）
);

    // =========================================================================
    // 双端口 RAM（1024 × 12-bit）
    //   综合工具将自动推断为 M9K 块 RAM
    // =========================================================================
    reg [11:0] mem [0:1023];

    // =========================================================================
    // 写端口逻辑
    // =========================================================================
    reg [9:0]  wr_addr;               // 写地址
    reg [9:0]  post_trig_cnt;         // 触发后计数器
    reg        locked;                 // 缓冲区锁定标志
    reg        armed;                  // 已填充一圈（至少 1024 点）
    reg [9:0]  auto_trig_cnt;         // 自触发计时（armed 后写入点数）
    localparam AUTO_TRIG_TIMEOUT = 10'd1023;  // 武装后无外部触发, 再过 1023 点强制自触发

    always @(posedge wr_clk or negedge wr_rst_n) begin
        if (!wr_rst_n) begin
            wr_addr        <= 10'd0;
            post_trig_cnt  <= 10'd0;
            locked         <= 1'b0;
            armed          <= 1'b0;
            buffer_ready   <= 1'b0;
            buffer_full    <= 1'b0;
            auto_trig_cnt  <= 10'd0;
        end else begin
            if (buffer_reset) begin
                // MCU 读取完成，释放缓冲区准备下一轮采集
                wr_addr        <= 10'd0;
                post_trig_cnt  <= 10'd0;
                locked         <= 1'b0;
                armed          <= 1'b0;
                buffer_ready   <= 1'b0;
                buffer_full    <= 1'b0;
                auto_trig_cnt  <= 10'd0;
            end else if (!locked) begin
                if (wr_en) begin
                    // 写入数据到当前地址
                    mem[wr_addr] <= wr_data;

                    // 环形写地址递增
                    wr_addr <= wr_addr + 10'd1;

                    // 检测是否已写满一圈
                    if (wr_addr == 10'd1023)
                        armed <= 1'b1;

                    // 自触发计时: armed 后每写入一点自增(饱和于阈值, 避免回绕)
                    if (armed && auto_trig_cnt < AUTO_TRIG_TIMEOUT)
                        auto_trig_cnt <= auto_trig_cnt + 10'd1;
                end

                // =================================================================
                // 外部触发 / 自触发 锁定路径 (Auto 模式)
                //   优先级: 外部触发(trigger_fired) > 触发后计数完成 > 自触发超时
                //   外部触发: 触发后继续采集 512 点再锁定, 保证波形完整
                //   自触发  : 武装后超过 AUTO_TRIG_TIMEOUT 点仍未发生外部触发,
                //            强制锁定缓冲区, 保证即使无信号/信号太弱, 示波器页也
                //            始终有波形(噪声底)可显示
                // =================================================================
                if (trigger_fired && armed) begin
                    // 外部触发优先: 进入"触发后计数", 取消自触发计时
                    post_trig_cnt <= 10'd1;
                    auto_trig_cnt <= 10'd0;
                end else if (post_trig_cnt > 10'd0 && post_trig_cnt < 10'd512) begin
                    // 触发后计数中: 每点 +1
                    if (wr_en)
                        post_trig_cnt <= post_trig_cnt + 10'd1;
                end else if (post_trig_cnt >= 10'd512) begin
                    // 触发后 512 点采集完毕, 锁定缓冲区
                    locked       <= 1'b1;
                    buffer_ready <= 1'b1;
                    buffer_full  <= 1'b1;
                end else if (armed && auto_trig_cnt >= AUTO_TRIG_TIMEOUT) begin
                    // 自触发: 无外部触发超时 → 强制锁定
                    locked       <= 1'b1;
                    buffer_ready <= 1'b1;
                    buffer_full  <= 1'b1;
                end
            end
        end
    end

    // =========================================================================
    // 读端口逻辑（组合逻辑读取，寄存器输出）
    // =========================================================================
    reg [11:0] rd_data_reg;

    always @(posedge rd_clk or negedge rd_rst_n) begin
        if (!rd_rst_n) begin
            rd_data_reg <= 12'd0;
        end else begin
            rd_data_reg <= mem[rd_addr];
        end
    end

    assign rd_data = rd_data_reg;

endmodule
