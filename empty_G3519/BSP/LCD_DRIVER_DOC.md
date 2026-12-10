# 示波器系统联调指南 — 引脚分配 & 硬件连接 & 验证清单

> 文档版本：v1.0 | 日期：2026-07-06

---

## 一、引脚分配总览

### 1.1 FPGA (EP4CE6F17C8) ↔ 模拟前端

| FPGA 引脚 | 信号名 | 方向 | 连接目标 | 引脚号 | 说明 |
|-----------|--------|------|----------|--------|------|
| N3 | MEAS_CLK | I | TLV3501 OUT | — | 测频方波信号 |
| A8 | ADC_D[0] | I | ADS805 D0 | — | ADC 数据线 bit0 |
| A9 | ADC_D[1] | I | ADS805 D1 | — | bit1 |
| B9 | ADC_D[2] | I | ADS805 D2 | — | bit2 |
| A11 | ADC_D[3] | I | ADS805 D3 | — | bit3 |
| B11 | ADC_D[4] | I | ADS805 D4 | — | bit4 |
| A12 | ADC_D[5] | I | ADS805 D5 | — | bit5 |
| B12 | ADC_D[6] | I | ADS805 D6 | — | bit6 |
| A13 | ADC_D[7] | I | ADS805 D7 | — | bit7 |
| B13 | ADC_D[8] | I | ADS805 D8 | — | bit8 |
| A14 | ADC_D[9] | I | ADS805 D9 | — | bit9 |
| B14 | ADC_D[10] | I | ADS805 D10 | — | bit10 |
| A15 | ADC_D[11] | I | ADS805 D11 | — | bit11 |
| A7 | ADC_CLK | O | ADS805 CLK | — | 采样时钟 |

### 1.2 FPGA ↔ MCU (UART 通信)

| FPGA 引脚 | 信号名 | 方向 | MCU 引脚 | 说明 |
|-----------|--------|------|----------|------|
| T13 | UART_RX | I | PA0 (UART0 TX) | MCU→FPGA |
| R13 | UART_TX | O | PA1 (UART0 RX) | FPGA→MCU |

**UART 参数**：115200 bps, 8N1, 3.3V LVTTL

**接线方式**：
- FPGA_T13 ← MCU_PA0 (MCU TX → FPGA RX)
- FPGA_R13 → MCU_PA1 (FPGA TX → MCU RX)
- 共地：FPGA GND ←→ MCU GND

### 1.3 MCU (MSPM0G3519) ↔ LCD (SSD1963)

| MCU 引脚 | LCD 模块引脚 | 功能 |
|----------|-------------|------|
| PB4 | DB0 (D0) | 数据线 bit0 |
| PB5 | DB1 (D1) | 数据线 bit1 |
| PB10 | DB2 (D2) | 数据线 bit2 |
| PB11 | DB3 (D3) | 数据线 bit3 |
| PB14 | DB4 (D4) | 数据线 bit4 |
| PB15 | DB5 (D5) | 数据线 bit5 |
| PB16 | DB6 (D6) | 数据线 bit6 |
| PB17 | DB7 (D7) | 数据线 bit7 |
| PC8 | RS | 数据/命令选择 |
| PC9 | CS (NCE) | 片选（低有效） |
| PB23 | RST | 复位 |
| PC5 | WR | 写信号 |
| PC4 | RD | 读信号（接 VCC） |

### 1.4 MCU 键盘 (4×4 矩阵)

| MCU 引脚 | 键盘功能 |
|----------|----------|
| PB6 | 行扫描 H1 |
| PB7 | 行扫描 H2 |
| PB8 | 行扫描 H3 |
| PB9 | 行扫描 H4 |
| PB20 | 列读取 V1 |
| PB24 | 列读取 V2 |
| PB25 | 列读取 V3 |
| PB27 | 列读取 V4 |

---

## 二、模拟前端电路连接

### 2.1 ADS805 ADC 接线

