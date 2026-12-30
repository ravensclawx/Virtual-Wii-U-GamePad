# Virtual Wii U GamePad

**Version 0.1.0** · [Releases](https://github.com/ravensclawx/Virtual-Wii-U-GamePad/releases) · [Hardware Compatibility](#hardware-compatibility) · [Setup & Pairing](#setup--pairing) · [Building from Source](#building-from-source)

Virtual Wii U GamePad is a standalone, hardware-emulated **Wii U GamePad** for **macOS, Windows, Linux, and Android**. It runs Nintendo's unmodified official GamePad firmware (`LVC_`) on an emulated ARM926EJ-S SoC and connects directly to a **real Wii U console** over a dedicated **5 GHz USB Wi-Fi adapter** (Realtek RTL8822BU) using userspace `libusb`—no root, no kernel extensions, and no console mods required.

## Downloads

Pre-built releases are published on the [Releases](https://github.com/ravensclawx/Virtual-Wii-U-GamePad/releases) page:

| Platform | Requirements | Installation |
| --- | --- | --- |
| **macOS** | macOS 13+ (Apple Silicon `arm64`) | Open the `.dmg` and drag **Virtual Wii U GamePad** to Applications. No kext or root needed. |
| **Windows** | Windows 10 / 11 (`x86-64`) | Extract the `.zip`, bind your RTL8822BU adapter to **WinUSB** with [Zadig](https://zadig.akeo.ie/), and run `virtual-wii-u-gamepad.exe`. |
| **Linux** | `x86-64` / `arm64`, Qt 6, SDL 3, FFmpeg | Extract the `.tar.gz`, install `99-virtual-wii-u-gamepad.rules` to `/etc/udev/rules.d/`, and run `./virtual-wii-u-gamepad`. |
| **Android** | Android 10+ (`arm64-v8a`), USB-C OTG | Install the `.apk` and plug your RTL8822BU adapter into USB-C OTG (or a USB-C PD hub to charge while playing). |

## What Works

- **Unmodified Official Firmware (`LVC_`):** Runs Nintendo's retail GamePad firmware on an ARM926EJ-S JIT (AArch64 and x86-64). The built-in setup downloads only the two GamePad NUS titles (~15–20 MB total: Firmware + Language Pack) using your Wii U Common Key.
- **Direct 5 GHz Link to a Real Wii U:** Full userspace IEEE 802.11n 5 GHz station (`SoftSta`) over `libusb`:
  - Native 4-symbol WPS PIN pairing (TV ↔ GamePad screen)
  - Nintendo's custom WPA2-PSK 4-way handshake (rotated PTK, `A4:C0:E1` RSN & GTK KDE, AES-128-CCMP)
  - 802.11n Block Ack (ADDBA), 64-packet sliding CCMP replay window, and live Wii U Beacon TSF clock lock
  - Bidirectional Wake-on-Wireless (WoWL), Standby, Quick Start Menu, and live OTA updates
- **Locked 59.94 fps Display & Audio:** 854×480 zero-frame-delay FFmpeg H.264 decode, skip-free 48 kHz stereo speaker + mono microphone (AAudio on Android, SDL3 on desktop), and single-touch resistive screen input.
- **Controls, Rumble & 6-Axis Motion:**
  - **Desktop:** Keyboard, mouse touchscreen, and SDL3 game controllers (Switch Pro, DualSense, DualShock 4, Xbox, etc.) with force-feedback rumble and 6-axis IMU passthrough.
  - **Android:** Transparent Wii U GamePad layout with unobstructed 854×480 touchscreen, floating analog sticks (double-tap-and-hold for L3/R3), live press-and-hold Power (short tap, ~1 s shutdown, 4 s force-off), red SYNC button, linear haptics, physical Bluetooth/USB controller support, and 200 Hz 1:1 6-axis IMU motion (verified in Splatoon).
- **Real Hardware Peripherals & LEDs:**
  - **NFC (amiibo & Japanese FeliCa IC cards):** Built-in Android NFC (`NfcA` Type 2 + `NfcF` FeliCa); USB PC/SC readers on macOS, Windows, and Linux (`libpcsclite`), plus direct `libusb` (`Sony PaSoRi RC-S380`).
  - **Infrared (TV Remote & IrDA):** Built-in Android IR blaster (`ConsumerIrManager`) using Wii U's real TV Remote codes; USB `Irdroid` / `USB Infrared Toy v2` (macOS, Windows, Linux) and `SigmaTel STIr4200` (`libusb`).
  - **Camera, Power & Hardware LEDs:** Front camera passthrough (patched `x264`), automatic headphone & battery/AC state forwarding, and authentic STM8 UIC `HOME` blue notification pulse and tri-color `BATTERY` LED.

## Hardware Compatibility

### 5 GHz USB Wi-Fi Adapters (Realtek RTL8822BU)
A dedicated USB Wi-Fi adapter is required because the Wii U's 5 GHz link uses custom WPA2 PTK rotation, vendor KDEs, and raw 802.11 WoWL frames that OS Wi-Fi stacks cannot emit:

- **NETGEAR A6150** (`0846:9055`) — primary tested adapter on macOS & Android
- TP-Link Archer T3U / T3U Plus / T4U v3 (`2357:012d`, `2357:0138`, `2357:0115`)
- ASUS USB-AC55 B1 / AC53 Nano / AC58 (`0b05:1841`, `0b05:184c`, `0b05:19aa`)
- Linksys WUSB6400M (`13b1:0043`) · D-Link DWA-182 D1 / DWA-181 (`2001:331c`, `2001:331e`)
- Edimax EW-7822ULC / EW-7822UTC (`7392:b822`, `7392:c822`) · TRENDnet TEW-808UBM (`20f4:808a`)
- Generic RTL8822BU (`0bda:b812`, `0bda:b82c`, `0bda:b81a`)

### Optional USB Peripherals (Desktop)
- **USB NFC Readers:** ACS `ACR122U`, `ACR1252U`, `Sony PaSoRi RC-S300`, `Identiv uTrust 3700 F` (PC/SC), and `Sony PaSoRi RC-S380` (`libusb`).
- **USB Infrared Transceivers:** `Irdroid USB IR Transceiver` / `Dangerous Prototypes USB Infrared Toy v2` (TV Remote 38 kHz), `SigmaTel STIr4200` (IrDA SIR).

## Setup & Pairing

> Wii U firmware and encryption keys are never included. You must supply your own Wii U Common Key during first-time setup.

1. **Connect your 5 GHz USB Wi-Fi adapter:**
   - **macOS:** Plug in directly—no driver setup needed.
   - **Windows:** Open [Zadig](https://zadig.akeo.ie/), select your RTL8822BU adapter, and install the **WinUSB** driver (one-time setup).
   - **Linux:** Install the udev rules once for non-root USB access:
     ```bash
     sudo cp resources/99-virtual-wii-u-gamepad.rules /etc/udev/rules.d/
     sudo udevadm control --reload-rules && sudo udevadm trigger
     ```
   - **Android:** Connect via a USB-C OTG adapter (or USB-C PD hub) and approve the USB permission prompt.
2. **Download GamePad firmware:** Launch **Virtual Wii U GamePad**, pick your console's region (`USA`, `EUR`, or `JPN`), enter the Wii U Common Key, and download the official GamePad firmware from Nintendo's servers.
3. **Pair with your real Wii U:**
   - Press the red **SYNC** button on your Wii U console **twice** until the 4 pairing symbols appear on your TV.
   - Press **SYNC** in the app (`Cmd+Y` / `Ctrl+Y` on desktop, or the small red **SYNC** button on Android).
   - Tap the 4 matching symbols on the GamePad screen. Pairing persists across reboots and supports Standby / Quick Start wake-up.

## Controls & Shortcuts (Desktop)

| Shortcut | Action |
| --- | --- |
| `Cmd+P` / `Ctrl+P` | Press Power |
| `Cmd+Y` / `Ctrl+Y` | Press Sync |
| `Cmd+T` / `Ctrl+T` | Press TV |
| `Cmd+0` / `Ctrl+0` | Actual Size (854×480) |
| `Ctrl+Cmd+F` / `F11` | Enter / Exit Full Screen |
| `Cmd+,` / `Ctrl+,` | Open Settings (General, Devices, Controls) |

Click or drag directly on the window to touch the GamePad screen. Plug in any SDL3-supported game controller for sticks, buttons, rumble, and motion.

## Building from Source

### macOS (Apple Silicon)
```zsh
./tools/build_x264_drh.sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Build self-contained .app and .dmg in dist/
./tools/package_macos.sh build dist
```

### Windows (x64, MSYS2 CLANG64)
```bash
pacman -S --needed git make zip \
  mingw-w64-clang-x86_64-{toolchain,cmake,ninja,pkgconf,nasm,qt6-base,sdl3,ffmpeg,openssl,curl,libusb}

./tools/build_x264_drh.sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Package standalone ZIP in dist/
./tools/package_windows.sh build dist
```

### Linux (x86-64 / arm64)
Requires Qt6 Widgets, SDL3, FFmpeg (`libavcodec`, `libavutil`), OpenSSL, libcurl, `libusb-1.0`, `nasm`, and optional `libpcsclite-dev`:
```bash
./tools/build_x264_drh.sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Package portable tarball in dist/
./tools/package_linux.sh build dist
```

### Android (`arm64-v8a`)
Requires Android SDK 35, NDK `27.2.12479018`, CMake `3.31.1`, and JDK 17:
```bash
./tools/build_ffmpeg_h264_android.sh
./tools/build_x264_drh_android.sh
cd android
./gradlew assembleRelease --no-daemon
```

## CLI Options (Desktop)

```bash
virtual-wii-u-gamepad                  # launch GUI (starts in Standby / Off)
virtual-wii-u-gamepad --power-on       # launch GUI and power on immediately
virtual-wii-u-gamepad --list-adapters  # list connected 5 GHz USB Wi-Fi adapters
virtual-wii-u-gamepad --scan [ssid]    # scan 5 GHz channels for a Wii U
virtual-wii-u-gamepad --wake-test [ch] # send WoWL wake burst and scan
virtual-wii-u-gamepad --headless [sec] # run without GUI
```

## Data & Settings Locations

- **macOS:** `~/Library/Application Support/Virtual Wii U GamePad`
- **Windows:** `%LOCALAPPDATA%\Virtual Wii U GamePad` (data) and `%APPDATA%\Virtual Wii U GamePad` (settings)
- **Linux:** `~/.local/share/virtual-wii-u-gamepad` (data) and `~/.config/virtual-wii-u-gamepad` (settings)
- **Android:** App-private storage (`files/system/gamepad`)

## License

Virtual Wii U GamePad is licensed under [GPL-3.0-or-later](LICENSE). This independent project is unaffiliated with Nintendo.
