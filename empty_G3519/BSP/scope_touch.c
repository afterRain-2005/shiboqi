/**
 * @file    scope_touch.c
 * @brief   示波器触控驱动实现 — FT5206 封装 + UI 区域映射 + 测试函数
 *
 * 设计要点 (行动边界保护):
 *   1. 坐标钳位: FT5206 返回的坐标理论上应在 [0,4095] 范围内 (12-bit),
 *      实际屏幕为 800x480, 需要做映射; 此处再做一次保护, 防止 LCD 绘图越界
 *   2. 区域边界: 使用半开区间 [a,b) 判断区域, 避免边界点重复触发
 *   3. 边沿检测: point_num 从 0→>0 视为按下; 从 >0→0 视为松开
 *      同一区域内连续按下只触发一次, 必须松开后才能再次触发
 *   4. 防抖: 移动距离 > 5px 才视为移动事件, 避免手抖误判
 *
 * 与原 XPT2046/GT911 版本差异:
 *   - FT5206 是电容触摸, I2C 接口, 速率比 SPI 慢但更稳定
 *   - FT5206 支持多点触控 (最多 5 点), 本驱动只取首点用于示波器 UI
 *   - FT5206 寄存器为 8-bit 地址 (GT911 为 16-bit)
 *   - FT5206 返回的坐标是 12-bit (0~4095), 需映射到 800x480
 */

#include "scope_touch.h"
#include "scope_ui.h"   /* SCOPE_TOP_BAR_H, SCOPE_BOTTOM_BAR_H 定义在此 */
#include "ft5206.h"
#include "lcd_tft.h"
#include <stdio.h>
#include <string.h>

/* ========== 内部状态 ========== */
static uint8_t  s_initialized = 0;       /* 初始化标志 */
static uint8_t  s_last_pressed = 0;      /* 上一帧是否按下 */
static uint16_t s_last_x = 0;            /* 上次触摸 X */
static uint16_t s_last_y = 0;            /* 上次触摸 Y */
static FT5206_TouchData_t s_touch_data;  /* FT5206 触摸数据缓冲区 */

/* ========== 坐标映射 + 钳位 ==========
 * FT5206 返回 12-bit 坐标 (0~4095), 实际屏幕 800x480
 * 手册未明确坐标范围, 假设 FT5206 配置为 800x480 输出
 * 若实测坐标超出屏幕, 此处做钳位保护
 */
static inline uint16_t clamp_x(uint16_t x)
{
    /* 如果坐标超过 800, 可能是 12-bit 范围, 做映射 */
    if (x >= 4096) x = 4095;
    if (x >= LCD_WIDTH) {
        /* 坐标超过屏幕宽度, 按比例映射 */
        x = (uint32_t)x * (LCD_WIDTH - 1) / 4095;
    }
    return x;
}

static inline uint16_t clamp_y(uint16_t y)
{
    if (y >= 4096) y = 4095;
    if (y >= LCD_HEIGHT) {
        y = (uint32_t)y * (LCD_HEIGHT - 1) / 4095;
    }
    return y;
}

/* ========== 公共 API ========== */

void scope_touch_init(void)
{
    FT5206_Init();
    s_initialized = 1;
    s_last_pressed = 0;
    s_last_x = 0;
    s_last_y = 0;
    memset(&s_touch_data, 0, sizeof(s_touch_data));
}

uint8_t scope_touch_scan(scope_touch_event_t *ev)
{
    if (!s_initialized || ev == NULL) {
        return 0;
    }

    /* FT5206_Scan 内部已做:
     *   - 读取状态寄存器 0x02
     *   - 解析触摸点数 (低 4 位)
     *   - 读取各触摸点 4 字节数据 (Event/X/Y/ID)
     */
    if (FT5206_Scan(&s_touch_data) && s_touch_data.point_num > 0) {
        /* 有触摸 — 取第一个触摸点 */
        uint16_t x = clamp_x(s_touch_data.points[0].x);
        uint16_t y = clamp_y(s_touch_data.points[0].y);

        if (!s_last_pressed) {
            /* 之前无触摸, 现在有 → 按下事件 */
            ev->type = SCOPE_TOUCH_DOWN;
            ev->x = x;
            ev->y = y;
            s_last_pressed = 1;
            s_last_x = x;
            s_last_y = y;
            return 1;
        }

        /* 之前有触摸, 现在也有 → 判断是否移动 */
        int32_t dx = (int32_t)x - (int32_t)s_last_x;
        int32_t dy = (int32_t)y - (int32_t)s_last_y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;

        if (dx > 5 || dy > 5) {
            /* 移动距离 > 5px 视为移动事件 */
            ev->type = SCOPE_TOUCH_MOVE;
            ev->x = x;
            ev->y = y;
            s_last_x = x;
            s_last_y = y;
            return 1;
        }

        /* 同一点, 不产生新事件 (避免重复触发) */
        return 0;
    } else {
        /* 无触摸 */
        if (s_last_pressed) {
            /* 之前有触摸, 现在无 → 松开事件 */
            ev->type = SCOPE_TOUCH_UP;
            ev->x = s_last_x;
            ev->y = s_last_y;
            s_last_pressed = 0;
            return 1;
        }
        return 0;
    }
}

