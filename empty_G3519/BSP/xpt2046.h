/**
 * @file    xpt2046.h
 * @brief   XPT2046 电阻触摸屏驱动 — GPIO 模拟 SPI
 * @note    移植自正点原子 touch.c (ADS7843/7846/XPT2046/TSC2046 系列)
 *          支持 12-bit ADC, 内置滤波 (5次读取+去首尾平均)
 *
 * 硬件连接 (G3519):
 *   TCLK → PB18 (PINCM44)  SPI 时钟 (复用原 GT911 SCL)
 *   TDIN → PB19 (PINCM45)  MOSI    (复用原 GT911 SDA)
 *   DOUT → PB21 (PINCM49)  MISO    (复用原 GT911 INT)
 *   TCS  → PA15 (PINCM37)  片选    (复用原 GT911 RST)
 *   PEN  → PB22 (PINCM50)  触摸中断 (新增, 低电平有效)
 *
 * 触摸屏校准: 免校准模式 (简单线性映射, 适合区域点击)
 *   - ADC 范围: 0~4095 (12-bit)
 *   - 屏幕范围: 800x480
 *   - 映射: screen = adc * screen_size / 4095
 */

#ifndef __XPT2046_H
#define __XPT2046_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== XPT2046 命令字节 ========== */
#define XPT2046_CMD_RDX   0xD0    // 读取 X 轴 ADC
#define XPT2046_CMD_RDY   0x90    // 读取 Y 轴 ADC

/* ========== 滤波参数 ========== */
#define XPT2046_READ_TIMES  5     // 每次读取次数
#define XPT2046_LOST_VAL    1     // 丢弃首尾各 1 个
#define XPT2046_ERR_RANGE   50    // 两次读取允许偏差

/* ========== 触摸状态 ========== */
#define XPT2046_PRES_DOWN   0x80  // 触摸按下
#define XPT2046_CATH_PRES   0x40  // 捕获按下

/* ========== 引脚定义 ========== */
// TCLK: PB18 (PINCM44)
#define XPT2046_CLK_HIGH()  DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_18)
#define XPT2046_CLK_LOW()   DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_18)

// TDIN (MOSI): PB19 (PINCM45)
#define XPT2046_MOSI_HIGH() DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_19)
#define XPT2046_MOSI_LOW()  DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_19)

// DOUT (MISO): PB21 (PINCM49)
#define XPT2046_MISO_READ() ((DL_GPIO_readPins(GPIOB, DL_GPIO_PIN_21) & DL_GPIO_PIN_21) ? 1 : 0)

// TCS: PA15 (PINCM37)
#define XPT2046_CS_HIGH()   DL_GPIO_setPins(GPIOA, DL_GPIO_PIN_15)
#define XPT2046_CS_LOW()    DL_GPIO_clearPins(GPIOA, DL_GPIO_PIN_15)

// PEN: PA24 (PINCM54) - 低电平表示有触摸
#define XPT2046_PEN_READ()  ((DL_GPIO_readPins(GPIOA, DL_GPIO_PIN_24) & DL_GPIO_PIN_24) ? 1 : 0)

/* ========== 触摸数据结构体 ========== */
typedef struct {
    uint16_t x;         // 屏幕 X 坐标 (0~799)
    uint16_t y;         // 屏幕 Y 坐标 (0~479)
    uint8_t  pressed;   // 1=按下, 0=释放
} xpt2046_touch_t;

/* ========== API ========== */

/**
 * @brief  初始化 XPT2046 (GPIO 配置)
 */
void XPT2046_Init(void);

/**
 * @brief  扫描触摸 (带滤波)
 * @param  touch 输出触摸数据
 * @retval 1=有触摸, 0=无触摸
 */
uint8_t XPT2046_Scan(xpt2046_touch_t *touch);

/**
 * @brief  写 1 字节到 XPT2046 (SPI MSB first)
 */
void XPT2046_WriteByte(uint8_t num);

/**
 * @brief  读取 ADC 值
 * @param  cmd 命令字节 (XPT2046_CMD_RDX / XPT2046_CMD_RDY)
 * @retval 12-bit ADC 值 (0~4095)
 */
uint16_t XPT2046_ReadAD(uint8_t cmd);

/**
 * @brief  带滤波读取 X 或 Y (5次读取+排序+去首尾+平均)
 */
uint16_t XPT2046_ReadXY(uint8_t cmd);

/**
 * @brief  双次读取 + 偏差检查
 * @param  x, y 输出 ADC 坐标
 * @retval 1=成功, 0=失败(偏差过大)
 */
uint8_t XPT2046_ReadXY2(uint16_t *x, uint16_t *y);

#ifdef __cplusplus
}
#endif

#endif /* __XPT2046_H */
