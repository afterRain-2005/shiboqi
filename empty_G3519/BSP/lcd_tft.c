/**
 * @file    lcd_tft.c
 * @brief   SSD1963 7寸 TFT LCD 驱动 (800x480) — 8080 并行接口
 * @note    严格移植自正点原子 STM32 例程 (lcd.c)
 *          将 FSMC 操作替换为 GPIO 模拟 8080 并行时序
 *
 * 移植对应关系:
 *   LCD_WR_REG(cmd)       → RS=0, 写 8080 总线
 *   LCD_WR_DATA(data)     → RS=1, 写 8080 总线
 *   LCD->LCD_RAM          → LCD_WriteBus(data) + RS=1
 *   LCD->LCD_REG          → LCD_WR_REG(reg)
 *   delay_ms / delay_us   → LCD_delay_ms / LCD_delay_us
 */

#include "lcd_tft.h"
#include "lcdfont.h"

/* ========== 全局变量 (移植自正点原子) ========== */
_lcd_dev lcddev;
uint16_t POINT_COLOR = COLOR_BLACK;   // 画笔颜色
uint16_t BACK_COLOR  = COLOR_WHITE;   // 背景颜色

/* ========== 延时函数 ========== */
// G3519 @ 80 MHz, 1 us ≈ 80 cycles
void LCD_delay_us(uint32_t us)
{
    // 简单循环延时, 每次循环约 4 个 cycle
    volatile uint32_t count = us * (CPUCLK_FREQ / 1000000) / 4;
    while (count--) {
        __NOP();
    }
}

void LCD_delay_ms(uint32_t ms)
{
    while (ms--) {
        LCD_delay_us(1000);
    }
}

/* ========== 8080 并行接口底层函数 ========== */

/**
 * @brief  将 8-bit 数据映射到 GPIOB 非连续引脚
 * @note   bit0→PB4, bit1→PB5, bit2→PB10, bit3→PB11,
 *         bit4→PB14, bit5→PB15, bit6→PB16, bit7→PB17
 *
 * 位映射推导:
 *   bit0 → PB4:   (data & 0x01) << 4
 *   bit1 → PB5:   (data & 0x02) << 4
 *   bit2 → PB10:  (data & 0x04) << 8
 *   bit3 → PB11:  (data & 0x08) << 8
 *   bit4 → PB14:  (data & 0x10) << 10
 *   bit5 → PB15:  (data & 0x20) << 10
 *   bit6 → PB16:  (data & 0x40) << 10
 *   bit7 → PB17:  (data & 0x80) << 10
 */
static inline void LCD_SetDataBus(uint8_t data)
{
    uint32_t val = GPIOB->DOUT31_0;
    val &= ~(LCD_DATA_PINS);
    val |= ((data & 0x03) << 4)   |   // bit0,1 → PB4,PB5
           ((data & 0x0C) << 8)   |   // bit2,3 → PB10,PB11
           ((data & 0xF0) << 10);     // bit4,5,6,7 → PB14,PB15,PB16,PB17
    GPIOB->DOUT31_0 = val;
}

/**
 * @brief  8080 并行写一个字节, WR 上升沿锁存
 */
static inline void LCD_WriteBus(uint8_t data)
{
    LCD_SetDataBus(data);
    __NOP(); __NOP();        // tDS ≥10ns 数据建立时间 (WR 拉低前数据须稳定)
    LCD_WR_LOW();
    __NOP(); __NOP(); __NOP();   // tWRL ≥15ns WR 低电平保持时间
    LCD_WR_HIGH();          // 上升沿锁存
    __NOP(); __NOP();       // tWRH ≥15ns WR 高电平保持时间 (连续写时必需)
}

/**
 * @brief  从 SSD1963 读取 8-bit 数据 (8080 并行读)
 * @note   需要将数据引脚切换为输入模式
 *         反向映射: PB4→bit0, PB5→bit1, PB10→bit2, PB11→bit3,
 *                   PB14→bit4, PB15→bit5, PB16→bit6, PB17→bit7
 */
static inline uint8_t LCD_ReadDataBus(void)
{
    // 数据引脚切换为输入
    GPIOB->DOECLR31_0 = LCD_DATA_PINS;
    LCD_RS_HIGH();
    LCD_CS_LOW();
    LCD_RD_LOW();
    __NOP(); __NOP(); __NOP();   // 读数据建立时间
    uint32_t pins = GPIOB->DIN31_0;
    LCD_RD_HIGH();
    LCD_CS_HIGH();
    // 恢复为输出
    GPIOB->DOESET31_0 = LCD_DATA_PINS;

    return ((pins >> 4)  & 0x03)   |   // PB4,PB5  → bit0,1
           ((pins >> 8)  & 0x0C)   |   // PB10,PB11 → bit2,3
           ((pins >> 10) & 0xF0);     // PB14~PB17 → bit4,5,6,7
}

