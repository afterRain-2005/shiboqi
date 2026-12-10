/**
 * @file    gt911.h
 * @brief   GT911 电容触摸屏驱动 — GPIO 模拟 I2C
 * @note    移植自正点原子 FT5206/FT5426 触摸驱动
 *          GT911 与 FT5206 寄存器地址不同，但扫描逻辑类似
 *
 * 硬件连接 (G3519):
 *   SCL → PB18 (GPIO 模拟 I2C 时钟)
 *   SDA → PB19 (GPIO 模拟 I2C 数据)
 *   INT → PB21 (GPIO 输入, 下降沿中断)
 *   RST → PA15 (GPIO 输出, 复位)
 *
 * 注: 原 PB14~PB17 已分配给 LCD 数据总线, 故 GT911 引脚移至此处
 */

#ifndef __GT911_H
#define __GT911_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== GT911 参数定义 ========== */
#define GT911_ADDR_7BIT    0x14    // GT911 I2C 7-bit 地址 (RST低时INT拉低)
#define GT911_ADDR_W       (GT911_ADDR_7BIT << 1)       // 写地址: 0x28
#define GT911_ADDR_R       ((GT911_ADDR_7BIT << 1) | 1) // 读地址: 0x29

#define GT911_MAX_TOUCH    5       // 最大触摸点数
#define GT911_REG_STATUS   0x814E  // 状态寄存器
#define GT911_REG_PID      0x8140  // 产品 ID 寄存器
#define GT911_REG_CFG      0x8047  // 配置寄存器起始
#define GT911_REG_RST      0x8040  // 软件复位寄存器
#define GT911_REG_TD0      0x8150  // 第一个触摸点数据起始

/* ========== GT911 触摸点结构体 ========== */
typedef struct {
    uint8_t  track_id;     // 触摸 ID
    uint16_t x;            // X 坐标
    uint16_t y;            // Y 坐标
    uint16_t size;         // 触摸面积
} GT911_TouchPoint_t;

/* ========== GT911 触摸数据结构体 ========== */
typedef struct {
    uint8_t            point_num;   // 当前触摸点数
    GT911_TouchPoint_t points[GT911_MAX_TOUCH];
} GT911_TouchData_t;

/* ========== I2C 引脚定义 ========== */
// SCL: PB18 (PINCM44)
#define GT911_SCL_PORT     GPIOB
#define GT911_SCL_PIN      DL_GPIO_PIN_18
#define GT911_SCL_HIGH()   DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_18)
#define GT911_SCL_LOW()    DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_18)

// SDA: PB19 (PINCM45)
#define GT911_SDA_PORT     GPIOB
#define GT911_SDA_PIN      DL_GPIO_PIN_19
#define GT911_SDA_HIGH()   DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_19)
#define GT911_SDA_LOW()    DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_19)
#define GT911_SDA_READ()   ((DL_GPIO_readPins(GPIOB, DL_GPIO_PIN_19) & DL_GPIO_PIN_19) ? 1 : 0)

// INT: PB21 (PINCM49)
#define GT911_INT_PORT     GPIOB
#define GT911_INT_PIN      DL_GPIO_PIN_21

// RST: PA15 (PINCM37)
#define GT911_RST_PORT     GPIOA
#define GT911_RST_PIN      DL_GPIO_PIN_15
#define GT911_RST_HIGH()   DL_GPIO_setPins(GPIOA, DL_GPIO_PIN_15)
#define GT911_RST_LOW()    DL_GPIO_clearPins(GPIOA, DL_GPIO_PIN_15)

/* ========== API ========== */
void     GT911_Init(void);
uint8_t  GT911_Scan(GT911_TouchData_t *touch_data);
void     GT911_ReadLen(uint8_t addr, uint16_t reg, uint8_t len, uint8_t *buf);
void     GT911_WriteLen(uint8_t addr, uint16_t reg, uint8_t len, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* __GT911_H */
