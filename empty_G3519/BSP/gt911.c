/**
 * @file    gt911.c
 * @brief   GT911 电容触摸屏驱动 — GPIO 模拟 I2C
 * @note    移植自正点原子触摸驱动，使用 GPIO bit-bang I2C
 *          G3519 硬件 I2C1 引脚被占用，故使用 GPIO 模拟
 *
 * I2C 时序参考:
 *   SCL 频率: ~400 kHz (G3519 @ 80 MHz, 每半周期 ~100 个 cycle)
 *   START: SDA 高→低 (SCL 为高)
 *   STOP:  SDA 低→高 (SCL 为高)
 *   ACK:   第 9 个时钟, 从机拉低 SDA
 */

#include "gt911.h"

/* ========== GPIO 方向切换 (SDA) ========== */

static inline void GT911_SDA_OUT(void)
{
    // PB19 设为输出
    GPIOB->DOESET31_0 = DL_GPIO_PIN_19;
}

static inline void GT911_SDA_IN(void)
{
    // PB19 设为输入
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_19;
}

/* ========== I2C 延时 (约 400kHz) ========== */

static inline void GT911_I2C_Delay(void)
{
    // G3519 @ 80 MHz, 每次循环约 4 cycle
    // 400 kHz I2C 需要半周期 1.25 us ≈ 100 cycle ≈ 25 次循环
    volatile uint8_t count = 20;
    while (count--) { __NOP(); }
}

/* ========== I2C 基本操作 ========== */

static void GT911_I2C_Start(void)
{
    GT911_SDA_OUT();
    GT911_SDA_HIGH();
    GT911_SCL_HIGH();
    GT911_I2C_Delay();
    GT911_SDA_LOW();   // START: SDA 高→低, SCL 为高
    GT911_I2C_Delay();
    GT911_SCL_LOW();
}

static void GT911_I2C_Stop(void)
{
    GT911_SDA_OUT();
    GT911_SCL_LOW();
    GT911_SDA_LOW();
    GT911_I2C_Delay();
    GT911_SCL_HIGH();
    GT911_I2C_Delay();
    GT911_SDA_HIGH();  // STOP: SDA 低→高, SCL 为高
    GT911_I2C_Delay();
}

static uint8_t GT911_I2C_Wait_Ack(void)
{
    uint8_t ack;
    GT911_SDA_IN();
    GT911_SDA_HIGH();
    GT911_SCL_HIGH();
    GT911_I2C_Delay();
    ack = GT911_SDA_READ() ? 1 : 0;
    GT911_SCL_LOW();
    GT911_I2C_Delay();
    return ack;
}

static void GT911_I2C_Ack(void)
{
    GT911_SDA_OUT();
    GT911_SCL_LOW();
    GT911_SDA_LOW();
    GT911_I2C_Delay();
    GT911_SCL_HIGH();
    GT911_I2C_Delay();
    GT911_SCL_LOW();
}

static void GT911_I2C_NAck(void)
{
    GT911_SDA_OUT();
    GT911_SCL_LOW();
    GT911_SDA_HIGH();
    GT911_I2C_Delay();
    GT911_SCL_HIGH();
    GT911_I2C_Delay();
    GT911_SCL_LOW();
}

static void GT911_I2C_SendByte(uint8_t data)
{
    uint8_t i;
    GT911_SDA_OUT();
    GT911_SCL_LOW();
    for (i = 0; i < 8; i++) {
        if (data & 0x80)
            GT911_SDA_HIGH();
        else
            GT911_SDA_LOW();
        data <<= 1;
        GT911_I2C_Delay();
        GT911_SCL_HIGH();
        GT911_I2C_Delay();
        GT911_SCL_LOW();
    }
}

static uint8_t GT911_I2C_ReadByte(uint8_t ack)
{
    uint8_t i, data = 0;
    GT911_SDA_IN();
    for (i = 0; i < 8; i++) {
        GT911_SCL_LOW();
        GT911_I2C_Delay();
        GT911_SCL_HIGH();
        data <<= 1;
        if (GT911_SDA_READ()) data |= 0x01;
        GT911_I2C_Delay();
    }
    if (ack)
        GT911_I2C_Ack();
    else
        GT911_I2C_NAck();
    return data;
}

/* ========== GT911 寄存器读写 ========== */

/**
 * @brief  从 GT911 读取多字节数据
 * @param  addr  I2C 设备地址 (7-bit 左移1位)
 * @param  reg   16-bit 寄存器地址
 * @param  len   读取长度
 * @param  buf   数据缓冲区
 */
void GT911_ReadLen(uint8_t addr, uint16_t reg, uint8_t len, uint8_t *buf)
{
    uint8_t i;
    GT911_I2C_Start();
    GT911_I2C_SendByte(addr);          // 写地址
    GT911_I2C_Wait_Ack();
    GT911_I2C_SendByte(reg >> 8);      // 寄存器高字节
    GT911_I2C_Wait_Ack();
    GT911_I2C_SendByte(reg & 0xFF);    // 寄存器低字节
    GT911_I2C_Wait_Ack();

    GT911_I2C_Start();                 // 重新开始
    GT911_I2C_SendByte(addr | 0x01);   // 读地址
    GT911_I2C_Wait_Ack();

    for (i = 0; i < len; i++) {
        buf[i] = GT911_I2C_ReadByte(i == (len - 1) ? 0 : 1);  // 最后一个字节 NACK
    }
    GT911_I2C_Stop();
}

