# Virtual Wii U GamePad

A standalone, hardware-emulated **Wii U GamePad** that runs Nintendo's official GamePad firmware (`LVC_`) on an emulated ARM926EJ-S SoC and connects directly to a **real Wii U console** over a dedicated **5 GHz USB Wi-Fi adapter** (Realtek RTL8822BU, such as the NETGEAR A6150).

Spun off from [Virtual Wii U](https://github.com/ravensclawx/Virtual-Wii-U).

## Features

- **Real GamePad Firmware & Setup Assistant:** Downloads *only* the two tiny GamePad NUS titles (~15–20 MB total: GamePad Firmware + GamePad Language Pack) using only the Wii U Common Key — or imports an existing `flash.bin` + `uic_eeprom.bin`.
- **Direct 5 GHz Wireless Link to a Real Wii U:** Userspace IEEE 802.11n 5 GHz Station (`SoftSta`) over libusb (`RTL8822BU`) with:
  - Selectable USB Wi-Fi adapter (`Settings → USB Wi-Fi Adapter` and `Settings → Connection…`)
  - 5 GHz channel scanning (non-DFS active probe + DFS passive listen)
  - Native WPS PIN pairing (4 symbols on TV ↔ GamePad screen)
  - Nintendo's custom WPA2-PSK 4-way handshake (3-byte rotated PTK, `A4:C0:E1` RSN & GTK KDE, AES-128-CCMP)
  - 802.11n Block Ack (ADDBA), 64-packet sliding CCMP replay window, and real-time Wii U Beacon TSF clock sync
  - Wake-on-Wireless (WoWL) in both directions
- **Display & Touchscreen:** 854×480 @ 60 Hz FFmpeg H.264 decode, aspect-preserving scaling, full screen (`F11` / `Alt+Enter`), mouse/touchscreen resistive touch input.
- **Input, Rumble & Motion:** Keyboard + SDL3 game controllers (Switch Pro, DualSense, DualShock 4, Xbox, etc.) with customizable profiles, force-feedback rumble, automatic 6-axis IMU accel/gyro passthrough, and right-click drag motion fallback.
- **Audio, Mic & Camera:** 48 kHz stereo GamePad speaker synced to the GamePad volume slider, headphone jack & charger/battery switches, host microphone input, and host webcam input (with optional patched `x264` encoder via `tools/build_x264_drh.sh`).
- **amiibo (NFC):** Scan raw 540-byte NTAG215 `.bin` dumps (`Ctrl+B` or drag-and-drop onto the window) with atomic `.written` sidecar persistence.
- **Infrared & Sensor Bar:** Built-in TV Remote (`Ctrl+T`), live IR activity monitor, Sensor Bar LED indicator, and optional UDP IrDA bridge.

## Building

### Dependencies (Linux / Arch / Omarchy)
- `cmake`, `ninja`, `clang` or `gcc`
- `qt6-base` (Qt6 Widgets)
- `sdl3`
- `ffmpeg` (`libavcodec`, `libavutil`)
- `openssl`, `curl`, `libusb`

```bash
# Optional: build patched x264 for GamePad front camera encoding
./tools/build_x264_drh.sh

cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

## Linux USB Wi-Fi Permissions (udev)

To open your 5 GHz USB Wi-Fi adapter (e.g. NETGEAR A6150 `0846:9055`) without root:

```bash
sudo cp resources/99-virtual-wii-u-gamepad.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## Pairing with a Real Wii U

1. Plug in your supported 5 GHz RTL8822BU USB Wi-Fi adapter (e.g. NETGEAR A6150).
2. Launch `./build/virtual-wii-u-gamepad` and complete the Setup Assistant (enter your Wii U Common Key or import existing `flash.bin` + `uic_eeprom.bin`, and choose your USB Wi-Fi adapter).
3. Press **SYNC** twice on your real Wii U console until the 4 pairing symbols appear on your TV.
4. Press **SYNC** (`Ctrl+Y` or `GamePad → Press Sync`) in Virtual Wii U GamePad and click the matching 4 symbols on the touchscreen.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)).
