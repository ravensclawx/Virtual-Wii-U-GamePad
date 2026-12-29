# Virtual Wii U GamePad

A standalone, hardware-emulated **Wii U GamePad** that runs Nintendo's official GamePad firmware (`LVC_`) on an emulated ARM926EJ-S SoC and connects directly to a **real Wii U console** over a dedicated **5 GHz USB Wi-Fi adapter** (Realtek RTL8822BU, such as the NETGEAR A6150) using userspace `libusb`.

Spun off from Virtual Wii U following the same hardware-emulation philosophy: no console emulation, no kernel extensions, just the GamePad hardware and its 5 GHz wireless link.

## Features

- **Real GamePad Firmware & Setup Assistant:** Downloads *only* the two GamePad NUS titles (~15–20 MB total: GamePad Firmware + GamePad Language Pack) using the Wii U Common Key — or imports an existing `flash.bin` + `uic_eeprom.bin`.
- **Direct 5 GHz Wireless Link to a Real Wii U:** Userspace IEEE 802.11n 5 GHz Station (`SoftSta`) over `libusb` (`RTL8822BU`) with:
  - Selectable USB Wi-Fi adapter (`Settings → USB Wi-Fi Adapter` or `--adapter <hex-loc>`)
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

### Linux (udev permissions)
To open your 5 GHz USB Wi-Fi adapter without root on Linux:

```bash
sudo cp resources/99-virtual-wii-u-gamepad.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## CLI Usage

```bash
virtual-wii-u-gamepad                  # launch GUI
virtual-wii-u-gamepad --list-adapters  # list connected 5 GHz USB Wi-Fi adapters
virtual-wii-u-gamepad --scan [ssid]    # scan 5 GHz channels for a Wii U
virtual-wii-u-gamepad --wake-test [ch] # send WoWL wake burst and scan
virtual-wii-u-gamepad --udp host:port  # connect to Virtual Wii U over UDP
virtual-wii-u-gamepad --headless [sec] # run without GUI
```

## Pairing with a Real Wii U

1. Plug in your supported 5 GHz RTL8822BU USB Wi-Fi adapter (e.g. NETGEAR A6150).
2. Run `virtual-wii-u-gamepad` and complete the Setup Assistant (or import existing `flash.bin` + `uic_eeprom.bin`).
3. Press **SYNC** twice on your real Wii U console until the 4 pairing symbols appear on your TV.
4. Press **SYNC** (`Cmd+Y` / `Ctrl+Y` or `GamePad → Press Sync`) and click the matching 4 symbols on the touchscreen.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)).
