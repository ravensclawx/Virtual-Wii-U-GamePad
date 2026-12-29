#include "host/audio_jack.h"

#ifdef __APPLE__
#include <CoreAudio/CoreAudio.h>
#include <cstdint>
#endif

namespace host {

bool HostHeadphonesConnected() {
#ifdef __APPLE__
    AudioDeviceID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &dev) != noErr ||
        dev == kAudioObjectUnknown) {
        return false;
    }

    // 1. Bluetooth audio output (AirPods, Bluetooth headphones)
    UInt32 transport = 0;
    size = sizeof(transport);
    AudioObjectPropertyAddress transAddr{
        kAudioDevicePropertyTransportType,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(dev, &transAddr, 0, nullptr, &size, &transport) == noErr) {
        if (transport == kAudioDeviceTransportTypeBluetooth ||
            transport == kAudioDeviceTransportTypeBluetoothLE) {
            return true;
        }
    }

    // 2. Built-in 3.5 mm headphone jack ('hdpn')
    UInt32 source = 0;
    size = sizeof(source);
    AudioObjectPropertyAddress srcAddr{
        kAudioDevicePropertyDataSource,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(dev, &srcAddr, 0, nullptr, &size, &source) == noErr) {
        if (source == 'hdpn') return true;
        if (source == 'ispk') return false;
    }

    // 3. Generic jack-connected property on external/USB headphone DACs
    UInt32 jack = 0;
    size = sizeof(jack);
    AudioObjectPropertyAddress jackAddr{
        kAudioDevicePropertyJackIsConnected,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectHasProperty(dev, &jackAddr) &&
        AudioObjectGetPropertyData(dev, &jackAddr, 0, nullptr, &size, &jack) == noErr) {
        return jack != 0;
    }
#endif
    return false;
}

} // namespace host
