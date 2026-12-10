/**
 * @file    ft5206.h
 * @brief   FT5206 电容触摸屏驱动 — GPIO 模拟 I2C
 * @note    适用于正点原子 ATK-MD0700 模块 (7寸 TFTLCD + FT5206 电容触摸)
 *          移植自正点原子 FT5206/FT5426 触摸驱动
 *
 * 硬件连接 (G3519, 参考 ATK-MD0700 模块用户手册 Table 2.1.1):
 *   屏幕丝印 MD_CLK  (Pin 34) → CT_SCL (I2C 时钟) → PB18 (PINCM44)
 *   屏幕丝印 MD_MOSI (Pin 30) → CT_SDA (I2C 数据) → PB19 (PINCM45)
 *   屏幕丝印 MD_PEN  (Pin 31) → CT_INT (触摸中断) → PB21 (PINCM49)
 *   屏幕丝印 MD_CS   (Pin 33) → CT_RST (触摸复位) → PA15 (PINCM37)
 *   屏幕丝印 MD_MISO (Pin 29) → NC    (未用到)    → 不接
 *   屏幕丝印 MD_BUSY (Pin 32) → NC    (未用到)    → 不接
 *
 * FT5206 寄存器 (参考手册 2.5.1 节):
 *   0x00       工作模式寄存器 (MODE[2:0], 000=正常工作)
 *   0x02       触摸状态寄存器 (低4位=触摸点数 1~5)
 *   0x03~0x06  触摸点1 数据 (Event FLAG + X[11:8] + X[7:0] + Touch ID + Y[11:8] + Y[7:0])
 *   0x09~0x0C  触摸点2 数据
 *   0x0F~0x12  触摸点3 数据
 *   0x15~0x18  触摸点4 数据
 *   0x1B~0x1E  触摸点5 数据
 *   0x80       有效触摸门限 (T[7:0], 默认70, 越小越灵敏)
 *   0x88       激活周期 (P[3:0], 范围3~14, 建议≥12)
 *   0xA1/0xA2  库版本 (高/低字节, ATK-MD0700 为 0x3003)
 *   0xA4       中断状态控制 (M=0查询模式, M=1触发模式)
 *
 * I2C 地址: 0x38 (7-bit), 写地址 0x70, 读地址 0x71
 */

#ifndef __FT5206_H
#define __FT5206_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== FT5206 参数定义 ========== */
#define FT5206_ADDR_7BIT    0x38    // FT5206 I2C 7-bit 地址
#define FT5206_ADDR_W       (FT5206_ADDR_7BIT << 1)       // 写地址: 0x70
#define FT5206_ADDR_R       ((FT5206_ADDR_7BIT << 1) | 1) // 读地址: 0x71

#define FT5206_MAX_TOUCH    5       // 最大触摸点数

/* ========== FT5206 寄存器定义 (参考手册 2.5.1 节) ========== */
#define FT5206_REG_MODE     0x00    // 工作模式寄存器
#define FT5206_REG_STATUS   0x02    // 触摸状态寄存器 (低4位=触摸点数)
#define FT5206_REG_TD0      0x03    // 第一个触摸点数据起始 (4字节: 0x03~0x06)
#define FT5206_REG_THRESH   0x80    // 有效触摸门限
#define FT5206_REG_PERIOD   0x88    // 激活周期
#define FT5206_REG_LIB_H    0xA1    // 库版本高字节
#define FT5206_REG_LIB_L    0xA2    // 库版本低字节
#define FT5206_REG_INT      0xA4    // 中断状态控制

/* ========== FT5206 触摸点结构体 ========== */
typedef struct {
    uint8_t  event;     // Event FLAG: 00=按下, 01=松开, 10=持续触摸, 11=保留
    uint8_t  track_id;  // Touch ID
    uint16_t x;         // X 坐标 (12-bit, 0~4095, 实际屏幕 0~799)
    uint16_t y;         // Y 坐标 (12-bit, 0~4095, 实际屏幕 0~479)
} FT5206_TouchPoint_t;

/* ========== FT5206 触摸数据结构体 ========== */
typedef struct {
    uint8_t            point_num;   // 当前触摸点数 (0~5)
    FT5206_TouchPoint_t points[FT5206_MAX_TOUCH];
} FT5206_TouchData_t;

/* ========== I2C 引脚定义 ========== */
// SCL: PB18 (PINCM44) - 对应屏幕 MD_CLK 丝印
#define FT5206_SCL_PORT     GPIOB
#define FT5206_SCL_PIN      DL_GPIO_PIN_18
#define FT5206_SCL_HIGH()   DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_18)
#define FT5206_SCL_LOW()    DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_18)

// SDA: PB19 (PINCM45) - 对应屏幕 MD_MOSI 丝印
#define FT5206_SDA_PORT     GPIOB
#define FT5206_SDA_PIN      DL_GPIO_PIN_19
#define FT5206_SDA_HIGH()   DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_19)
#define FT5206_SDA_LOW()    DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_19)
#define FT5206_SDA_READ()   ((DL_GPIO_readPins(GPIOB, DL_GPIO_PIN_19) & DL_GPIO_PIN_19) ? 1 : 0)

// INT: PB21 (PINCM49) - 对应屏幕 MD_PEN 丝印
#define FT5206_INT_PORT     GPIOB
#define FT5206_INT_PIN      DL_GPIO_PIN_21
#define FT5206_INT_READ()   ((DL_GPIO_readPins(GPIOB, DL_GPIO_PIN_21) & DL_GPIO_PIN_21) ? 1 : 0)

// RST: PA15 (PINCM37) - 对应屏幕 MD_CS 丝印
#define FT5206_RST_PORT     GPIOA
#define FT5206_RST_PIN      DL_GPIO_PIN_15
#define FT5206_RST_HIGH()   DL_GPIO_setPins(GPIOA, DL_GPIO_PIN_15)
#define FT5206_RST_LOW()    DL_GPIO_clearPins(GPIOA, DL_GPIO_PIN_15)

/* ========== API ========== */

/**
 * @brief  初始化 FT5206 (GPIO 配置 + IC 复位 + 寄存器配置)
 * @note   必须在 LCD_Init 之后调用
 */
void FT5206_Init(void);

/**
 * @brief  扫描触摸数据
 * @param  touch_data 输出触摸数据
 * @retval 1=有触摸, 0=无触摸
 */
uint8_t FT5206_Scan(FT5206_TouchData_t *touch_data);

/**
 * @brief  从 FT5206 读取多字节数据
 * @param  reg  8-bit 寄存器地址
 * @param  len  读取长度
 * @param  buf  数据缓冲区
 */
void FT5206_ReadLen(uint8_t reg, uint8_t len, uint8_t *buf);

/**
 * @brief  向 FT5206 写入多字节数据
 * @param  reg  8-bit 寄存器地址
 * @param  len  写入长度
 * @param  buf  数据缓冲区
 */
void FT5206_WriteLen(uint8_t reg, uint8_t len, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* __FT5206_H */
