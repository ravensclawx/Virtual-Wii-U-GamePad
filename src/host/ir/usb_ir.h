#pragma once
// Physical USB Infrared transceiver discovery and drivers:
// - Irdroid / Dangerous Prototypes USB Infrared Toy (CDC-ACM serial, 38 kHz TV Remote blasting)
// - SigmaTel STIr4200 (libusb, raw SIR 9600..115200 bps IrDA for Wii Fit U Fit Meter / IrDA)
#include "gamepad/ir_device.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace host::ir {

struct IrAdapterInfo {
    std::string id;          // "irdroid:/dev/cu.usbmodem..." or "stir4200:<bus>:<addr>"
    std::string displayName; // Human-readable device name
    std::string backend;     // "irdroid" or "stir4200"
};

std::vector<IrAdapterInfo> ListAdapters();
std::shared_ptr<gamepad::IrDevice> OpenAdapter(const std::string& id, std::string& error);

// Converts GamePad UART2 TV-Remote bitstream (MSB-first bits, 1 bit = 1 carrier period)
// into IRToy 21.3333 us big-endian 16-bit mark/space pulse counts ending with 0xFF 0xFF.
std::vector<uint8_t> EncodeIrToyPulses(const uint8_t* data, uint32_t length, uint32_t carrierHz);

// Backend hooks (internal)
std::vector<IrAdapterInfo> ListIrdroidAdapters();
std::shared_ptr<gamepad::IrDevice> OpenIrdroidAdapter(const std::string& serialPath, std::string& error);

std::vector<IrAdapterInfo> ListStir4200Adapters();
std::shared_ptr<gamepad::IrDevice> OpenStir4200Adapter(const std::string& id, std::string& error);

} // namespace host::ir
