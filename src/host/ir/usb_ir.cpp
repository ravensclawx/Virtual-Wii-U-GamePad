#include "host/ir/usb_ir.h"
#include <algorithm>
#include <cmath>

namespace host::ir {

std::vector<uint8_t> EncodeIrToyPulses(const uint8_t* data, uint32_t length, uint32_t carrierHz) {
    std::vector<uint8_t> out;
    if (!data || length == 0) return out;
    const double hz = (carrierHz >= 20000u && carrierHz <= 80000u) ? double(carrierHz) : 38000.0;
    const double bitUs = 1e6 / hz;
    // IRToy sampling timer tick: 21.3333 us (48 MHz / 4 / 256 -> 46875 Hz)
    constexpr double kIrToyTickUs = 21.3333333333;

    // Skip leading dark (0) bits so the IRToy transmit stream begins on a mark (1) pulse.
    const size_t totalBits = size_t(length) * 8u;
    size_t bitIdx = 0;
    while (bitIdx < totalBits) {
        const bool b = ((data[bitIdx / 8] >> (7 - (bitIdx % 8))) & 1u) != 0;
        if (b) break;
        bitIdx++;
    }
    if (bitIdx >= totalBits) return out;

    bool cur = true;
    uint32_t run = 0;
    auto emitRun = [&](uint32_t bits) {
        if (bits == 0) return;
        const double us = double(bits) * bitUs;
        uint32_t ticks = uint32_t(std::lround(us / kIrToyTickUs));
        if (ticks == 0) ticks = 1;
        if (ticks > 0xFFFEu) ticks = 0xFFFEu;
        out.push_back(uint8_t((ticks >> 8) & 0xFFu));
        out.push_back(uint8_t(ticks & 0xFFu));
    };

    for (; bitIdx < totalBits; bitIdx++) {
        const bool b = ((data[bitIdx / 8] >> (7 - (bitIdx % 8))) & 1u) != 0;
        if (b == cur) {
            run++;
        } else {
            emitRun(run);
            cur = b;
            run = 1;
        }
    }
    // Emit trailing run only if it's a mark (or always keep mark/space pairs balanced)
    if (cur && run > 0) emitRun(run);

    if (!out.empty()) {
        out.push_back(0xFF);
        out.push_back(0xFF);
    }
    return out;
}

std::vector<IrAdapterInfo> ListAdapters() {
    std::vector<IrAdapterInfo> out;
    auto irdroid = ListIrdroidAdapters();
    out.insert(out.end(), irdroid.begin(), irdroid.end());
    auto stir = ListStir4200Adapters();
    out.insert(out.end(), stir.begin(), stir.end());
    return out;
}

std::shared_ptr<gamepad::IrDevice> OpenAdapter(const std::string& id, std::string& error) {
    if (id.empty()) {
        const auto list = ListAdapters();
        if (list.empty()) {
            error = "No USB IR transceiver detected";
            return nullptr;
        }
        return OpenAdapter(list.front().id, error);
    }
    if (id.rfind("irdroid:", 0) == 0) {
        return OpenIrdroidAdapter(id.substr(8), error);
    }
    if (id.rfind("stir4200:", 0) == 0) {
        return OpenStir4200Adapter(id, error);
    }
    error = "Unknown IR adapter id: " + id;
    return nullptr;
}

} // namespace host::ir
