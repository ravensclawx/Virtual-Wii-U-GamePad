#pragma once
// Unified Settings window (General + Controls) and About dialog.
#include "app/input.h"
#include "app/settings.h"
#include <functional>

class QWidget;

namespace app::gui {

struct DialogCallbacks {
    std::function<void()> onSettingsChanged;
    std::function<void()> onConnectionChanged;
    std::function<void()> onInputChanged;
};

void ShowSettingsDialog(Settings& settings, GamePadInputConfig& input,
                        const DialogCallbacks& cbs, QWidget* parent);
void ShowAboutDialog(QWidget* parent);

// Internal helper implemented in input_dialog.cpp for the Controls tab of Settings.
QWidget* CreateControlsTab(GamePadInputConfig& input, const DialogCallbacks& cbs, QWidget* parent);
void RefreshControlsTab(QWidget* tab);

void RefreshOpenDialogs();
void CloseAllDialogs();

} // namespace app::gui
