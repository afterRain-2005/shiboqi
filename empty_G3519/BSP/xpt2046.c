/**
 * @file    xpt2046.c
 * @brief   XPT2046 电阻触摸屏驱动实现 — GPIO 模拟 SPI
 * @note    移植自正点原子 touch.c
 *          免校准模式: 简单线性映射 ADC→屏幕坐标
 */

#include "xpt2046.h"
#include "lcd_tft.h"

/* ========== 简单延时 (GPIO 模拟 SPI 不需要精确延时, 几个 NOP 即可) ========== */
#define XPT2046_DELAY()  __NOP(); __NOP(); __NOP()

/* ========== 初始化 ========== */

void XPT2046_Init(void)
{
    /* TCLK: PB18 (PINCM44) - 输出 */
    DL_GPIO_initDigitalOutput(IOMUX_PINCM44);
    /* TDIN: PB19 (PINCM45) - 输出 */
    DL_GPIO_initDigitalOutput(IOMUX_PINCM45);
    /* TCS: PA15 (PINCM37) - 输出 (默认高电平空闲) */
    DL_GPIO_initDigitalOutput(IOMUX_PINCM37);

    /* DOUT: PB21 (PINCM49) - 输入, 上拉 (SPI MISO 空闲高阻, 上拉避免浮空) */
    DL_GPIO_initDigitalInputFeatures(IOMUX_PINCM49,
        DL_GPIO_INVERSION_DISABLE, DL_GPIO_RESISTOR_PULL_UP,
        DL_GPIO_HYSTERESIS_DISABLE, DL_GPIO_WAKEUP_DISABLE);

    /* PEN: PA24 (PINCM54) - 输入, 上拉 (XPT2046 PEN 为开漏, 低电平有效,
     * 必须加上拉才能在无触摸时保持高电平; 注: 原 PB22 被 SW8 占用, 改用 PA24) */
    DL_GPIO_initDigitalInputFeatures(IOMUX_PINCM54,
        DL_GPIO_INVERSION_DISABLE, DL_GPIO_RESISTOR_PULL_UP,
        DL_GPIO_HYSTERESIS_DISABLE, DL_GPIO_WAKEUP_DISABLE);

    /* 使能输出 */
    DL_GPIO_enableOutput(GPIOB, DL_GPIO_PIN_18 | DL_GPIO_PIN_19);
    DL_GPIO_enableOutput(GPIOA, DL_GPIO_PIN_15);

    /* 初始状态: CS 高, CLK 高, MOSI 低 */
    XPT2046_CS_HIGH();
    XPT2046_CLK_HIGH();
    XPT2046_MOSI_LOW();

    /* 空闲时 CS 拉高后, PEN 上拉到高电平需要一点时间 (RC 充电),
     * 这里插入一小段延时让 PEN 稳定到高电平, 避免初始化后误判为有触摸 */
    for (volatile uint32_t i = 0; i < 1000; i++) { __NOP(); }
}

/* ========== SPI 写 1 字节 (MSB first) ========== */

void XPT2046_WriteByte(uint8_t num)
{
    uint8_t count;

    for (count = 0; count < 8; count++) {
        if (num & 0x80) {
            XPT2046_MOSI_HIGH();
        } else {
            XPT2046_MOSI_LOW();
        }
        num <<= 1;
        XPT2046_CLK_LOW();
        XPT2046_DELAY();
        XPT2046_CLK_HIGH();     /* 上升沿锁存 */
        XPT2046_DELAY();
    }
}

/* ========== 读取 ADC 值 (12-bit) ========== */

uint16_t XPT2046_ReadAD(uint8_t cmd)
{
    uint8_t count;
    uint16_t Num = 0;

    XPT2046_CLK_LOW();     /* 拉低时钟 */
    XPT2046_MOSI_LOW();    /* 准备数据 */
    XPT2046_CS_LOW();      /* 选中 XPT2046 */

    XPT2046_WriteByte(cmd);/* 发送命令 */
    XPT2046_DELAY();       /* 转换等待, 最长 6us */

    XPT2046_CLK_LOW();
    XPT2046_DELAY();
    XPT2046_CLK_HIGH();    /* 1 个时钟, 清 BUSY */
    XPT2046_DELAY();
    XPT2046_CLK_LOW();

    /* 读取 16 位数据, 只有高 12 位有效 */
    for (count = 0; count < 16; count++) {
        Num <<= 1;
        XPT2046_CLK_LOW();     /* 下降沿有效 */
        XPT2046_DELAY();
        XPT2046_CLK_HIGH();
        if (XPT2046_MISO_READ()) {
            Num++;
        }
        XPT2046_DELAY();
    }

    Num >>= 4;             /* 右移 4 位, 取高 12 位 */
    XPT2046_CS_HIGH();     /* 释放片选 */
    return Num;
}

