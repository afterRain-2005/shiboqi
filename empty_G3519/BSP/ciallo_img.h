/**
 * @file    ciallo_img.h
 * @brief   ciallo 图片 RGB565 数组 (150x150)
 * @note    由 gen_ciallo_img.py 自动生成, 勿手动修改
 *         透明像素已预乘为黑色背景
 */

#ifndef __CIALLO_IMG_H
#define __CIALLO_IMG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CIALLO_IMG_W   150
#define CIALLO_IMG_H   150
#define CIALLO_IMG_PX  (CIALLO_IMG_W * CIALLO_IMG_H)

extern const uint16_t ciallo_img[CIALLO_IMG_PX];

#ifdef __cplusplus
}
#endif

#endif