/* ========== 命令/数据写入 (对应正点原子 LCD_WR_REG / LCD_WR_DATA) ========== */

/**
 * @brief  写命令 (RS=0)
 * @note   对应正点原子: LCD_WR_REG(cmd)
 */
void LCD_WR_REG(uint16_t reg)
{
    LCD_RS_LOW();    // 命令模式
    LCD_CS_LOW();
    LCD_WriteBus(reg & 0xFF);
    LCD_CS_HIGH();
}

/**
 * @brief  写 8-bit 命令参数 (RS=1, 单字节)
 * @note   8-bit 8080 接口模式下, SSD1963 命令参数本身为 8-bit,
 *         必须只写一个字节, 否则参数序列错位导致初始化失败
 *         (此函数对应 STM32 16-bit FSMC 下 LCD_WR_DATA(8bit值) 的行为:
 *          FSMC 发 16-bit, SSD1963 取低 8 位作为参数)
 */
void LCD_WR_REG_PARAM(uint8_t param)
{
    LCD_RS_HIGH();   // 数据模式
    LCD_CS_LOW();
    LCD_WriteBus(param);
    LCD_CS_HIGH();
}

/**
 * @brief  写 16-bit 像素数据 (RS=1, 拆为两个字节)
 * @note   仅用于写 RGB565 像素 (16-bit), 不能用于写命令参数!
 *         命令参数请用 LCD_WR_REG_PARAM()
 */
void LCD_WR_DATA(uint16_t data)
{
    LCD_RS_HIGH();   // 数据模式
    LCD_CS_LOW();
    LCD_WriteBus((data >> 8) & 0xFF);   // 高字节
    LCD_WriteBus(data & 0xFF);           // 低字节
    LCD_CS_HIGH();
}

/**
 * @brief  写寄存器 (命令 + 8-bit 参数)
 * @note   对应正点原子: LCD_WriteReg(LCD_Reg, LCD_RegValue)
 *         SSD1963 寄存器参数为 8-bit, 用 LCD_WR_REG_PARAM 写入
 */
void LCD_WriteReg(uint16_t LCD_Reg, uint16_t LCD_RegValue)
{
    LCD_WR_REG(LCD_Reg);
    LCD_WR_REG_PARAM(LCD_RegValue & 0xFF);
}

/**
 * @brief  读寄存器
 * @note   对应正点原子: LCD_ReadReg(LCD_Reg)
 */
uint16_t LCD_ReadReg(uint16_t LCD_Reg)
{
    LCD_WR_REG(LCD_Reg);
    uint16_t val = LCD_ReadDataBus();
    return val;
}

/**
 * @brief  准备写 GRAM
 * @note   对应正点原子: LCD_WriteRAM_Prepare()
 */
void LCD_WriteRAM_Prepare(void)
{
    LCD_WR_REG(lcddev.wramcmd);
}

/**
 * @brief  写 GRAM 数据
 * @note   SSD1963 在 8-bit 总线下使用 24bpp RGB888 模式 (0xF0=0x00)
 *         每像素需要写 3 字节: R, G, B (各 8 位)
 *         本函数从 RGB565 提取 R/G/B 并扩展到 8 位
 *
 * RGB565 → RGB888 转换:
 *   R5 → R8: R << 3
 *   G6 → G8: G << 2
 *   B5 → B8: B << 3
 */
void LCD_WriteRAM(uint16_t RGB_Code)
{
    uint8_t r, g, b;

    /* 从 RGB565 提取并扩展到 RGB888 */
    r = (RGB_Code >> 11) & 0x1F;  r = (r << 3) | (r >> 2);  /* R5 → R8 */
    g = (RGB_Code >> 5)  & 0x3F;  g = (g << 2) | (g >> 4);  /* G6 → G8 */
    b = RGB_Code         & 0x1F;  b = (b << 3) | (b >> 2);  /* B5 → B8 */

    LCD_RS_HIGH();
    LCD_CS_LOW();
    LCD_WriteBus(r);              /* 写 R */
    LCD_WriteBus(g);              /* 写 G */
    LCD_WriteBus(b);              /* 写 B */
    LCD_CS_HIGH();
}

/* ========== 显示控制 (移植自正点原子 lcd.c 行131~141) ========== */

void LCD_DisplayOn(void)
{
    // SSD1963: 发送 Display On 命令
    LCD_WR_REG(0x29);
}

void LCD_DisplayOff(void)
{
    // SSD1963: 发送 Display Off 命令
    LCD_WR_REG(0x28);
}

/* ========== 光标设置 (移植自正点原子 lcd.c 行145~180) ========== */

