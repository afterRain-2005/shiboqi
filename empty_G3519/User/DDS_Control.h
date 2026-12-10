#ifndef __DDS_CONTROL_H
#define __DDS_CONTROL_H

#include "ti_msp_dl_config.h"
#include <stdint.h>
#include <stdbool.h>

#define DDS_CLK_FREQ       50000000UL
#define DDS_PHASE_ACC_BITS 28
#define DDS_PHASE_MAX      ((1UL << DDS_PHASE_ACC_BITS) - 1)

#define WAVE_SINE      0
#define WAVE_SQUARE    1
#define WAVE_TRIANGLE  2
#define WAVE_SAWTOOTH  3

#define DDS_FREQ_MIN    100
#define DDS_FREQ_MAX    2000000

typedef struct {
    uint32_t frequency;
    uint8_t  wave_type;
    uint32_t kw;
} DDS_Params;

#define KEY_NONE   0
#define KEY_UP     11
#define KEY_DOWN   12
#define KEY_STEP   13
#define KEY_WAVE   14
#define KEY_SEND   15

void DDS_Control_Init(void);
void DDS_Control_SetFreq(uint32_t freq);
void DDS_Control_SetWaveType(uint8_t wave);
void DDS_Control_SendCmd(void);
void DDS_Control_UpdateDisplay(void);
void DDS_Control_ProcessKey(uint8_t key);
void DDS_Control_RefreshAll(void);

#endif