scope_touch_area_t scope_touch_get_area(uint16_t x, uint16_t y)
{
    /* 顶部栏不响应 */
    if (y < SCOPE_TOP_BAR_H) {
        return SCOPE_AREA_NONE;
    }

    /* 底部栏: 按 X 坐标划分 5 个区域 (每 160px) */
    if (y >= (LCD_HEIGHT - SCOPE_BOTTOM_BAR_H)) {
        if (x < 160)  return SCOPE_AREA_AUTO;
        if (x < 320)  return SCOPE_AREA_RANGE;
        if (x < 480)  return SCOPE_AREA_WAVE;
        if (x < 640)  return SCOPE_AREA_TIMEBASE;
        return SCOPE_AREA_RUN_PAUSE;
    }

    /* 波形区暂不响应 (未来可扩展为触发电平调节) */
    return SCOPE_AREA_NONE;
}

/* ========== 触摸测试函数 ========== */
/* 在 LCD 上显示触摸坐标和区域, 验证 FT5206 硬件是否工作
 * 调用此函数后进入死循环, 不返回
 *
 * 显示内容:
 *   - 顶部: "FT5206 Test" 标题
 *   - 第1行: 库版本 (应显示 0x3003, ATK-MD0700 模块标准值)
 *   - 第2行: 状态寄存器实时值 + 触摸点数
 *   - 第3行: 事件类型 + 触摸坐标 (扫描后)
 *   - 第4行: 触摸区域名称
 *   - 底部: 5 个区域分隔线 (与示波器 UI 一致)
 *   - 触摸时: 在触摸位置画一个黄色十字标记
 *
 * 诊断流程 (按此顺序排查):
 *   A. 库版本全 0x00 或全 0xFF
 *      → I2C 通信失败: SCL/SDA 接错、RST 未释放、I2C 地址不对
 *   B. 库版本正确, 但状态寄存器一直 0x00
 *      → 触摸屏未连好 / INT 线断 / FT5206 未进入正常工作模式
 *   C. 状态寄存器有变化 (TD[3:0] > 0), 但坐标不对
 *      → 坐标映射函数 clamp_x/clamp_y 需调整
 *   D. 一切正常, 但示波器主程序仍无反应
 *      → 检查 scope_touch_scan 的边沿检测逻辑
 *
 * 测试步骤:
 *   1. 烧录后复位, LCD 显示黑底 + 标题 + 区域分隔线
 *   2. 观察库版本: 应为 0x3003 (非全 0 或全 F)
 *   3. 用手指点击屏幕各区域
 *   4. 观察状态寄存器: 触摸时 TD[3:0] > 0
 *   5. 观察坐标是否随触摸变化, 区域名称是否正确
 *   6. 若 I2C 通信失败, 检查 SCL/SDA/RST 接线
 */