void LCD_SetCursor(uint16_t Xpos, uint16_t Ypos)
{
    if (lcddev.id == 0X1963) {
        if (lcddev.dir == 0) {  // 竖屏时 X 坐标需要变换
            Xpos = lcddev.width - 1 - Xpos;
        }
        // SSD1963 8-bit 模式: 0x2A 参数 = SC_HI, SC_LO, EC_HI, EC_LO
        LCD_WR_REG(lcddev.setxcmd);
        LCD_WR_REG_PARAM(Xpos >> 8);
        LCD_WR_REG_PARAM(Xpos & 0xFF);
        LCD_WR_REG_PARAM(Xpos >> 8);
        LCD_WR_REG_PARAM(Xpos & 0xFF);
        LCD_WR_REG(lcddev.setycmd);
        LCD_WR_REG_PARAM(Ypos >> 8);
        LCD_WR_REG_PARAM(Ypos & 0xFF);
        LCD_WR_REG_PARAM(Ypos >> 8);
        LCD_WR_REG_PARAM(Ypos & 0xFF);
    } else {
        LCD_WR_REG(lcddev.setxcmd);
        LCD_WR_REG_PARAM(Xpos >> 8);
        LCD_WR_REG_PARAM(Xpos & 0XFF);
        LCD_WR_REG(lcddev.setycmd);
        LCD_WR_REG_PARAM(Ypos >> 8);
        LCD_WR_REG_PARAM(Ypos & 0XFF);
    }
}

/* ========== 扫描方向 (移植自正点原子 lcd.c 行184~275) ========== */

void LCD_Scan_Dir(uint8_t dir)
{
    uint16_t regval = 0;
    uint16_t temp;

    // 横屏时对 1963 不改变扫描方向; 竖屏时 1963 改变方向
    if ((lcddev.dir == 1 && lcddev.id != 0X1963) ||
        (lcddev.dir == 0 && lcddev.id == 0X1963)) {
        switch (dir) {
            case L2R_U2D: dir = U2D_L2R; break;
            case R2L_U2D: dir = U2D_R2L; break;
            case L2R_D2U: dir = D2U_L2R; break;
            case R2L_D2U: dir = D2U_R2L; break;
            case U2D_L2R: dir = L2R_U2D; break;
            case U2D_R2L: dir = R2L_U2D; break;
            case D2U_L2R: dir = L2R_D2U; break;
            case D2U_R2L: dir = R2L_D2U; break;
        }
    }

    // 根据方向设置寄存器值
    switch (dir) {
        case L2R_U2D: regval |= (0 << 7) | (0 << 6) | (0 << 5); break;
        case R2L_U2D: regval |= (0 << 7) | (1 << 6) | (0 << 5); break;
        case L2R_D2U: regval |= (1 << 7) | (0 << 6) | (0 << 5); break;
        case R2L_D2U: regval |= (1 << 7) | (1 << 6) | (0 << 5); break;
        case U2D_L2R: regval |= (0 << 7) | (0 << 6) | (1 << 5); break;
        case U2D_R2L: regval |= (0 << 7) | (1 << 6) | (1 << 5); break;
        case D2U_L2R: regval |= (1 << 7) | (0 << 6) | (1 << 5); break;
        case D2U_R2L: regval |= (1 << 7) | (1 << 6) | (1 << 5); break;
    }

    // SSD1963 不需要 BGR
    // (正点原子: 5310/5510/1963 不需要 BGR, 其他 IC 需要 regval |= 0X08)

    LCD_WriteReg(0X36, regval);

    // 1963 不做坐标处理
    if (lcddev.id != 0X1963) {
        if (regval & 0X20) {
            if (lcddev.width < lcddev.height) {
                temp = lcddev.width;
                lcddev.width = lcddev.height;
                lcddev.height = temp;
            }
        } else {
            if (lcddev.width > lcddev.height) {
                temp = lcddev.width;
                lcddev.width = lcddev.height;
                lcddev.height = temp;
            }
        }
    }

    // 设置全屏窗口 (SSD1963 8-bit 模式: SC_HI, SC_LO, EC_HI, EC_LO)
    LCD_WR_REG(lcddev.setxcmd);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM((lcddev.width - 1) >> 8);
    LCD_WR_REG_PARAM((lcddev.width - 1) & 0XFF);
    LCD_WR_REG(lcddev.setycmd);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM((lcddev.height - 1) >> 8);
    LCD_WR_REG_PARAM((lcddev.height - 1) & 0XFF);
}

/* ========== 画点 (移植自正点原子 lcd.c 行280~315) ========== */

void LCD_DrawPoint(uint16_t x, uint16_t y)
{
    LCD_SetCursor(x, y);
    LCD_WriteRAM_Prepare();
    LCD_WriteRAM(POINT_COLOR);
}

