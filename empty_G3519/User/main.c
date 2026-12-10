#include "ti_msp_dl_config.h"
#include "lcd_tft.h"

/* scope_main 定义在 BSP/scope_main.c, 示波器主循环 (键盘交互版) */
extern void scope_main(void);
/* scope_touch_test 定义在 BSP/scope_touch.c, FT5206 触摸硬件诊断 (已弃用, 备用) */
extern void scope_touch_test(void);

/* ===== 调试入口选择 =====
 * 默认 0: 进入示波器主循环 (键盘交互: 8/2/4/6/5/0/x)
 * 改成 1: 进入 FT5206 触摸硬件诊断界面 (已弃用, 触摸改键盘后不再使用)
 *          保留代码作为备用, 如未来重新启用触屏可改回 1 排查
 */
#define RUN_TOUCH_TEST   0


int main(void)
{
    /* 1. 系统初始化 (GPIO/UART/SPI/I2C 由 SysConfig 配置) */
    SYSCFG_DL_init();

    /* 2. LCD 初始化 (末尾会清屏为白色) */
    LCD_Init();

    /* 3. LED_L1 亮: 系统初始化完成 */
    DL_GPIO_setPins(LED_L1_PORT, LED_L1_PIN);

#if RUN_TOUCH_TEST
    /* 4a. 进入 FT5206 触摸硬件诊断 (已弃用, 永不返回) */
    scope_touch_test();
#else
    /* 4b. 进入示波器主循环 (键盘交互, 永不返回) */
    scope_main();
#endif

    while (1) {
        /* 不应到达这里 */
    }
}
                                         