/**
 * @brief  向 GT911 写入多字节数据
 * @param  addr  I2C 设备地址 (7-bit 左移1位)
 * @param  reg   16-bit 寄存器地址
 * @param  len   写入长度
 * @param  buf   数据缓冲区
 */
void GT911_WriteLen(uint8_t addr, uint16_t reg, uint8_t len, uint8_t *buf)
{
    uint8_t i;
    GT911_I2C_Start();
    GT911_I2C_SendByte(addr);          // 写地址
    GT911_I2C_Wait_Ack();
    GT911_I2C_SendByte(reg >> 8);      // 寄存器高字节
    GT911_I2C_Wait_Ack();
    GT911_I2C_SendByte(reg & 0xFF);    // 寄存器低字节
    GT911_I2C_Wait_Ack();

    for (i = 0; i < len; i++) {
        GT911_I2C_SendByte(buf[i]);
        GT911_I2C_Wait_Ack();
    }
    GT911_I2C_Stop();
}

/* ========== GT911 初始化 ========== */

void GT911_Init(void)
{
    uint8_t id_buf[4] = {0};

    /* ---- GPIO 初始化 ---- */
    // SCL: PB18 (PINCM44) - 输出
    DL_GPIO_initDigitalOutput(IOMUX_PINCM44);
    // SDA: PB19 (PINCM45) - 输出/输入切换 (I2C)
    DL_GPIO_initDigitalOutput(IOMUX_PINCM45);
    // INT: PB21 (PINCM49) - 输入
    DL_GPIO_initDigitalInput(IOMUX_PINCM49);
    // RST: PA15 (PINCM37) - 输出
    DL_GPIO_initDigitalOutput(IOMUX_PINCM37);

    // 使能输出 (SCL, SDA, RST)
    DL_GPIO_enableOutput(GPIOB, DL_GPIO_PIN_18 | DL_GPIO_PIN_19);
    DL_GPIO_enableOutput(GPIOA, DL_GPIO_PIN_15);

    // 初始状态: SCL=高, SDA=高, RST=高
    GT911_SCL_HIGH();
    GT911_SDA_HIGH();
    GT911_RST_HIGH();

    /*
     * GT911 I2C 地址选择:
     *   - RST 拉低期间, INT 拉低 → 地址 0x14
     *   - RST 拉低期间, INT 拉高/悬空 → 地址 0x5D
     * 我们使用 0x14
     */

    // 1. RST 拉低, INT 设为输出并拉低 → 设置 I2C 地址为 0x14
    GT911_RST_LOW();
    // 将 INT (PB21) 临时设为输出并拉低
    GPIOB->DOESET31_0 = DL_GPIO_PIN_21;   // PB21 输出
    DL_GPIO_clearPins(GPIOB, DL_GPIO_PIN_21);  // INT = 0
    // 延时等待地址锁存
    volatile uint32_t delay = 1000;
    while (delay--) { __NOP(); }

    // 2. 释放 RST
    GT911_RST_HIGH();
    delay = 10000;
    while (delay--) { __NOP(); }  // 约 10ms

    // 3. 释放 INT, 切换为输入 (下降沿中断)
    DL_GPIO_setPins(GPIOB, DL_GPIO_PIN_21);   // 先拉高
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_21;      // PB21 输入
    delay = 100000;
    while (delay--) { __NOP(); }  // 约 100ms

    // 4. 读取产品 ID 验证
    GT911_ReadLen(GT911_ADDR_W, GT911_REG_PID, 4, id_buf);
    // 预期: id_buf = "911\0" 或 "9117"

    // 5. 软件复位
    uint8_t reset_cmd = 0x02;
    GT911_WriteLen(GT911_ADDR_W, GT911_REG_RST, 1, &reset_cmd);
    delay = 30000;
    while (delay--) { __NOP(); }  // 约 30ms
    reset_cmd = 0x00;
    GT911_WriteLen(GT911_ADDR_W, GT911_REG_RST, 1, &reset_cmd);
    delay = 100000;
    while (delay--) { __NOP(); }  // 约 100ms
}

/* ========== GT911 触摸扫描 ========== */

uint8_t GT911_Scan(GT911_TouchData_t *touch_data)
{
    uint8_t status;
    uint8_t i;

    GT911_ReadLen(GT911_ADDR_W, GT911_REG_STATUS, 1, &status);

    if (status & 0x80) {
        // 数据就绪
        touch_data->point_num = status & 0x0F;
        if (touch_data->point_num > GT911_MAX_TOUCH) {
            touch_data->point_num = GT911_MAX_TOUCH;
        }

        // 读取各触摸点数据
        for (i = 0; i < touch_data->point_num; i++) {
            uint8_t buf[6];
            GT911_ReadLen(GT911_ADDR_W, GT911_REG_TD0 + i * 6, 6, buf);
            touch_data->points[i].track_id = buf[0];
            touch_data->points[i].x  = buf[1] | (buf[2] << 8);
            touch_data->points[i].y  = buf[3] | (buf[4] << 8);
            touch_data->points[i].size = buf[5];
        }

        // 清除状态寄存器 (写 0x00 表示已读取)
        uint8_t clr = 0x00;
        GT911_WriteLen(GT911_ADDR_W, GT911_REG_STATUS, 1, &clr);

        return 1;  // 有触摸
    }

    if (touch_data->point_num != 0) {
        touch_data->point_num = 0;
    }
    return 0;  // 无触摸
}