void LCD_Fast_DrawPoint(uint16_t x, uint16_t y, uint32_t color)
{
    if (lcddev.id == 0X1963) {
        if (lcddev.dir == 0) x = lcddev.width - 1 - x;
        // SSD1963 8-bit 模式: 0x2A 参数 = SC_HI, SC_LO, EC_HI, EC_LO
        LCD_WR_REG(lcddev.setxcmd);
        LCD_WR_REG_PARAM(x >> 8);
        LCD_WR_REG_PARAM(x & 0xFF);
        LCD_WR_REG_PARAM(x >> 8);
        LCD_WR_REG_PARAM(x & 0xFF);
        LCD_WR_REG(lcddev.setycmd);
        LCD_WR_REG_PARAM(y >> 8);
        LCD_WR_REG_PARAM(y & 0xFF);
        LCD_WR_REG_PARAM(y >> 8);
        LCD_WR_REG_PARAM(y & 0xFF);
    }
    LCD_WR_REG(lcddev.wramcmd);
    LCD_WriteRAM(color);
}

/* ========== 背光设置 (移植自正点原子 lcd.c 行318~327) ========== */

void LCD_SSD_BackLightSet(uint8_t pwm)
{
    LCD_WR_REG(0xBE);                  // 配置 PWM 输出
    LCD_WR_REG_PARAM(0x05);            // 设置 PWM 频率
    LCD_WR_REG_PARAM((uint8_t)(pwm * 2.55)); // 设置 PWM 占空比 (0~100 → 0~255)
    LCD_WR_REG_PARAM(0x01);            // 设置 C
    LCD_WR_REG_PARAM(0xFF);            // 设置 D
    LCD_WR_REG_PARAM(0x00);            // 设置 E
    LCD_WR_REG_PARAM(0x00);            // 设置 F
}

/* ========== 显示方向 (移植自正点原子 lcd.c 行331~395) ========== */

void LCD_Display_Dir(uint8_t dir)
{
    if (dir == 0) {  // 竖屏
        lcddev.dir = 0;
        if (lcddev.id == 0X1963) {
            lcddev.wramcmd = 0X2C;
            lcddev.setxcmd = 0X2B;   // 竖屏: X 用 0x2B
            lcddev.setycmd = 0X2A;   // 竖屏: Y 用 0x2A
            lcddev.width  = 480;
            lcddev.height = 800;
        }
    } else {  // 横屏
        lcddev.dir = 1;
        if (lcddev.id == 0X1963) {
            lcddev.wramcmd = 0X2C;
            lcddev.setxcmd = 0X2A;   // 横屏: X 用 0x2A
            lcddev.setycmd = 0X2B;   // 横屏: Y 用 0x2B
            lcddev.width  = 800;
            lcddev.height = 480;
        }
    }
    LCD_Scan_Dir(DFT_SCAN_DIR);
}

/* ========== 设置窗口 (移植自正点原子 lcd.c 行400~441) ========== */

void LCD_Set_Window(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height)
{
    uint16_t twidth  = sx + width  - 1;
    uint16_t theight = sy + height - 1;

    if (lcddev.dir == 1 && lcddev.id == 0X1963) {
        // SSD1963 横屏 (8-bit 模式: SC_HI, SC_LO, EC_HI, EC_LO)
        LCD_WR_REG(lcddev.setxcmd);
        LCD_WR_REG_PARAM(sx >> 8);
        LCD_WR_REG_PARAM(sx & 0XFF);
        LCD_WR_REG_PARAM(twidth >> 8);
        LCD_WR_REG_PARAM(twidth & 0XFF);
        LCD_WR_REG(lcddev.setycmd);
        LCD_WR_REG_PARAM(sy >> 8);
        LCD_WR_REG_PARAM(sy & 0XFF);
        LCD_WR_REG_PARAM(theight >> 8);
        LCD_WR_REG_PARAM(theight & 0XFF);
    } else if (lcddev.id == 0X1963) {
        // SSD1963 竖屏特殊处理
        sx = lcddev.width - width - sx;
        height = sy + height - 1;
        LCD_WR_REG(lcddev.setxcmd);
        LCD_WR_REG_PARAM(sx >> 8);
        LCD_WR_REG_PARAM(sx & 0XFF);
        LCD_WR_REG_PARAM((sx + width - 1) >> 8);
        LCD_WR_REG_PARAM((sx + width - 1) & 0XFF);
        LCD_WR_REG(lcddev.setycmd);
        LCD_WR_REG_PARAM(sy >> 8);
        LCD_WR_REG_PARAM(sy & 0XFF);
        LCD_WR_REG_PARAM(height >> 8);
        LCD_WR_REG_PARAM(height & 0XFF);
    }
}

/* ========== 清屏 (移植自正点原子 lcd.c 行1959~1973) ========== */

void LCD_Clear(uint32_t color)
{
    uint32_t index = 0;
    uint32_t totalpoint = lcddev.width;
    totalpoint *= lcddev.height;

    /* 设置全屏窗口 (SC=0, EC=width-1, SP=0, EP=height-1)
     * 注意: 不能调用 LCD_SetCursor, 它会把 EC/EP 设成 SC/SP,
     * 导致窗口变成 1x1, 后续连续 GRAM 写入无法地址自增 */
    LCD_WR_REG(lcddev.setxcmd);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM((lcddev.width - 1) >> 8);
    LCD_WR_REG_PARAM((lcddev.width - 1) & 0xFF);
    LCD_WR_REG(lcddev.setycmd);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM(0);
    LCD_WR_REG_PARAM((lcddev.height - 1) >> 8);
    LCD_WR_REG_PARAM((lcddev.height - 1) & 0xFF);

    LCD_WriteRAM_Prepare();        /* 发送 0x2C, 开始写 GRAM */
    for (index = 0; index < totalpoint; index++) {
        LCD_WriteRAM(color);
    }
}

