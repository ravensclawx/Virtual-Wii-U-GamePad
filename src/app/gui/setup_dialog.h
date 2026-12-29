#pragma once
// GamePad Firmware Downloader (downloads only the Wii U GamePad firmware + language pack from NUS).
#include <string>

class QWidget;

namespace app::gui {

bool RunSetupAssistant(const std::string& dataFolder, bool firstRun, QWidget* parent = nullptr);

} // namespace app::gui
