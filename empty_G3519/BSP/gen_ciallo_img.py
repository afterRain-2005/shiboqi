"""
将 ciallo.png 转换为 RGB565 C 数组
- 缩放到 150x150
- 透明像素输出为 0x0000 (黑色)
- 生成 ciallo_img.c / ciallo_img.h
"""
from PIL import Image
import os

SRC = r'd:\shiboqi\ciallo.png'
OUT_DIR = r'd:\shiboqi\empty_G3519\BSP'
SIZE = 150
IMG_NAME = 'ciallo_img'

def rgb888_to_rgb565(r, g, b):
    """RGB888 -> RGB565"""
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)

def main():
    im = Image.open(SRC).convert('RGBA')
    im = im.resize((SIZE, SIZE), Image.LANCZOS)
    px = im.load()

    # 生成数据
    data = []
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b, a = px[x, y]
            if a < 128:
                # 透明 -> 黑色
                data.append(0x0000)
            else:
                # 与黑色背景预混合 (alpha 合成)
                # result = src * alpha + bg * (1 - alpha), bg=0
                ar = a / 255.0
                rr = int(r * ar)
                gg = int(g * ar)
                bb = int(b * ar)
                data.append(rgb888_to_rgb565(rr, gg, bb))

    # 写 .h
    h_path = os.path.join(OUT_DIR, IMG_NAME + '.h')
    with open(h_path, 'w', encoding='utf-8') as f:
        f.write('/**\n')
        f.write(' * @file    ciallo_img.h\n')
        f.write(' * @brief   ciallo 图片 RGB565 数组 (150x150)\n')
        f.write(' * @note    由 gen_ciallo_img.py 自动生成, 勿手动修改\n')
        f.write(' *         透明像素已预乘为黑色背景\n')
        f.write(' */\n\n')
        f.write('#ifndef __CIALLO_IMG_H\n')
        f.write('#define __CIALLO_IMG_H\n\n')
        f.write('#include <stdint.h>\n\n')
        f.write('#ifdef __cplusplus\n')
        f.write('extern "C" {\n')
        f.write('#endif\n\n')
        f.write('#define CIALLO_IMG_W   150\n')
        f.write('#define CIALLO_IMG_H   150\n')
        f.write('#define CIALLO_IMG_PX  (CIALLO_IMG_W * CIALLO_IMG_H)\n\n')
        f.write('extern const uint16_t ciallo_img[CIALLO_IMG_PX];\n\n')
        f.write('#ifdef __cplusplus\n')
        f.write('}\n')
        f.write('#endif\n\n')
        f.write('#endif\n')

    # 写 .c
    c_path = os.path.join(OUT_DIR, IMG_NAME + '.c')
    with open(c_path, 'w', encoding='utf-8') as f:
        f.write('/**\n')
        f.write(' * @file    ciallo_img.c\n')
        f.write(' * @brief   ciallo 图片 RGB565 数据 (150x150)\n')
        f.write(' * @note    由 gen_ciallo_img.py 自动生成\n')
        f.write(' *         透明像素已预乘为黑色背景\n')
        f.write(' */\n\n')
        f.write('#include "ciallo_img.h"\n\n')
        f.write('const uint16_t ciallo_img[CIALLO_IMG_PX] = {\n')
        for y in range(SIZE):
            f.write('    ')
            for x in range(SIZE):
                idx = y * SIZE + x
                f.write('0x{:04X},'.format(data[idx]))
            f.write('\n')
        f.write('};\n')

    print(f'Generated: {h_path}')
    print(f'Generated: {c_path}')
    print(f'Total pixels: {len(data)}')
    print(f'Data size: {len(data) * 2} bytes = {len(data) * 2 / 1024:.1f} KB')

if __name__ == '__main__':
    main()
