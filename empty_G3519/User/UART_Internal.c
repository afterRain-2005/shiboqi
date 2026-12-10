#include "UART_Internal.h"

void UART_Internal_Init(void)
{
}

void UART_Internal_SendByte(uint8_t data)
{
    DL_UART_transmitDataBlocking(UART_0_INST, data);
}

void UART_Internal_SendBytes(const uint8_t *data, uint8_t len)
{
    uint8_t i;
    for (i = 0; i < len; i++) {
        DL_UART_transmitDataBlocking(UART_0_INST, data[i]);
    }
}