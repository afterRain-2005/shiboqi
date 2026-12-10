/**
 * @file    ft5206.c
 * @brief   FT5206 电容触摸屏驱动实现 — GPIO 模拟 I2C
 * @note    适用于正点原子 ATK-MD0700 模块 (7寸 TFTLCD + FT5206 电容触摸)
 *          移植自正点原子 FT5206/FT5426 触摸驱动
 *
 * I2C 时序参考:
 *   SCL 频率: ~400 kHz (G3519 @ 80 MHz, 每半周期 ~100 个 cycle)
 *   START: SDA 高→低 (SCL 为高)
 *   STOP:  SDA 低→高 (SCL 为高)
 *   ACK:   第 9 个时钟, 从机拉低 SDA
 *
 * FT5206 与 GT911 区别:
 *   - I2C 地址: FT5206=0x38, GT911=0x14
 *   - 寄存器位宽: FT5206=8-bit, GT911=16-bit
 *   - 状态寄存器: FT5206=0x02, GT911=0x814E
 *   - 触摸数据起始: FT5206=0x03, GT911=0x8150
 *   - 复位时序: FT5206 仅需 CT_RST 拉低再拉高, 无需 INT 配合设置地址
 */

#include "ft5206.h"

/* ========== GPIO 方向切换 (SDA) ========== */

static inline void FT5206_SDA_OUT(void)
{
    // PB19 设为输出
    GPIOB->DOESET31_0 = DL_GPIO_PIN_19;
}

static inline void FT5206_SDA_IN(void)
{
    // PB19 设为输入
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_19;
}

/* ========== I2C 延时 (约 400kHz) ========== */

static inline void FT5206_I2C_Delay(void)
{
    // G3519 @ 80 MHz, 每次循环约 4 cycle
    // 400 kHz I2C 需要半周期 1.25 us ≈ 100 cycle ≈ 25 次循环
    volatile uint8_t count = 20;
    while (count--) { __NOP(); }
}

/* ========== I2C 基本操作 ========== */

static void FT5206_I2C_Start(void)
{
    FT5206_SDA_OUT();
    FT5206_SDA_HIGH();
    FT5206_SCL_HIGH();
    FT5206_I2C_Delay();
    FT5206_SDA_LOW();   // START: SDA 高→低, SCL 为高
    FT5206_I2C_Delay();
    FT5206_SCL_LOW();
}

static void FT5206_I2C_Stop(void)
{
    FT5206_SDA_OUT();
    FT5206_SCL_LOW();
    FT5206_SDA_LOW();
    FT5206_I2C_Delay();
    FT5206_SCL_HIGH();
    FT5206_I2C_Delay();
    FT5206_SDA_HIGH();  // STOP: SDA 低→高, SCL 为高
    FT5206_I2C_Delay();
}

static uint8_t FT5206_I2C_Wait_Ack(void)
{
    uint8_t ack;
    FT5206_SDA_IN();
    FT5206_SDA_HIGH();
    FT5206_SCL_HIGH();
    FT5206_I2C_Delay();
    ack = FT5206_SDA_READ() ? 1 : 0;
    FT5206_SCL_LOW();
    FT5206_I2C_Delay();
    return ack;
}

static void FT5206_I2C_Ack(void)
{
    FT5206_SDA_OUT();
    FT5206_SCL_LOW();
    FT5206_SDA_LOW();
    FT5206_I2C_Delay();
    FT5206_SCL_HIGH();
    FT5206_I2C_Delay();
    FT5206_SCL_LOW();
}

static void FT5206_I2C_NAck(void)
{
    FT5206_SDA_OUT();
    FT5206_SCL_LOW();
    FT5206_SDA_HIGH();
    FT5206_I2C_Delay();
    FT5206_SCL_HIGH();
    FT5206_I2C_Delay();
    FT5206_SCL_LOW();
}