```
ADS805 引脚         → 目标
─────────────────────────────────
D0~D11 (12根)      → FPGA ADC_D[0]~ADC_D[11]
CLK                 → FPGA ADC_CLK (R5)
OTR                 → FPGA ADC_OTR (K8)
VREF (可选)         → 2.5V 基准 (内部或外部)
AVDD                → +5V 模拟电源
DRVDD               → +3.3V 数字 IO 电源
AGND, DGND          → GND
```

### 2.2 TLV3501 比较器接线（测频）

```
信号路径: 待测信号 → 电压跟随器 → 2x 放大 → TLV3501 → FPGA MEAS_CLK

TLV3501 引脚        → 目标
─────────────────────────────────
IN+                  ← 放大后信号
IN-                  ← 参考电压 (约 2.5V, 电阻分压)
V+                   ← +5V
V-                   → GND
OUT                  → FPGA MEAS_CLK (N3) [串联 100Ω 电阻]
```

---

## 三、项目构建集成步骤

### 3.1 Quartus (FPGA)

1. 打开工程 `empty_FPGA/DDS_FPGA.qpf`
2. 确认 `.qsf` 已更新（TOP_LEVEL_ENTITY = scope_top，文件列表包含新模块）
3. 在 Quartus IP Catalog 中确认 `pll_160m` IP 核已存在并重新生成（如需要）
4. `Processing → Start Compilation` 全编译
5. 检查时序报告（`output_files/DDS_FPGA.sta.rpt`），确认无 setup/hold 违例
6. 通过 USB Blaster 下载 `.sof` 文件到 FPGA

### 3.2 Keil (MCU)

1. 打开工程 `empty_G3519/Project/Button_OLED.uvprojx`
2. 工程已包含全部源文件：
   - BSP 组：`scope_main.c`、`scope_ui.c`、`scope_keyboard.c`、`scope_auto.c`、`lcd_tft.c` 等
   - User 组：`main.c`、`fpga_comm.c`、`measurement.c`、`ti_msp_dl_config.c` 等
   - 已移除 `scope_input.c`（测试用模拟数据源已删除，系统默认使用 FPGA 实时数据）
3. 编译下载

### 3.3 数据流说明

系统默认使用 FPGA 实时数据流（无编译开关，数据源完全依赖 FPGA）：
- **波形**：主循环每 ~50ms 请求 400 点 → FPGA 回传 → `on_fpga_wave_point` 回调填充 `g_data.samples[]` → UI 增量刷新
- **测量**：FPGA 自动上报 → `measurement_convert()` 转换 → 刷新顶部栏 + 测量面板
- **键盘调节**：量程/时基/触发变化时同步下发 FPGA 配置命令（`fpga_comm_start_sample` / `fpga_comm_set_trigger_level`）

> 注意：FPGA 硬件未联调前，屏幕将无波形显示。

---

## 四、系统调试验证清单

### 4.1 上电自检

| 检查项 | 预期结果 | 通过标准 |
|--------|----------|----------|
| MCU LED_L1 亮 | 系统初始化完成 | 上电 1 秒内亮起 |
| MCU LED_L2 亮 | 键盘初始化完成 | scope_main() 执行后亮起 |
| MCU LED_L3 亮 | UI 初始化完成 | 图标网格显示后亮起 |
| LCD 显示网格 | 800×480 黑色背景 + 10×8 灰色网格 | 网格线清晰、中心十字可见 |
| LCD 显示底部菜单 | 5 个菜单项 (AUTO/Range/Wave/Time/RunStop) | Range 项高亮(黄色边框) |

### 4.2 UART 通信验证

| 检查项 | 测试方法 | 通过标准 |
|--------|----------|----------|
| FPGA UART RX | MCU 发送 `AA 55 06 00 36` → 测 FPGA RX 引脚波形 | 可捕获正确 UART 帧 |
| FPGA UART TX | FPGA 回发 `BB 55 06 0F ... CHK` → 测 FPGA TX 引脚波形 | 帧头 BB 55 正确 |
| MCU 帧解析 | MCU fpga_comm_poll() 能解析响应帧 | `fpga_comm_is_connected()` 返回 1 |
| 数码管显示 | FPGA 数码管位5 显示 UART 字节计数增加 | 数字滚动 |