/* ========== 填充 (移植自正点原子 lcd.c 行1974~1985) ========== */

void LCD_Fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint32_t color)
{
    uint16_t i, j;
    uint16_t width  = ex - sx + 1;
    uint16_t height = ey - sy + 1;

    /* 设置矩形窗口 (SC=sx, EC=ex, SP=sy, EP=ey)
     * 注意: 不能调用 LCD_SetCursor, 它会把 EC/EP 设成 SC/SP,
     * 导致窗口变成 1x1, 后续连续 GRAM 写入无法地址自增 */
    LCD_WR_REG(lcddev.setxcmd);
    LCD_WR_REG_PARAM(sx >> 8);
    LCD_WR_REG_PARAM(sx & 0xFF);
    LCD_WR_REG_PARAM(ex >> 8);
    LCD_WR_REG_PARAM(ex & 0xFF);
    LCD_WR_REG(lcddev.setycmd);
    LCD_WR_REG_PARAM(sy >> 8);
    LCD_WR_REG_PARAM(sy & 0xFF);
    LCD_WR_REG_PARAM(ey >> 8);
    LCD_WR_REG_PARAM(ey & 0xFF);

    LCD_WriteRAM_Prepare();        /* 发送 0x2C, 开始写 GRAM */
    for (i = 0; i < height; i++) {
        for (j = 0; j < width; j++) {
            LCD_WriteRAM(color);
        }
    }
}

/* ========== 颜色填充 (移植自正点原子 lcd.c 行1989~2001) ========== */

void LCD_Color_Fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t *color)
{
    uint16_t height, width;
    uint16_t i, j;
    width  = ex - sx + 1;
    height = ey - sy + 1;

    /* 设置矩形窗口 (同 LCD_Fill, 不能用 LCD_SetCursor) */
    LCD_WR_REG(lcddev.setxcmd);
    LCD_WR_REG_PARAM(sx >> 8);
    LCD_WR_REG_PARAM(sx & 0xFF);
    LCD_WR_REG_PARAM(ex >> 8);
    LCD_WR_REG_PARAM(ex & 0xFF);
    LCD_WR_REG(lcddev.setycmd);
    LCD_WR_REG_PARAM(sy >> 8);
    LCD_WR_REG_PARAM(sy & 0xFF);
    LCD_WR_REG_PARAM(ey >> 8);
    LCD_WR_REG_PARAM(ey & 0xFF);

    LCD_WriteRAM_Prepare();
    for (i = 0; i < height; i++) {
        for (j = 0; j < width; j++) {
            LCD_WriteRAM(color[i * width + j]);
        }
    }
}

/* ========== 显示 RGB565 图片数组 (常量数据, 适合存放于 Flash) ==========
 * 与 LCD_Color_Fill 区别: 接受 const 指针, 可直接传入 Flash 中的图片数组
 */
void LCD_ShowImage(uint16_t x, uint16_t y, uint16_t width, uint16_t height, const uint16_t *img)
{
    uint16_t ex, ey;
    uint16_t i, j;
    uint32_t k = 0;

    if (img == NULL || width == 0 || height == 0) return;

    /* 边界裁剪 */
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT) return;
    ex = x + width - 1;
    ey = y + height - 1;
    if (ex >= LCD_WIDTH)  ex = LCD_WIDTH - 1;
    if (ey >= LCD_HEIGHT) ey = LCD_HEIGHT - 1;

    /* 设置矩形窗口 */
    LCD_WR_REG(lcddev.setxcmd);
    LCD_WR_REG_PARAM(x >> 8);
    LCD_WR_REG_PARAM(x & 0xFF);
    LCD_WR_REG_PARAM(ex >> 8);
    LCD_WR_REG_PARAM(ex & 0xFF);
    LCD_WR_REG(lcddev.setycmd);
    LCD_WR_REG_PARAM(y >> 8);
    LCD_WR_REG_PARAM(y & 0xFF);
    LCD_WR_REG_PARAM(ey >> 8);
    LCD_WR_REG_PARAM(ey & 0xFF);

    LCD_WriteRAM_Prepare();
    for (i = 0; i < height; i++) {
        for (j = 0; j < width; j++) {
            if (x + j < LCD_WIDTH && y + i < LCD_HEIGHT) {
                LCD_WriteRAM(img[k]);
            }
            k++;
        }
    }
}

/* ========== 画线 (移植自正点原子 lcd.c 行2005~2038) ========== */

