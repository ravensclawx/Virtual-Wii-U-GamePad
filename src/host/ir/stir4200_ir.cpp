// SigmaTel STIr4200 USB-IrDA dongle (066f:4200) userspace libusb backend.
// Provides raw IrDA SIR (9600..115200 bps) for physical IrDA peripherals (e.g. Wii Fit U Fit Meter).
#include "host/ir/usb_ir.h"
#include "host/platform.h"
#include <libusb-1.0/libusb.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace host::ir {

namespace {

constexpr uint16_t kStirVid = 0x066Fu;
constexpr uint16_t kStirPid = 0x4200u;

// STIr4200 register indices (from Linux drivers/net/irda/stir4200.c)
constexpr uint8_t kRegMode  = 0x01;
constexpr uint8_t kRegPdclk = 0x02;
constexpr uint8_t kRegCtrl1 = 0x03;
constexpr uint8_t kRegCtrl2 = 0x04;

std::string StirId(uint8_t bus, uint8_t addr) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "stir4200:%u:%u", unsigned(bus), unsigned(addr));
    return buf;
}

class Stir4200IrDevice final : public gamepad::IrDevice {
public:
    Stir4200IrDevice(libusb_context* ctx, libusb_device_handle* dev, uint8_t epIn, uint8_t epOut)
        : ctx_(ctx), dev_(dev), epIn_(epIn), epOut_(epOut) {
        SetSirSpeed(9600);
        running_.store(true, std::memory_order_release);
        rxThread_ = std::thread([this] { RxLoop(); });
    }

    ~Stir4200IrDevice() override {
        running_.store(false, std::memory_order_release);
        if (rxThread_.joinable()) rxThread_.join();
        if (dev_) {
            libusb_release_interface(dev_, 0);
            libusb_close(dev_);
        }
        if (ctx_) libusb_exit(ctx_);
    }

    void Send(const uint8_t* data, uint32_t length, uint32_t baudRate, uint32_t mode) override {
        if (!dev_ || !data || length == 0) return;
        // Skip TV Remote 38 kHz mode (STIr4200 is an IrDA SIR transceiver)
        if ((mode & 3u) == 3u) return;

        std::lock_guard<std::mutex> lk(txMu_);
        if (baudRate > 0 && baudRate != curBaud_) SetSirSpeed(baudRate);

        // STIr4200 bulk TX framing: 0x55 0xAA <lenL> <lenH> <raw SIR bytes...>
        const uint16_t n = uint16_t(std::min<uint32_t>(length, 4092u));
        std::vector<uint8_t> pkt(4 + n);
        pkt[0] = 0x55;
        pkt[1] = 0xAA;
        pkt[2] = uint8_t(n & 0xFFu);
        pkt[3] = uint8_t((n >> 8) & 0xFFu);
        std::memcpy(pkt.data() + 4, data, n);

        int xfer = 0;
        libusb_bulk_transfer(dev_, epOut_, pkt.data(), int(pkt.size()), &xfer, 200);
    }

    uint32_t Receive(uint8_t* dst, uint32_t maxLen) override {
        if (!dst || maxLen == 0) return 0;
        std::lock_guard<std::mutex> lk(rxMu_);
        uint32_t n = 0;
        while (n < maxLen && !rxQ_.empty()) {
            dst[n++] = rxQ_.front();
            rxQ_.pop_front();
        }
        return n;
    }

    void ClearReceive() override {
        std::lock_guard<std::mutex> lk(rxMu_);
        rxQ_.clear();
    }

private:
    void WriteReg(uint8_t reg, uint8_t val) {
        libusb_control_transfer(dev_,
                                LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE | LIBUSB_ENDPOINT_OUT,
                                0x03, // REQ_WRITE_REG
                                val, reg, nullptr, 0, 100);
    }

