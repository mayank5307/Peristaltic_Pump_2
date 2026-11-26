# Peristaltic_Pump_2
Most Accurate Peristaltic Pump Dosing System

A programmable peristaltic dosing pump with a 3D-printed PLA body. It uses a NEMA 23 stepper motor to drive a YZ1515x pump head. An ESP32 handles the user interface and Wi-Fi, and an STM32 generates the stepper pulses. The pump can prime the tubing and dose exact volumes into a batch of bottles.

Features:

- Priming mode: run the pump forward (Prime In) or in reverse (Prime Out) to fill or empty the tubing, with adjustable speed and direction.
- Dosing mode: dispense a set volume (mL) into a set number of bottles, with a configurable pause between bottles and a running bottle counter.
- Liquid presets: store up to 12 presets (name, volume, bottle count, pause time, calibration in steps/mL) in the ESP32's flash.
- Automatic speed mapping: motor speed is interpolated linearly between two calibration points (for example 2 mL at 50 RPM and 10 mL at 200 RPM), so small doses run gently and large doses run faster.
- Smooth motion: configurable acceleration and deceleration ramps, with a hard cap of 200 RPM.
- Local controls: 16x2 I2C LCD with a 4-button analog keypad for menu navigation.
- Web interface: edit presets and motion settings from any phone or PC browser. Presets can be exported and imported as CSV. Editing is locked while a dosing cycle or OTA update is running.
- Easy network setup: WiFiManager captive portal (`PeristalticPump-AP`) on first boot, then access via `http://pump.local`.
- OTA updates: update the ESP32 firmware over Wi-Fi.

Components:

Main controller- ESP32-S3 Board

Motor controller- STM32 blue pill (STM32F103C8T6) 

Motor- NEMA 23 stepper motor 

Stepper driver- DM542 (set to 1/8 microstepping, 1600 steps/rev) 

Pump head- YZ1515x peristaltic pump 

Display- 16x2 I2C LCD (address 0x27) 

Input- Acebott 4 button analog keypad module 

Body- 3D-printed PLA body 

Working:

The ESP32 runs the menus, web server, and dosing logic. It sends short text commands to the STM32 over UART at 115200 baud (`V` speed, `D` direction, `A` ramp rates, `M` dose by step count, `S` start/stop, `X` emergency stop, `Z` zero counter). The STM32 uses a hardware timer to generate precise step pulses with trapezoidal acceleration and deceleration. It sends back live step counts and a `DONE` message when a dose finishes. Volume is converted to steps using each preset's steps-per-mL calibration value.

## Repository Contents

| File | Description |
|---|---|
| `ESP.ino` | ESP32 firmware: LCD menus, keypad, web server, presets, OTA |
| `index_html.h` | Web UI served by the ESP32 |
| `STM.ino` | STM32 firmware: stepper pulse generation and motion ramping |
| `Main_Body.stl` | 3D-printable pump body (print in PLA) |

## Wiring

**ESP32 to STM32 (UART)**

| ESP32 | STM32 |
|---|---|
| GPIO 18 (RX) | PA3 (TX) |
| GPIO 17 (TX) | PA2 (RX) |
| GND | GND |

**STM32 to stepper driver:** PB12 → PUL, PB13 → DIR, PB14 → ENA (open-drain outputs).

**Other ESP32 pins:** LCD SDA on GPIO 8, SCL on GPIO 9. Keypad signal on GPIO 4 (ADC).

## Getting Started

1. **Print the body**: print `Main_Body.stl` in PLA.
2. **Assemble**: mount the NEMA 23 motor and YZ1515x pump head, then wire everything as above.
3. **Flash the STM32**: upload `STM.ino` using the STM32F1 (Roger Clark / Maple) Arduino core.
4. **Flash the ESP32**: install the libraries `WiFiManager` and `LiquidCrystal_I2C`, then upload `ESP.ino` (keep `index_html.h` in the same folder).
5. **Connect to Wi-Fi**: on first boot, join the `PeristalticPump-AP` network and enter your Wi-Fi credentials.
6. **Open the web UI** at `http://pump.local` (or the IP address shown on the LCD).
7. **Calibrate**: dispense into a measuring container and adjust the **Steps/mL** value for each liquid.

## Notes

- Maximum speed is limited to 200 RPM in both firmwares.
- The default calibration (1951 steps/mL) is a starting point. Calibrate for your tubing and liquid.
- OTA updates are not password-protected by default. Set a password in `setupOta()` if the pump is on a shared network.

## License

Add your preferred license (e.g., MIT).
