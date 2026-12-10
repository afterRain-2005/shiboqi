// =============================================================================
// dac_module.v
// DAC 输出模块：14位并行数据 + DAC时钟
// =============================================================================
// 修改说明（相对原文件）：
//   【严重Bug修复】DAC数据建立时间违规：
//     原代码：
//       assign DA_CLK  = CLK_100M;
//       assign DA_DATA = WAVE_DATA;
//     问题：WAVE_DATA 在 CLK_100M 上升沿更新，DA_DATA 组合直出，
//           DAC 在上升沿采样时数据正在变化，建立/保持时间无法保证。
//           原注释依赖"FPGA输出缓冲器延迟2-6ns"是脆弱的工程假设。
//     修复（遵循 project_memory 要求：
//           "DAC data must be registered on CLK_100M下降沿
//            to ensure setup time for external DAC"）：
//       在 CLK_100M 下降沿寄存 DA_DATA，这样数据在上升沿到来前
//       已稳定半个时钟周期（5ns），满足大多数外部DAC的建立时间要求。
// =============================================================================

module dac_module
(
    CLK_100M, WAVE_DATA, DA_CLK, DA_DATA
);

    input         CLK_100M;
    input  [13:0] WAVE_DATA;
    output        DA_CLK;
    output [13:0] DA_DATA;

    // DA_CLK 直出 100MHz 时钟（外部DAC在上升沿采样）
    assign DA_CLK = CLK_100M;

    // 在 CLK_100M 下降沿寄存 DAC 数据
    // → 数据在上升沿前已稳定 5ns（半时钟周期），满足外部DAC建立时间
    reg [13:0] da_data_r;
    always @(negedge CLK_100M) begin
        da_data_r <= WAVE_DATA;
    end

    assign DA_DATA = da_data_r;

endmodule
