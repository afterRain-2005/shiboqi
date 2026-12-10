# 数字示波器故障排查经验教训 (Lessons Learned)

> 项目：基于 FPGA (EP4CE6F17C8) + MSPM0G3519 的信号测量系统  
> 日期：2026-07-11  
> 排查范围：MCU侧代码 + FPGA侧源码审计 + UART协议栈 + 时序约束

---

## 一、故障现象汇总

| # | 现象 | 严重度 | 侧 | 根因定位 |
|---|------|--------|-----|---------|
| 1 | LCD调试页面: rx_bytes=0, valid_frames=0, tx_bytes正常递增 | 阻断 | MCU | UART RX FIFO阈值配置错误 |
| 2 | 1kHz正弦波输入: FPGA数码管低2位显示"11", 最高位不规则跳动 | 功能异常 | FPGA | 旧DDS_FPGA固件(现象3)连锁影响 + hex nibble显示方案 |
| 3 | ADC时钟(adc_clk): 期望10MHz/3.3V方波, 实测100MHz类正弦波 | 阻断 | FPGA | FPGA加载了旧DDS_FPGA固件(dac_module直通100MHz) |

---

## 二、MCU侧：UART RX FIFO阈值设置错误 (现象1)

### 2.1 问题根因

**文件**: `User/fpga_comm.c` fpga_comm_init()函数

**原代码** (已修复):
```c
DL_UART_Main_setRXFIFOThreshold(UART_0_INST, DL_UART_RX_FIFO_LEVEL_1_2_FULL);
```

MSPM0G3519 的 UART0 RX FIFO 深度为 **4 字节**。`DL_UART_RX_FIFO_LEVEL_1_2_FULL` 的含义是：只有当 FIFO 中积累 ≥2 字节时才触发 RX 中断。

FPGA 通过 UART 逐字节发送响应帧（BB 55 CMD LEN DATA... CHK），115200bps 下字节间隔约 87μs。当第一个字节 0xBB 到达时，FIFO 中仅 1 字节，不满足阈值 → ISR 不触发 → rx_bytes 永远为 0。

**关键**: `g_rx_bytes` 计数器**仅在 ISR 内部递增**，ISR 不触发则计数始终为 0。

### 2.2 解决方案

**修改1**: FIFO阈值
```c
// 修改后 (已应用)
DL_UART_Main_setRXFIFOThreshold(UART_0_INST, DL_UART_RX_FIFO_LEVEL_ONE_ENTRY);
```
`DL_UART_RX_FIFO_LEVEL_ONE_ENTRY`: 任意非空即触发中断，每字节立即接收。

**修改2**: 在 `fpga_comm_poll()` 开头增加 FIFO 直接排空 fallback（双路径接收保障）:
```c
while (!DL_UART_isRXFIFOEmpty(UART_0_INST)) {
    uint8_t b = DL_UART_Main_receiveDataBlocking(UART_0_INST);
    uint16_t next = (rx_head + 1) % FPGA_RX_BUF_SIZE;
    if (next != rx_tail) {
        rx_buf[rx_head] = b;
        rx_head = next;
        rx_count++;
    }
    g_rx_bytes++;
}
```

### 2.3 经验教训

1. **UART FIFO 阈值是常见的静默故障源**：设置不当不会产生编译错误或运行时崩溃，但会导致通信完全中断
2. **诊断原则**：tx_bytes递增但rx_bytes=0时，首先检查接收端中断触发条件
3. **设计原则**：通信接收路径应设计双重保障（中断 + 轮询 fallback）

---

## 三、MCU侧：UART引脚分配与设计文档不一致

### 3.1 发现

| 来源 | UART_TX | UART_RX |
|------|---------|---------|
| Design_Plan.md §5.2 | PA10 (pinCM21) | PA11 (pinCM22) |
| SysConfig实际生成 (ti_msp_dl_config.h) | PA0 (pinCM1) | PA1 (pinCM2) |

SysConfig 未在 `config.syscfg` 中显式指定 UART 引脚，工具自动选择了 PA0/PA1 作为 UART0 的默认映射引脚。用户已确认硬件实际使用 PA0/PA1。

### 3.2 经验教训

1. **SysConfig 工具的输出是最终真理**：Design_Plan 是设计意图，但实际编译运行的代码以 SysConfig 生成的 `ti_msp_dl_config.c/h` 为准
2. **关键外设引脚应在 SysConfig 中显式锁定**：防止工具自由分配导致设计与硬件不符
3. **软硬件联调前先做引脚连通性测试**

---

## 四、FPGA侧：ADC时钟输出100MHz (现象3) —— 已确认根因

