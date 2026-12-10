# =============================================================================
# DDS_FPGA.sdc — 时序约束文件
# =============================================================================
# 约束说明：
#   1. CLK: 50MHz 输入时钟（20ns 周期）
#   2. PLL 派生时钟: 100MHz（10ns 周期），由 derive_pll_clocks 自动生成
#   3. 异步时钟组: 50MHz 与 100MHz 之间为异步关系，需 set_clock_groups
#   4. UART RX/TX: 115200bps，时序宽裕，无需额外约束
# =============================================================================

# 输入时钟 50MHz
create_clock -name clk -period 20.000 [get_ports {CLK}]

# 自动推导 PLL 派生时钟（100MHz）
derive_pll_clocks

# 异步时钟组：50MHz 与 100MHz 域之间无同步路径约束
# （CDC 路径已通过3级同步器处理，时序分析器不应检查这些路径）
set_clock_groups -asynchronous \
    -group [get_clocks {clk}] \
    -group [get_clocks {u_pll_160m|altpll_component|auto_generated|pll1|clk[0]}]

# 自动推导时钟不确定性
derive_clock_uncertainty

# =============================================================================
# I/O 约束（相对宽松，主要确保内部时序）
# =============================================================================

# UART RX 输入：115200bps，位周期 8.68us，时序极度宽裕
set_input_delay  -clock clk -max 5.0 [get_ports {UART_RX}]
set_input_delay  -clock clk -min 1.0 [get_ports {UART_RX}]
set_input_delay  -clock clk -max 5.0 [get_ports {RSTn}]
set_input_delay  -clock clk -min 1.0 [get_ports {RSTn}]

# =============================================================================
# ADC 接口约束 (scope_top, 100MHz 域)
# =============================================================================

# ADS805 采样时钟输出: 由 sample_controller 分频生成 (默认10MHz)
#   ADC_CLK 是 100MHz 时钟域的输出，建立/保持参考 ADS805 数据手册
#   ADS805 最大 20MSPS，ADC_CLK 频率 ≤20MHz，时序宽裕，设宽松约束
set_output_delay -clock {u_pll_160m|altpll_component|auto_generated|pll1|clk[0]} -max 2.0 [get_ports {ADC_CLK}]
set_output_delay -clock {u_pll_160m|altpll_component|auto_generated|pll1|clk[0]} -min -1.0 [get_ports {ADC_CLK}]

# ADC 数据输入: ADS805 → FPGA, 在 ADC_CLK 下降沿后数据稳定
#   (ADS805 数据手册: t_OD = 12ns max 输出延迟)
#   参考 100MHz PLL 时钟域约束
set_input_delay -clock {u_pll_160m|altpll_component|auto_generated|pll1|clk[0]} -max 15.0 [get_ports {ADC_D[*]}]
set_input_delay -clock {u_pll_160m|altpll_component|auto_generated|pll1|clk[0]} -min 2.0  [get_ports {ADC_D[*]}]

# 测频信号输入: TLV3501 比较器 → FPGA, 50MHz 域同步
#   最高输入频率 1MHz (1μs 周期), 时序宽裕
set_input_delay -clock clk -max 5.0 [get_ports {MEAS_CLK}]
set_input_delay -clock clk -min 1.0 [get_ports {MEAS_CLK}]

# UART TX / 数码管输出：50MHz 时钟域
set_output_delay -clock clk -max 5.0 [get_ports {UART_TX}]
set_output_delay -clock clk -min 1.0 [get_ports {UART_TX}]
set_output_delay -clock clk -max 5.0 [get_ports {Digitron_Out[*]}]
set_output_delay -clock clk -min 1.0 [get_ports {Digitron_Out[*]}]
set_output_delay -clock clk -max 5.0 [get_ports {DigitronCS_Out[*]}]
set_output_delay -clock clk -min 1.0 [get_ports {DigitronCS_Out[*]}]
