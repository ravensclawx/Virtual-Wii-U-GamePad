#pragma once
#include "app/audio.h"
#include "app/controls.h"
#include "app/gui/screen_widget.h"
#include "app/input.h"
#include "app/ir_monitor.h"
#include "app/settings.h"
#include <QMainWindow>
#include <SDL3/SDL_scancode.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class QAction;
class QLabel;
class QMenu;
class QTimer;

namespace app::gui {

class MainWindow final : public QMainWindow {
public:
    MainWindow(std::string dataFolder, Settings settings);
    ~MainWindow() override;

    bool StartGamepad(std::string& error, int mode = 0, bool startOff = false, uint8_t subParam0 = 0);
    void ApplyConnection();

protected:
    void closeEvent(QCloseEvent* e) override;
    void changeEvent(QEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void BuildMenus();
    void ApplySettings();
    void SetFullScreen(bool on);
    void Tick();
    void UpdateStatusBar();
    void ScanAmiiboPath(const std::string& path);
    void RebuildAdapterQuickMenu();

    std::string dataFolder_;
    Settings settings_;
    GamePadInputConfig inputCfg_;
    Controls controls_;
    Audio audio_;
    std::shared_ptr<IrMonitorDevice> irMonitor_;

    ScreenWidget* screen_ = nullptr;
    QLabel *connStatus_ = nullptr, *hwStatus_ = nullptr;
    QTimer* tickTimer_ = nullptr;
    QMenu* adapterMenu_ = nullptr;
    QAction *fullScreenAct_ = nullptr, *removeAmiiboAct_ = nullptr;
    QAction *headphonesAct_ = nullptr, *chargerAct_ = nullptr;

    std::array<bool, SDL_SCANCODE_COUNT> keys_{};
    std::vector<uint8_t> rgbaBuf_;
    uint64_t lastScreenGen_ = 0;
    double padPowerUntil_ = 0.0;
    int statusTick_ = 0;
    bool wasMaximized_ = false;
    int startMode_ = 0;
    bool startOff_ = false;
    uint8_t startSubParam0_ = 0;
};

} // namespace app::gui
