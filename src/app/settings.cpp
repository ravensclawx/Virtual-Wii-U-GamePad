#include "app/settings.h"
#include "app/prefs.h"
#include <algorithm>
#include <cstdlib>

namespace app {

Settings Settings::Load() {
    Settings s;
    if (auto loc = prefs::Get("Connection.UsbWifiLocation")) {
        s.usbWifiLocation = uint32_t(std::strtoul(loc->c_str(), nullptr, 10));
    }

    s.speakerEnabled = prefs::GetBool("Audio.Speaker", true);
    s.padVolume = std::clamp(prefs::GetInt("Audio.PadVolume", 200), 0, 255);

    s.padCamera = prefs::GetBool("Devices.Camera", false);
    s.cameraDevice = prefs::Get("Devices.CameraName").value_or("");
    s.padMicrophone = prefs::GetBool("Devices.Microphone", false);
    s.micDevice = prefs::Get("Devices.MicrophoneName").value_or("");
    s.padNfc = prefs::GetBool("Devices.Nfc", false);
    s.nfcDevice = prefs::Get("Devices.NfcId").value_or("");
    s.padIr = prefs::GetBool("Devices.Ir", false);
    s.irDevice = prefs::Get("Devices.IrId").value_or("");
    return s;
}

void Settings::Save() const {
    prefs::Set("Connection.UsbWifiLocation", std::to_string(usbWifiLocation));

    prefs::Set("Audio.Speaker", speakerEnabled ? "1" : "0");
    prefs::Set("Audio.PadVolume", std::to_string(padVolume));

    prefs::Set("Devices.Camera", padCamera ? "1" : "0");
    prefs::Set("Devices.CameraName", cameraDevice);
    prefs::Set("Devices.Microphone", padMicrophone ? "1" : "0");
    prefs::Set("Devices.MicrophoneName", micDevice);
    prefs::Set("Devices.Nfc", padNfc ? "1" : "0");
    prefs::Set("Devices.NfcId", nfcDevice);
    prefs::Set("Devices.Ir", padIr ? "1" : "0");
    prefs::Set("Devices.IrId", irDevice);
}

} // namespace app
