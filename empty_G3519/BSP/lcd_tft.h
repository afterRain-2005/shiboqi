/**
 * @file    lcd_tft.h
 * @brief   SSD1963 7寸 TFT LCD 驱动 (800x480) — 8080 并行接口
 * @note    移植自正点原子 STM32 例程，适配 MSPM0G3519 GPIO 模拟 8080 时序
 *
 * 硬件连接:
 *   数据线 D0~D7 (8-bit 模式) → PB4,PB5,PB10,PB11,PB14,PB15,PB16,PB17
 *   注意: 8-bit 模式连接屏幕排针 Pin21~28 (DB0~DB7), 不是 Pin7~14 (DB8~DB15)
 *   RS (DC)  → PC8   (复用 OLED_DC, 二选一)
 *   CS       → PC9   (复用 OLED_CS, 二选一)
 *   RST      → PB23  (复用 OLED_RES, 二选一)
 *   WR       → PC5
 *   RD       → PC4   (仅写时可接VCC)
 *   BL       → 无 (SSD1963 内部 PWM 驱动)
 */

#ifndef __LCD_TFT_H
#define __LCD_TFT_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== LCD 分辨率参数 (来自正点原子 lcd.h) ========== */
#define SSD_HOR_RESOLUTION   800
#define SSD_VER_RESOLUTION   480

#define SSD_HOR_PULSE_WIDTH  1
#define SSD_HOR_BACK_PORCH   46
#define SSD_HOR_FRONT_PORCH  210

#define SSD_VER_PULSE_WIDTH  1
#define SSD_VER_BACK_PORCH   23
#define SSD_VER_FRONT_PORCH  22

#define SSD_HT  (SSD_HOR_RESOLUTION + SSD_HOR_BACK_PORCH + SSD_HOR_FRONT_PORCH)
#define SSD_HPS (SSD_HOR_BACK_PORCH)
#define SSD_VT  (SSD_VER_RESOLUTION + SSD_VER_BACK_PORCH + SSD_VER_FRONT_PORCH)
#define SSD_VPS (SSD_VER_BACK_PORCH)

/* ========== LCD 逻辑分辨率 (默认横屏) ========== */
#define LCD_WIDTH   800
#define LCD_HEIGHT  480

/* ========== 颜色定义 (RGB565) ========== */
#define COLOR_WHITE      0xFFFF
#define COLOR_BLACK      0x0000
#define COLOR_RED        0xF800
#define COLOR_GREEN      0x07E0
#define COLOR_BLUE       0x001F
#define COLOR_YELLOW     0xFFE0
#define COLOR_CYAN       0x7FFF
#define COLOR_GRAY       0x8430
#define COLOR_ORANGE     0xFD20
#define COLOR_DARKGREEN  0x03E0
#define COLOR_MAROON     0x8000

/* ========== 扫描方向定义 (移植自正点原子) ========== */
#define L2R_U2D  0  // 从左到右, 从上到下
#define R2L_U2D  1  // 从右到左, 从上到下
#define L2R_D2U  2  // 从左到右, 从下到上
#define R2L_D2U  3  // 从右到左, 从下到上
#define U2D_L2R  4  // 从上到下, 从左到右
#define U2D_R2L  5  // 从上到下, 从右到左
#define D2U_L2R  6  // 从下到上, 从左到右
#define D2U_R2L  7  // 从下到上, 从右到左

#define DFT_SCAN_DIR  L2R_U2D  // 默认扫描方向

/* ========== 显示方向 ========== */
#define LCD_DIR_PORTAIT  0  // 竖屏 (480x800)
#define LCD_DIR_LANDSCAPE 1 // 横屏 (800x480)

/* ========== 8080 并行接口引脚控制宏 ========== */

// 数据总线引脚 — 使用 SysConfig 定义的 LCD_DATA_PORT / LCD_DATA_PINS
// LCD_DATA_PORT = GPIOB, LCD_DATA_PINS = PB4|PB5|PB10|PB11|PB14|PB15|PB16|PB17

// 控制线 — RS(DC)   复用 OLED_DC (PC8)
#define LCD_RS_LOW()      DL_GPIO_clearPins(OLED_DC_PORT, OLED_DC_PIN)   // 命令模式
#define LCD_RS_HIGH()     DL_GPIO_setPins(OLED_DC_PORT, OLED_DC_PIN)    // 数据模式

// 控制线 — CS       复用 OLED_CS (PC9)
#define LCD_CS_LOW()      DL_GPIO_clearPins(OLED_CS_PORT, OLED_CS_PIN)
#define LCD_CS_HIGH()     DL_GPIO_setPins(OLED_CS_PORT, OLED_CS_PIN)

