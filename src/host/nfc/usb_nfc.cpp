#include "host/nfc/usb_nfc.h"

namespace host::nfc {

std::vector<NfcReaderInfo> ListReaders() {
    std::vector<NfcReaderInfo> out;
    auto pasori = ListPasoriReaders();
    out.insert(out.end(), pasori.begin(), pasori.end());
    auto pcsc = ListPcscReaders();
    out.insert(out.end(), pcsc.begin(), pcsc.end());
    return out;
}

std::shared_ptr<gamepad::NfcDevice> OpenReader(const std::string& id, std::string& error) {
    if (id.empty()) {
        const auto list = ListReaders();
        if (list.empty()) {
            error = "No USB NFC reader detected";
            return nullptr;
        }
        return OpenReader(list.front().id, error);
    }
    if (id.rfind("pasori:", 0) == 0) {
        return OpenPasoriReader(id, error);
    }
    if (id.rfind("pcsc:", 0) == 0) {
        return OpenPcscReader(id.substr(5), error);
    }
    error = "Unknown NFC reader id: " + id;
    return nullptr;
}

} // namespace host::nfc
