#pragma once
// Physical USB NFC reader discovery and backends (PC/SC CCID + Sony PaSoRi RC-S380 over libusb).
// Exposes physical NFC-A Type 2 (amiibo / NTAG215) and NFC-F FeliCa (Suica / PASMO / ICOCA) tags
// directly to the emulated GamePad's BCM20791 NCI controller.
#include "gamepad/nfc_device.h"
#include <memory>
#include <string>
#include <vector>

namespace host::nfc {

struct NfcReaderInfo {
    std::string id;          // "pcsc:<readerName>" or "pasori:<bus>:<addr>"
    std::string displayName; // Human-readable reader name
    std::string backend;     // "pcsc" or "pasori"
};

std::vector<NfcReaderInfo> ListReaders();

// Open a specific reader by `id` (or auto-select the first detected reader when `id` is empty).
std::shared_ptr<gamepad::NfcDevice> OpenReader(const std::string& id, std::string& error);

// Backend hooks (internal)
std::vector<NfcReaderInfo> ListPcscReaders();
std::shared_ptr<gamepad::NfcDevice> OpenPcscReader(const std::string& readerName, std::string& error);

std::vector<NfcReaderInfo> ListPasoriReaders();
std::shared_ptr<gamepad::NfcDevice> OpenPasoriReader(const std::string& id, std::string& error);

} // namespace host::nfc
