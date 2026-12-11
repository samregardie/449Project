# Pin assignments (Lab 6, our PCB)

From the Lab 4 PCB (`../lab4/Schematic/Schematic.kicad_sch`), `stm32-front/app.overlay`,
`stm32-rear/app.overlay` and `stm32-common/pcb.dtsi`. Update this file whenever an overlay changes.

The STM32s are bare STM32F401REs, so pins are MCU names only (no Arduino/morpho headers).
Z1 = Pi (N1), Z2 = front STM32 U7 (N2), Z3 = rear STM32 U3 (N3).

## Both STM32s

| Signal | Pin | Notes |
|---|---|---|
| HSE crystal | PH0/PH1, 16 MHz | Nucleo was 8 MHz from the ST-Link: `pcb.dtsi` sets div-m 16 |
| LSE crystal | PC14/PC15, 32.768 kHz | Not used yet |
| Console (USART2) | PA2 TX, PA3 RX | Header J6 (Z2), J4 (Z3); needs a USB-serial adapter |
| SWD | PA13 SWDIO, PA14 SWCLK, NRST, PB3 SWO | Header J3 (Z2), J2 (Z3) |
| SPI1 (both MCP2515s) | PA5 SCK, PB4 MISO, PB5 MOSI | MCP2515 crystals are 16 MHz |
| Battery sense | PC2 | ADC1 IN12 (`sense.c`), 3 M / 1 M divider from +12 V: pin = battery / 4. TP32 (Z2), TP31 (Z3) |
| WS2812B chain | PB15 | SPI2 MOSI only (`leds.c`, `pcb.dtsi`); 6 LEDs on Z2 (D2-D7), 7 on Z3 (D8, D21-D27). Through a 2N7002 level shifter (or JP7/JP8 bypass) |

## Front, Z2 / N2

| Signal | Lab 5 (Nucleo) | PCB |
|---|---|---|
| Servo PWM (SRV) | PA0 (TIM5 CH1) | PA0 (TIM5 CH1), J9 |
| Servo 7 V regulator off (SHDN) | - | PC3, high = off, pulled up: firmware drives it low |
| Servo current (INA181A2) | - | PC4, ADC1 IN14 (`sense.c`): 20 mohm shunt R71 in the 7 V line, gain 50 = 1 V/A, one direction only. TP47 / TP75 |
| FL blinker | PA6 | PA6 (net FL_BLINK, D12; its value FR_BLINKER is a schematic mislabel) |
| FR blinker | PB9 | PB9 (net FR_BLINK, D11; valued FL_BLINKER, also mislabeled) |
| DEG_A / DEG_B / ERR | PA1 / PA4 / PB0 | same |
| CAN_RX_A / CAN_RX_B | PA10 / PA9 | same |
| CAN_TX_A / CAN_TX_B | PA7 / PB8 | same |
| RELAY_TX | PC1 | same |
| CAN A CS / INT | PB6 / PB10 | same |
| CAN B CS / INT | PC7 / PA8 | same |
| Test button | PC13 | PC13 (S4, pulled up, press = low) |
| Buzzer | - | PA15 (LS1), TIM2 CH1 (`buzzer.c`) |
| SYNC / LEADER / REF_RX / PPS | PD2 / PA15 / PB7 / PC3 | none: optional in `globaltime.c` |

EXTI lines in use: CAN 10, 8; button 13.

## Rear, Z3 / N3

| Signal | Lab 5 (Nucleo) | PCB |
|---|---|---|
| Right motor PWM (L298N IN1) | PA10 (TIM1 CH3) | PA6 (TIM3 CH1); also PWM_OUT (TP15) |
| Left motor PWM (IN3) | PA7 (TIM3 CH2) | PA7 (TIM3 CH2) |
| Right motor DIR (IN2) | PB0 | PA4 |
| Left motor DIR (IN4) | PC0 | PC5 (also TP13 "MOTOR_DIR") |
| Right / left motor EN (ENA/ENB) | tied high | PB0 / PB1 via JP10/JP12, driven high |
| 5 V regulator off (SHDN) | - | PB2, high = off, pulled up: firmware drives it low. Powers L298N logic and ACS712s |
| Right / left motor current (ACS712-05B) | - | PC3 / PC4, ADC1 IN13 / IN14 (`sense.c`): 2.5 V at 0 A, 185 mV/A, clips above ~+4.3 A (3.3 V). JP5/JP6 bridged, so R103-R106 (TBD) do not divide. Sensor side TP46 / TP45, pin side TP85 / TP84. U2 (left) is mounted reversed: sign flipped in `main.c` |
| Right encoder A / B | PA1 / PA4 | PA0 / PA1 (J7) |
| Left encoder A / B | PA9 / PA0 | PA8 / PA9 (J8) |
| RL blinker | PA6 | PB13 |
| RR blinker | PB9 | PB8 |
| DIR_A test point | PB8 | PC1 (TP59) |
| PWM_SET test point | PC1 | PC0 (TP14) |
| DEG_A / DEG_B | PC10 / PC11 | PC11 / PC10 (swapped) |
| ERR | PC12 | PA15 |
| CAN_RX_A / CAN_RX_B | PC9 / PC8 | PC8 / PC9 (swapped) |
| CAN_TX_A / CAN_TX_B | PC6 / PC5 | PC6 / PC7 |
| CAN A CS / INT | PB6 / PB10 | PD2 / PC12 |
| CAN B CS / INT | PC7 / PA8 | PB6 / PB7 |
| RELAY_TX | PC2 | none (PC2 is battery sense): optional in `relay.c` |
| Test button | PC13 | PB14 (S1, pulled up, press = low): `sw0` moved in the overlay |
| Buzzer | - | PB10 (LS2), TIM2 CH3 (`buzzer.c`) |
| SYNC / LEADER / REF_RX / PPS | PD2 / PA15 / PB7 / PC3 | none: optional in `globaltime.c` |

EXTI lines in use: CAN 12, 7; encoders 0, 1, 8, 9; button 14.

## Pi, Z1 / N1 (BCM numbers, header pin in brackets)

| Signal | Lab 5 | PCB |
|---|---|---|
| UDP_RX / CMD_TX | GPIO2 (3) / GPIO3 (5) | same |
| CAN_TX_A / CAN_TX_B | GPIO5 (29) / GPIO6 (31) | same |
| DEG_A / DEG_B / ERR | GPIO13 (33) / GPIO19 (35) / GPIO26 (37) | same |
| SPI SCK / MOSI / MISO | GPIO11 / GPIO10 / GPIO9 | same |
| CS bus A / B | CE0 GPIO8 / CE1 GPIO7 | same |
| INT bus A / B | GPIO25 (22) / GPIO24 (18) | same |
| Test button | wheel button only | GPIO0 (27), S5 (pulled up, press = low), as well as the wheel button |
| LEDs strip J16 | - | GPIO18 (12), 12 V connector |
| LEDs strip J17 | - | GPIO20 (38), 12 V connector |
| LEADER / SYNC / PPS | GPIO16 / GPIO20 / GPIO23 | removed: not routed, and GPIO20 is now J17's data line. PPS still prints |
