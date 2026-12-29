#pragma once
#include <cstdint>
#include <string>

namespace app {

struct Settings {
    uint32_t usbWifiLocation = 0; // 0 = auto-pick first supported 5 GHz USB Wi-Fi adapter

    bool speakerEnabled = true;
    int padVolume = 200; // 0..255

    bool padCamera = false;
    std::string cameraDevice;
    bool padMicrophone = false;
    std::string micDevice;
    bool padNfc = false;
    std::string nfcDevice;
    bool padIr = false;
    std::string irDevice;

    static Settings Load();
    void Save() const;
};

} // namespace app