void LCD_DrawLine(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    uint16_t t;
    int xerr = 0, yerr = 0, delta_x, delta_y, distance;
    int incx, incy, uRow, uCol;

    delta_x = x2 - x1;
    delta_y = y2 - y1;
    uRow = x1;
    uCol = y1;

    if (delta_x > 0) incx = 1;
    else if (delta_x == 0) incx = 0;
    else { incx = -1; delta_x = -delta_x; }

    if (delta_y > 0) incy = 1;
    else if (delta_y == 0) incy = 0;
    else { incy = -1; delta_y = -delta_y; }

    if (delta_x > delta_y) distance = delta_x;
    else distance = delta_y;

    for (t = 0; t <= distance + 1; t++) {
        LCD_DrawPoint(uRow, uCol);
        xerr += delta_x;
        yerr += delta_y;
        if (xerr > distance) {
            xerr -= distance;
            uRow += incx;
        }
        if (yerr > distance) {
            yerr -= distance;
            uCol += incy;
        }
    }
}

/* ========== 画矩形 (移植自正点原子 lcd.c 行2041~2047) ========== */

void LCD_DrawRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    LCD_DrawLine(x1, y1, x2, y1);
    LCD_DrawLine(x1, y1, x1, y2);
    LCD_DrawLine(x1, y2, x2, y2);
    LCD_DrawLine(x2, y1, x2, y2);
}

/* ========== 画圆 (移植自正点原子 lcd.c 行2051~2076) ========== */

void LCD_Draw_Circle(uint16_t x0, uint16_t y0, uint8_t r)
{
    int a, b;
    int di;
    a = 0; b = r;
    di = 3 - (r << 1);
    while (a <= b) {
        LCD_DrawPoint(x0 + a, y0 - b);
        LCD_DrawPoint(x0 + b, y0 - a);
        LCD_DrawPoint(x0 + b, y0 + a);
        LCD_DrawPoint(x0 + a, y0 + b);
        LCD_DrawPoint(x0 - a, y0 + b);
        LCD_DrawPoint(x0 - b, y0 + a);
        LCD_DrawPoint(x0 - a, y0 - b);
        LCD_DrawPoint(x0 - b, y0 - a);
        a++;
        if (di < 0) {
            di += 4 * a + 6;
        } else {
            di += 10 + 4 * (a - b);
            b--;
        }
    }
}

/* ========== 显示字符 (移植自正点原子 lcd.c 行2082~2111) ========== */

void LCD_ShowChar(uint16_t x, uint16_t y, uint8_t num, uint8_t size, uint8_t mode)
{
    uint8_t temp, t1, t;
    uint16_t y0 = y;
    uint8_t csize = (size / 8 + ((size % 8) ? 1 : 0)) * (size / 2);
    num = num - ' ';
    for (t = 0; t < csize; t++) {
        if (size == 12)       temp = asc2_1206[num][t];
        else if (size == 16)  temp = asc2_1608[num][t];
        else if (size == 24)  temp = asc2_2412[num][t];
        else if (size == 32)  temp = asc2_3216[num][t];
        else return;

        for (t1 = 0; t1 < 8; t1++) {
            if (temp & 0x80)
                LCD_Fast_DrawPoint(x, y, POINT_COLOR);
            else if (mode == 0)
                LCD_Fast_DrawPoint(x, y, BACK_COLOR);
            temp <<= 1;
            y++;
            if (y >= lcddev.height) return;
            if ((y - y0) == size) {
                y = y0;
                x++;
                if (x >= lcddev.width) return;
                break;
            }
        }
    }
}

/* ========== m^n 函数 (移植自正点原子 lcd.c 行2114~2119) ========== */

static uint32_t LCD_Pow(uint8_t m, uint8_t n)
{
    uint32_t result = 1;
    while (n--) result *= m;
    return result;
}

/* ========== 显示数字 (移植自正点原子 lcd.c 行2126~2144) ========== */

void LCD_ShowNum(uint16_t x, uint16_t y, uint32_t num, uint8_t len, uint8_t size)
{
    uint8_t t, temp;
    uint8_t enshow = 0;
    for (t = 0; t < len; t++) {
        temp = (num / LCD_Pow(10, len - t - 1)) % 10;
        if (enshow == 0 && t < (len - 1)) {
            if (temp == 0) {
                LCD_ShowChar(x + (size / 2) * t, y, ' ', size, 0);
                continue;
            } else {
                enshow = 1;
            }
        }
        LCD_ShowChar(x + (size / 2) * t, y, temp + '0', size, 0);
    }
}

/* ========== 显示数字(高位为0也显示) (移植自正点原子 lcd.c 行2154~2173) ========== */

