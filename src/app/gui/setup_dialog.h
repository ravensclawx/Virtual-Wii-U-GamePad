#pragma once
// GamePad-only Setup Assistant & Firmware Downloader.
// Downloads ONLY the Wii U GamePad firmware + language pack (~15-20 MB) using only the Wii U Common Key,
// or imports existing flash.bin + uic_eeprom.bin, and lets the user choose their 5 GHz USB Wi-Fi adapter.
#include <cstdint>
#include <string>

class QWidget;

namespace app::gui {

// Returns true if firmware was installed/imported into `dataFolder`.
// `selectedUsbLocation` is updated with the chosen USB Wi-Fi adapter locationId (0 = auto).
bool RunSetupAssistant(const std::string& dataFolder, bool firstRun,
                       uint32_t& selectedUsbLocation, QWidget* parent = nullptr);

} // namespace app::gui