static void FT5206_I2C_SendByte(uint8_t data)
{
    uint8_t i;
    FT5206_SDA_OUT();
    FT5206_SCL_LOW();
    for (i = 0; i < 8; i++) {
        if (data & 0x80)
            FT5206_SDA_HIGH();
        else
            FT5206_SDA_LOW();
        data <<= 1;
        FT5206_I2C_Delay();
        FT5206_SCL_HIGH();
        FT5206_I2C_Delay();
        FT5206_SCL_LOW();
    }
}

static uint8_t FT5206_I2C_ReadByte(uint8_t ack)
{
    uint8_t i, data = 0;
    FT5206_SDA_IN();
    for (i = 0; i < 8; i++) {
        FT5206_SCL_LOW();
        FT5206_I2C_Delay();
        FT5206_SCL_HIGH();
        data <<= 1;
        if (FT5206_SDA_READ()) data |= 0x01;
        FT5206_I2C_Delay();
    }
    if (ack)
        FT5206_I2C_Ack();
    else
        FT5206_I2C_NAck();
    return data;
}

/* ========== FT5206 寄存器读写 ========== */

/**
 * @brief  从 FT5206 读取多字节数据
 * @param  reg  8-bit 寄存器地址 (FT5206 寄存器为 8-bit 地址)
 * @param  len  读取长度
 * @param  buf  数据缓冲区
 */
void FT5206_ReadLen(uint8_t reg, uint8_t len, uint8_t *buf)
{
    uint8_t i;
    FT5206_I2C_Start();
    FT5206_I2C_SendByte(FT5206_ADDR_W);     // 写地址 (设置寄存器地址)
    FT5206_I2C_Wait_Ack();
    FT5206_I2C_SendByte(reg);               // 8-bit 寄存器地址
    FT5206_I2C_Wait_Ack();

    FT5206_I2C_Start();                     // 重新开始
    FT5206_I2C_SendByte(FT5206_ADDR_R);     // 读地址
    FT5206_I2C_Wait_Ack();

    for (i = 0; i < len; i++) {
        buf[i] = FT5206_I2C_ReadByte(i == (len - 1) ? 0 : 1);  // 最后一个字节 NACK
    }
    FT5206_I2C_Stop();
}

/**
 * @brief  向 FT5206 写入多字节数据
 * @param  reg  8-bit 寄存器地址
 * @param  len  写入长度
 * @param  buf  数据缓冲区
 */
void FT5206_WriteLen(uint8_t reg, uint8_t len, uint8_t *buf)
{
    uint8_t i;
    FT5206_I2C_Start();
    FT5206_I2C_SendByte(FT5206_ADDR_W);     // 写地址
    FT5206_I2C_Wait_Ack();
    FT5206_I2C_SendByte(reg);               // 8-bit 寄存器地址
    FT5206_I2C_Wait_Ack();

    for (i = 0; i < len; i++) {
        FT5206_I2C_SendByte(buf[i]);
        FT5206_I2C_Wait_Ack();
    }
    FT5206_I2C_Stop();
}

/* ========== FT5206 初始化 ========== */