void LCD_ShowxNum(uint16_t x, uint16_t y, uint32_t num, uint8_t len, uint8_t size, uint8_t mode)
{
    uint8_t t, temp;
    uint8_t enshow = 0;
    for (t = 0; t < len; t++) {
        temp = (num / LCD_Pow(10, len - t - 1)) % 10;
        if (enshow == 0 && t < (len - 1)) {
            if (temp == 0) {
                if (mode & 0X80)
                    LCD_ShowChar(x + (size / 2) * t, y, '0', size, mode & 0X01);
                else
                    LCD_ShowChar(x + (size / 2) * t, y, ' ', size, mode & 0X01);
                continue;
            } else {
                enshow = 1;
            }
        }
                                                LCD_ShowChar(x + (size / 2) * t, y, temp + '0', size, mode & 0X01);
    }
}

/* ========== 显示字符串 (移植自正点原子 lcd.c 行2179~2192) ========== */

void LCD_ShowString(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint8_t size, uint8_t *p)
{
    uint8_t x0 = x;
    width  += x;
    height += y;
    while ((*p <= '~') && (*p >= ' ')) {
        if (x >= width) { x = x0; y += size; }
        if (y >= height) break;
        LCD_ShowChar(x, y, *p, size, 0);
        x += size / 2;
        p++;
    }
}

/* ================================================================== */
/*                    SSD1963 初始化 (核心移植部分)                      */
/* 严格移植自正点原子 lcd.c 行1871~1943 的 SSD1963 初始化序列            */
/* ================================================================== */

