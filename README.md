# shiboqi

Digital oscilloscope based on Intel Cyclone IV (EP4CE6F17C8) FPGA + MSPM0G3519 MCU.

- `empty_FPGA/` — Quartus project: equal-precision frequency counter, equivalent-time sampling (200 MSa/s), edge triggering, UART protocol
- `empty_G3519/` — Keil project: waveform display (SSD1963 800×480), 4×4 keypad menu, AUTO range/timebase
