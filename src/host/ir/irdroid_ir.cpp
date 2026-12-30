// Irdroid USB Infrared Transceiver & Dangerous Prototypes USB Infrared Toy v2 (CDC-ACM serial).
// Converts the GamePad TV Remote's 38 kHz UART2 pulse streams into IRToy binary TX commands
// over native USB CDC-ACM serial (macOS /dev/cu.usbmodem*, Linux /dev/ttyACM*, Windows COMx).
#include "host/ir/usb_ir.h"
#include "host/platform.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <setupapi.h>
#else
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

class IrdroidIrDevice final : public gamepad::IrDevice {
public:
#ifdef _WIN32
    IrdroidIrDevice(HANDLE h, std::string path) : handle_(h), path_(std::move(path)) {
        InitIrToy();
    }
    ~IrdroidIrDevice() override {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
#else
    IrdroidIrDevice(int fd, std::string path) : fd_(fd), path_(std::move(path)) {
        InitIrToy();
    }
    ~IrdroidIrDevice() override {
        if (fd_ >= 0) close(fd_);
    }
#endif

    void Send(const uint8_t* data, uint32_t length, uint32_t baudRate, uint32_t mode) override {
#ifdef _WIN32
        if (handle_ == INVALID_HANDLE_VALUE || !data || length == 0) return;
#else
        if (fd_ < 0 || !data || length == 0) return;
#endif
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
#ifdef _WIN32
            DWORD w = 0;
            if (!WriteFile(handle_, buf + sent, DWORD(n - sent), &w, nullptr) || w == 0) break;
            sent += size_t(w);
#else
            const ssize_t w = write(fd_, buf + sent, n - sent);
            if (w > 0) sent += size_t(w);
            else break;
#endif
        }
    }

    void DrainInput() {
        uint8_t tmp[64];
#ifdef _WIN32
        DWORD got = 0;
        while (ReadFile(handle_, tmp, sizeof(tmp), &got, nullptr) && got > 0) {}
#else
        while (read(fd_, tmp, sizeof(tmp)) > 0) {}
#endif
    }

    void InitIrToy() {
        // 5x 0x00 resets IRToy to main mode, then 'S' enters IRman/Sampling mode
        const uint8_t reset[5] = { 0, 0, 0, 0, 0 };
        WriteAll(reset, sizeof(reset));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const uint8_t sampling = 'S';
        WriteAll(&sampling, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        DrainInput();
    }

#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
    std::string path_;
    std::mutex mu_;
};

#if defined(__linux__) && !defined(__ANDROID__)
bool ReadHexFile(const std::filesystem::path& p, uint16_t& out) {
    std::ifstream in(p);
    if (!in) return false;
    std::string s;
    if (!std::getline(in, s)) return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (end == s.c_str()) return false;
    out = uint16_t(v & 0xFFFFu);
    return true;
}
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
#elif defined(__linux__) && !defined(__ANDROID__)
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/tty", ec)) {
        const std::string ttyName = entry.path().filename().string();
        if (ttyName.rfind("ttyACM", 0) != 0 && ttyName.rfind("ttyUSB", 0) != 0) continue;
        std::filesystem::path devDir = std::filesystem::canonical(entry.path() / "device", ec);
        if (ec) continue;
        uint16_t vid = 0, pid = 0;
        for (int depth = 0; depth < 6 && !devDir.empty(); depth++) {
            if (ReadHexFile(devDir / "idVendor", vid) && ReadHexFile(devDir / "idProduct", pid)) break;
            devDir = devDir.parent_path();
        }
        if (const char* name = MatchIrToyName(vid, pid)) {
            IrAdapterInfo info;
            info.id = "irdroid:/dev/" + ttyName;
            info.displayName = name;
            info.backend = "irdroid";
            out.push_back(std::move(info));
        }
    }
#elif defined(_WIN32)
    static const GUID kGuidDevClassPorts = {
        0x4d36e978, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 }
    };
    HDEVINFO set = SetupDiGetClassDevsA(&kGuidDevClassPorts, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA devInfo{};
    devInfo.cbSize = sizeof(devInfo);
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(set, idx, &devInfo); idx++) {
        char hwId[512] = {};
        if (!SetupDiGetDeviceRegistryPropertyA(set, &devInfo, SPDRP_HARDWAREID, nullptr,
                                               reinterpret_cast<PBYTE>(hwId), sizeof(hwId) - 1, nullptr)) {
            continue;
        }
        std::string upper(hwId);
        std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        uint16_t vid = 0, pid = 0;
        if (const auto vp = upper.find("VID_"); vp != std::string::npos && vp + 8 <= upper.size()) {
            vid = uint16_t(std::strtoul(upper.substr(vp + 4, 4).c_str(), nullptr, 16));
        }
        if (const auto pp = upper.find("PID_"); pp != std::string::npos && pp + 8 <= upper.size()) {
            pid = uint16_t(std::strtoul(upper.substr(pp + 4, 4).c_str(), nullptr, 16));
        }
        const char* name = MatchIrToyName(vid, pid);
        if (!name) continue;
        HKEY key = SetupDiOpenDevRegKey(set, &devInfo, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        char portName[64] = {};
        DWORD sz = sizeof(portName) - 1;
        DWORD type = 0;
        if (RegQueryValueExA(key, "PortName", nullptr, &type, reinterpret_cast<LPBYTE>(portName), &sz) == ERROR_SUCCESS &&
            portName[0] != '\0') {
            IrAdapterInfo info;
            info.id = std::string("irdroid:") + portName;
            info.displayName = std::string(name) + " (" + portName + ")";
            info.backend = "irdroid";
            out.push_back(std::move(info));
        }
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(set);
#endif
    return out;
}

std::shared_ptr<gamepad::IrDevice> OpenIrdroidAdapter(const std::string& serialPath, std::string& error) {
#ifdef _WIN32
    const std::string devPath = (serialPath.rfind("\\\\.\\", 0) == 0) ? serialPath : ("\\\\.\\" + serialPath);
    HANDLE h = CreateFileA(devPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "Could not open IR serial device " + serialPath;
        return nullptr;
    }
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (GetCommState(h, &dcb)) {
        dcb.BaudRate = CBR_115200;
        dcb.ByteSize = 8;
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_ENABLE;
        SetCommState(h, &dcb);
    }
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = MAXDWORD;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 0;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 200;
    SetCommTimeouts(h, &to);
    std::printf("[IR-Irdroid] Opened %s\n", serialPath.c_str());
    return std::make_shared<IrdroidIrDevice>(h, serialPath);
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
