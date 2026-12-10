/**
 * @file    scope_touch.h
 * @brief   示波器触控驱动 — FT5206 封装 + UI 区域映射
 * @note    本文件在 ft5206.c (底层 I2C 驱动) 之上封装:
 *            1. 触摸事件检测 (按下/松开/移动)
 *            2. 坐标边界检查 (确保不破坏 UI)
 *            3. UI 区域映射 (底部栏 5 个虚拟按钮)
 *            4. 触摸测试函数 (验证 FT5206 硬件可用)
 *
 * 硬件依赖:
 *   FT5206 引脚配置见 ft5206.h:
 *     SCL → PB18 (MD_CLK), SDA → PB19 (MD_MOSI),
 *     INT → PB21 (MD_PEN), RST → PA15 (MD_CS)
 *
 * 触摸区域映射 (LCD 800x480 横屏):
 *   ┌────────────────────────────────────────────┐
 *   │ 顶部栏 y=[0, 32)      — 参数显示, 不响应触摸 │
 *   ├────────────────────────────────────────────┤
 *   │ 波形区 y=[32, 400)    — 预留 (未来触发电平) │
 *   ├────────────────────────────────────────────┤
 *   │ 底部栏 y=[400, 480)   — 5 个虚拟按钮        │
 *   │  [0,160) [160,320) [320,480) [480,640) [640,800) │
 *   │  AUTO    Range     Wave      Time      Run/Stop  │
 *   └────────────────────────────────────────────┘
 */

#ifndef __SCOPE_TOUCH_H
#define __SCOPE_TOUCH_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ========== 触摸事件类型 ========== */
typedef enum {
    SCOPE_TOUCH_DOWN = 0,    /* 按下事件 */
    SCOPE_TOUCH_UP,          /* 松开事件 */
    SCOPE_TOUCH_MOVE         /* 移动事件 (按下中) */
} scope_touch_type_t;

/* ========== 触摸事件结构体 ========== */
typedef struct {
    scope_touch_type_t type;   /* 事件类型 */
    uint16_t x;                /* X 坐标 (0~799) */
    uint16_t y;                /* Y 坐标 (0~479) */
} scope_touch_event_t;

/* ========== UI 区域枚举 (供 scope_main 使用) ========== */
typedef enum {
    SCOPE_AREA_NONE = 0,       /* 无效区域 */
    SCOPE_AREA_AUTO,           /* AUTO 自动设置区 */
    SCOPE_AREA_RANGE,          /* 量程切换区 */
    SCOPE_AREA_WAVE,           /* 波形切换区 */
    SCOPE_AREA_TIMEBASE,       /* 时基切换区 */
    SCOPE_AREA_RUN_PAUSE       /* 运行/暂停区 */
} scope_touch_area_t;

/* ========== API ========== */

/**
 * @brief  初始化触摸驱动 (调用 FT5206_Init)
 * @note   必须在 LCD_Init 之后调用
 */
void scope_touch_init(void);

/**
 * @brief  扫描触摸事件 (边沿检测, 防抖)
 * @param  ev  输出触摸事件
 * @return 1=有新事件, 0=无事件
 */
uint8_t scope_touch_scan(scope_touch_event_t *ev);

/**
 * @brief  将坐标映射到 UI 区域
 * @param  x, y  触摸坐标
 * @return 区域枚举
 */
scope_touch_area_t scope_touch_get_area(uint16_t x, uint16_t y);

/**
 * @brief  FT5206 触摸测试函数 (独立验证硬件)
 * @note   在 LCD 上显示触摸坐标和区域, 用于验证 FT5206 是否工作
 *         调用此函数后进入死循环, 不会返回
 */
void scope_touch_test(void);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_TOUCH_H */
