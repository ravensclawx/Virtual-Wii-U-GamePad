// PC/SC CCID USB NFC reader backend (macOS PCSC.framework, Windows winscard, Linux libpcsclite).
// Supports ACS ACR122U (PN532 direct transmit), ACR1252U, Sony PaSoRi RC-S300, Identiv uTrust 3700 F,
// and other standard PC/SC contactless readers for both NFC-A Type 2 (amiibo) and NFC-F FeliCa cards.
#include "host/nfc/usb_nfc.h"
#include "host/platform.h"

#if defined(__APPLE__) || defined(_WIN32) || defined(VWUG_HAVE_PCSCLITE)
#ifdef __APPLE__
#include <PCSC/winscard.h>
#include <PCSC/wintypes.h>
#elif defined(_WIN32)
#include <windows.h>
#include <winscard.h>
#else
#include <winscard.h>
#endif

#ifdef _WIN32
#define VWUG_SCARD_CONNECT          SCardConnectA
#define VWUG_SCARD_STATUS           SCardStatusA
#define VWUG_SCARD_LIST_READERS     SCardListReadersA
#define VWUG_SCARD_GET_STATUS       SCardGetStatusChangeA
#define VWUG_SCARD_READERSTATE      SCARD_READERSTATEA
#else
#define VWUG_SCARD_CONNECT          SCardConnect
#define VWUG_SCARD_STATUS           SCardStatus
#define VWUG_SCARD_LIST_READERS     SCardListReaders
#define VWUG_SCARD_GET_STATUS       SCardGetStatusChange
#define VWUG_SCARD_READERSTATE      SCARD_READERSTATE
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace host::nfc {

namespace {

bool IsAcr122Reader(const std::string& name) {
    return name.find("ACR122") != std::string::npos || name.find("acr122") != std::string::npos;
}

bool TransmitApdu(SCARDHANDLE card, const SCARD_IO_REQUEST* pci,
                  const uint8_t* apdu, size_t apduLen,
                  std::vector<uint8_t>& resp) {
    uint8_t buf[300] = {};
    DWORD recvLen = DWORD(sizeof(buf));
    const LONG rc = SCardTransmit(card, pci, apdu, DWORD(apduLen), nullptr, buf, &recvLen);
    if (rc != SCARD_S_SUCCESS || recvLen < 2) return false;
    resp.assign(buf, buf + recvLen);
    return true;
}

// Parse PC/SC Part 3 contactless storage ATR (3B 8F 80 01 80 4F 0C A0 00 00 03 06 <SS> <NN NN> ...)
gamepad::NfcTech DetectTechFromAtr(const uint8_t* atr, size_t len) {
    if (len >= 15 && atr[0] == 0x3B && atr[1] == 0x8F) {
        // RID A0 00 00 03 06 at offset 7..11
        if (atr[7] == 0xA0 && atr[8] == 0x00 && atr[9] == 0x00 && atr[10] == 0x03 && atr[11] == 0x06) {
            const uint8_t ss = atr[12];
            const uint16_t nn = uint16_t((atr[13] << 8) | atr[14]);
            if (ss == 0x11 || ss == 0x12 || nn == 0x003B) return gamepad::NfcTech::NfcF_FeliCa;
            return gamepad::NfcTech::NfcA_Type2;
        }
    }
    return gamepad::NfcTech::NfcA_Type2;
}

class PcscNfcDevice final : public gamepad::NfcDevice {
public:
    PcscNfcDevice(SCARDCONTEXT ctx, std::string readerName)
        : ctx_(ctx), readerName_(std::move(readerName)), acr122_(IsAcr122Reader(readerName_)) {
        running_.store(true, std::memory_order_release);
        pollThread_ = std::thread([this] { PollLoop(); });
    }

    ~PcscNfcDevice() override {
        running_.store(false, std::memory_order_release);
        SCardCancel(ctx_);
        if (pollThread_.joinable()) pollThread_.join();
        DisconnectCardLocked();
        SCardReleaseContext(ctx_);
    }

    void SetDiscovery(bool active) override {
        discovering_.store(active, std::memory_order_release);
    }

    bool PollTag(gamepad::NfcTagInfo& out) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!cardPresent_ || tag_.tech == gamepad::NfcTech::None) return false;
        out = tag_;
        return true;
    }

    int Transceive(const uint8_t* tx, size_t txLen, uint8_t* rx, size_t rxMax) override {
        if (!tx || txLen == 0 || !rx || rxMax == 0) return -1;
        std::lock_guard<std::mutex> lk(mu_);
        if (!cardPresent_ || card_ == 0) return -1;

        std::vector<uint8_t> resp;
        if (acr122_) {
            // ACR122U PN532 InCommunicateThru: FF 00 00 00 <2 + txLen> D4 42 <tx...>
            if (txLen > 248) return -1;
            std::vector<uint8_t> apdu(7 + txLen);
            apdu[0] = 0xFF; apdu[1] = 0x00; apdu[2] = 0x00; apdu[3] = 0x00;
            apdu[4] = uint8_t(2 + txLen);
            apdu[5] = 0xD4; apdu[6] = 0x42;
            std::memcpy(apdu.data() + 7, tx, txLen);
            if (!TransmitApdu(card_, pci_, apdu.data(), apdu.size(), resp)) return -1;
            // Expect D5 43 00 <rx...> 90 00
            if (resp.size() < 5 || resp[resp.size() - 2] != 0x90 || resp[resp.size() - 1] != 0x00) return -1;
            if (resp[0] != 0xD5 || resp[1] != 0x43 || resp[2] != 0x00) return -1;
            const size_t n = std::min(rxMax, resp.size() - 5);
            if (n > 0) std::memcpy(rx, resp.data() + 3, n);
            return int(n);
        }

        // Standard PC/SC 2.01 Transparent Exchange (ACR1252U, PaSoRi RC-S300, Identiv uTrust 3700 F)
        if (!transparentActive_) {
            static const uint8_t kStartTrans[] = { 0xFF, 0xC2, 0x00, 0x00, 0x02, 0x81, 0x00 };
            if (TransmitApdu(card_, pci_, kStartTrans, sizeof(kStartTrans), resp) &&
                resp.size() >= 2 && resp[resp.size() - 2] == 0x90 && resp[resp.size() - 1] == 0x00) {
                transparentActive_ = true;
            }
        }
        if (transparentActive_ && txLen <= 240) {
            std::vector<uint8_t> apdu(7 + txLen);
            apdu[0] = 0xFF; apdu[1] = 0xC2; apdu[2] = 0x00; apdu[3] = 0x01;
            apdu[4] = uint8_t(2 + txLen);
            apdu[5] = 0x95; // Transceive Data Object TLV
            apdu[6] = uint8_t(txLen);
            std::memcpy(apdu.data() + 7, tx, txLen);
            if (TransmitApdu(card_, pci_, apdu.data(), apdu.size(), resp) &&
                resp.size() >= 2 && resp[resp.size() - 2] == 0x90 && resp[resp.size() - 1] == 0x00) {
                // Parse TLV 0x97 (ICC Response Data Object)
                const size_t bodyLen = resp.size() - 2;
                for (size_t p = 0; p + 2 <= bodyLen; ) {
                    const uint8_t tag = resp[p];
                    const uint8_t len = resp[p + 1];
                    if (p + 2 + len > bodyLen) break;
                    if (tag == 0x97) {
                        const size_t n = std::min(rxMax, size_t(len));
                        if (n > 0) std::memcpy(rx, resp.data() + p + 2, n);
                        return int(n);
                    }
                    p += 2 + len;
                }
            }
        }

        // Fallback for Type 2 READ/WRITE via standard PC/SC storage APDUs
        if (tag_.tech == gamepad::NfcTech::NfcA_Type2) {
            if (tx[0] == 0x30 && txLen >= 2) { // READ 4 pages (16 bytes)
                const uint8_t apdu[] = { 0xFF, 0xB0, 0x00, tx[1], 0x10 };
                if (!TransmitApdu(card_, pci_, apdu, sizeof(apdu), resp)) return -1;
                if (resp.size() < 2 || resp[resp.size() - 2] != 0x90) return -1;
                const size_t n = std::min(rxMax, resp.size() - 2);
                std::memcpy(rx, resp.data(), n);
                return int(n);
            }
            if (tx[0] == 0xA2 && txLen == 6) { // WRITE 1 page (4 bytes)
                const uint8_t apdu[] = { 0xFF, 0xD6, 0x00, tx[1], 0x04, tx[2], tx[3], tx[4], tx[5] };
                if (!TransmitApdu(card_, pci_, apdu, sizeof(apdu), resp)) return -1;
                if (resp.size() < 2 || resp[resp.size() - 2] != 0x90) return -1;
                rx[0] = 0x0A;
                return 1;
            }
        }
        return -1;
    }

private:
    void DisconnectCardLocked() {
        if (card_ != 0) {
            if (transparentActive_) {
                std::vector<uint8_t> resp;
                static const uint8_t kEndTrans[] = { 0xFF, 0xC2, 0x00, 0x00, 0x02, 0x82, 0x00 };
                TransmitApdu(card_, pci_, kEndTrans, sizeof(kEndTrans), resp);
                transparentActive_ = false;
            }
            SCardDisconnect(card_, SCARD_LEAVE_CARD);
            card_ = 0;
        }
        cardPresent_ = false;
        tag_ = gamepad::NfcTagInfo{};
    }

    bool ConnectAndProbeLocked() {
        DWORD activeProto = 0;
        const LONG rc = VWUG_SCARD_CONNECT(ctx_, readerName_.c_str(), SCARD_SHARE_SHARED,
                                           SCARD_PROTOCOL_T0 | SCARD_PROTOCOL_T1, &card_, &activeProto);
        if (rc != SCARD_S_SUCCESS) {
            card_ = 0;
            return false;
        }
        pci_ = (activeProto == SCARD_PROTOCOL_T0) ? SCARD_PCI_T0 : SCARD_PCI_T1;
        transparentActive_ = false;

        // Read ATR to distinguish NFC-A Type 2 vs NFC-F FeliCa
        uint8_t atr[64] = {};
        DWORD atrLen = sizeof(atr);
        DWORD state = 0, proto = 0;
        char rname[256] = {};
        DWORD rnameLen = sizeof(rname);
        gamepad::NfcTech tech = gamepad::NfcTech::NfcA_Type2;
        if (VWUG_SCARD_STATUS(card_, rname, &rnameLen, &state, &proto, atr, &atrLen) == SCARD_S_SUCCESS) {
            tech = DetectTechFromAtr(atr, atrLen);
        }

        gamepad::NfcTagInfo info{};
        info.tech = tech;

        std::vector<uint8_t> resp;
        if (tech == gamepad::NfcTech::NfcF_FeliCa) {
            // Get IDm (FF CA 00 00 00) and PMm (FF CA 01 00 00)
            static const uint8_t kGetIdm[] = { 0xFF, 0xCA, 0x00, 0x00, 0x00 };
            if (!TransmitApdu(card_, pci_, kGetIdm, sizeof(kGetIdm), resp) || resp.size() < 10 ||
                resp[resp.size() - 2] != 0x90) {
                DisconnectCardLocked();
                return false;
            }
            std::memcpy(info.idm, resp.data(), 8);
            static const uint8_t kGetPmm[] = { 0xFF, 0xCA, 0x01, 0x00, 0x00 };
            if (TransmitApdu(card_, pci_, kGetPmm, sizeof(kGetPmm), resp) && resp.size() >= 10 &&
                resp[resp.size() - 2] == 0x90) {
                std::memcpy(info.pmm, resp.data(), 8);
            }
            info.bitRate = 0x01; // 212 kbps
            std::printf("[NFC-PCSC] FeliCa card detected on %s (IDm=%02x%02x%02x%02x%02x%02x%02x%02x)\n",
                        readerName_.c_str(), info.idm[0], info.idm[1], info.idm[2], info.idm[3],
                        info.idm[4], info.idm[5], info.idm[6], info.idm[7]);
        } else {
            // NFC-A Type 2: Get UID (FF CA 00 00 00)
            static const uint8_t kGetUid[] = { 0xFF, 0xCA, 0x00, 0x00, 0x00 };
            if (!TransmitApdu(card_, pci_, kGetUid, sizeof(kGetUid), resp) || resp.size() < 6 ||
                resp[resp.size() - 2] != 0x90) {
                DisconnectCardLocked();
                return false;
            }
            const size_t uidLen = std::min<size_t>(10, resp.size() - 2);
            info.uidLen = uint8_t(uidLen);
            std::memcpy(info.uid, resp.data(), uidLen);
            info.sensRes[0] = 0x44;
            info.sensRes[1] = 0x00;
            info.selRes = 0x00;
            std::printf("[NFC-PCSC] NFC-A Type 2 tag detected on %s (UID len=%u)\n",
                        readerName_.c_str(), unsigned(info.uidLen));
        }

        tag_ = info;
        cardPresent_ = true;
        return true;
    }

    void PollLoop() {
        host::SetThreadName("NFC-PCSC");
        VWUG_SCARD_READERSTATE rs{};
        rs.szReader = readerName_.c_str();
        rs.dwCurrentState = SCARD_STATE_UNAWARE;

        while (running_.load(std::memory_order_acquire)) {
            const LONG rc = VWUG_SCARD_GET_STATUS(ctx_, 200, &rs, 1);
            if (!running_.load(std::memory_order_acquire)) break;
            if (static_cast<uint32_t>(rc) == static_cast<uint32_t>(SCARD_E_TIMEOUT)) continue;
            if (rc != SCARD_S_SUCCESS) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
            const bool present = (rs.dwEventState & SCARD_STATE_PRESENT) != 0;
            rs.dwCurrentState = rs.dwEventState;

            std::lock_guard<std::mutex> lk(mu_);
            if (present && !cardPresent_) {
                ConnectAndProbeLocked();
            } else if (!present && cardPresent_) {
                std::printf("[NFC-PCSC] Tag removed from %s\n", readerName_.c_str());
                DisconnectCardLocked();
            }
        }
    }

    SCARDCONTEXT ctx_ = 0;
    std::string readerName_;
    bool acr122_ = false;
    std::atomic<bool> running_{false};
    std::atomic<bool> discovering_{false};
    std::thread pollThread_;

    std::mutex mu_;
    SCARDHANDLE card_ = 0;
    const SCARD_IO_REQUEST* pci_ = SCARD_PCI_T1;
    bool transparentActive_ = false;
    bool cardPresent_ = false;
    gamepad::NfcTagInfo tag_{};
};

} // namespace