/* ========== 带滤波读取 X 或 Y ========== */
/* 5 次读取 + 排序 + 去首尾各 1 + 平均 */

uint16_t XPT2046_ReadXY(uint8_t cmd)
{
    uint16_t i, j;
    uint16_t buf[XPT2046_READ_TIMES];
    uint16_t sum = 0;
    uint16_t temp;

    for (i = 0; i < XPT2046_READ_TIMES; i++) {
        buf[i] = XPT2046_ReadAD(cmd);
    }

    /* 冒泡排序 */
    for (i = 0; i < XPT2046_READ_TIMES - 1; i++) {
        for (j = i + 1; j < XPT2046_READ_TIMES; j++) {
            if (buf[i] > buf[j]) {
                temp = buf[i];
                buf[i] = buf[j];
                buf[j] = temp;
            }
        }
    }

    /* 去首尾, 取中间平均 */
    sum = 0;
    for (i = XPT2046_LOST_VAL; i < XPT2046_READ_TIMES - XPT2046_LOST_VAL; i++) {
        sum += buf[i];
    }
    temp = sum / (XPT2046_READ_TIMES - 2 * XPT2046_LOST_VAL);
    return temp;
}

/* ========== 双次读取 + 偏差检查 ========== */
/* 读两次 X+Y, 检查偏差 < ERR_RANGE, 取平均 */

uint8_t XPT2046_ReadXY2(uint16_t *x, uint16_t *y)
{
    uint16_t x1, y1;
    uint16_t x2, y2;

    /* 第一次读取 */
    x1 = XPT2046_ReadXY(XPT2046_CMD_RDX);
    y1 = XPT2046_ReadXY(XPT2046_CMD_RDY);

    /* 第二次读取 */
    x2 = XPT2046_ReadXY(XPT2046_CMD_RDX);
    y2 = XPT2046_ReadXY(XPT2046_CMD_RDY);

    /* 偏差检查 */
    if (((x2 <= x1 && x1 < x2 + XPT2046_ERR_RANGE) ||
         (x1 <= x2 && x2 < x1 + XPT2046_ERR_RANGE)) &&
        ((y2 <= y1 && y1 < y2 + XPT2046_ERR_RANGE) ||
         (y1 <= y2 && y2 < y1 + XPT2046_ERR_RANGE))) {
        *x = (x1 + x2) / 2;
        *y = (y1 + y2) / 2;
        return 1;
    }
    return 0;
}

/* ========== 触摸扫描 (免校准, 简单线性映射) ========== */
/* ADC 范围: 0~4095, 屏幕范围: 800x480
 * 实际有效区域可能不到 4095, 这里用 3800 作为上限避免边缘溢出
 * 方向: XPT2046 的 X 轴对应屏幕 Y, Y 轴对应屏幕 X (取决于硬件接线)
 *       如果方向不对, 交换 x/y 即可
 */

uint8_t XPT2046_Scan(xpt2046_touch_t *touch)
{
    uint16_t adc_x, adc_y;

    if (touch == NULL) return 0;

    /* 检查 PEN (低电平=有触摸) */
    if (XPT2046_PEN_READ() != 0) {
        touch->pressed = 0;
        return 0;
    }

    /* 读取 ADC 坐标 */
    if (XPT2046_ReadXY2(&adc_x, &adc_y) == 0) {
        touch->pressed = 0;
        return 0;
    }

    /* 免校准线性映射 (可调参数)
     * ADC 实测范围: X 约 300~3800, Y 约 300~3800
     * 映射到屏幕 0~799, 0~479
     * 注意: XPT2046 的 X 轴通常对应屏幕的 Y, 这里交换
     */
    /* X 轴 (屏幕 X) */
    if (adc_y > 200) {
        touch->x = (uint16_t)((int32_t)(adc_y - 200) * 800 / 3600);
    } else {
        touch->x = 0;
    }
    if (touch->x > 799) touch->x = 799;

    /* Y 轴 (屏幕 Y) */
    if (adc_x > 200) {
        touch->y = (uint16_t)((int32_t)(adc_x - 200) * 480 / 3600);
    } else {
        touch->y = 0;
    }
    if (touch->y > 479) touch->y = 479;

    touch->pressed = 1;
    return 1;
}
