# MSPM0G3519 核心板 AI 解读

源文件：`核心板MSPM0G3519_V1_2.pdf`

版本说明：文件名包含 `V1_2`，但原理图图框标题标注为 `MSPMG3519_Core V2.0`。后续引用版本时优先回看源 PDF 图框或实物丝印确认。

用途：下次让 AI 处理这个核心板相关问题时，优先读取本文件。只有需要核对原理图细节、封装、器件位号位置或不确定网络时，再打开源 PDF。

## 板卡概览

核心板主控为 `MSPM0G3519SPNR`，板上集成：

- USB Type-C 供电/USB 数据口
- CH340X USB 转串口
- DAP-Link-V2 接口
- 5V 转 3V3 DC-DC
- MSPM0G3519 主控及双 2x18 Header
- ICM-45686 IMU，独立 `3V3_imu` 供电
- 1.69 寸 TFT/OLED 类显示接口
- 复位键、用户键、两颗普通 LED、SK6812MINI RGB
- SWD/UART 调试口
- 4x4 键盘接口

## 电源

- USB-C `VBUS` 提供 `5V`。
- Type-C 的 `CC1`、`CC2` 通过 `5.1K` 下拉到 GND，表现为受电设备。
- `D1` 是 5V TVS。
- `U2` 是 5V 到 3V3 的 DC-DC，外围包括：
  - `U6`：1uH 电感
  - `C3`：4.7uF 输入电容
  - `C7`：120pF
  - `C10`：10uF
  - `C12`：0.1uF
  - `R12`：450K，`R13`：100K 反馈分压
- `3V3` 给 MCU、普通 IO、显示、RGB 等供电。
- `A5V` 是模拟 5V 轨，由 `5V` 经 `U3 600Ω/100M` 类磁珠/阻抗件得到。
- `A3V3` 是模拟 3.3V 轨：
  - 一路由 `A5V` 经 `U4 ADP150AUJZ-3.3-R7` 输出，并连接 `VREF+`。
  - 另一路和 `3V3` 之间有 `U7 600Ω/100M` 类磁珠/阻抗件，属于模拟电源配置/滤波路径。
- `LED4` 是电源指示灯，`R11 5.6K` 串到 `3V3`。

## USB、串口、下载

### Type-C

- `USBC1` 为 TYPE-C-31-M-12。
- `VBUS` 接 `5V`。
- `D+`、`D-` 接 CH340X。
- `CC1`、`CC2` 分别通过 `R6/R7 5.1K` 下拉。

### CH340X UART

- `U1` 是 CH340X。
- USB 侧：`UD+`、`UD-` 接 Type-C 的 `D+`、`D-`。
- 串口侧：
  - `UART0_TX` 经过 `R4 22Ω`
  - `UART0_RX` 经过 `R5 22Ω`
- `NRST` 通过 `R1 1K` 与 CH340X 控制脚相关联，用于复位/下载控制。
- 板上测试点：`T1 TX`、`T2 RX`。

### DAP-Link

`L1 DAP-Link-V2` 接口引出：

| Pin | Signal |
|---:|---|
| 1 | L-5V |
| 2 | 3V3 |
| 3 | D+ |
| 4 | D- |
| 5 | UART0_RX |
| 6 | UART0_TX |
| 7 | SWCLK |
| 8 | SWDIO |
| 9 | GND |

`R8 0Ω` 用于 `5V` 与 `L-5V` 之间的连接配置。

## MCU 关键引脚映射

主控：`U8 MSPM0G3519SPNR`

### 电源和基础控制

| Signal | MCU pin | 说明 |
|---|---:|---|
| NRST | 6 | 复位 |
| VCORE | 80 | 核心电源电容节点 |
| VDD | 8, 49 | 3V3 |
| VSS | 9, 48 | GND |
| BOOT | PA18 / pin 55 | Boot 按键/启动模式 |
| SWDIO | PA19 / pin 56 | SWD 数据 |
| SWCLK | PA20 / pin 57 | SWD 时钟 |
| VREF- | PA21 / pin 61 | 模拟参考负端 |
| VREF+ | PA23 / pin 72 | 模拟参考正端 |

