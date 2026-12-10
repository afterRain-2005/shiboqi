# 示波器代码审查报告 (critic_2)

> 审查日期: 2026-07-13
> 审查范围: BSP/scope_main.c, BSP/scope_ui.c, BSP/scope_keyboard.c, User/fpga_comm.c, User/adc_scope.c, User/measurement.c, BSP/scope_auto.c, BSP/Keyboard.c 等
> 审查原则: 未阅读 critic.md，独立分析当前代码

---

## 一、显示类问题

### 1.1 【已修复·无需处理】电压刻度 2mV 档全部显示 0.0
- 位置: `BSP/scope_ui.c:193-210`
- 状态: C-3 修复已加智能单位切换 (V / mV)
- 判断依据: 见 `/* C-3 修复: 智能单位切换, 2mV 档用 mV 显示避免 %.1f 全部显示 0.0 */`

### 1.2 【已修复·无需处理】时间刻度快时基全部显示 "0m"
- 位置: `BSP/scope_ui.c:235-254`
- 状态: C-2 修复已加智能单位切换 (ns / µs / ms)
- 判断依据: 见 `/* C-2 修复: 智能单位切换, 避免快时基档位全部显示 "0m" */`

### 1.3 【无问题】snprintf 缓冲区容量
- `scope_ui_draw_voltage_scale` 用 `char buf[12]`，最长输出 "+1.0" / "+4.0" / "+8m"，安全
- `scope_ui_draw_measure_panel` 用 `char buf[24]`，最长 "Vpp: 99.999V" 11 字符，安全
- `scope_ui_draw_top_bar` 用 `char buf[40]`，最长 "Vpp: 99.99V" 11 字符，安全
- 判断依据: 逐函数核对 `buf` 容量与最长可能输出

---

## 二、逻辑/算法类问题

### 2.1 【P0·BUG】`eq_buffer_accumulate` 在 `pts_per_period == 1` 时坍缩到单一 bin
- 位置: `User/adc_scope.c:399`
- 代码:
  ```c
  int bin = (i * EQ_PHASE_BINS / pts_per_period + frame_offset) % EQ_PHASE_BINS;
  ```
- 物理推导:
  - `pts_per_period = T_sig_ns / T_sample_ns = 1` 时（极高频信号，`T_sig_ns ≈ T_sample_ns ≈ 4438ns`，对应 ~225kHz 以上）
  - 公式化为 `bin = (i * 400 + frame_offset) % 400 = frame_offset`（对所有 i 恒成立）
  - 一帧 400 点全部累积到 `bin = frame_offset` 单一 bin
- 后果:
  - 又有 `s_eq_total_frames` 被 `EQ_MAX_FRAMES = 20` 截断（`adc_scope.c:851`）
  - 实际只填 20 个 bin，剩下 380 个 bin 在 `eq_buffer_rebuild`（`adc_scope.c:418`）被填成 2048
  - 屏幕显示"基本是直线 + 20 个尖刺"
- 判断依据: 不变式 `i * 400 % 400 == 0` 成立；`EQ_MAX_FRAMES` 上限（`adc_scope.c:851`）独立于 `pts_per_period`
- 修复方向（仅描述，未改）:
  - 方案 A: 去掉 `EQ_MAX_FRAMES` 上限，让 `s_eq_total_frames = EQ_PHASE_BINS / pts_per_period = 400`
  - 方案 B: 在 `pts_per_period == 1` 分支把 `frame_offset` 步进缩小为 1（每帧填 1 个 bin）
  - 方案 C: 改用 TIMG12 硬件精确延时，跳过软件相位计算

### 2.2 【P2·逻辑不一致】周期由两条路径计算
- 位置 A: `BSP/scope_main.c:184`
  ```c
  g_measure.period = (filtered > 0) ? (1000.0f / (float)filtered) : 0.0f;
  ```
  从频率反推 (ms)
- 位置 B: `User/measurement.c:44`
  ```c
  m->period = (fr->period_ns > 0) ? ((float)fr->period_ns / 1000000.0f) : 0.0f;
  ```
  从 `period_ns` 转换 (ms)
- 后果: 二者谁后跑谁覆盖，频率/周期会有微小不一致（FPGA 内部分频精度差异）
- 判断依据: 两处都对 `m->period` 赋值，调用顺序不定
- 修复方向: 选其中一个作为唯一来源，注释清楚；建议统一从 `period_ns` 来（FPGA 直接测的更准）

