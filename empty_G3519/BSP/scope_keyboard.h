/**
 * @file    scope_keyboard.h
 * @brief   示波器键盘事件封装 — 4x4 矩阵键盘 → 方向键 + OK 键
 * @note    在 Keyboard.c (4x4 矩阵扫描) 之上封装:
 *            1. 把数字键 '8'/'2'/'4'/'6'/'5' 映射为 上/下/左/右/OK
 *            2. 把 '0' 映射为 AUTO 快捷键, 'x' 映射为 Run/Stop 快捷键
 *            3. 边沿触发 (按下瞬间触发一次, 松开后才能再次触发)
 *
 * 硬件依赖:
 *   4x4 矩阵键盘引脚 (ti_msp_dl_config.h):
 *     H1~H4 (行, 输出) → PB6, PB7, PB8, PB9
 *     V1~V4 (列, 输入) → PB20, PB24, PB25, PB27
 *
 * 键盘物理布局 (Keys[] 数组索引 1~16, 见 Keyboard.h:14):
 *   ┌────┬────┬────┬────┐
 *   │ '7'│ '4'│ '1'│ 'x'│   'x' = Run/Stop 快捷键
 *   ├────┼────┼────┼────┤
 *   │ '8'│ '5'│ '2'│ '0'│   '8'=上 '5'=OK '2'=下 '0'=AUTO 快捷键
 *   ├────┼────┼────┼────┤
 *   │ '9'│ '6'│ '3'│ '.'│   '6' = 右
 *   ├────┼────┼────┼────┤
 *   │ '+'│ '-'│ '*'│ '/'│   (未使用)
 *   └────┴────┴────┴────┘
 *
 *   '4' = 左 (第1行第2列)
 *
 * 九宫格方向键映射 (与手机九宫格一致):
 *   '8' 上   '5' OK   '2' 下
 *   '4' 左            '6' 右
 */

#ifndef __SCOPE_KEYBOARD_H
#define __SCOPE_KEYBOARD_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== 按键事件类型 ========== */
typedef enum {
    SCOPE_KEY_NONE = 0,    /* 无按键 (默认) */
    SCOPE_KEY_UP,          /* '8' 上 (菜单项上移) */
    SCOPE_KEY_DOWN,        /* '2' 下 (菜单项下移) */
    SCOPE_KEY_LEFT,        /* '4' 左 (值减小) */
    SCOPE_KEY_RIGHT,       /* '6' 右 (值增大) */
    SCOPE_KEY_OK,          /* '5' OK (确认/进入) */
    SCOPE_KEY_AUTO,        /* '0' AUTO 快捷键 */
    SCOPE_KEY_RUNSTOP,     /* 'x' Run/Stop 快捷键 */
    SCOPE_KEY_DEBUG,       /* '1' UART 调试页面切换 */
    SCOPE_KEY_MODE         /* '3' MCU-ADC / FPGA 模式切换 */
} scope_key_t;

/* ========== API ========== */

/**
 * @brief  初始化示波器键盘 (调用 Keyboard_init)
 * @note   必须在 SYSCFG_DL_init 之后调用
 */
void scope_keyboard_init(void);

/**
 * @brief  扫描按键 (含边沿触发去抖)
 * @return 按键事件, SCOPE_KEY_NONE 表示无新按键
 * @note   按下瞬间触发一次, 按住不放不会重复触发
 *         松开后才能再次触发同一按键
 */
scope_key_t scope_keyboard_scan(void);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_KEYBOARD_H */