### 固定板载外设映射

| 外设/网络 | MCU 引脚 |
|---|---|
| UART0_TX | PA10 / pin 28 |
| UART0_RX | PA11 / pin 29 |
| LED1 | PA14 / pin 43 |
| LED2 | PA17 / pin 54 |
| RGB DIN | PA29 / pin 4 |
| OLED-BLK | PA30 / pin 5 |
| OLED-D1 | PB2 / pin 18 |
| OLED-CLK | PB3 / pin 19 |
| OLED-RES | PB23 / pin 70 |
| OLED-DC | PC8 / pin 65 |
| OLED-CS | PC9 / pin 66 |
| SPI1_CS1 | PB12 / pin 36 |
| SPI1_MISO | PB14 / pin 38 |
| SPI1_MOSI | PB15 / pin 39 |
| SPI1_SCK | PB16 / pin 40 |
| IMU_INT1 | PB22 / pin 69 |
| IMU_INT2 | PB28 / pin 24 |
| Key H1 | PB6 / pin 30 |
| Key H2 | PB7 / pin 31 |
| Key H3 | PB8 / pin 32 |
| Key H4 | PB9 / pin 33 |
| Key V1 | PB20 / pin 67 |
| Key V2 | PB24 / pin 71 |
| Key V3 | PB25 / pin 75 |
| Key V4 | PB27 / pin 77 |

### MCU 端口引脚表

| Port | 引脚 |
|---|---|
| PA | PA0 pin1, PA1 pin2, PA2 pin10, PA3 pin11, PA4 pin12, PA5 pin13, PA6 pin14, PA7 pin17, PA8 pin22, PA9 pin23, PA10 pin28, PA11 pin29, PA12 pin41, PA13 pin42, PA14 pin43, PA15 pin44, PA16 pin45, PA17 pin54, PA18 pin55, PA19 pin56, PA20 pin57, PA21 pin61, PA22 pin62, PA23 pin72, PA24 pin73, PA25 pin74, PA26 pin78, PA27 pin79, PA28 pin3, PA29 pin4, PA30 pin5, PA31 pin7 |
| PB | PB0 pin15, PB1 pin16, PB2 pin18, PB3 pin19, PB4 pin20, PB5 pin21, PB6 pin30, PB7 pin31, PB8 pin32, PB9 pin33, PB10 pin34, PB11 pin35, PB12 pin36, PB13 pin37, PB14 pin38, PB15 pin39, PB16 pin40, PB17 pin58, PB18 pin59, PB19 pin60, PB20 pin67, PB21 pin68, PB22 pin69, PB23 pin70, PB24 pin71, PB25 pin75, PB26 pin76, PB27 pin77, PB28 pin24, PB29 pin25, PB30 pin26, PB31 pin27 |
| PC | PC0 pin46, PC1 pin47, PC2 pin50, PC3 pin51, PC4 pin52, PC5 pin53, PC6 pin63, PC7 pin64, PC8 pin65, PC9 pin66 |

## 核心板 Header

### J1 Pin HDR2X18

| Pin | Signal | Pin | Signal |
|---:|---|---:|---|
| 1 | SWDIO | 2 | GND |
| 3 | SWCLK | 4 | 5V |
| 5 | PA12 | 6 | 3V3 |
| 7 | PA13 | 8 | NRST |
| 9 | PB10 | 10 | BOOT |
| 11 | PB11 | 12 | PB4 |
| 13 | PB16 | 14 | PB5 |
| 15 | PB15 | 16 | PB0 |
| 17 | PB14 | 18 | PB1 |
| 19 | PB13 | 20 | PA1 |
| 21 | PA7 | 22 | PA0 |
| 23 | PA8 | 24 | PA15 |
| 25 | PA9 | 26 | PB26 |
| 27 | PA12 | 28 | PB28 |
| 29 | PA13 | 30 | PB29 |
| 31 | PA16 | 32 | PB30 |
| 33 | PA22 | 34 | PC6 |
| 35 | PB22 | 36 | PC7 |