void FT5206_Init(void)
{
    /* ---- GPIO 初始化 ---- */
    // SCL: PB18 (PINCM44) - 输出, 对应屏幕 MD_CLK 丝印
    DL_GPIO_initDigitalOutput(IOMUX_PINCM44);
    // SDA: PB19 (PINCM45) - 输出/输入切换 (I2C), 对应屏幕 MD_MOSI 丝印
    DL_GPIO_initDigitalOutput(IOMUX_PINCM45);
    // INT: PB21 (PINCM49) - 输入, 对应屏幕 MD_PEN 丝印
    DL_GPIO_initDigitalInput(IOMUX_PINCM49);
    // RST: PA15 (PINCM37) - 输出, 对应屏幕 MD_CS 丝印
    DL_GPIO_initDigitalOutput(IOMUX_PINCM37);

    // 使能输出 (SCL, SDA, RST)
    DL_GPIO_enableOutput(GPIOB, DL_GPIO_PIN_18 | DL_GPIO_PIN_19);
    DL_GPIO_enableOutput(GPIOA, DL_GPIO_PIN_15);

    // 初始状态: SCL=高, SDA=高, RST=高
    FT5206_SCL_HIGH();
    FT5206_SDA_HIGH();
    FT5206_RST_HIGH();

    /*
     * FT5206 复位时序 (参考手册 2.5.2 节):
     *   1. CT_RST 拉低, 至少保持 1ms
     *   2. CT_RST 拉高, 等待 100ms 让 IC 进入正常工作模式
     *   注: FT5206 无需像 GT911 那样在复位期间配置 INT 来设置 I2C 地址
     *       FT5206 的 I2C 地址固定为 0x38
     */
    FT5206_RST_LOW();
    volatile uint32_t delay = 10000;   // 约 10ms (大于 1ms 要求)
    while (delay--) { __NOP(); }

    FT5206_RST_HIGH();
    delay = 200000;                    // 约 200ms (大于 100ms 要求)
    while (delay--) { __NOP(); }

    /* ---- 寄存器配置 (参考手册 2.5.1 节) ---- */

    // 1. 工作模式寄存器 (0x00) = 0x00 (正常工作模式)
    uint8_t mode = 0x00;
    FT5206_WriteLen(FT5206_REG_MODE, 1, &mode);

    // 2. 中断状态控制 (0xA4) = 0x00 (查询模式, M=0)
    uint8_t int_ctrl = 0x00;
    FT5206_WriteLen(FT5206_REG_INT, 1, &int_ctrl);

    // 3. 有效触摸门限 (0x80) = 70 (默认值, 越小越灵敏)
    uint8_t threshold = 70;
    FT5206_WriteLen(FT5206_REG_THRESH, 1, &threshold);

    // 4. 激活周期 (0x88) = 14 (建议范围 3~14, 不小于 12)
    uint8_t period = 14;
    FT5206_WriteLen(FT5206_REG_PERIOD, 1, &period);
}

/* ========== FT5206 触摸扫描 ========== */

uint8_t FT5206_Scan(FT5206_TouchData_t *touch_data)
{
    uint8_t status;
    uint8_t i;

    // 读取触摸状态寄存器 (0x02)
    // 低 4 位 TD[3:0] = 触摸点数 (1~5), 0 表示无触摸
    FT5206_ReadLen(FT5206_REG_STATUS, 1, &status);
    touch_data->point_num = status & 0x0F;

    if (touch_data->point_num > FT5206_MAX_TOUCH) {
        touch_data->point_num = FT5206_MAX_TOUCH;
    }

    if (touch_data->point_num == 0) {
        return 0;  // 无触摸
    }

    // 读取各触摸点数据 (每个点 4 字节, 起始地址 0x03 + i*6)
    // 注: 手册显示触摸点之间间隔 6 字节 (0x03~0x06, 0x09~0x0C, 0x0F~0x12, ...)
    //     实际是 0x03 + i*6: 0x03, 0x09, 0x0F, 0x15, 0x1B
    for (i = 0; i < touch_data->point_num; i++) {
        uint8_t buf[4];
        uint8_t reg = FT5206_REG_TD0 + i * 6;  // 0x03, 0x09, 0x0F, 0x15, 0x1B
        FT5206_ReadLen(reg, 4, buf);

        // Byte 0: [7:6]=Event FLAG, [3:0]=X[11:8]
        touch_data->points[i].event    = (buf[0] >> 6) & 0x03;
        touch_data->points[i].x        = ((uint16_t)(buf[0] & 0x0F) << 8) | buf[1];

        // Byte 2: [7:4]=Touch ID, [3:0]=Y[11:8]
        touch_data->points[i].track_id = (buf[2] >> 4) & 0x0F;
        touch_data->points[i].y        = ((uint16_t)(buf[2] & 0x0F) << 8) | buf[3];
    }

    return 1;  // 有触摸
}