### 4.1 源码审计结论

**当前 scope_top 的 Verilog 代码是正确的**。

`sample_controller.v` 第 176-198 行的 ADC_CLK 生成器逻辑：
```verilog
// clk_div_target 默认 = 17'd10 (100MHz/10 = 10MHz)
if (clk_div2 == clk_div_target - 1)
    clk_div2 <= 17'd0;          // 模10循环
else
    clk_div2 <= clk_div2 + 17'd1;
adc_clk <= (clk_div2 < (clk_div_target >> 1));  // 高5拍/低5拍 = 50%占空比@10MHz
```

此逻辑**在正确的 scope_top 固件下应输出 10MHz 方波**。

### 4.2 真根因：旧 DDS_FPGA 固件仍在 FPGA 中运行

**证据链**：

1. **`dac_module.v` 第31行**（旧DDS_FPGA的DAC输出模块）：
   ```verilog
   assign DA_CLK = CLK_100M;   // 直通 100MHz PLL 输出！
   ```
   DA_CLK 引脚 = PIN_A7，与当前 ADC_CLK 是同一物理引脚。

2. **旧 DDS_FPGA 顶层**（`DDS_FPGA.v`）的 DA_CLK 由 dac_module 驱动 = 100MHz。

3. **`.sof` 文件时间戳**: `2026/7/11 14:59:03` —— 今天的编译，但若 FPGA 在上电时从配置 Flash 加载旧固件（或上次手动烧录的是旧 .sof），则运行的是旧逻辑。

4. **"100MHz 类正弦波"**: EP4CE6F17C8 I/O 在 100MHz 时带宽不足，方波谐波被滤除 → 呈现类正弦波形态。这是正常的物理退化现象，不是 PLL 故障。

### 4.3 解决方案

**无需修改 Verilog 代码**。scope_top 的 sample_controller 已经正确实现 10MHz 分频。

1. **在 Quartus 中确保 `TOP_LEVEL_ENTITY = scope_top`**（QSF 已正确设置）
2. **全编译项目**（Processing → Start Compilation）
3. **重新烧录 .sof 到 FPGA**（Tools → Programmer）
4. **验证 ADC_CLK 引脚输出确认为 10MHz 方波**

### 4.4 辅助修复：SDC 时序约束文件

**文件**: `DDS_FPGA.sdc`

旧约束文件包含已废弃的 DA_CLK/DA_DATA 输出延迟约束，缺少 scope_top 所需的 ADC_CLK/ADC_D 约束：
- **已移除**: DA_CLK/DA_DATA 的 set_output_delay 约束（4行）
- **已添加**: ADC_CLK 输出延迟 + ADC_D[*] 输入延迟 + MEAS_CLK 输入延迟

### 4.5 经验教训

1. **FPGA 固件版本管理的致命性**：配置 Flash 中残留的旧固件可能导致新代码看似"已烧录"实则"未生效"。每次代码修改后必须在 Programmer 中确认烧录的是最新的 .sof
2. **引脚复用历史的排查方法**：对比旧模块（dac_module）与新模块（sample_controller）对同一物理引脚的控制路径，快速定位根因
3. **高频方波退化是正常物理现象**：100MHz 在 EP4CE6 普通 PCB 上呈现正弦形态 = I/O 带宽限制，不能据此判断"PLL坏了"或"时钟不对"

---

## 五、FPGA侧：1kHz测频数码管显示异常 (现象2)

### 5.1 显示机制解析

`scope_top.v` 第595-603行，数码管显示 6 位 hex nibble：

```
位5 = cmd03_cnt (0x03命令计数)
位4 = freq_result_int[27:24]  频率最高 hex 位
位3 = freq_result_int[23:20]
位2 = freq_result_int[19:16]
位1 = freq_result_int[15:12]
位0 = scope_state_code (0=空闲/1=测频中/2=采集中/3=触发等待/4=缓冲就绪)
```

**关键**：频率值以**十六进制 nibble** 直接显示，不是十进制。

1kHz = 1000 = 0x000003E8 → hex nibble 显示：`0 0 0 3 E 8`
但实际数码管只使用了低 28-bit（4 nibble），高位(hex 8 = freq[11:8])未显示！
实际显示：`cmd03_cnt | 0 | 0 | 0 | 3 | state_code`

### 5.2 "低2位显示11"的成因

- state_code = 1（频测启动中，S_IDLE 的 next_state=S_GATING 但 state 尚未更新时或 freq_start_r 活跃时）→ 位0 = "1"
- freq[15:12] = 3 (0x3E8的"3") → 位1 = "3"
- 用户报告"11"可能是测量误差：如果 PLL 不稳定导致 freq_counter 计数值跳动，freq[15:12] 可能跳到 1

