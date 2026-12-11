# A4 Arm Panel

USB joystick firmware for an ESP32-S3-DevKitC-1 N16R8 (16 MB flash, 8 MB octal PSRAM). Windows lists the device as **TinyUSB HID**. The native USB socket is the joystick and a serial port at 115200. The UART pins stay available for upload.

## Build and upload

These steps use the [PlatformIO Core](https://docs.piolabs.com/get-started/install/installer-script) command line. The environment name is `esp32-s3-n16r8`. In CLion, select that same environment. The upload behavior below is the same either way.

### Install PlatformIO Core

Install [Python 3.9 or later](https://www.python.org/downloads/). On Windows, enable **Add python.exe to PATH** in the installer.

Download [get-platformio.py](https://raw.githubusercontent.com/platformio/platformio-core-installer/master/get-platformio.py). From the folder that contains the script:

```
python get-platformio.py
```

The installer does not put `pio` on `PATH`.

On Windows, add this folder to the user **Path** variable, then open a new terminal:

```
%USERPROFILE%\.platformio\penv\Scripts
```

On macOS and Linux, `~/.local/bin` must already be on `PATH`:

```
mkdir -p ~/.local/bin
ln -s ~/.platformio/penv/bin/pio ~/.local/bin/pio
ln -s ~/.platformio/penv/bin/platformio ~/.local/bin/platformio
```

Open a new terminal and check the install:

```
pio --version
```

On Linux, install the [PlatformIO udev rules](https://docs.piolabs.com/get-started/install/udev-rules) so a normal user can open the serial port.

### Build

```
git clone https://github.com/avimalka/A4-Arm-Panel.git
cd A4-Arm-Panel
pio run -e esp32-s3-n16r8
```

The first build downloads the ESP32 toolchain and can take several minutes. Later builds reuse it.

### Upload

The DevKitC-1 has two USB sockets.

- **UART.** The USB-serial bridge on GPIO 43 and 44. Use this socket for the first install, and whenever the board is running other firmware.
- **USB.** Native USB on GPIO 19 and 20. After this firmware is running, Windows lists it as **TinyUSB HID** and as a serial port at 115200. Close the serial monitor before uploading. The upload opens that port at 1200 baud, the board reboots into the bootloader, and a new COM port appears.

List the ports, then build and upload. PlatformIO picks a port on its own.

```
pio device list
pio run -e esp32-s3-n16r8 -t upload
```

To choose the port, pass `--upload-port`. On Windows that looks like `COM5`. On macOS and Linux it looks like `/dev/cu.usbmodem1101` or `/dev/ttyACM0`.

```
pio run -e esp32-s3-n16r8 -t upload --upload-port COM5
```

If the upload still cannot connect, hold **BOOT**, tap **RESET**, release **BOOT**, and upload again.

### Serial monitor

Status lines are printed on both the UART port and the native USB port. The speed is 115200.

```
pio device monitor -e esp32-s3-n16r8
```

Quit with Ctrl+C. Pass `--port` when more than one port is present.

### Prebuilt firmware

Start **Build firmware** from the Actions tab when you want a release. Each run builds `esp32-s3-n16r8` and publishes one [release](https://github.com/avimalka/A4-Arm-Panel/releases). Leave the tag empty to name it `firmware-` plus the short commit, or set a tag such as `v1.0.0`.

The release file `A4_Arm_Panel-flash.bin` is the full flash image. Flash it through the UART USB socket with the esptool command in the release notes. If the upload cannot connect, hold **BOOT**, tap **RESET**, and release **BOOT**.

## Wiring

Every switch input uses the internal pull-up. The common side of each switch goes to GND. Closed to GND is ON. Do not add an external pull-up.

Leave these pins unwired:

| GPIO | Why |
| --- | --- |
| 19, 20 | Native USB D− and D+. This is the joystick. |
| 35, 36, 37 | Octal PSRAM on the N16R8. |
| 43, 44 | UART TX and RX, used to upload. |
| 0 | BOOT button. |
| 48 | Onboard RGB. This is not the yellow panel lamp. |

Header order below matches the Espressif DevKitC-1 with the module at the top and the USB socket at the bottom. The numbers on the silk are the GPIO numbers.

## Pin map

### Toggles

INPUT_PULLUP. Closed to GND is ON.

| GPIO | Control | Joystick |
| --- | --- | --- |
| 11 | Toggle 1 | Button 1 |
| 12 | Toggle 2 | Button 2 |
| 13 | Toggle 3 | Button 3 |
| 15 | Toggle 4 | Button 4 |
| 16 | Toggle 5 | Button 5 |
| 17 | Toggle 6 | Button 6 |
| 18 | Toggle 7 | Button 7 |
| 21 | Toggle 8 | Button 8 |

### Three-way

Both legs are INPUT_PULLUP. Common to GND. GPIO 38 is leg A, GPIO 39 is leg B.

| Legs | Position | Joystick |
| --- | --- | --- |
| 38 low, 39 high | Left | Button 9 |
| 38 high, 39 high | Center / off | Button 43 |
| 38 high, 39 low | Right | Button 10 |
| both low | Fault | No button |

On a v1.1 board the onboard RGB shares GPIO 38. The firmware lights that lamp once at boot, then releases the pin for the switch.

### Rotary ladders

12-bit ADC, about 0–4095. Wiper to the GPIO, bottom of the ladder to GND. One joystick button stays held for the current click.

| GPIO | Control | Clicks | ADC at each click | Joystick |
| --- | --- | --- | --- | --- |
| 1 | Rot 1 | 12 | Even steps, click k near k × 4095 / 12. Click 12 turns the yellow LED off. | Buttons 11–22 |
| 2 | Rot 2 | 6 | 0, 620, 1200, 1900, 2600, 3300 | Buttons 23–28 |
| 4 | Rot 3 | 7 | 0, 500, 1000, 1600, 2200, 2800, 3500 | Buttons 29–35 |
| 5 | Rot 4 | 7 | 0, 520, 1070, 1600, 2200, 2800, 3500 | Buttons 36–42 |

### DROP INTVL pot

Wiper to GPIO 6. Ends of the track to 3.3 V and GND. This is joystick axis X. The middle of the moving span is center.

The track is flat at both stops, so axis travel uses raw ADC about 500–3600. The axis holds its last value until the raw reading moves by more than 10.

### Yellow LED

GPIO 8, through 220 Ω, to the LED anode. Cathode to GND. PWM duty is 12 of 255. Rot 1 click 12 turns this LED off. Every other Rot 1 click turns it on. The onboard RGB is not this lamp.

## Joystick report

64 buttons. Bit 0 is Windows button 1. Axis X is a signed 16-bit axis.

| Buttons | Control |
| --- | --- |
| 1–8 | Toggles |
| 9 | 3-way left |
| 10 | 3-way right |
| 11–22 | Rot 1 |
| 23–28 | Rot 2 |
| 29–35 | Rot 3 |
| 36–42 | Rot 4 |
| 43 | 3-way center |
| Axis X | DROP INTVL pot |