void scope_touch_test(void)
{
    scope_touch_event_t ev;
    char buf[48];
    uint8_t last_status = 0xFF;
    uint8_t last_point_num = 0xFF;
    uint8_t lib_h = 0, lib_l = 0;
    uint8_t lib_first = 1;

    /* 初始化 LCD (假设 main.c 已调用 LCD_Init) */
    LCD_Clear(COLOR_BLACK);

    /* 画标题 */
    POINT_COLOR = COLOR_YELLOW;
    BACK_COLOR  = COLOR_BLACK;
    LCD_ShowString(260, 10, 280, 32, 32, (uint8_t *)"FT5206 Test");

    /* 画 5 个区域分隔线 (与示波器 UI 一致: 底部栏 y=400~479) */
    POINT_COLOR = 0x4208;  /* 暗灰 */
    LCD_DrawLine(0, 400, 799, 400);
    LCD_DrawLine(160, 400, 160, 479);
    LCD_DrawLine(320, 400, 320, 479);
    LCD_DrawLine(480, 400, 480, 479);
    LCD_DrawLine(640, 400, 640, 479);

    /* 区域标签 */
    POINT_COLOR = COLOR_WHITE;
    BACK_COLOR  = COLOR_BLACK;
    LCD_ShowString(50,  440, 100, 24, 24, (uint8_t *)"AUTO");
    LCD_ShowString(210, 440, 100, 24, 24, (uint8_t *)"Range");
    LCD_ShowString(370, 440, 100, 24, 24, (uint8_t *)"Wave");
    LCD_ShowString(530, 440, 100, 24, 24, (uint8_t *)"Time");
    LCD_ShowString(680, 440, 120, 24, 24, (uint8_t *)"Run/Stop");

    /* 初始化触摸 */
    scope_touch_init();

    /* 提示信息 */
    POINT_COLOR = COLOR_WHITE;
    BACK_COLOR  = COLOR_BLACK;
    LCD_ShowString(10, 100, 480, 24, 24, (uint8_t *)"Touch the screen...");
    LCD_ShowString(10, 130, 480, 24, 16, (uint8_t *)"L2=Init OK  L3=Scanning");

    /* 引脚映射提示 (方便对照硬件接线) */
    POINT_COLOR = 0x07FF;  /* 青色 */
    LCD_ShowString(10, 160, 600, 16, 16,
        (uint8_t *)"SCL=PB18(MD_CLK) SDA=PB19(MD_MOSI) INT=PB21(MD_PEN) RST=PA15(MD_CS)");

    /* L2 亮: 触摸初始化完成 */
    DL_GPIO_setPins(LED_L2_PORT, LED_L2_PIN);

    while (1) {
        /* L3 闪烁: 主循环运行中 */
        DL_GPIO_togglePins(LED_L3_PORT, LED_L3_PIN);

        /* === 硬件诊断: 读取库版本 (仅首次) + 状态寄存器实时值 === */
        if (lib_first) {
            FT5206_ReadLen(FT5206_REG_LIB_H, 1, &lib_h);
            FT5206_ReadLen(FT5206_REG_LIB_L, 1, &lib_l);
            LCD_Fill(10, 200, 480, 230, COLOR_BLACK);
            POINT_COLOR = COLOR_WHITE;
            BACK_COLOR  = COLOR_BLACK;
            snprintf(buf, sizeof(buf), "Lib: %02X %02X (expect 30 03)",
                     lib_h, lib_l);
            LCD_ShowString(10, 200, 480, 24, 24, (uint8_t *)buf);
            lib_first = 0;
        }

        /* 实时显示状态寄存器和触摸点数 */
        uint8_t status = 0;
        FT5206_ReadLen(FT5206_REG_STATUS, 1, &status);
        uint8_t point_num = status & 0x0F;

        if (status != last_status || point_num != last_point_num) {
            LCD_Fill(10, 230, 480, 260, COLOR_BLACK);
            POINT_COLOR = COLOR_WHITE;
            BACK_COLOR  = COLOR_BLACK;
            snprintf(buf, sizeof(buf), "Status=%02X  PNum=%u",
                     status, point_num);
            LCD_ShowString(10, 230, 480, 24, 24, (uint8_t *)buf);
            last_status = status;
            last_point_num = point_num;
        }

        /* === 触摸事件扫描 === */
        if (scope_touch_scan(&ev)) {
            /* 清除上次事件行 */
            LCD_Fill(10, 270, 480, 350, COLOR_BLACK);

            /* 显示事件类型 */
            const char *ev_str = (ev.type == SCOPE_TOUCH_DOWN) ? "DOWN" :
                                 (ev.type == SCOPE_TOUCH_UP)   ? "UP  " :
                                                                 "MOVE";
            POINT_COLOR = COLOR_WHITE;
            BACK_COLOR  = COLOR_BLACK;
            snprintf(buf, sizeof(buf), "Event: %s  X=%4u Y=%4u",
                     ev_str, ev.x, ev.y);
            LCD_ShowString(10, 270, 480, 24, 24, (uint8_t *)buf);

            /* 显示区域 */
            scope_touch_area_t area = scope_touch_get_area(ev.x, ev.y);
            const char *area_str = "None";
            uint16_t area_color = COLOR_WHITE;
            switch (area) {
                case SCOPE_AREA_AUTO:       area_str = "AUTO";    area_color = COLOR_CYAN;    break;
                case SCOPE_AREA_RANGE:      area_str = "Range";   area_color = COLOR_GREEN;   break;
                case SCOPE_AREA_WAVE:       area_str = "Wave";    area_color = COLOR_YELLOW;  break;
                case SCOPE_AREA_TIMEBASE:   area_str = "Time";    area_color = 0x07FF;        break; /* 青色 */
                case SCOPE_AREA_RUN_PAUSE:  area_str = "Run/Stop";area_color = COLOR_RED;     break;
                default: break;
            }
            POINT_COLOR = area_color;
            BACK_COLOR  = COLOR_BLACK;
            snprintf(buf, sizeof(buf), "Area: %s", area_str);
            LCD_ShowString(10, 300, 480, 24, 24, (uint8_t *)buf);

            /* 按下/移动时在触摸位置画十字标记 */
            if (ev.type == SCOPE_TOUCH_DOWN || ev.type == SCOPE_TOUCH_MOVE) {
                POINT_COLOR = COLOR_YELLOW;
                LCD_DrawLine(ev.x - 5, ev.y, ev.x + 5, ev.y);
                LCD_DrawLine(ev.x, ev.y - 5, ev.x, ev.y + 5);
            }
        }

        LCD_delay_ms(20);  /* 50fps 扫描 */
    }
}
