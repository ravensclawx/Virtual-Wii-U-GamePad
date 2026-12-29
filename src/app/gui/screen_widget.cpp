#include "app/gui/screen_widget.h"
#include "app/gui/design.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QTouchEvent>
#include <QUrl>
#include <algorithm>
#include <cstring>

namespace app::gui {

ScreenWidget::ScreenWidget(QWidget* parent)
    : QWidget(parent),
      image_(gamepad::kScreenWidth, gamepad::kScreenHeight, QImage::Format_RGBA8888) {
    image_.fill(Qt::black);
    setMinimumSize(427, 240);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_AcceptTouchEvents);
    setAcceptDrops(true);
    setMouseTracking(false);
}

void ScreenWidget::UpdateFrame(const uint8_t* rgba, bool powered) {
    powered_ = powered;
    if (powered && rgba) {
        for (int y = 0; y < gamepad::kScreenHeight; y++) {
            std::memcpy(image_.scanLine(y), rgba + size_t(y) * gamepad::kScreenWidth * 4,
                        size_t(gamepad::kScreenWidth) * 4);
        }
    } else {
        image_.fill(Qt::black);
    }
    update();
}

void ScreenWidget::SetPowerOverlay(const QString& title, const QString& subtitle) {
    if (overlayTitle_ != title || overlaySubtitle_ != subtitle) {
        overlayTitle_ = title;
        overlaySubtitle_ = subtitle;
        if (!powered_) update();
    }
}

void ScreenWidget::SetFullScreenMode(bool fs) {
    if (fullScreen_ != fs) {
        fullScreen_ = fs;
        update();
    }
}

QRectF ScreenWidget::ScreenRect() const {
    const double margin = fullScreen_ ? 0.0 : 10.0;
    const double aw = std::max(1.0, double(width()) - 2.0 * margin);
    const double ah = std::max(1.0, double(height()) - 2.0 * margin);
    const double k = std::min(aw / double(gamepad::kScreenWidth), ah / double(gamepad::kScreenHeight));
    const double sw = double(gamepad::kScreenWidth) * k;
    const double sh = double(gamepad::kScreenHeight) * k;
    return QRectF(margin + (aw - sw) * 0.5, margin + (ah - sh) * 0.5, sw, sh);
}

bool ScreenWidget::MapToScreen(const QPointF& pos, int& outX, int& outY) const {
    const QRectF r = ScreenRect();
    if (!r.contains(pos) || r.width() <= 0 || r.height() <= 0) return false;
    const double u = (pos.x() - r.x()) / r.width();
    const double v = (pos.y() - r.y()) / r.height();
    outX = std::clamp(int(u * gamepad::kScreenWidth), 0, gamepad::kScreenWidth - 1);
    outY = std::clamp(int(v * gamepad::kScreenHeight), 0, gamepad::kScreenHeight - 1);
    return true;
}

void ScreenWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), StageColour());
    const QRectF dst = ScreenRect();
    if (powered_) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(dst, image_);
    } else {
        p.fillRect(dst, QColor(14, 16, 20));
        if (!overlayTitle_.isEmpty() || !overlaySubtitle_.isEmpty()) {
            p.setRenderHint(QPainter::TextAntialiasing, true);
            QFont titleFont = font();
            titleFont.setPointSize(16);
            titleFont.setWeight(QFont::DemiBold);
            p.setFont(titleFont);
            p.setPen(QColor(210, 218, 228));
            const QRectF titleRect(dst.x() + 24, dst.center().y() - 34, dst.width() - 48, 30);
            p.drawText(titleRect, Qt::AlignHCenter | Qt::AlignBottom, overlayTitle_);

            QFont subFont = font();
            subFont.setPointSize(12);
            p.setFont(subFont);
            p.setPen(QColor(140, 152, 168));
            const QRectF subRect(dst.x() + 24, dst.center().y() + 6, dst.width() - 48, 48);
            p.drawText(subRect, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, overlaySubtitle_);
        }
    }
}

void ScreenWidget::mousePressEvent(QMouseEvent* e) {
    setFocus(Qt::MouseFocusReason);
    if (e->button() == Qt::LeftButton) {
        int x = 0, y = 0;
        if (MapToScreen(e->position(), x, y)) {
            touchDown_ = true;
            touchX_ = x;
            touchY_ = y;
        }
        e->accept();
    } else if (e->button() == Qt::RightButton) {
        rightDrag_ = true;
        lastRightPos_ = e->position();
        dragTimer_.restart();
        e->accept();
    } else {
        QWidget::mousePressEvent(e);
    }
}

void ScreenWidget::mouseMoveEvent(QMouseEvent* e) {
    if (touchDown_ && (e->buttons() & Qt::LeftButton)) {
        const QRectF r = ScreenRect();
        if (r.width() > 0 && r.height() > 0) {
            const double u = (e->position().x() - r.x()) / r.width();
            const double v = (e->position().y() - r.y()) / r.height();
            touchX_ = std::clamp(int(u * gamepad::kScreenWidth), 0, gamepad::kScreenWidth - 1);
            touchY_ = std::clamp(int(v * gamepad::kScreenHeight), 0, gamepad::kScreenHeight - 1);
        }
        e->accept();
        return;
    }
    if (rightDrag_ && (e->buttons() & Qt::RightButton)) {
        const QPointF delta = e->position() - lastRightPos_;
        lastRightPos_ = e->position();
        const float dtSec = std::max(0.004f, float(dragTimer_.restart()) / 1000.0f);
        if (onMouseMotion) {
            constexpr float kRadPerPx = 0.006f;
            onMouseMotion(float(-delta.y()) * kRadPerPx, float(delta.x()) * kRadPerPx, dtSec);
        }
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void ScreenWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        touchDown_ = false;
        e->accept();
    } else if (e->button() == Qt::RightButton) {
        rightDrag_ = false;
        if (onMouseMotionEnd) onMouseMotionEnd();
        e->accept();
    } else {
        QWidget::mouseReleaseEvent(e);
    }
}

bool ScreenWidget::event(QEvent* e) {
    if (e->type() == QEvent::TouchBegin || e->type() == QEvent::TouchUpdate || e->type() == QEvent::TouchEnd || e->type() == QEvent::TouchCancel) {
        auto* te = static_cast<QTouchEvent*>(e);
        if (e->type() == QEvent::TouchEnd || e->type() == QEvent::TouchCancel || te->points().isEmpty()) {
            touchDown_ = false;
        } else {
            const auto& pt = te->points().first();
            int x = 0, y = 0;
            if (MapToScreen(pt.position(), x, y)) {
                touchDown_ = (pt.state() != QEventPoint::Released);
                touchX_ = x;
                touchY_ = y;
            }
        }
        e->accept();
        return true;
    }
    return QWidget::event(e);
}

void ScreenWidget::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void ScreenWidget::dropEvent(QDropEvent* e) {
    for (const QUrl& url : e->mimeData()->urls()) {
        if (url.isLocalFile() && onAmiiboDropped) {
            onAmiiboDropped(url.toLocalFile().toStdString());
            break;
        }
    }
    e->acceptProposedAction();
}

} // namespace app::gui