std::vector<NfcReaderInfo> ListPcscReaders() {
    std::vector<NfcReaderInfo> out;
    SCARDCONTEXT ctx = 0;
    if (SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &ctx) != SCARD_S_SUCCESS) {
        return out;
    }
    DWORD len = 0;
    if (VWUG_SCARD_LIST_READERS(ctx, nullptr, nullptr, &len) == SCARD_S_SUCCESS && len > 1) {
        std::vector<char> names(len, '\0');
        if (VWUG_SCARD_LIST_READERS(ctx, nullptr, names.data(), &len) == SCARD_S_SUCCESS) {
            for (const char* p = names.data(); *p; p += std::strlen(p) + 1) {
                NfcReaderInfo info;
                info.id = std::string("pcsc:") + p;
                info.displayName = p;
                info.backend = "pcsc";
                out.push_back(std::move(info));
            }
        }
    }
    SCardReleaseContext(ctx);
    return out;
}

std::shared_ptr<gamepad::NfcDevice> OpenPcscReader(const std::string& readerName, std::string& error) {
    SCARDCONTEXT ctx = 0;
    const LONG rc = SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &ctx);
    if (rc != SCARD_S_SUCCESS) {
        error = "Could not connect to PC/SC smart card service";
        return nullptr;
    }
    std::printf("[NFC-PCSC] Opened reader: %s\n", readerName.c_str());
    return std::make_shared<PcscNfcDevice>(ctx, readerName);
}

} // namespace host::nfc

#else

namespace host::nfc {
std::vector<NfcReaderInfo> ListPcscReaders() { return {}; }
std::shared_ptr<gamepad::NfcDevice> OpenPcscReader(const std::string&, std::string& error) {
    error = "PC/SC NFC backend is not enabled on this platform";
    return nullptr;
}
} // namespace host::nfc

#endif