void LCD_Init(void)
{
    /* ---- 0. GPIO 初始化已由 SysConfig (SYSCFG_DL_GPIO_init) 完成 ---- */
    // 数据总线: PB4(D0), PB5(D1), PB10(D2), PB11(D3), PB14(D4), PB15(D5), PB16(D6), PB17(D7)
    // 控制线: PC4(RD), PC5(WR), PC8(RS/OLED_DC), PC9(CS/OLED_CS), PB23(RST/OLED_RES)
    // 以上引脚均在 ti_msp_dl_config.c 中配置为推挽输出，初始低电平

    // 控制线初始状态: CS=高, RS=高, WR=高, RD=高, RST=高
    LCD_CS_HIGH();
    LCD_RS_HIGH();
    LCD_WR_HIGH();
    LCD_RD_HIGH();
    LCD_RST_HIGH();
    LCD_BL_OFF();

    /* ---- 1. 硬件复位 (延长到 50ms，确保 SSD1963 完全复位内部状态机) ----
     * 对比 STM32 FSMC 例程使用 100ms，原 10ms 在 SSD1963 异常状态下
     * 可能不足以完全复位，导致 5 次 RST 周期性黑屏/花屏现象 */
    LCD_RST_LOW();
    LCD_delay_ms(50);
    LCD_RST_HIGH();
    LCD_delay_ms(50);
    LCD_delay_ms(50);                       // 总共等待 100ms，让内部状态稳定

    /* ---- 2. 设置 LCD ID ---- */
    // 注意: 8-bit 8080 模式下读取 SSD1963 ID 较复杂 (需哑读且字节拆分),
    // 正点原子原版通过 16-bit FSMC 读 ID, 在 8-bit GPIO 模拟下不直接适用。
    // 已知使用 SSD1963, 直接设置 ID 为 0x1963
    lcddev.id = 0X1963;

    /* ---- 3. SSD1963 初始化序列 ----
     * 参考网络例程调整顺序: 软复位放在 PLL 配置之前，PLL 切换后不再发软复位
     * (原正点原子顺序在 PLL 切换后发软复位 0x01，可能导致 SSD1963 内部
     *  PLL/系统时钟状态不一致，是 5 次 RST 周期现象的可疑根因) */
    if (lcddev.id == 0X1963) {
        // 先发软复位，确保 SSD1963 处于已知状态 (参考 CSDN ssd1963fb_hard_init)
        LCD_WR_REG(0x01);                   // 软复位
        LCD_delay_ms(50);

        // Set PLL with OSC = 10MHz (hardware),
        // Multiplier N = 29, VCO = OSC*(N+1) = 300MHz
        LCD_WR_REG(0xE2);                   // Set PLL MN
        LCD_WR_REG_PARAM(0x1D);             // 参数1: N = 29 (0x1D)
        LCD_WR_REG_PARAM(0x02);             // 参数2: Divider M = 2, PLL = 300/(M+1) = 100MHz
        LCD_WR_REG_PARAM(0x04);             // 参数3: Validate M and N values
        LCD_delay_us(100);

        LCD_WR_REG(0xE0);                   // Start PLL command
        LCD_WR_REG_PARAM(0x01);             // enable PLL
        LCD_delay_ms(50);                   // 延长 PLL 锁定等待 (原 10ms 可能不足)

        LCD_WR_REG(0xE0);                   // Start PLL command again
        LCD_WR_REG_PARAM(0x03);             // now, use PLL output as system clock
        LCD_delay_ms(50);                   // 延长等待 (原 12ms 可能不足)

        // 不再发软复位！PLL 切换后 SSD1963 处于稳定状态，发软复位可能导致状态不一致

        // 设置像素频率, 33MHz
        LCD_WR_REG(0xE6);                   // Set LSHIFT freq
        LCD_WR_REG_PARAM(0x2F);
        LCD_WR_REG_PARAM(0xFF);
        LCD_WR_REG_PARAM(0xFF);

        // 设置 LCD 模式
        LCD_WR_REG(0xB0);                   // Set LCD panel
        LCD_WR_REG_PARAM(0x20);             // 24位模式
        LCD_WR_REG_PARAM(0x00);             // TFT 模式
        LCD_WR_REG_PARAM((SSD_HOR_RESOLUTION - 1) >> 8);     // 设置 LCD 水平像素 高字节
        LCD_WR_REG_PARAM((SSD_HOR_RESOLUTION - 1) & 0xFF);   // 设置 LCD 水平像素 低字节
        LCD_WR_REG_PARAM((SSD_VER_RESOLUTION - 1) >> 8);     // 设置 LCD 垂直像素 高字节
        LCD_WR_REG_PARAM((SSD_VER_RESOLUTION - 1) & 0xFF);   // 设置 LCD 垂直像素 低字节
        LCD_WR_REG_PARAM(0x00);             // RGB 序列: 0x00=RGB (0x08=BGR 测试失败)

        // Set horizontal period
        LCD_WR_REG(0xB4);
        LCD_WR_REG_PARAM((SSD_HT - 1) >> 8);
        LCD_WR_REG_PARAM((SSD_HT - 1) & 0xFF);
        LCD_WR_REG_PARAM(SSD_HPS >> 8);
        LCD_WR_REG_PARAM(SSD_HPS & 0xFF);
        LCD_WR_REG_PARAM(SSD_HOR_PULSE_WIDTH - 1);
        LCD_WR_REG_PARAM(0x00);
        LCD_WR_REG_PARAM(0x00);
        LCD_WR_REG_PARAM(0x00);

        // Set vertical period
        LCD_WR_REG(0xB6);
        LCD_WR_REG_PARAM((SSD_VT - 1) >> 8);
        LCD_WR_REG_PARAM((SSD_VT - 1) & 0xFF);
        LCD_WR_REG_PARAM(SSD_VPS >> 8);
        LCD_WR_REG_PARAM(SSD_VPS & 0xFF);
        LCD_WR_REG_PARAM(SSD_VER_FRONT_PORCH - 1);
        LCD_WR_REG_PARAM(0x00);
        LCD_WR_REG_PARAM(0x00);

        // 设置 SSD1963 像素数据接口为 8-bit 24bpp (RGB888)
        // 重要: SSD1963 在 8-bit 总线下不支持 16-bit 565 模式!
        //   0x02/0x03 = 16-bit 565 → 颜色错乱 (黑色变橙色/黄色)
        //   0x00 = 8-bit 24bpp → 每像素 3 字节 (R, G, B), 8-bit 总线下唯一可靠模式
        // 参考: https://community.ugfx.io/topic/580-ugfx-ssd1963-8-bit-interface-16bbp565-issue/
        // 2026-07-05: 从 0x02 改为 0x00, 修复颜色错乱问题
        LCD_WR_REG(0xF0);                   // Set Pixel Data Interface
        LCD_WR_REG_PARAM(0x00);             // 8-bit 24bpp (RGB888)

        // 开启显示
        LCD_WR_REG(0x29);                   // Set display on

        // 设置 PWM 输出 — 背光通过占空比可调
        LCD_WR_REG(0xD0);                   // 设置自动白平衡 DBC
        LCD_WR_REG_PARAM(0x00);             // disable

        LCD_WR_REG(0xBE);                   // 配置 PWM 输出
        LCD_WR_REG_PARAM(0x05);             // 1 设置 PWM 频率
        LCD_WR_REG_PARAM(0xFE);             // 2 设置 PWM 占空比
        LCD_WR_REG_PARAM(0x01);             // 3 设置 C
        LCD_WR_REG_PARAM(0x00);             // 4 设置 D
        LCD_WR_REG_PARAM(0x00);             // 5 设置 E
        LCD_WR_REG_PARAM(0x00);             // 6 设置 F

        // 设置 GPIO 配置
        LCD_WR_REG(0xB8);
        LCD_WR_REG_PARAM(0x03);             // 2 个 IO 口设置成输出
        LCD_WR_REG_PARAM(0x01);             // GPIO 使用正常的 IO 功能

        LCD_WR_REG(0xBA);
        LCD_WR_REG_PARAM(0X01);             // GPIO[1:0] = 01, 控制 LCD 方向

        LCD_SSD_BackLightSet(100);          // 背光设置为最亮
    }

    /* ---- 4. 初始化显示方向 (移植自正点原子 lcd.c 行1953~1955) ---- */
    LCD_Display_Dir(1);     // 默认横屏 (800x480)
    LCD_BL_ON();            // 点亮背光
    LCD_Clear(COLOR_WHITE); // 清屏为白色
}
