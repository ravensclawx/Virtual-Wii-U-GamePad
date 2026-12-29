#include "app/gui/dialogs.h"
#include "app/controls.h"
#include "app/gui/design.h"
#include "app/gui/keys.h"
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <array>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

class ControlsTab final : public QWidget {
public:
    ControlsTab(GamePadInputConfig& cfg, DialogCallbacks cbs, QWidget* parent)
        : QWidget(parent), cfg_(cfg), cbs_(std::move(cbs)) {
        setFocusPolicy(Qt::StrongFocus);
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);

        auto* content = new QWidget;
        auto* vl = new QVBoxLayout(content);
        vl->setContentsMargins(16, 12, 16, 16);
        vl->setSpacing(12);

        auto* top = new Form(500);
        top->Section("Controller");
        device_ = new QComboBox;
        device_->setFixedWidth(260);
        connect(device_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            cfg_.device = device_->currentData().toString().toStdString();
            SaveAndNotify();
        });
        top->Row("Game Controller", device_);

        profile_ = new QComboBox;
        profile_->setFixedWidth(150);
        auto* saveProf = new QPushButton("Save…");
        auto* delProf = new QPushButton("Delete");
        connect(profile_, &QComboBox::activated, this, [this] {
            const QString name = profile_->currentData().toString();
            if (!name.isEmpty() && LoadInputProfile(name.toStdString(), cfg_)) {
                SaveAndNotify();
                Refresh();
            }
        });
        connect(saveProf, &QPushButton::clicked, this, [this] {
            bool ok = false;
            const QString name = QInputDialog::getText(this, "Save Profile", "Profile name:", QLineEdit::Normal, {}, &ok).trimmed();
            if (ok && !name.isEmpty()) {
                SaveInputProfile(name.toStdString(), cfg_);
                RefreshProfiles();
            }
        });
        connect(delProf, &QPushButton::clicked, this, [this] {
            const QString name = profile_->currentData().toString();
            if (!name.isEmpty()) {
                DeleteInputProfile(name.toStdString());
                RefreshProfiles();
            }
        });
        top->Row("Profile", {profile_, saveProf, delProf});
        top->Footer("Controllers with 6-axis IMU (Switch Pro, DualSense, DualShock 4) automatically provide GamePad motion.");
        vl->addWidget(top);

        auto* gridGroup = new Group;
        auto* grid = new QGridLayout(gridGroup);
        grid->setContentsMargins(14, 10, 14, 10);
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(4);

        grid->addWidget(new QLabel("<b>Control</b>"), 0, 0);
        grid->addWidget(new QLabel("<b>Keyboard</b>"), 0, 1);
        grid->addWidget(new QLabel("<b>Controller</b>"), 0, 2);

        static const struct { const char* section; int from; int to; } kGroups[] = {
            {"Buttons", pad_ctrl::A, pad_ctrl::Home},
            {"D-Pad", pad_ctrl::DpadUp, pad_ctrl::DpadRight},
            {"Left Stick", pad_ctrl::LStickUp, pad_ctrl::LStickClick},
            {"Right Stick", pad_ctrl::RStickUp, pad_ctrl::RStickClick},
            {"Hardware", pad_ctrl::Power, pad_ctrl::VolUp},
        };

        int row = 1;
        for (const auto& g : kGroups) {
            grid->addWidget(Hint(g.section), row++, 0, 1, 3);
            for (int i = g.from; i <= g.to; i++) {
                auto* lbl = new QLabel(ControlLabel(i));
                auto* kb = new QPushButton;
                kb->setFixedWidth(120);
                auto* pb = new QPushButton;
                pb->setFixedWidth(150);
                connect(kb, &QPushButton::clicked, this, [this, i] { BeginCapture(i, false); });
                connect(pb, &QPushButton::clicked, this, [this, i] { BeginCapture(i, true); });
                grid->addWidget(lbl, row, 0);
                grid->addWidget(kb, row, 1);
                grid->addWidget(pb, row, 2);
                keyBtns_[size_t(i)] = kb;
                padBtns_[size_t(i)] = pb;
                row++;
            }
        }
        vl->addWidget(gridGroup);

        auto* foot = new QHBoxLayout;
        auto* hint = Hint("Click a binding to change it. Press Esc to cancel or Delete to clear.");
        auto* resetBtn = new QPushButton("Reset Defaults");
        connect(resetBtn, &QPushButton::clicked, this, [this] {
            cfg_ = GamePadInputConfig::Defaults();
            SaveAndNotify();
            Refresh();
        });
        foot->addWidget(hint, 1);
        foot->addWidget(resetBtn);
        vl->addLayout(foot);

        root->addWidget(ScrollBody(content));

        pollTimer_ = new QTimer(this);
        connect(pollTimer_, &QTimer::timeout, this, [this] { PollCapture(); });
    }

    void Refresh() {
        refreshing_ = true;
        CancelCapture();
        device_->clear();
        device_->addItem("Any Connected Controller", QString());
        int devIdx = 0;
        for (const auto& p : ListHostPads()) {
            QString label = Str(p.name);
            if (p.hasMotion) label += " (Motion)";
            device_->addItem(label, Str(p.id));
            if (!cfg_.device.empty() && cfg_.device == p.id) devIdx = device_->count() - 1;
        }
        device_->setCurrentIndex(devIdx);
        RefreshProfiles();
        for (int i = 0; i < pad_ctrl::Count; i++) {
            keyBtns_[size_t(i)]->setText(Str(KeyName(cfg_.keys[size_t(i)])));
            const std::string pName = PadBindName(cfg_.pad[size_t(i)], cfg_.device);
            padBtns_[size_t(i)]->setText(pName.empty() ? "—" : Str(pName));
        }
        refreshing_ = false;
    }

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if (capturing_ < 0) { QWidget::keyPressEvent(e); return; }
        if (e->key() == Qt::Key_Escape) {
            CancelCapture();
            return;
        }
        if (e->key() == Qt::Key_Delete || (capturePad_ && e->key() == Qt::Key_Backspace)) {
            if (capturePad_) cfg_.pad[size_t(capturing_)] = PadBind{};
            else cfg_.keys[size_t(capturing_)] = 0;
            SaveAndNotify();
            Refresh();
            return;
        }
        if (!capturePad_) {
            const int sc = ScancodeOf(*e);
            if (sc > 0) {
                cfg_.keys[size_t(capturing_)] = sc;
                SaveAndNotify();
                Refresh();
            }
        }
    }

