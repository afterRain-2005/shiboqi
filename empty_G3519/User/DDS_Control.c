#include "DDS_Control.h"
#include "UART_Internal.h"
#include "oled_spi_V0.2.h"
#include "Keyboard.h"
#include <string.h>
#include <stdio.h>

static DDS_Params g_dds;
static uint32_t g_freq_step = 10;
static const uint32_t g_step_table[] = {10, 100, 1000, 10000, 100000};
static uint8_t g_step_idx = 0;

static void DDS_CalcKW(void)
{
    g_dds.kw = (uint32_t)(((uint64_t)g_dds.frequency << DDS_PHASE_ACC_BITS) / DDS_CLK_FREQ);
}

static void DDS_ClampFreq(void)
{
    if (g_dds.frequency < DDS_FREQ_MIN) g_dds.frequency = DDS_FREQ_MIN;
    if (g_dds.frequency > DDS_FREQ_MAX) g_dds.frequency = DDS_FREQ_MAX;
}

void DDS_Control_Init(void)
{
    g_dds.frequency = 100;
    g_dds.wave_type = WAVE_SINE;
    g_freq_step = 10;
    g_step_idx = 0;
    DDS_CalcKW();
}

void DDS_Control_SetFreq(uint32_t freq)
{
    g_dds.frequency = freq;
    DDS_ClampFreq();
    DDS_CalcKW();
}

void DDS_Control_SetWaveType(uint8_t wave)
{
    if (wave > WAVE_SAWTOOTH) wave = WAVE_SINE;
    g_dds.wave_type = wave;
}

void DDS_Control_SendCmd(void)
{
    uint8_t cmd[7];
    uint8_t wave_byte;

    cmd[0] = 0xAA;

    wave_byte = g_dds.wave_type + 1;
    cmd[1] = wave_byte;

    cmd[2] = (uint8_t)(g_dds.kw >> 24);
    cmd[3] = (uint8_t)(g_dds.kw >> 16);
    cmd[4] = (uint8_t)(g_dds.kw >> 8);
    cmd[5] = (uint8_t)(g_dds.kw);

    cmd[6] = 0x55;

    UART_Internal_SendBytes(cmd, 7);
}

static const char *DDS_WaveName(uint8_t wave)
{
    switch (wave) {
        case WAVE_SINE:     return "Sine    ";
        case WAVE_SQUARE:   return "Square  ";
        case WAVE_TRIANGLE: return "Triangle";
        case WAVE_SAWTOOTH: return "Sawtooth";
        default:            return "Unknown ";
    }
}

void DDS_Control_UpdateDisplay(void)
{
    char buf[32];

    OLED_ShowString(0, 0, "DDS Generator");
    OLED_ShowString(0, 2, "Wave: ");
    OLED_ShowString(48, 2, (char *)DDS_WaveName(g_dds.wave_type));

    snprintf(buf, sizeof(buf), "Freq: %5lu Hz", g_dds.frequency);
    OLED_ShowString(0, 4, buf);

    snprintf(buf, sizeof(buf), "Step: %5lu Hz", g_freq_step);
    OLED_ShowString(0, 6, buf);
}

void DDS_Control_ProcessKey(uint8_t key)
{
    switch (key) {
        case KEY_UP:
            g_dds.frequency += g_freq_step;
            DDS_ClampFreq();
            DDS_CalcKW();
            DDS_Control_SendCmd();
            DDS_Control_UpdateDisplay();
            break;

        case KEY_DOWN:
            if (g_dds.frequency > g_freq_step) {
                g_dds.frequency -= g_freq_step;
            } else {
                g_dds.frequency = DDS_FREQ_MIN;
            }
            DDS_ClampFreq();
            DDS_CalcKW();
            DDS_Control_SendCmd();
            DDS_Control_UpdateDisplay();
            break;

        case KEY_STEP:
            g_step_idx = (g_step_idx + 1) % 5;
            g_freq_step = g_step_table[g_step_idx];
            DDS_Control_UpdateDisplay();
            break;

        case KEY_WAVE:
            g_dds.wave_type = (g_dds.wave_type + 1) % 4;
            DDS_Control_SendCmd();
            DDS_Control_UpdateDisplay();
            break;

        case KEY_SEND:
            DDS_Control_SendCmd();
            DDS_Control_UpdateDisplay();
            break;

        default:
            break;
    }
}

void DDS_Control_RefreshAll(void)
{
    DDS_CalcKW();
    DDS_Control_SendCmd();
    DDS_Control_UpdateDisplay();
}