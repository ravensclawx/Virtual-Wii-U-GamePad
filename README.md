# Virtual Wii U GamePad

A standalone, hardware-emulated **Wii U GamePad** for **macOS, Windows, Linux, and Android** that runs Nintendo's unmodified official GamePad firmware (`LVC_`) on an emulated ARM926EJ-S SoC and connects directly to a **real Wii U console** over a dedicated **5 GHz USB Wi-Fi adapter** (Realtek RTL8822BU, such as the NETGEAR A6150) using userspace `libusb`.

## Features

- **Unmodified Official Firmware (`LVC_`):** Downloads only the two GamePad NUS titles (~15–20 MB total: GamePad Firmware + Language Pack) using your Wii U Common Key—no console dump required.
- **Direct 5 GHz Wireless Link to a Real Wii U:** Userspace IEEE 802.11n 5 GHz Station (`SoftSta`) over `libusb` (`RTL8822BU`):
  - Native WPS PIN pairing (4 symbols on TV ↔ GamePad screen)
  - Nintendo's custom WPA2-PSK 4-way handshake (rotated PTK, `A4:C0:E1` RSN & GTK KDE, AES-128-CCMP)
  - 802.11n Block Ack (ADDBA), 64-packet sliding CCMP replay window, and live Wii U Beacon TSF clock sync
  - Bidirectional Wake-on-Wireless (WoWL), Standby, Quick Start Menu, and live OTA updates
- **Low-Latency 60 fps Video & Audio:** 854×480 @ 59.94 Hz zero-delay FFmpeg H.264 decode, skip-free 48 kHz stereo speaker + mono mic, and resistive touchscreen input.
- **Controls, Rumble & 6-Axis Motion:** Keyboard + SDL3 game controllers (Switch Pro, DualSense, DualShock 4, Xbox, etc.) on desktop; transparent Wii U layout + physical controller support on Android; force-feedback rumble and 1:1 6-axis IMU accel/gyro passthrough.
- **Real Peripherals & Hardware LEDs:**
  - **NFC (amiibo + Japanese FeliCa IC cards):** Built-in Android NFC (`NfcA`/`NfcF`); USB PC/SC readers (`ACR122U`, `ACR1252U`, `Sony PaSoRi RC-S300`, `Identiv uTrust 3700 F`) on macOS, Windows, and Linux (`libpcsclite`), plus direct `libusb` (`Sony PaSoRi RC-S380`).
  - **Infrared (TV Remote & IrDA):** Built-in Android IR blaster (`ConsumerIrManager`); USB `Irdroid` / `USB Infrared Toy v2` (macOS, Windows, Linux) and `SigmaTel STIr4200` (`libusb`).
  - **Camera, Power & LEDs:** Front camera passthrough (patched `x264`), automatic headphone & battery/AC state forwarding, and authentic STM8 UIC `HOME` & tri-color `BATTERY` LEDs.

## Supported 5 GHz USB Wi-Fi Adapters (RTL8822BU)

Tested with the **NETGEAR A6150** (`0846:9055`) and supports standard Realtek RTL8822BU USB adapters (TP-Link Archer T3U/T4U v3, ASUS USB-AC55 B1/AC53 Nano/AC58, Linksys WUSB6400M, D-Link DWA-182 D1/181, Edimax EW-7822ULC/UTC, TRENDnet TEW-808UBM).

## Platform Setup & Building

### macOS (Apple Silicon)
Zero kernel extensions or root required.

```zsh
# Optional: build patched x264 for GamePad front camera encoding
./tools/build_x264_drh.sh

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Package drag-and-drop .app and .dmg into dist/
./tools/package_macos.sh build dist
```

### Windows (x64, MSYS2 CLANG64)
1. **One-time USB driver setup:** Plug in your RTL8822BU adapter, open **[Zadig](https://zadig.akeo.ie/)**, select the adapter (`0846:9055` etc.), and replace its driver with **WinUSB** so userspace `libusb` can control it directly.
2. **Build & package** in an MSYS2 `CLANG64` shell:

```bash
pacman -S --needed git make zip \
  mingw-w64-clang-x86_64-{toolchain,cmake,ninja,pkgconf,nasm,qt6-base,sdl3,ffmpeg,openssl,curl,libusb}

./tools/build_x264_drh.sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Package standalone Windows ZIP into dist/
./tools/package_windows.sh build dist
```

### Linux (x86_64 / arm64)
1. **One-time udev permissions** (grants non-root access to RTL8822BU Wi-Fi, PaSoRi NFC, and USB IR adapters):

```bash
sudo cp resources/99-virtual-wii-u-gamepad.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

2. **Build & package** (install Qt6 Widgets, SDL3, FFmpeg `libavcodec`/`libavutil`, OpenSSL, libcurl, `libusb-1.0`, and optional `libpcsclite-dev`):

```bash
./tools/build_x264_drh.sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Package portable Linux tarball into dist/
./tools/package_linux.sh build dist
```

### Android (arm64-v8a)
Connect your RTL8822BU Wi-Fi adapter via a USB-C OTG adapter or USB-C PD hub (zero root required—uses Android `UsbManager` + `libusb_wrap_sys_device`).

```bash
# Build 0-frame NEON FFmpeg H.264 decoder & patched x264 camera encoder
./tools/build_ffmpeg_h264_android.sh
./tools/build_x264_drh_android.sh

cd android
./gradlew assembleRelease --no-daemon
adb install -r app/build/outputs/apk/release/app-release.apk
```

## Pairing with a Real Wii U

1. Plug in your supported 5 GHz RTL8822BU USB Wi-Fi adapter (e.g. NETGEAR A6150).
2. Launch **Virtual Wii U GamePad** and download the GamePad firmware using your Wii U Common Key.
3. Press **SYNC** twice on your real Wii U console until the 4 pairing symbols appear on your TV.
4. Press **SYNC** (`Cmd+Y` / `Ctrl+Y` on desktop, or the red **SYNC** button on Android) and tap the matching 4 symbols on the touchscreen.

## CLI Options (Desktop)

```bash
virtual-wii-u-gamepad                  # launch GUI (starts in Standby / Off)
virtual-wii-u-gamepad --power-on       # launch GUI and power on immediately
virtual-wii-u-gamepad --list-adapters  # list connected 5 GHz USB Wi-Fi adapters
virtual-wii-u-gamepad --scan [ssid]    # scan 5 GHz channels for a Wii U
virtual-wii-u-gamepad --wake-test [ch] # send WoWL wake burst and scan
virtual-wii-u-gamepad --headless [sec] # run without GUI
```

## License

GPL-3.0-or-later ([LICENSE](LICENSE)).
