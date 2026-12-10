// =============================================================================
// cmd_parser.v — 7字节命令帧解析模块
// =============================================================================
// 修改说明（相对原文件）：
//   1. 【帧重同步】任何状态下收到 0xAA 都重新开始接收新帧
//      → 避免因单字节错误导致后续所有帧失步
//   2. 【移除未使用的 HEADER 状态】原代码定义了 HEADER 但未使用，直接
//      IDLE 收到 0xAA 跳转 WAVE
//   3. 【波形类型校验】只接受 0x01~0x04，其他值不更新 wave_r
//   4. 【复位默认值】复位时 KW=5369 (1kHz @ 50MHz等效), WAVE_TYPE=00 (正弦)
// =============================================================================

module cmd_parser
(
    CLK, RSTn, RX_DATA, RX_VALID, KW, WAVE_TYPE, CMD_VALID
);

    input        CLK;
    input        RSTn;
    input  [7:0] RX_DATA;
    input        RX_VALID;
    output reg [27:0] KW;
    output reg [1:0]  WAVE_TYPE;
    output reg        CMD_VALID;

    localparam IDLE  = 4'd0;
    localparam WAVE  = 4'd1;
    localparam KW_B3 = 4'd2;
    localparam KW_B2 = 4'd3;
    localparam KW_B1 = 4'd4;
    localparam KW_B0 = 4'd5;
    localparam TAIL  = 4'd6;

    reg [3:0]  state;
    reg [31:0] kw32_r;
    reg [1:0]  wave_r;

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            state     <= IDLE;
            KW        <= 28'd5369;     // 默认 1kHz @ 50MHz 等效
            WAVE_TYPE <= 2'b00;        // 默认正弦
            CMD_VALID <= 1'b0;
            kw32_r    <= 32'd0;
            wave_r    <= 2'b00;
        end else begin
            CMD_VALID <= 1'b0;

            if (RX_VALID) begin
                // 帧重同步：任何状态下收到 0xAA 都重新开始
                if (RX_DATA == 8'hAA && state != IDLE) begin
                    state <= WAVE;
                end else begin
                    case (state)
                        // -------------------------------------------------
                        IDLE: begin
                            if (RX_DATA == 8'hAA)
                                state <= WAVE;
                        end

                        // -------------------------------------------------
                        // 波形类型：0x01=正弦, 0x02=方波, 0x03=三角, 0x04=锯齿
                        WAVE: begin
                            if (RX_DATA >= 8'h01 && RX_DATA <= 8'h04) begin
                                wave_r <= RX_DATA[1:0] - 2'b01;
                                state  <= KW_B3;
                            end else begin
                                state  <= IDLE;   // 无效波形，丢弃
                            end
                        end

                        // -------------------------------------------------
                        KW_B3: begin
                            kw32_r[31:24] <= RX_DATA;
                            state          <= KW_B2;
                        end

                        KW_B2: begin
                            kw32_r[23:16] <= RX_DATA;
                            state          <= KW_B1;
                        end

                        KW_B1: begin
                            kw32_r[15:8] <= RX_DATA;
                            state         <= KW_B0;
                        end

                        KW_B0: begin
                            kw32_r[7:0] <= RX_DATA;
                            state        <= TAIL;
                        end

                        // -------------------------------------------------
                        TAIL: begin
                            if (RX_DATA == 8'h55) begin
                                KW        <= kw32_r[27:0];
                                WAVE_TYPE <= wave_r;
                                CMD_VALID <= 1'b1;
                            end
                            state <= IDLE;
                        end

                        default: state <= IDLE;
                    endcase
                end
            end
        end
    end

endmodule
