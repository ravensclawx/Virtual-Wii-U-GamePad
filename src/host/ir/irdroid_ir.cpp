// Irdroid USB Infrared Transceiver & Dangerous Prototypes USB Infrared Toy v2 (CDC-ACM serial).
// Converts the GamePad TV Remote's 38 kHz UART2 pulse streams into IRToy binary TX commands
// over macOS's native AppleUSBCDCACM driver (/dev/cu.usbmodem*, zero kexts/root).
#include "host/ir/usb_ir.h"
#include "host/platform.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <IOKit/usb/IOUSBLib.h>
#endif

namespace host::ir {

namespace {

// Known CDC-ACM VID/PID pairs for Irdroid USB Infrared Transceiver & Dangerous Prototypes USB Infrared Toy
struct IrToyVidPid {
    uint16_t vid;
    uint16_t pid;
    const char* name;
};
constexpr IrToyVidPid kKnownIrToys[] = {
    { 0x04D8u, 0xFD08u, "USB Infrared Toy / Irdroid" },
    { 0x04D8u, 0xF58Bu, "Irdroid USB IR Transceiver" },
};

const char* MatchIrToyName(uint16_t vid, uint16_t pid) {
    for (const auto& k : kKnownIrToys) {
        if (k.vid == vid && k.pid == pid) return k.name;
    }
    return nullptr;
}

#ifndef _WIN32
class IrdroidIrDevice final : public gamepad::IrDevice {
public:
    IrdroidIrDevice(int fd, std::string path) : fd_(fd), path_(std::move(path)) {
        InitIrToy();
    }

    ~IrdroidIrDevice() override {
        if (fd_ >= 0) close(fd_);
    }

    void Send(const uint8_t* data, uint32_t length, uint32_t baudRate, uint32_t mode) override {
        if (fd_ < 0 || !data || length == 0) return;
        // Only handle TV Remote modulated carrier mode (UART2 mode bits 1..0 == 3)
        if ((mode & 3u) != 3u) return;

        auto pulses = EncodeIrToyPulses(data, length, baudRate);
        if (pulses.empty()) return;

        std::lock_guard<std::mutex> lk(mu_);
        // Set carrier frequency PR2: PR2 = round(12e6 / (4 * freq)) - 1 (at 38 kHz -> 0x4E)
        const uint32_t hz = (baudRate >= 20000u && baudRate <= 80000u) ? baudRate : 38000u;
        const uint8_t pr2 = uint8_t(std::clamp<int>(int(std::lround(12000000.0 / (4.0 * double(hz)))) - 1, 10, 250));
        const uint8_t setMod[] = { 0x06, pr2, 0x00 };
        WriteAll(setMod, sizeof(setMod));

        // Begin IRToy transmit (0x03) + 62-byte chunked pulse stream ending with 0xFF 0xFF
        const uint8_t txCmd = 0x03;
        WriteAll(&txCmd, 1);
        for (size_t off = 0; off < pulses.size(); ) {
            const size_t chunk = std::min<size_t>(62, pulses.size() - off);
            WriteAll(pulses.data() + off, chunk);
            off += chunk;
            // Brief pacing so the PIC18F2550 USB CDC buffer never overflows
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    uint32_t Receive(uint8_t*, uint32_t) override { return 0; }

private:
    void WriteAll(const uint8_t* buf, size_t n) {
        size_t sent = 0;
        while (sent < n) {
            const ssize_t w = write(fd_, buf + sent, n - sent);
            if (w > 0) sent += size_t(w);
            else break;
        }
    }

    void InitIrToy() {
        // 5x 0x00 resets IRToy to main mode, then 'S' enters IRman/Sampling mode
        const uint8_t reset[5] = { 0, 0, 0, 0, 0 };
        WriteAll(reset, sizeof(reset));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const uint8_t sampling = 'S';
        WriteAll(&sampling, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        // Drain version reply ("S01")
        uint8_t tmp[64];
        while (read(fd_, tmp, sizeof(tmp)) > 0) {}
    }

    int fd_ = -1;
    std::string path_;
    std::mutex mu_;
};
#endif

} // namespace

std::vector<IrAdapterInfo> ListIrdroidAdapters() {
    std::vector<IrAdapterInfo> out;
#ifdef __APPLE__
    CFMutableDictionaryRef match = IOServiceMatching(kIOSerialBSDServiceValue);
    if (!match) return out;
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &it) != KERN_SUCCESS) return out;