### 2.3 【P3·死代码】`freq_median` 内部 `tmp[FREQ_FILTER_SIZE]` 重复拷贝
- 位置: `BSP/scope_main.c:142-152` `freq_median` 内 `uint32_t tmp[5]` 拷贝入参到 `tmp`
- 实际情况: `BSP/scope_main.c:176-180` `on_fpga_freq` 已把数据拷到自己的 `tmp` 数组再传入
- 影响: 浪费 20B 栈，无功能影响
- 修复方向: `freq_median` 改用 `arr` 直接排序，去掉本地 `tmp`

### 2.4 【P3·未使用参数】`scope_auto_set` 的 `data` 参数未读取
- 位置: `BSP/scope_auto.c:121`
- 现状: 函数接收 `const scope_data_t *data`，但函数体内无 `data->xxx` 引用
- 影响: 调用方传 `&g_data` 是冗余，API 误导
- 修复方向: 删掉 `data` 参数，更新头文件 `scope_auto.h` 与所有调用方

---

## 三、并发/资源类问题

### 3.1 【P1·BUG】`enter_realtime_mode` 不重置 `s_frame_ready`
- 位置: `User/adc_scope.c:498-538`
- 现状: 进入 real-time 模式后 `s_frame_ready` 若残留 `1`，主循环会立即把旧 buffer 视为新帧并绘制
- 判断依据: `enter_realtime_mode` 函数体内无 `s_frame_ready = 0`
- 修复方向: 在 `enter_realtime_mode` 末尾加:
  ```c
  s_frame_ready = 0;
  s_frame_running = 0;
  ```

### 3.2 【P1·BUG】`on_fpga_error` 回调丢弃错误码
- 位置: `User/fpga_comm.c:228-232`（`BSP/scope_main.c:228-232` 注册的回调）
- 现状: 回调收到 `error_code` 但仅 `(void)error_code;` 丢弃
- 影响: 通信异常（CHKSUM 失败、解析错误）时无可见反馈，调试困难
- 修复方向:
  - 累计 `g_chk_failures_total` 计数
  - 在调试页面显示错误统计
  - LED 闪烁指示

### 3.3 【P3·ISR 竞态（已声明可接受）】`fpga_comm.c:80` ISR 读 `rx_tail` 无原子保护
- 位置: `User/fpga_comm.c:80`
- 现状: ISR 中 `if (next != rx_tail)` 直接读主循环写的 `rx_tail`（非 `volatile`）
- 注释已说明: "最坏情况只是当前字节被丢弃(满时), 这是可接受的"
- 判断依据: `fpga_comm.c:18` 注释 + `fpga_comm.c:80` 实际无 `__disable_irq`
- 风险等级: 低（注释已声明可接受）
- 处理: 不修

### 3.4 【P3·栈开销】`scope_ui_draw_waveform` 每次绘制分配 800B 栈
- 位置: `BSP/scope_ui.c:116`
- 现状: `uint16_t cur_y[SCOPE_SAMPLE_COUNT]` 400×2B = 800B，调用频率 ~50ms/次
- 判断依据: 函数体内 `static` 未使用，是栈变量
- 影响: MSPM0G3519 默认栈 4KB 仍能容纳，但与 `s_prev_y`（已经是 `static`）可统一为 `static` 更稳
- 修复方向: 改 `static uint16_t cur_y[SCOPE_SAMPLE_COUNT];`

### 3.5 【P2·诊断耗时】启动 1 秒诊断测试【保留·用户确认不改】
- 位置: `BSP/scope_main.c:559-575`
- 现状: 10 次波形请求 × 800000 循环 ≈ 100ms，总 ~1s 阻塞
- 用户决策: **保留不改**（首次烧录验证 FPGA RX 必要）
- 判断依据: 内层 `for (dly = 0; dly < 800000; dly++)` 约 10ms × 10 = 100ms
- 备注: 注释中 "~200ms" 实际应为 ~10ms，是注释笔误

---

## 四、配置/边界类问题

