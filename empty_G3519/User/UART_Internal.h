#ifndef __UART_INTERNAL_H
#define __UART_INTERNAL_H

#include "ti_msp_dl_config.h"
#include <stdint.h>

void UART_Internal_Init(void);
void UART_Internal_SendByte(uint8_t data);
void UART_Internal_SendBytes(const uint8_t *data, uint8_t len);

#endif