注：J1 上 `PA12`、`PA13` 在图中出现两组，使用前如涉及硬件改线应回源 PDF 或 PCB 再核对。

### J2 Pin HDR2X18

| Pin | Signal | Pin | Signal |
|---:|---|---:|---|
| 1 | PB3 | 2 | PA16 |
| 3 | PB2 | 4 | PA22 |
| 5 | PC8 | 6 | PC2 |
| 7 | PC9 | 8 | PC3 |
| 9 | PB23 | 10 | PC4 |
| 11 | PB6 | 12 | PC5 |
| 13 | PB7 | 14 | PC0 |
| 15 | PB8 | 16 | PC1 |
| 17 | PB9 | 18 | PA28 |
| 19 | PB20 | 20 | PA31 |
| 21 | PB24 | 22 | PA27 |
| 23 | PB25 | 24 | PA26 |
| 25 | PB27 | 26 | PA25 |
| 27 | PA14 | 28 | PA24 |
| 29 | PA17 | 30 | PB17 |
| 31 | A3V3 | 32 | PB18 |
| 33 | A5V | 34 | PB19 |
| 35 | GND | 36 | PB21 |

## 板载外设

### IMU

- `U10`：ICM-45686。
- 通过 SPI1 连接 MCU：
  - `SPI1_MISO`
  - `SPI1_MOSI`
  - `SPI1_SCK`
  - `SPI1_CS1`
- 中断：
  - `IMU_INT1`
  - `IMU_INT2`
- `U9` 是 IMU 独立 LDO，输入 `5V`，输出 `3V3_imu`。
- `U9` 输入前的 `R18` 标注为 `NC/0Ω`，实际 IMU 供电是否接通需结合 BOM/实物贴装确认。
- IMU 周边若干电容标为 `NC/10uF`、`NC/0.1uF`、`NC/10nF`，实际是否贴装需要看 BOM/实物。

### 显示接口 U5

标注为 `1.69寸TFT显示屏`。

| Pin | Signal |
|---:|---|
| 1 | GND |
| 2 | VCC / 3V3 |
| 3 | OLED-CLK |
| 4 | OLED-D1 |
| 5 | OLED-RES |
| 6 | OLED-DC |
| 7 | OLED-CS |
| 8 | OLED-BLK |

### LED、按键、RGB

- `K1`：NRST 复位键，`R2 47K` 上拉到 3V3，`C1 0.01uF` 到 GND。
- `K2`：用户键，网络 `PB31`，按下接 GND。
- `LED1`：`PA14`，串 `R9 5.6K` 到 `3V3`。
- `LED2`：`PA17`，串 `R10 5.6K` 到 `3V3`。
- `LED3`：SK6812MINI-ER，`DIN` 接 `PA29`，供电 `3V3`。

### 调试口 J3

| Pin | Signal |
|---:|---|
| 1 | 5V |
| 2 | 3V3 |
| 3 | UART0_RX |
| 4 | UART0_TX |
| 5 | SWCLK |
| 6 | SWDIO |
| 7 | GND |

### 4x4 键盘接口 J4

| Pin | Signal |
|---:|---|
| 1 | H1 |
| 2 | H2 |
| 3 | H3 |
| 4 | H4 |
| 5 | V1 |
| 6 | V2 |
| 7 | V3 |
| 8 | V4 |

## 使用建议

- 需要写固件时，优先从“固定板载外设映射”和“Header”两节找 GPIO。
- 需要和底板配合时，用网络名关联，例如底板 `OLED-CLK` 对应本核心板 `PB3`，底板 `H1` 对应本核心板 `PB6`。
- 涉及上电、跳线、贴装选项、NC 器件时，必须再核对 PDF/BOM/实物。
