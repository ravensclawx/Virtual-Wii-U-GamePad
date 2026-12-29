// Sony PaSoRi RC-S380 (Port-100 / RC-S956) direct libusb NFC reader backend.
// Native raw RF support for both NFC-F FeliCa (Suica, PASMO, ICOCA, etc.) and NFC-A Type 2 (amiibo / NTAG215).
#include "host/nfc/usb_nfc.h"
#include "host/platform.h"
#include <libusb-1.0/libusb.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace host::nfc {

namespace {

constexpr uint16_t kSonyVid = 0x054Cu;
constexpr uint16_t kRcs380Pids[] = { 0x06C1u, 0x06C3u };

bool IsPasori(uint16_t vid, uint16_t pid) {
    if (vid != kSonyVid) return false;
    for (uint16_t p : kRcs380Pids) if (pid == p) return true;
    return false;
}

std::string PasoriId(uint8_t bus, uint8_t addr) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "pasori:%u:%u", unsigned(bus), unsigned(addr));
    return buf;
}

class PasoriNfcDevice final : public gamepad::NfcDevice {
public:
    PasoriNfcDevice(libusb_context* ctx, libusb_device_handle* dev, uint8_t epIn, uint8_t epOut)
        : ctx_(ctx), dev_(dev), epIn_(epIn), epOut_(epOut) {
        InitChip();
        running_.store(true, std::memory_order_release);
        pollThread_ = std::thread([this] { PollLoop(); });
    }

    ~PasoriNfcDevice() override {
        running_.store(false, std::memory_order_release);
        if (pollThread_.joinable()) pollThread_.join();
        if (dev_) {
            SwitchRf(false);
            libusb_release_interface(dev_, 0);
            libusb_close(dev_);
        }
        if (ctx_) libusb_exit(ctx_);
    }

    void SetDiscovery(bool active) override {
        discovering_.store(active, std::memory_order_release);
    }

    bool PollTag(gamepad::NfcTagInfo& out) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!present_ || tag_.tech == gamepad::NfcTech::None) return false;
        out = tag_;
        return true;
    }

    int Transceive(const uint8_t* tx, size_t txLen, uint8_t* rx, size_t rxMax) override {
        if (!tx || txLen == 0 || !rx || rxMax == 0) return -1;
        std::lock_guard<std::mutex> lk(mu_);
        if (!present_) return -1;
        std::vector<uint8_t> resp;
        if (!InCommRf(tx, txLen, 100, resp)) {
            present_ = false;
            tag_ = gamepad::NfcTagInfo{};
            return -1;
        }
        const size_t n = std::min(rxMax, resp.size());
        if (n > 0) std::memcpy(rx, resp.data(), n);
        return int(n);
    }