### 4.3 频率测量

| 测试信号 | 门控 | 预期精度 | 通过标准 |
|----------|------|----------|----------|
| 1 Hz 方波 | 1s | ±1 Hz | 显示 1 Hz |
| 1 kHz 方波 | 0.1s | ±1 Hz | 显示 1000±1 Hz |
| 100 kHz 方波 | 0.1s | ±1 Hz | 显示 100000±1 Hz |
| 1 MHz 方波 | 0.1s | ±1 Hz | 显示 1000000±1 Hz |
| 0.1 Hz 方波 | 1s | ±1 Hz | 显示 0 Hz (下限, 视为 0) |

### 4.4 ADC 采样验证

| 检查项 | 测试方法 | 通过标准 |
|--------|----------|----------|
| ADC_CLK 输出 | 示波器测 ADC_CLK 引脚 | 方波，频率=目标采样率 |
| ADC 数据读取 | 输入已知 DC 电压 (如 2.5V) | ADC 值 ≈ 2048±5 |
| 溢出检测 | 输入 >5V 信号 | ADC_OTR 拉高 |

### 4.5 波形显示 (示波器模式)

| 测试信号 | 量程 | 预期波形 | 通过标准 |
|----------|------|----------|----------|
| 1 kHz 正弦 3Vpp | 0.1x | 正弦波, 2-4 周期 | 波形稳定无明显抖动 |
| 1 kHz 方波 3Vpp | 0.1x | 方波, 上升沿清晰 | 过冲<10% |
| 50 kHz 正弦 50mVpp | 100x | 正弦波, 放大显示 | SNR>20dB |
| 10 Hz 正弦 1Vpp | 2x | 正弦波, 多周期 | 低频不丢点 |

### 4.6 键盘交互

| 按键 | 预期行为 | 通过标准 |
|------|----------|----------|
| 上/下 (8/2) | 菜单项高亮循环移动 | 5 次循环回原位 |
| 左/右 (4/6) | Range/Wave/Time 值切换 | 循环切换所有选项 |
| OK (5) | AUTO→执行自动设置; RunStop→切换运行/暂停 | 状态变化+UI 刷新 |
| 0 (AUTO) | 自动设置 | 量程/时基自适应变化 |
| x (RunStop) | 切换运行/暂停 | 波形停止刷新/恢复刷新 |

### 4.7 性能指标

| 指标 | 目标值 | 测试方法 | 通过标准 |
|------|--------|----------|----------|
| 波形刷新率 | ≥15 fps | 帧计数器/秒 | 视觉流畅无明显卡顿 |
| UI 响应延迟 | ≤100 ms | 按键→UI 变化延时 | <100 ms |
| UART 响应延迟 | ≤200 ms | 命令→响应间隔 | <200 ms |
| 测频精度 @1MHz | ±1 Hz | 等精度法理论值 | 实测 <±2 Hz |
| ADC 有效位数 | ≥10 bit | 信号源+Vpp分析 | ENOB ≥ 10 |

---

## 五、常见问题排查

| 症状 | 可能原因 | 排查步骤 |
|------|----------|----------|
| LCD 无显示 | 背光未开 / 初始化失败 | 检查 PB4~PB17 数据线连接; 检查复位时序 |
| 键盘无响应 | 行/列引脚冲突 | 确认 PB6~PB9 为输出高, PB20/24/25/27 为上拉输入 |
| UART 无数据 | TX/RX 交叉接反 | FPGA_T13←MCU_PA0, FPGA_R13→MCU_PA1 |
| 频率显示 0 | TLV3501 无输出 | 检查比较器电源和参考电压 |
| ADC 全 0 | ADC_CLK 未生成 | 检查 sample_controller 状态机是否正确启动 |
| 波形乱码 | 量程/ADC 换算错误 | 检查 measurement_adc_to_voltage() 换算系数 |
| 波形不触发 | 触发电平不当 | 按 AUTO 自动设置, 或调整 trig_level |
