#include "app/settings.h"
#include "app/prefs.h"
#include <algorithm>
#include <cstdlib>

namespace app {

Settings Settings::Load() {
    Settings s;
    const int mode = prefs::GetInt("Connection.Mode", 0);
    if (mode >= 0 && mode <= 2) s.connection = ConnectionMode(mode);
    if (auto loc = prefs::Get("Connection.UsbWifiLocation")) {
        s.usbWifiLocation = uint32_t(std::strtoul(loc->c_str(), nullptr, 10));
    }
    if (auto h = prefs::Get("Connection.UdpHost"); h && !h->empty()) s.udpHost = *h;
    s.udpPort = std::clamp(prefs::GetInt("Connection.UdpPort", 51500), 1, 65535);

    s.speakerEnabled = prefs::GetBool("Audio.Speaker", true);
    s.padVolume = std::clamp(prefs::GetInt("Audio.PadVolume", 200), 0, 255);
    s.headphones = prefs::GetBool("GamePad.Headphones", false);
    s.charger = prefs::GetBool("GamePad.Charger", true);
    s.battery = std::clamp(prefs::GetInt("GamePad.Battery", 6), 1, 6);

    s.padCamera = prefs::GetBool("Devices.Camera", false);
    s.cameraDevice = prefs::Get("Devices.CameraName").value_or("");
    s.padMicrophone = prefs::GetBool("Devices.Microphone", false);
    s.micDevice = prefs::Get("Devices.MicrophoneName").value_or("");
    s.irLink = prefs::Get("Devices.IrLink").value_or("");
    return s;
}

void Settings::Save() const {
    prefs::Set("Connection.Mode", std::to_string(int(connection)));
    prefs::Set("Connection.UsbWifiLocation", std::to_string(usbWifiLocation));
    prefs::Set("Connection.UdpHost", udpHost);
    prefs::Set("Connection.UdpPort", std::to_string(udpPort));

    prefs::Set("Audio.Speaker", speakerEnabled ? "1" : "0");
    prefs::Set("Audio.PadVolume", std::to_string(padVolume));
    prefs::Set("GamePad.Headphones", headphones ? "1" : "0");
    prefs::Set("GamePad.Charger", charger ? "1" : "0");
    prefs::Set("GamePad.Battery", std::to_string(battery));

    prefs::Set("Devices.Camera", padCamera ? "1" : "0");
    prefs::Set("Devices.CameraName", cameraDevice);
    prefs::Set("Devices.Microphone", padMicrophone ? "1" : "0");
    prefs::Set("Devices.MicrophoneName", micDevice);
    prefs::Set("Devices.IrLink", irLink);
}

} // namespace app