### 4.1 【P3·默认模式】上电默认 MCU-ADC 模式
- 位置: `BSP/scope_main.c:88`
- 现状: `g_scope_mode = 1` (MCU-ADC)，但首帧 `g_measure.freq == 0`
- 兜底: `User/adc_scope.c:714` `if (freq_hz == 0) freq_hz = 1000;`
- 影响: 冷启动首帧无频率参考，假设 1kHz 测
- 处理: 不修，行为已可接受

### 4.2 【P3·inline 失效】`Keyboard.c:21` `inline bool readButton` 在 .c 文件
- 位置: `BSP/Keyboard.c:21`
- 现状: C 标准中 .c 文件内 `inline` 函数不强制内联，编译器多半忽略
- 影响: 每次按键扫描多 2-3 cycle，无功能问题
- 修复方向: 移至头文件或去掉 `inline` 关键字

### 4.3 【P3·格式风格】`scope_ui.c:227` `"%.0fm"` 等单位无空格
- 位置: `BSP/scope_ui.c:245/249/253`
- 现状: 显示效果如 `"100m" / "5u" / "500n"`
- 影响: 纯显示偏好，不影响功能
- 处理: 不修

---

## 五、未发现的问题（已自检）

| 项 | 位置 | 结论 |
|---|------|------|
| 帧解析状态机 | `fpga_comm.c:166-287` | ✅ 长度超限、CHKSUM 失败都有兜底 |
| `on_fpga_wave_point` 越界 | `scope_main.c:208-226` | ✅ 不会越界写入 `g_data.samples` |
| 环形缓冲区 head/tail | `fpga_comm.c:16-87` | ✅ 单生产者-单消费者模式安全 |
| `volatile` 用法 | 多处 | ✅ 跨 ISR/主循环变量都标记 |
| `__disable_irq` 32-bit 统计读取 | `fpga_comm.c:390-402` | ✅ 使用正确 |
| 键盘数组边界 | `scope_keyboard.c:49-50` | ✅ `key_idx < 17` 正确 |
| `scope_redraw_by_level` 路径 | `scope_main.c:476-504` | ✅ 各级重画路径完整 |
| `freq_median` 排序 | `scope_main.c:140-153` | ✅ O(n²) 但 n ≤ 5 |
| `eq_buffer_rebuild` 空洞填充 | `adc_scope.c:410-422` | ✅ 填 2048 合理 |
| `s_eq_total_phases` 守卫 | `adc_scope.c:855` | ✅ BUG7 修复后正确赋非零 |
| 模式切换非 FPGA 模式 | `scope_main.c:200` | ✅ C-1 修复已加 `g_scope_mode != 0` 守卫 |
| 范围/时基枚举 | `scope_ui.h:64-87` | ✅ 3 档量程 + 6 档时基符合 PRD |
| 测量值转换 | `measurement.c:13-72` | ✅ `get_full_scale_v` 与 `scope_get_vdiv` 一致 |
| 自动设置算法 | `scope_auto.c:34-108` | ✅ 评分函数无明显漏洞 |
| Build 编译 | `Project/build.log` | ✅ 0 Error, 0 Warning |

---

## 六、核心问题优先级汇总

| 优先级 | 问题编号 | 问题描述 | 位置 |
|--------|---------|---------|------|
| **P0** | 2.1 | eq 采样高频时 380 bin 坍缩为空洞 | `adc_scope.c:399` + `:851` |
| **P1** | 3.1 | `s_frame_ready` 残留导致首帧错乱 | `adc_scope.c:498-538` |
| **P1** | 3.2 | 错误回调未处理，无法定位通信问题 | `scope_main.c:228-232` |
| **P2** | 2.2 | 频率/周期两路来源不一致 | `scope_main.c:184` vs `measurement.c:44` |
| **P3** | 2.3 | `freq_median` 冗余 `tmp` 拷贝 | `scope_main.c:142-152` |
| **P3** | 2.4 | `scope_auto_set` 未使用 `data` 参数 | `scope_auto.c:121` |
| **P3** | 3.4 | `cur_y[]` 应改 static 节省栈 | `scope_ui.c:116` |
| **P3** | 4.2 | `inline` 在 .c 文件失效 | `Keyboard.c:21` |

---

## 七、用户决策记录

- 3.5 启动 1s 诊断测试: **保留不改**（用户确认）
- 1.1 / 1.2 已修复: **无需处理**
- 3.3 ISR 竞态: **已声明可接受，不修**

---

*文档结束 — critic_2 审查完成*