    void SetSirSpeed(uint32_t baud) {
        // PDCLK = round(48 MHz / (16 * baud)) - 1 (clamped to STIr4200 SIR range)
        uint8_t pdclk = 25; // 115200 bps default
        if (baud <= 9600) pdclk = 255; // 9600 bps uses divider + mode bits
        else if (baud <= 19200) pdclk = 155;
        else if (baud <= 38400) pdclk = 77;
        else if (baud <= 57600) pdclk = 51;
        else pdclk = 25; // 115200 bps

        WriteReg(kRegMode, 0x08u | 0x01u); // MODE_SIR | MODE_NRESET
        WriteReg(kRegPdclk, pdclk);
        WriteReg(kRegCtrl1, 0x00u);
        WriteReg(kRegCtrl2, 0x00u);
        curBaud_ = baud;
    }

    void RxLoop() {
        host::SetThreadName("IR-STIr4200");
        uint8_t buf[2048];
        while (running_.load(std::memory_order_acquire)) {
            int xfer = 0;
            const int rc = libusb_bulk_transfer(dev_, epIn_, buf, sizeof(buf), &xfer, 50);
            if (rc == 0 && xfer > 0) {
                std::lock_guard<std::mutex> lk(rxMu_);
                for (int i = 0; i < xfer && rxQ_.size() < 32768; i++) {
                    rxQ_.push_back(buf[i]);
                }
            }
        }
    }

    libusb_context* ctx_ = nullptr;
    libusb_device_handle* dev_ = nullptr;
    uint8_t epIn_ = 0, epOut_ = 0;
    uint32_t curBaud_ = 0;
    std::atomic<bool> running_{false};
    std::thread rxThread_;
    std::mutex txMu_;
    std::mutex rxMu_;
    std::deque<uint8_t> rxQ_;
};

} // namespace

std::vector<IrAdapterInfo> ListStir4200Adapters() {
    std::vector<IrAdapterInfo> out;
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return out;
    libusb_device** devs = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &devs);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(devs[i], &desc) == 0 &&
            desc.idVendor == kStirVid && desc.idProduct == kStirPid) {
            IrAdapterInfo info;
            info.id = StirId(libusb_get_bus_number(devs[i]), libusb_get_device_address(devs[i]));
            info.displayName = "SigmaTel STIr4200 (IrDA)";
            info.backend = "stir4200";
            out.push_back(std::move(info));
        }
    }
    if (devs) libusb_free_device_list(devs, 1);
    libusb_exit(ctx);
    return out;
}

std::shared_ptr<gamepad::IrDevice> OpenStir4200Adapter(const std::string& id, std::string& error) {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) {
        error = "libusb initialization failed";
        return nullptr;
    }
    libusb_device** devs = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &devs);
    libusb_device_handle* handle = nullptr;
    uint8_t epIn = 0, epOut = 0;

    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(devs[i], &desc) != 0 ||
            desc.idVendor != kStirVid || desc.idProduct != kStirPid) continue;
        const std::string curId = StirId(libusb_get_bus_number(devs[i]), libusb_get_device_address(devs[i]));
        if (!id.empty() && id != curId) continue;

        libusb_config_descriptor* cfg = nullptr;
        if (libusb_get_active_config_descriptor(devs[i], &cfg) == 0 && cfg) {
            if (cfg->bNumInterfaces > 0 && cfg->interface[0].num_altsetting > 0) {
                const auto& intf = cfg->interface[0].altsetting[0];
                for (uint8_t e = 0; e < intf.bNumEndpoints; e++) {
                    const auto& ep = intf.endpoint[e];
                    if ((ep.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK) continue;
                    if (ep.bEndpointAddress & LIBUSB_ENDPOINT_IN) epIn = ep.bEndpointAddress;
                    else epOut = ep.bEndpointAddress;
                }
            }
            libusb_free_config_descriptor(cfg);
        }
        if (epIn && epOut && libusb_open(devs[i], &handle) == 0) {
            if (libusb_claim_interface(handle, 0) == 0) break;
            libusb_close(handle);
            handle = nullptr;
        }
    }
    if (devs) libusb_free_device_list(devs, 1);

    if (!handle) {
        libusb_exit(ctx);
        error = "Could not open SigmaTel STIr4200 USB-IrDA dongle";
        return nullptr;
    }
    std::printf("[IR-STIr4200] Opened %s\n", id.c_str());
    return std::make_shared<Stir4200IrDevice>(ctx, handle, epIn, epOut);
}

} // namespace host::ir
