#pragma once
// Settings & tool dialogs: Connection (USB Wi-Fi adapter selector), Input, Audio, Camera & Mic, Infrared, About.
#include "app/input.h"
#include "app/ir_monitor.h"
#include "app/settings.h"
#include <functional>
#include <memory>
#include <string>

class QWidget;

namespace app::gui {

struct DialogCallbacks {
    std::function<void()> onSettingsChanged;
    std::function<void()> onConnectionChanged;
    std::function<void()> onInputChanged;
};

void ShowConnectionDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent);
void ShowAudioDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent);
void ShowDevicesDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent);
void ShowInputDialog(GamePadInputConfig& input, const DialogCallbacks& cbs, QWidget* parent);
void ShowInfraredDialog(Settings& settings, std::shared_ptr<IrMonitorDevice> ir, const DialogCallbacks& cbs, QWidget* parent);
void ShowAboutDialog(QWidget* parent);

void RefreshOpenDialogs();
void CloseAllDialogs();

} // namespace app::gui