private:
    void RefreshProfiles() {
        profile_->clear();
        profile_->addItem("Saved Profiles…", QString());
        for (const auto& n : ListInputProfiles()) profile_->addItem(Str(n), Str(n));
    }

    void BeginCapture(int idx, bool isPad) {
        CancelCapture();
        capturing_ = idx;
        capturePad_ = isPad;
        if (isPad) {
            padBtns_[size_t(idx)]->setText("Press button…");
            PadBind dummy; std::string dev;
            CaptureHostPad(dummy, dev);
            pollTimer_->start(30);
        } else {
            keyBtns_[size_t(idx)]->setText("Press key…");
        }
        setFocus();
    }

    void CancelCapture() {
        if (pollTimer_) pollTimer_->stop();
        if (capturing_ >= 0) {
            const int i = capturing_;
            capturing_ = -1;
            keyBtns_[size_t(i)]->setText(Str(KeyName(cfg_.keys[size_t(i)])));
            const std::string pName = PadBindName(cfg_.pad[size_t(i)], cfg_.device);
            padBtns_[size_t(i)]->setText(pName.empty() ? "—" : Str(pName));
        }
    }

    void PollCapture() {
        if (capturing_ < 0 || !capturePad_) { pollTimer_->stop(); return; }
        PadBind b;
        std::string dev;
        if (CaptureHostPad(b, dev)) {
            cfg_.pad[size_t(capturing_)] = b;
            SaveAndNotify();
            Refresh();
        }
    }

    void SaveAndNotify() {
        cfg_.Save();
        if (cbs_.onInputChanged) cbs_.onInputChanged();
    }

    GamePadInputConfig& cfg_;
    DialogCallbacks cbs_;
    QComboBox *device_ = nullptr, *profile_ = nullptr;
    std::array<QPushButton*, pad_ctrl::Count> keyBtns_{};
    std::array<QPushButton*, pad_ctrl::Count> padBtns_{};
    QTimer* pollTimer_ = nullptr;
    int capturing_ = -1;
    bool capturePad_ = false;
    bool refreshing_ = false;
};

} // namespace

QWidget* CreateControlsTab(GamePadInputConfig& input, const DialogCallbacks& cbs, QWidget* parent) {
    return new ControlsTab(input, cbs, parent);
}

void RefreshControlsTab(QWidget* tab) {
    if (auto* t = dynamic_cast<ControlsTab*>(tab)) t->Refresh();
}

} // namespace app::gui
