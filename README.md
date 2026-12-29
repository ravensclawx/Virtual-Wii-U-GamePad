# Virtual Wii U GamePad

A standalone, hardware-emulated **Wii U GamePad** that runs Nintendo's official GamePad firmware (`LVC_`) on an emulated ARM926EJ-S SoC and connects directly to a **real Wii U console** over a dedicated **5 GHz USB Wi-Fi adapter** (Realtek RTL8822BU, such as the NETGEAR A6150) using userspace `libusb`.

## Features

- **Real GamePad Firmware & Setup Assistant:** Downloads only the two GamePad NUS titles (~15–20 MB total: GamePad Firmware + Language Pack) using the Wii U Common Key.
- **Direct 5 GHz Wireless Link to a Real Wii U:** Userspace IEEE 802.11n 5 GHz Station (`SoftSta`) over `libusb` (`RTL8822BU`):
  - Native WPS PIN pairing (4 symbols on TV ↔ GamePad screen)
  - Nintendo's custom WPA2-PSK 4-way handshake (rotated PTK, `A4:C0:E1` RSN & GTK KDE, AES-128-CCMP)
  - 802.11n Block Ack (ADDBA), 64-packet sliding CCMP replay window, and live Wii U Beacon TSF clock sync
  - Bidirectional Wake-on-Wireless (WoWL), Standby, Quick Start Menu, and live OTA language/firmware flashing
- **Display & Touchscreen:** 854×480 @ 60 Hz FFmpeg H.264 decode, aspect-preserving scaling, native full screen, mouse/touch resistive input.
- **Input, Rumble & Motion:** Keyboard + SDL3 game controllers (Switch Pro, DualSense, DualShock 4, Xbox, etc.) with profiles, force-feedback rumble, and automatic 6-axis IMU accel/gyro passthrough.
- **Audio, Mic, Camera & Power:** 48 kHz stereo GamePad speaker, host microphone input, host webcam input (with optional patched `x264` via `tools/build_x264_drh.sh`), automatic CoreAudio headphone detection (wired 3.5 mm jack and Bluetooth), and automatic host battery/AC power reporting.
- **Physical USB NFC Readers:** Plug-and-play USB NFC passthrough for both **NFC-A Type 2 (amiibo / NTAG215)** and **NFC-F FeliCa (Japanese Suica / PASMO / ICOCA IC cards)** via macOS/Windows PC/SC (`ACR122U`, `ACR1252U`, `Sony PaSoRi RC-S300`, `Identiv uTrust 3700 F`) and direct `libusb` (`Sony PaSoRi RC-S380`).
- **Physical USB Infrared Transceivers:** Plug-and-play USB IR passthrough for TV Remote 38 kHz blasting (`Irdroid` / `USB Infrared Toy v2`) and raw SIR IrDA (`SigmaTel STIr4200` over `libusb`).

## Building

### Dependencies (macOS / Linux / Windows)
- `cmake`, `ninja`, `clang` or `gcc`
- Qt6 Widgets (`qt6-base`)
- `sdl3`
- `ffmpeg` (`libavcodec`, `libavutil`)
- `openssl`, `curl`, `libusb-1.0`

### macOS (Apple Silicon)
Works directly with userspace `libusb`—no kernel extension or root privileges required for supported RTL8822BU adapters (such as the NETGEAR A6150 `0846:9055`).

```zsh
# Optional: build patched x264 for GamePad front camera encoding
./tools/build_x264_drh.sh

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### Android (arm64-v8a)
Native Material 3 Android frontend sharing `vwug_core` and `vwug_provision` via NDK CMake, supporting USB-C OTG 5 GHz Wi-Fi adapters (zero root via `UsbManager` + `libusb_wrap_sys_device`), built-in NFC (`NfcA` amiibo + `NfcF` FeliCa), built-in IR blaster (`ConsumerIrManager`), 6-axis IMU, AAudio speaker/mic, linear haptics, and front camera.

```bash
cd android
./gradlew assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

### Linux (udev permissions)
To open your 5 GHz USB Wi-Fi adapter without root on Linux:

```bash
sudo cp resources/99-virtual-wii-u-gamepad.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## CLI Usage

```bash
virtual-wii-u-gamepad                  # launch GUI (starts in Standby / Off)
virtual-wii-u-gamepad --power-on       # launch GUI and power on immediately
virtual-wii-u-gamepad --list-adapters  # list connected 5 GHz USB Wi-Fi adapters
virtual-wii-u-gamepad --scan [ssid]    # scan 5 GHz channels for a Wii U
virtual-wii-u-gamepad --wake-test [ch] # send WoWL wake burst and scan
virtual-wii-u-gamepad --headless [sec] # run without GUI
```

## Pairing with a Real Wii U

1. Plug in your supported 5 GHz RTL8822BU USB Wi-Fi adapter (e.g. NETGEAR A6150).
2. Run `virtual-wii-u-gamepad` and complete the firmware download using the Wii U Common Key.
3. Press **SYNC** twice on your real Wii U console until the 4 pairing symbols appear on your TV.
4. Press **SYNC** (`Cmd+Y` / `Ctrl+Y` or `GamePad → Press Sync`) and click the matching 4 symbols on the touchscreen.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)).