    io_object_t svc = 0;
    while ((svc = IOIteratorNext(it)) != 0) {
        uint16_t vid = 0, pid = 0;
        // Walk up the IORegistry parent chain to find idVendor / idProduct
        io_registry_entry_t cur = svc;
        IOObjectRetain(cur);
        for (int depth = 0; depth < 8 && (vid == 0 || pid == 0); depth++) {
            CFTypeRef vRef = IORegistryEntryCreateCFProperty(cur, CFSTR(kUSBVendorID), kCFAllocatorDefault, 0);
            CFTypeRef pRef = IORegistryEntryCreateCFProperty(cur, CFSTR(kUSBProductID), kCFAllocatorDefault, 0);
            if (vRef && CFGetTypeID(vRef) == CFNumberGetTypeID()) {
                int v = 0;
                if (CFNumberGetValue(static_cast<CFNumberRef>(vRef), kCFNumberIntType, &v)) vid = uint16_t(v);
            }
            if (pRef && CFGetTypeID(pRef) == CFNumberGetTypeID()) {
                int p = 0;
                if (CFNumberGetValue(static_cast<CFNumberRef>(pRef), kCFNumberIntType, &p)) pid = uint16_t(p);
            }
            if (vRef) CFRelease(vRef);
            if (pRef) CFRelease(pRef);
            if (vid && pid) break;
            io_registry_entry_t parent = 0;
            if (IORegistryEntryGetParentEntry(cur, kIOServicePlane, &parent) != KERN_SUCCESS) break;
            IOObjectRelease(cur);
            cur = parent;
        }
        IOObjectRelease(cur);

        if (const char* name = MatchIrToyName(vid, pid)) {
            CFTypeRef callout = IORegistryEntryCreateCFProperty(svc, CFSTR(kIOCalloutDeviceKey), kCFAllocatorDefault, 0);
            if (callout && CFGetTypeID(callout) == CFStringGetTypeID()) {
                char pathBuf[256] = {};
                if (CFStringGetCString(static_cast<CFStringRef>(callout), pathBuf, sizeof(pathBuf), kCFStringEncodingUTF8)) {
                    IrAdapterInfo info;
                    info.id = std::string("irdroid:") + pathBuf;
                    info.displayName = name;
                    info.backend = "irdroid";
                    out.push_back(std::move(info));
                }
            }
            if (callout) CFRelease(callout);
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
#endif
    return out;
}

std::shared_ptr<gamepad::IrDevice> OpenIrdroidAdapter(const std::string& serialPath, std::string& error) {
#ifdef _WIN32
    (void)serialPath;
    error = "Irdroid serial backend is not enabled on Windows";
    return nullptr;
#else
    const int fd = open(serialPath.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        error = "Could not open IR serial device " + serialPath;
        return nullptr;
    }
    termios tio{};
    if (tcgetattr(fd, &tio) == 0) {
        cfmakeraw(&tio);
        cfsetspeed(&tio, B115200);
        tio.c_cflag |= (CLOCAL | CREAD);
        tio.c_cflag &= ~CRTSCTS;
        tcsetattr(fd, TCSANOW, &tio);
    }
    std::printf("[IR-Irdroid] Opened %s\n", serialPath.c_str());
    return std::make_shared<IrdroidIrDevice>(fd, serialPath);
#endif
}

} // namespace host::ir