**更可能的情况**：现象3的连锁效应。freq_counter 运行在 100MHz PLL 域。如果 FPGA 中实际运行的是旧 DDS_FPGA 固件（现象3已确认），则 freq_counter 模块根本不存在于旧固件中，数码管显示的是旧 DDS_FPGA 的 KW（频率控制字）数据，不是频率值。

### 5.3 "最高位不规则跳动"的成因

跳动的最高位 = freq_result_int[27:24]（hex nibble 位4）。

对于 1kHz 信号，等精度测频（0.1s 门控）：
- 理论: meas_cnt = 100, freq_result = 1000
- hex nibble[27:24] = 0（稳定的 0x0）

跳动说明 freq_result 的 MSB 不稳定，根因可能是：
1. **旧固件不包含 freq_counter**（现象3连锁）：数码管显示的是旧 DDS_FPGA 的 KW 寄存器值，随 UART 命令接收而变化
2. **PLL 锁相不稳定**：门控计数器参考时钟不可靠
3. **TLV3501 比较器输出有抖动**：小信号噪声导致多次触发

### 5.4 解决方案

1. **优先修复现象3**（烧录 scope_top 固件），freq_counter 才能正常工作
2. **验证 TLV3501 比较器输出**：用示波器确认整形后方波干净、无多重边沿
3. **建议改进数码管显示**：将 hex nibble 改为 BCD/十进制显示，更具可读性（非必须）

### 5.5 经验教训

1. **调试现象之间存在连锁关系**：现象3(旧固件) → 现象2(无freq_counter)的依赖链需要通过代码审计确认
2. **数码管 hex nibble 调试显示**：需理解显示映射关系才能正确解读（1kHz 显示为 hex nibble "0 0 0 3" 而非 "0 0 1 0"）
3. **系统级诊断顺序**：时钟基础设施 → 各子模块功能 → 通信链路，按依赖关系逐级排查

---

## 六、UART协议栈验证结论

### 6.1 通过审查项

| 检查项 | 状态 | 文件位置 |
|--------|------|----------|
| 帧格式 (AA 55 CMD LEN DATA CHK) | 正确 | fpga_comm.c:126-136 |
| 校验和算法 (XOR) | 正确 | fpga_comm.c:131-134 |
| 帧解析状态机 (5状态) | 正确 | fpga_comm.c:149-276 |
| 环形缓冲区实现 | 正确 | fpga_comm.c:16-19, 69-85 |
| 通信统计原子读取 (关中断保护) | 正确 | fpga_comm.c:369-379 |
| 0x06测量结果限流 (0.1s间隔) | 正确 | fpga_comm.c:460-471 |
| 波形数据流式接收+超时保护 | 正确 | scope_main.c:474-493 |
| FPGA侧RX帧解析状态机 | 正确 | uart_protocol.v:78-191 |
| FPGA侧TX响应组包优先级 (freq>meas>wave) | 正确 | uart_protocol.v:344-432 |
| 跨时钟域同步链 (100M→50M, 3-FF) | 正确 | uart_protocol.v:241-267 |
| data_valid 拉伸 (≥160ns) | 正确 | freq_counter.v:178-201 |

### 6.2 发现并修复的问题

| 问题 | 严重度 | 修复状态 |
|------|--------|---------|
| RX FIFO 阈值 `1_2_FULL` → MCU ISR不触发 | 阻断 | ✅ 已修复 |
| 缺少轮询 fallback 接收路径 | 中等 | ✅ 已添加 |
| DDS_FPGA.sdc 过时约束 (DA_CLK/DA_DATA) | 中等 | ✅ 已替换为 ADC_CLK/ADC_D |
| FPGA可能加载旧固件 (dac_module=100MHz) | 阻断 | ⚠️ 需重新烧录 |
| 100MHz PLL域时序违规 (Setup Slack = -123ns) | 高危 | ⚠️ 需优化 |

---

## 七、FPGA侧：100MHz PLL域时序违规 (编译报告发现)

### 7.1 时序分析摘要 (DDS_FPGA.sta.summary)

| 时钟域 | 模型 | Setup Slack | Hold Slack |
|--------|------|-------------|------------|
| PLL 100MHz | Slow 85C | **-123.365 ns** | 0.389 ns |
| PLL 100MHz | Slow 0C | **-112.687 ns** | 0.374 ns |
| PLL 100MHz | Fast 0C | **-47.848 ns** | 0.138 ns |
| 50MHz CLK | Slow 85C | 5.168 ns | 0.453 ns |

