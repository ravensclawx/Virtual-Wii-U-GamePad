#pragma once
// Open-source TVcode SPI flash partition builder (0x01900000..0x01ADFFFF in GamePad flash.bin).
// Encodes standard public IR protocols (NEC, NEC-Extended, Samsung32, Sony SIRC-12, Panasonic Kaseikyo)
// in the exact binary format read by Nintendo's unmodified GamePad firmware (LVC_), enabling the
// built-in Wii U TV Remote on NUS-provisioned flashes without requiring a physical GamePad dump.
#include <cstdint>
#include <string>
#include <vector>

namespace provision {

inline constexpr uint32_t kTvCodeFlashOffset = 0x01900000u;
inline constexpr uint32_t kTvCodeMaxSize     = 0x001E0000u; // 0x01900000..0x01ADFFFF

// Builds the complete binary TVcode v3 partition covering major TV brands (Vizio, LG, Samsung, Sony,
// Panasonic, Toshiba, Insignia/Dynex, Hisense, TCL/Roku, Sanyo, Sharp, Philips, RCA/Element).
std::vector<uint8_t> BuildOpenTvCodePartition();

// If `flashPath` exists and its 0x01900000 TVcode header byte is erased (0xFF), writes the
// open-source TVcode partition into `flashPath` in place. Leaves real factory dumps untouched.
bool EnsureTvCodePartition(const std::string& flashPath);

} // namespace provision