// 控制线 — RST      复用 OLED_RES (PB23)
#define LCD_RST_LOW()     DL_GPIO_clearPins(OLED_RES_PORT, OLED_RES_PIN)
#define LCD_RST_HIGH()    DL_GPIO_setPins(OLED_RES_PORT, OLED_RES_PIN)

// 控制线 — WR / RD — 使用 SysConfig 定义的 LCD_WR_PIN / LCD_RD_PIN
#define LCD_WR_LOW()      DL_GPIO_clearPins(LCD_WR_PORT, LCD_WR_PIN)
#define LCD_WR_HIGH()     DL_GPIO_setPins(LCD_WR_PORT, LCD_WR_PIN)
#define LCD_RD_LOW()      DL_GPIO_clearPins(LCD_RD_PORT, LCD_RD_PIN)
#define LCD_RD_HIGH()     DL_GPIO_setPins(LCD_RD_PORT, LCD_RD_PIN)

// 背光控制 — SSD1963 内部 PWM 自动驱动, 无需外部 BL 引脚
#define LCD_BL_ON()       ((void)0)
#define LCD_BL_OFF()      ((void)0)

/* ========== LCD 设备结构体 (移植自正点原子 lcddev) ========== */
typedef struct {
    uint16_t id;         // LCD ID (0x1963 for SSD1963)
    uint16_t width;      // LCD 宽度
    uint16_t height;     // LCD 高度
    uint8_t  dir;        // 0:竖屏  1:横屏
    uint16_t wramcmd;    // 写 GRAM 命令
    uint16_t setxcmd;    // 设置 X 坐标命令
    uint16_t setycmd;    // 设置 Y 坐标命令
} _lcd_dev;

extern _lcd_dev lcddev;       // LCD 设备参数
extern uint16_t POINT_COLOR;  // 画点颜色
extern uint16_t BACK_COLOR;   // 背景颜色

/* ========== 核心 API ========== */

// 初始化
void LCD_Init(void);

// 底层 8080 接口
void LCD_WR_REG(uint16_t reg);
void LCD_WR_REG_PARAM(uint8_t param);   // 写 8-bit 命令参数 (8-bit 接口模式专用)
void LCD_WR_DATA(uint16_t data);        // 写 16-bit 像素数据 (拆为 2 字节)
void LCD_WriteReg(uint16_t LCD_Reg, uint16_t LCD_RegValue);
uint16_t LCD_ReadReg(uint16_t LCD_Reg);
void LCD_WriteRAM_Prepare(void);
void LCD_WriteRAM(uint16_t RGB_Code);

// 显示控制
void LCD_DisplayOn(void);
void LCD_DisplayOff(void);
void LCD_Display_Dir(uint8_t dir);
void LCD_Scan_Dir(uint8_t dir);

// 坐标/窗口
void LCD_SetCursor(uint16_t Xpos, uint16_t Ypos);
void LCD_Set_Window(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height);

// 绘图
void LCD_DrawPoint(uint16_t x, uint16_t y);
void LCD_Fast_DrawPoint(uint16_t x, uint16_t y, uint32_t color);
void LCD_Clear(uint32_t color);
void LCD_Fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint32_t color);
void LCD_Color_Fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t *color);

// 显示 RGB565 图片数组 (常量数据, 适合存放于 Flash)
void LCD_ShowImage(uint16_t x, uint16_t y, uint16_t width, uint16_t height, const uint16_t *img);

// 几何图形
void LCD_DrawLine(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);
void LCD_DrawRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);
void LCD_Draw_Circle(uint16_t x0, uint16_t y0, uint8_t r);

// 字符/数字显示
void LCD_ShowChar(uint16_t x, uint16_t y, uint8_t num, uint8_t size, uint8_t mode);
void LCD_ShowNum(uint16_t x, uint16_t y, uint32_t num, uint8_t len, uint8_t size);
void LCD_ShowxNum(uint16_t x, uint16_t y, uint32_t num, uint8_t len, uint8_t size, uint8_t mode);
void LCD_ShowString(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint8_t size, uint8_t *p);

// 背光
void LCD_SSD_BackLightSet(uint8_t pwm);  // pwm: 0~100

// 延时 (需在 lcd_tft.c 中实现, 依赖 SysTick 或 cycle delay)
void LCD_delay_ms(uint32_t ms);
void LCD_delay_us(uint32_t us);

#ifdef __cplusplus
}
#endif

#endif /* __LCD_TFT_H */