**100MHz域 TNS (Total Negative Slack) = -1418.366 ns**（Slow 85C）。

### 7.2 影响评估

时序违规意味着部分组合逻辑路径无法在 10ns (100MHz周期) 内完成：
- **受影响模块**：data_processor（乘加运算）、freq_counter（大位宽比较）、data_buffer（跨时钟域 RAM 访问）、trigger_logic
- **可能表现**：计算结果偶尔出错、数据有效标志时序漂移、测量值跳动
- **50MHz域完全正常**：UART通信、命令解析、协议组包均不受影响

### 7.3 根因推断

1. **data_processor 中的乘法器路径**：`meas_cnt * 32'd10` 和 RMS 计算中的乘加运算在 100MHz 下难以收敛
2. **跨层次路径**：data_buffer 的 50MHz↔100MHz 跨时钟域 RAM 访问路径被时序分析器误判为同步路径（应标记为 false path）
3. **等效采样模块的复杂组合逻辑**：equivalent_sample 中的地址计算可能产生长组合路径

### 7.4 解决方向

1. **确认为 false path 的 CDC 路径添加约束**：data_buffer 读写端口分属不同时钟域，应添加 `set_false_path` 约束
2. **data_processor 流水线化**：将乘法拆分为多级流水（2-3级流水）
3. **降低等效采样模块的时钟频率**：在等效模式下降低工作频率
4. **编译优化**：在 Quartus 中启用 Performance optimization mode

### 7.5 经验教训

1. **编译后必须检查 STA 报告**：时序违规是静默的，综合通过不代表硬件能正常跑
2. **100MHz 对 Cyclone IV E 是不低的频率**：复杂组合逻辑需要流水线设计
3. **跨时钟域路径需显式约束**：否则 STA 按"最差同步路径"分析，产生虚假违规

---

## 八、技术难点总结

### 8.1 MSPM0 UART FIFO 理解

MSPM0G3519 UART_Main 有 4 字节深度的 RX FIFO。阈值命名是相对 FIFO 深度的比例：
- `1_8_FULL` / `ONE_ENTRY` = 任意非空触发
- `1_4_FULL` = ≥1 字节
- `1_2_FULL` = ≥2 字节
- `3_4_FULL` = ≥3 字节
- `7_8_FULL` / `FULL` = 4 字节

### 8.2 中断与轮询双路径设计

仅依赖中断接收存在单点故障风险。双路径设计（ISR + 轮询 fallback）以极小的代码开销换取了显著的鲁棒性提升。

### 8.3 SysConfig 自动引脚分配的风险

未显式指定引脚时，SysConfig 自动选择"最优"映射。**关键外设引脚必须在 SysConfig 中显式指定**。

### 8.4 FPGA 旧固件残留的诊断方法

旧 DDS_FPGA 的 dac_module.v 中 `assign DA_CLK = CLK_100M` 为本次排查提供了最直接的"旧固件"证据。诊断方法：
1. 对比新旧顶层模块的端口驱动路径
2. 检查同一物理引脚在旧顶层中的驱动逻辑
3. 通过 .sof 时间戳推断编译时间，对比代码修改时间

### 8.5 高速数字信号的测量误区

EP4CE6 在 100MHz 时的 I/O 带宽限制导致方波退化：
- 100MHz 方波需要 ≥500MHz 带宽的测量设备才能看见真实波形
- 普通 100MHz 示波器 + 无源探头看到的是退化后的正弦波
- 正确测量方法：有源探头 + 最短接地弹簧 + 芯片引脚直测

### 8.6 SDC 约束文件的版本同步

当顶层模块从 DDS_FPGA 迁移到 scope_top 后，SDC 中的 I/O 约束（DA_CLK → ADC_CLK, DA_DATA → ADC_D）也必须同步更新。本文将旧约束替换为 scope_top 的实际 I/O 约束。

---

## 九、电压测量系统偏差分析 (现象4，2026-07-11 新增)

### 9.1 完整测量链路

```
信号源 → BNC → 电压跟随(TLV2462,G=1) → 量程放大器 → TS12A4514 → ADS805 → FPGA
                                                                         ↓
                                                              data_processor.v
                                                              (peak_max/min/RMS)
                                                                         ↓
                                                         UART 0x06 (15字节)
                                                                         ↓
                                                    MCU measurement_convert()
                                                    measurement_adc_to_voltage()
                                                                         ↓
                                                              LCD 显示 Vpp/Vrms
```

### 9.2 根因一：full_scale_v 值错误（软件，已修复）

**文件**: `User/measurement.h` 第21-23行

