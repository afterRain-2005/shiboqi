// =============================================================================
// Digitron_NumDisplay.v — 6位数码管动态扫描显示模块
// =============================================================================
// 修改说明（相对原文件）：
//   1. 【混合赋值问题修复】原代码在同一时序always块中混用阻塞(=)与非阻塞(<=)
//      赋值，会导致仿真/综合不一致。重构为：
//        - 组合逻辑块计算下一状态（next-state logic）
//        - 时序逻辑块寄存当前状态
//   2. 【复位完整性】原代码复位时未初始化 W_DigitronCS_Out/W_Digitron_Out，
//      会导致复位后显示随机内容。现添加完整复位。
//   3. 【参数重命名】T100MS 实际为 200 个时钟周期（4us @ 50MHz），
//      重命名为 SCAN_DIV 避免误解
// =============================================================================

module Digitron_NumDisplay
(
    CLK, RSTn, Hex_SixNum, Digitron_Out, DigitronCS_Out
);
    input        CLK;
    input        RSTn;
    input  [29:0] Hex_SixNum;
    output [7:0]  Digitron_Out;
    output [5:0]  DigitronCS_Out;

    // 扫描分频：200 个时钟周期切换一位（4us @ 50MHz，6位总刷新率 ~833Hz）
    parameter SCAN_DIV = 16'd200;

    reg [15:0] Count;
    reg [4:0]  SingleNum;
    reg [7:0]  W_Digitron_Out;
    reg [5:0]  W_DigitronCS_Out;

    // 数码管字模（共阳）
    parameter _0 = 8'b1100_0000, _1 = 8'b1111_1001, _2 = 8'b1010_0100,
              _3 = 8'b1011_0000, _4 = 8'b1001_1001, _5 = 8'b1001_0010,
              _6 = 8'b1000_0010, _7 = 8'b1111_1000, _8 = 8'b1000_0000,
              _9 = 8'b1001_0000, _A = 8'b1000_1000, _B = 8'b1000_0011,
              _C = 8'b1100_0110, _D = 8'b1010_0001, _E = 8'b1000_0110,
              _F = 8'b1000_1110, _P = 8'b1000_1100, _DASH = 8'b1011_1111,
              _OFF = 8'b1111_1111, _X = 8'b1000_1001;

    // =========================================================================
    // 组合逻辑：计算下一个位选和段码
    // =========================================================================
    reg [5:0] cs_next;
    reg [4:0] single_num_next;
    reg [7:0] seg_next;

    always @(*) begin
        // 旋转位选
        cs_next = {W_DigitronCS_Out[0], W_DigitronCS_Out[5:1]};
        if (cs_next == 6'd0) cs_next = 6'b11_1110;

        // 根据位选选择显示数据
        case (cs_next)
            6'b11_1110: single_num_next = Hex_SixNum[4:0];
            6'b11_1101: single_num_next = Hex_SixNum[9:5];
            6'b11_1011: single_num_next = Hex_SixNum[14:10];
            6'b11_0111: single_num_next = Hex_SixNum[19:15];
            6'b10_1111: single_num_next = Hex_SixNum[24:20];
            6'b01_1111: single_num_next = Hex_SixNum[29:25];
            default:    single_num_next = 5'd18;  // _OFF
        endcase

        // 段码译码
        case (single_num_next)
            5'd0:  seg_next = _0;
            5'd1:  seg_next = _1;
            5'd2:  seg_next = _2;
            5'd3:  seg_next = _3;
            5'd4:  seg_next = _4;
            5'd5:  seg_next = _5;
            5'd6:  seg_next = _6;
            5'd7:  seg_next = _7;
            5'd8:  seg_next = _8;
            5'd9:  seg_next = _9;
            5'd10: seg_next = _A;
            5'd11: seg_next = _B;
            5'd12: seg_next = _C;
            5'd13: seg_next = _D;
            5'd14: seg_next = _E;
            5'd15: seg_next = _F;
            5'd16: seg_next = _P;
            5'd17: seg_next = _DASH;
            5'd18: seg_next = _OFF;
            5'd19: seg_next = _X;
            default: seg_next = _OFF;
        endcase
    end

    // =========================================================================
    // 时序逻辑：寄存当前状态
    // =========================================================================
    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            Count          <= 16'd0;
            W_DigitronCS_Out <= 6'b11_1110;
            W_Digitron_Out  <= _OFF;
            SingleNum       <= 5'd18;
        end else if (Count == SCAN_DIV) begin
            Count          <= 16'd0;
            W_DigitronCS_Out <= cs_next;
            W_Digitron_Out  <= seg_next;
            SingleNum       <= single_num_next;
        end else begin
            Count <= Count + 16'd1;
        end
    end

    assign Digitron_Out   = ~W_Digitron_Out;
    assign DigitronCS_Out = W_DigitronCS_Out;

endmodule
