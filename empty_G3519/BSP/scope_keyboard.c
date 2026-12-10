/**
 * @file    scope_keyboard.c
 * @brief   示波器键盘事件封装实现 — 4x4 矩阵键盘 → 方向键 + OK 键
 * @note    在 Keyboard.c 的 KeySCInput() 之上封装:
 *            1. 调用 KeySCInput() 获取按键索引 (0~16)
 *            2. 用 Keys[] 数组把索引转为字符
 *            3. 把字符映射为方向键事件 (SCOPE_KEY_UP/DOWN/LEFT/RIGHT/OK)
 *            4. 边沿触发: 只在按键"刚按下"时返回事件, 按住不重复
 *
 * 去抖策略:
 *   - KeySCInput() 内部已有 3200 cycle 延时 (~40us @ 80MHz), 起到硬件去抖作用
 *   - 软件层再加边沿检测: 同一按键索引连续两帧相同则不触发
 *   - 松开 (key_idx=0) 后才能再次触发同一按键
 *
 * 性能:
 *   - KeySCInput() 全扫描约 4 * 3200 = 12800 cycle ≈ 160us
 *   - 无按键时也需扫描 4 行, 主循环 10ms 帧延时下 CPU 占用 < 2%
 */

#include "scope_keyboard.h"
#include "Keyboard.h"

/* ========== 内部状态 ========== */
static uint16_t s_last_key_idx = 0;   /* 上一帧按键索引, 0=无按键 */

/* ========== 公共 API ========== */

void scope_keyboard_init(void)
{
    Keyboard_init();
    s_last_key_idx = 0;
}

scope_key_t scope_keyboard_scan(void)
{
    /* KeySCInput() 返回 0~16:
     *   0  = 无按键
     *   1~16 = 按键索引, 对应 Keys[] 数组
     */
    uint16_t key_idx = KeySCInput();
    scope_key_t ev = SCOPE_KEY_NONE;

    /* 边沿检测: 同一按键按住不放, 不重复触发 */
    if (key_idx != 0 && key_idx == s_last_key_idx) {
        return SCOPE_KEY_NONE;
    }

    /* 新按键按下 (key_idx != 0 且不等于 last) → 映射为事件 */
    if (key_idx != 0 && key_idx < 17) {
        char key_char = Keys[key_idx];
        switch (key_char) {
            case '8': ev = SCOPE_KEY_UP;      break;
            case '2': ev = SCOPE_KEY_DOWN;    break;
            case '4': ev = SCOPE_KEY_LEFT;    break;
            case '6': ev = SCOPE_KEY_RIGHT;   break;
            case '5': ev = SCOPE_KEY_OK;      break;
            case '0': ev = SCOPE_KEY_AUTO;    break;
            case 'x': ev = SCOPE_KEY_RUNSTOP; break;
            case '1': ev = SCOPE_KEY_DEBUG;   break;
            case '3': ev = SCOPE_KEY_MODE;   break;
            default:  ev = SCOPE_KEY_NONE;    break;  /* 其他按键不响应 */
        }
    }

    s_last_key_idx = key_idx;
    return ev;
}
