#pragma once
// Qt6 GamePad display widget (854x480) with aspect-preserving smooth scaling,
// left-click/touch resistive touchscreen input, right-drag motion/gyro fallback,
// and drag-and-drop amiibo (.bin) loading.
#include "gamepad/gamepad.h"
#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <functional>
#include <string>
#include <vector>

namespace app::gui {

class ScreenWidget final : public QWidget {
public:
    explicit ScreenWidget(QWidget* parent = nullptr);

    void UpdateFrame(const uint8_t* rgba, bool powered);
    void SetPowerOverlay(const QString& title, const QString& subtitle);
    void SetFullScreenMode(bool fs);

    bool TouchDown() const { return touchDown_; }
    int TouchX() const { return touchX_; }
    int TouchY() const { return touchY_; }

    std::function<void(float dPitchRad, float dYawRad, float dtSec)> onMouseMotion;
    std::function<void()> onMouseMotionEnd;
    std::function<void(const std::string& path)> onAmiiboDropped;

protected:
    void paintEvent(QPaintEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    bool event(QEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QRectF ScreenRect() const;
    bool MapToScreen(const QPointF& pos, int& outX, int& outY) const;

    QImage image_;
    bool powered_ = false;
    bool fullScreen_ = false;
    QString overlayTitle_;
    QString overlaySubtitle_;

    bool touchDown_ = false;
    int touchX_ = 0, touchY_ = 0;

    bool rightDrag_ = false;
    QPointF lastRightPos_;
    QElapsedTimer dragTimer_;
};

} // namespace app::gui