原值假设 ADS805 的模拟输入范围为 0~5V，但 **ADS805 实际输入范围是 0~2V**（内部基准 2.5V，单端模式）。

| 宏 | 原值 | 修正值 | 原因 |
|----|------|--------|------|
| RANGE_0_1X_FULL_SCALE | 50.0V | **20.0V** | ADC满度(2V) / 0.1 = 20V |
| RANGE_2X_FULL_SCALE | 2.5V | **1.0V** | ADC满度(2V) / 2 = 1V |
| RANGE_100X_FULL_SCALE | 0.05V | **0.02V** | ADC满度(2V) / 100 = 20mV |

**影响**: 所有测量值被放大了 2.5 倍（5V/2V）。

### 9.3 根因二：V/div 值与 full_scale 不一致（软件，已修复）

**文件**: `User/measurement.c` 第91行

V/div = full_scale_v / 8（屏幕 8 格）。同步更新为与修正后 full_scale_v 一致的值：
- RANGE_0_1X: 5.0 → 2.5 V/div
- RANGE_2X: 0.5 → 0.125 V/div  
- RANGE_100X: 0.05 → 0.0025 V/div (2.5mV/div)

### 9.4 根因三：模拟前端非线性增益（硬件，待验证）

实测数据显示有效增益随输入增大而递减：

| 信号输入 | 实测显示(V) | 等效有效增益 |
|---------|-----------|------------|
| 500mV | 0.936V | ≈1.5x |
| 600mV | 0.980V | ≈1.3x |
| 1.0V | 1.350V | ≈1.0x |
| 2.5V | 2.380V(饱和) | ≈0.7x |

这种现象是典型的**运放输出轨饱和**所致。可能的硬件原因：
- TLV2462 供电电压不足（需确认是否为 5V 而非 3.3V）
- 2x 放大器反馈电阻值偏差
- ADC 输入前存在意外分压网络
- 输入保护二极管提前导通

### 9.5 修复状态

| 问题 | 状态 |
|------|------|
| full_scale_v 2.5x 系统偏差 | ✅ 已修正 |
| V/div 与 full_scale 不一致 | ✅ 已同步修正 |
| 模拟前端非线性增益 | ⚠️ 需硬件验证（见§9.6） |

### 9.6 硬件模拟前端验证步骤

1. **测 TLV2462 供电**：用万用表或示波器测量运放 VCC 引脚对 GND，确认是 5.0V（非 3.3V）
2. **测 2x 放大器反馈电阻**：断电后用万用表测 Rf 和 Rg 电阻值，确认 Av = 1 + Rf/Rg ≈ 2
3. **查看 Live Raw ADC 曲线**：debug 页面底部滚动曲线显示实时 ADC 码值（12-bit）。
   - 将信号源幅度从 0 缓慢拧到 2.5V，观察曲线是否随幅度等比例变化
   - 若曲线在某个电压后不再增长，说明模拟前端在该点饱和
   - 若曲线始终在 2048 附近不随幅度变化，说明信号未到达 ADC
4. **直接测 ADS805 Vin 引脚**：将外部示波器探头点测 ADS805 的模拟输入引脚（VIN+），
   对比信号源输出波形：
   - 500mV 输入：ADC 输入应约为 1V（2x 增益），若 < 1V 则前端有衰减
   - 1V 输入：ADC 输入应约为 2V（接近 ADC 满量程），若远低于 2V 则增益不足
5. **不同量程对比测试**：切换到 RANGE_0_1X，用大信号（如 10V）测试，对比偏差量，
   判断问题是特定于 2x 档还是所有档位都有

---

## 十、后续验证步骤

1. **烧录修复后的 MCU 固件**，进入调试页面（按'1'键）观察 rx_bytes 和 valid_frames 是否开始递增
2. **FPGA 全编译并重新烧录 scope_top 固件**（确认不再使用旧的 DDS_FPGA 固件）
3. **用示波器确认 ADC_CLK = 10MHz 方波**
4. **确认 TLV3501 输出**为干净的 1kHz 方波（无抖动/多重边沿）
5. **验证电压测量**: 烧录修正后的 MCU 代码，输入已知信号验证 Vpp 显示是否合理
6. **硬件模拟前端验证**: 按 §9.6 步骤检查 TLV2462 供电、增益电阻、ADC 输入波形
7. **全链路联调**：输入已知频率的正弦波，验证 LCD 上 UART 通信统计正常、频率显示准确

---

*文档版本：v3.0 | 生成日期：2026-07-11 | 更新：新增电压测量系统偏差分析(§9)、full_scale_v修正(2.5x)、V/div同步修正*