private:
    bool SendAck() {
        static const uint8_t kAck[] = { 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };
        int xfer = 0;
        return libusb_bulk_transfer(dev_, epOut_, const_cast<uint8_t*>(kAck), sizeof(kAck), &xfer, 100) == 0;
    }

    bool SendCommand(uint8_t cmd, const uint8_t* payload, size_t payloadLen, std::vector<uint8_t>& out) {
        // Extended Port-100 frame: 00 00 FF FF FF lenL lenH lcs D6 cmd [payload...] dcs 00
        const uint16_t frameLen = uint16_t(2 + payloadLen);
        const uint8_t lenL = uint8_t(frameLen & 0xFFu);
        const uint8_t lenH = uint8_t((frameLen >> 8) & 0xFFu);
        const uint8_t lcs = uint8_t(-(lenL + lenH));

        uint8_t sum = uint8_t(0xD6u + cmd);
        for (size_t i = 0; i < payloadLen; i++) sum = uint8_t(sum + payload[i]);
        const uint8_t dcs = uint8_t(-sum);

        std::vector<uint8_t> pkt;
        pkt.reserve(12 + payloadLen);
        pkt.insert(pkt.end(), { 0x00, 0x00, 0xFF, 0xFF, 0xFF, lenL, lenH, lcs, 0xD6, cmd });
        if (payloadLen > 0) pkt.insert(pkt.end(), payload, payload + payloadLen);
        pkt.push_back(dcs);
        pkt.push_back(0x00);

        int xfer = 0;
        if (libusb_bulk_transfer(dev_, epOut_, pkt.data(), int(pkt.size()), &xfer, 200) != 0) return false;

        // Read ACK (6 bytes)
        uint8_t ack[64] = {};
        if (libusb_bulk_transfer(dev_, epIn_, ack, sizeof(ack), &xfer, 200) != 0 || xfer < 6) return false;
        if (ack[0] != 0x00 || ack[1] != 0x00 || ack[2] != 0xFF || ack[3] != 0x00 || ack[4] != 0xFF) return false;

        // Read response frame
        uint8_t rx[512] = {};
        if (libusb_bulk_transfer(dev_, epIn_, rx, sizeof(rx), &xfer, 300) != 0 || xfer < 12) return false;
        if (rx[0] != 0x00 || rx[1] != 0x00 || rx[2] != 0xFF || rx[3] != 0xFF || rx[4] != 0xFF) return false;
        const uint16_t rLen = uint16_t(rx[5] | (rx[6] << 8));
        if (rLen < 2 || size_t(8 + rLen + 2) > size_t(xfer)) return false;
        if (rx[8] != 0xD7 || rx[9] != uint8_t(cmd + 1)) return false;
        out.assign(rx + 10, rx + 8 + rLen);
        return true;
    }

    void InitChip() {
        SendAck();
        std::vector<uint8_t> r;
        const uint8_t mode = 0x01;
        SendCommand(0x2A, &mode, 1, r); // SetCommandType(1)
        SwitchRf(false);
    }

    bool SwitchRf(bool on) {
        std::vector<uint8_t> r;
        const uint8_t v = on ? 0x01 : 0x00;
        return SendCommand(0x06, &v, 1, r);
    }

    bool InSetRf(uint8_t txMode, uint8_t txSpeed, uint8_t rxMode, uint8_t rxSpeed) {
        std::vector<uint8_t> r;
        const uint8_t p[] = { txMode, txSpeed, rxMode, rxSpeed };
        return SendCommand(0x00, p, sizeof(p), r);
    }

    bool InSetProtocol(const uint8_t* pairs, size_t len) {
        std::vector<uint8_t> r;
        return SendCommand(0x02, pairs, len, r);
    }

    bool InCommRf(const uint8_t* data, size_t len, uint16_t timeoutMs, std::vector<uint8_t>& out) {
        std::vector<uint8_t> p(2 + len);
        const uint16_t t = uint16_t((timeoutMs + 1) * 10);
        p[0] = uint8_t(t & 0xFFu);
        p[1] = uint8_t((t >> 8) & 0xFFu);
        if (len > 0) std::memcpy(p.data() + 2, data, len);
        std::vector<uint8_t> r;
        if (!SendCommand(0x04, p.data(), p.size(), r) || r.size() < 5) return false;
        // Status (4 bytes LE) + validBits (1 byte) + payload
        if (r[0] != 0 || r[1] != 0 || r[2] != 0 || r[3] != 0) return false;
        out.assign(r.begin() + 5, r.end());
        return true;
    }

    bool PollFeliCaLocked(gamepad::NfcTagInfo& info) {
        // NFC-F 212 kbps
        if (!InSetRf(0x01, 0x01, 0x0F, 0x01)) return false;
        static const uint8_t kProto[] = {
            0x00, 0x18, 0x01, 0x01, 0x02, 0x01, 0x03, 0x00, 0x04, 0x00, 0x05, 0x00,
            0x06, 0x00, 0x07, 0x08, 0x08, 0x00, 0x09, 0x00, 0x0A, 0x00, 0x0B, 0x00,
            0x0C, 0x00, 0x0E, 0x04, 0x0F, 0x00, 0x10, 0x00, 0x11, 0x00, 0x12, 0x00, 0x13, 0x06
        };
        if (!InSetProtocol(kProto, sizeof(kProto))) return false;
        // SENSF_REQ: len=6, cmd=0x00, SC=FFFF, RC=0x01 (request system code), TSN=0x00
        static const uint8_t kSensfReq[] = { 0x06, 0x00, 0xFF, 0xFF, 0x01, 0x00 };
        std::vector<uint8_t> resp;
        if (!InCommRf(kSensfReq, sizeof(kSensfReq), 30, resp) || resp.size() < 18 || resp[1] != 0x01) {
            return false;
        }
        info = gamepad::NfcTagInfo{};
        info.tech = gamepad::NfcTech::NfcF_FeliCa;
        std::memcpy(info.idm, resp.data() + 2, 8);
        std::memcpy(info.pmm, resp.data() + 10, 8);
        if (resp.size() >= 20) {
            info.systemCode = uint16_t((resp[18] << 8) | resp[19]);
        }
        info.bitRate = 0x01;
        return true;
    }

    bool PollNfcALocked(gamepad::NfcTagInfo& info) {
        // NFC-A 106 kbps
        if (!InSetRf(0x02, 0x03, 0x0F, 0x03)) return false;
        static const uint8_t kProtoBase[] = {
            0x00, 0x18, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, 0x01, 0x05, 0x00,
            0x06, 0x00, 0x07, 0x07, 0x08, 0x00, 0x09, 0x00, 0x0A, 0x00, 0x0B, 0x00,
            0x0C, 0x00, 0x0E, 0x04, 0x0F, 0x00, 0x10, 0x00, 0x11, 0x00, 0x12, 0x00, 0x13, 0x06
        };
        if (!InSetProtocol(kProtoBase, sizeof(kProtoBase))) return false;
        static const uint8_t kShortFrame[] = { 0x01, 0x00, 0x02, 0x00, 0x03, 0x01, 0x04, 0x01, 0x06, 0x00 };
        InSetProtocol(kShortFrame, sizeof(kShortFrame));

        // REQA (0x26, 7-bit short frame)
        const uint8_t reqa = 0x26;
        std::vector<uint8_t> atqa;
        if (!InCommRf(&reqa, 1, 20, atqa) || atqa.size() < 2) return false;

        static const uint8_t kAnticollProto[] = { 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, 0x01, 0x06, 0x01 };
        InSetProtocol(kAnticollProto, sizeof(kAnticollProto));

        // Cascade level 1 anticollision + select
        const uint8_t cl1[] = { 0x93, 0x20 };
        std::vector<uint8_t> uid1;
        if (!InCommRf(cl1, sizeof(cl1), 20, uid1) || uid1.size() < 5) return false;

        static const uint8_t kCrcProto[] = { 0x01, 0x01, 0x02, 0x01, 0x03, 0x00, 0x04, 0x01, 0x06, 0x00 };
        InSetProtocol(kCrcProto, sizeof(kCrcProto));

        uint8_t sel1[7] = { 0x93, 0x70, uid1[0], uid1[1], uid1[2], uid1[3], uid1[4] };
        std::vector<uint8_t> sak1;
        if (!InCommRf(sel1, sizeof(sel1), 20, sak1) || sak1.empty()) return false;

        info = gamepad::NfcTagInfo{};
        info.tech = gamepad::NfcTech::NfcA_Type2;
        info.sensRes[0] = atqa[0];
        info.sensRes[1] = atqa[1];
        if (uid1[0] == 0x88 && (sak1[0] & 0x04)) {
            // 7-byte UID (NTAG215 / amiibo): Cascade level 2
            InSetProtocol(kAnticollProto, sizeof(kAnticollProto));
            const uint8_t cl2[] = { 0x95, 0x20 };
            std::vector<uint8_t> uid2;
            if (!InCommRf(cl2, sizeof(cl2), 20, uid2) || uid2.size() < 5) return false;
            InSetProtocol(kCrcProto, sizeof(kCrcProto));
            uint8_t sel2[7] = { 0x95, 0x70, uid2[0], uid2[1], uid2[2], uid2[3], uid2[4] };
            std::vector<uint8_t> sak2;
            if (!InCommRf(sel2, sizeof(sel2), 20, sak2) || sak2.empty()) return false;
            info.uidLen = 7;
            info.uid[0] = uid1[1]; info.uid[1] = uid1[2]; info.uid[2] = uid1[3];
            std::memcpy(info.uid + 3, uid2.data(), 4);
            info.selRes = sak2[0];
        } else {
            info.uidLen = 4;
            std::memcpy(info.uid, uid1.data(), 4);
            info.selRes = sak1[0];
        }
        return true;
    }

    void PollLoop() {
        host::SetThreadName("NFC-PaSoRi");
        while (running_.load(std::memory_order_acquire)) {
            if (!discovering_.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (!present_) {
                    gamepad::NfcTagInfo found;
                    if (PollNfcALocked(found) || PollFeliCaLocked(found)) {
                        tag_ = found;
                        present_ = true;
                        std::printf("[NFC-PaSoRi] %s tag detected\n",
                                    found.tech == gamepad::NfcTech::NfcF_FeliCa ? "FeliCa" : "NFC-A Type 2");
                    } else {
                        SwitchRf(false);
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    }

    libusb_context* ctx_ = nullptr;
    libusb_device_handle* dev_ = nullptr;
    uint8_t epIn_ = 0, epOut_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> discovering_{false};
    std::thread pollThread_;
    std::mutex mu_;
    bool present_ = false;
    gamepad::NfcTagInfo tag_{};
};

} // namespace

std::vector<NfcReaderInfo> ListPasoriReaders() {
    std::vector<NfcReaderInfo> out;
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return out;
    libusb_device** devs = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &devs);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(devs[i], &desc) == 0 && IsPasori(desc.idVendor, desc.idProduct)) {
            NfcReaderInfo info;
            info.id = PasoriId(libusb_get_bus_number(devs[i]), libusb_get_device_address(devs[i]));
            info.displayName = (desc.idProduct == 0x06C3u) ? "Sony PaSoRi RC-S380/P" : "Sony PaSoRi RC-S380";
            info.backend = "pasori";
            out.push_back(std::move(info));
        }
    }
    if (devs) libusb_free_device_list(devs, 1);
    libusb_exit(ctx);
    return out;
}

std::shared_ptr<gamepad::NfcDevice> OpenPasoriReader(const std::string& id, std::string& error) {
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
        if (libusb_get_device_descriptor(devs[i], &desc) != 0 || !IsPasori(desc.idVendor, desc.idProduct)) continue;
        const std::string curId = PasoriId(libusb_get_bus_number(devs[i]), libusb_get_device_address(devs[i]));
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
        error = "Could not open Sony PaSoRi RC-S380 over USB";
        return nullptr;
    }
    std::printf("[NFC-PaSoRi] Opened Sony PaSoRi RC-S380 (%s)\n", id.c_str());
    return std::make_shared<PasoriNfcDevice>(ctx, handle, epIn, epOut);
}

} // namespace host::nfc
