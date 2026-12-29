#pragma once
#include <cstdint>
#include <string>

namespace app {

enum class ConnectionMode : int {
    UsbWifi = 0,   // Real Wii U over 5 GHz USB Wi-Fi adapter (RTL8822BU)
    UdpAir  = 1,   // Virtual Wii U over UDP air protocol
    Offline = 2,   // Standalone (no console link; e.g. TV Remote / testing)
};

struct Settings {
    ConnectionMode connection = ConnectionMode::UsbWifi;
    uint32_t usbWifiLocation = 0; // 0 = auto-pick first supported adapter
    std::string udpHost = "127.0.0.1";
    int udpPort = 51500;

    bool speakerEnabled = true;
    int padVolume = 200; // 0..255
    bool headphones = false;
    bool charger = true;
    int battery = 6;     // 1..6

    bool padCamera = false;
    std::string cameraDevice;
    bool padMicrophone = false;
    std::string micDevice;

    std::string irLink;

    static Settings Load();
    void Save() const;
};

} // namespace app
