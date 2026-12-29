#include "app/controls.h"
#include "gamepad/buttons.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace app {

namespace {

constexpr float kDeadZone = 0.15f, kPressAt = 0.4f, kCaptureAt = 0.5f;
constexpr float kStandardGravity = 9.80665f;

struct HostPadState {
    SDL_JoystickID id = 0;
    SDL_Gamepad* pad = nullptr;
    std::string guid, name;
    bool accel = false, gyro = false;
    bool baselined = false;
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> held{};
    std::array<float, SDL_GAMEPAD_AXIS_COUNT> pushed{};
    bool rumbling = false;
    Uint64 rumbleSent = 0;
};

std::vector<HostPadState> g_pads;
bool g_padsFailed = false;
bool g_padsReady = false;

bool StartPads() {
    if (g_padsReady && SDL_WasInit(SDL_INIT_GAMEPAD)) return true;
    if (g_padsFailed) return false;
    if (g_padsReady) { g_pads.clear(); g_padsReady = false; }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "[INPUT] no host game controllers: %s\n", SDL_GetError());
        g_padsFailed = true;
        return false;
    }
    SDL_SetGamepadEventsEnabled(false);
    SDL_SetJoystickEventsEnabled(false);
    g_padsReady = true;
    return true;
}

std::string GuidText(SDL_GUID guid) {
    char text[64] = {};
    SDL_GUIDToString(guid, text, int(sizeof text));
    return text;
}

void RefreshPads() {
    if (!StartPads()) return;
    SDL_UpdateGamepads();
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    std::vector<SDL_JoystickID> now(ids, ids + (ids ? count : 0));
    SDL_free(ids);
    for (auto it = g_pads.begin(); it != g_pads.end();) {
        if (std::find(now.begin(), now.end(), it->id) == now.end() || !SDL_GamepadConnected(it->pad)) {
            std::printf("[INPUT] controller disconnected: %s\n", it->name.c_str());
            SDL_CloseGamepad(it->pad);
            it = g_pads.erase(it);
        } else {
            ++it;
        }
    }
    bool opened = false;
    for (SDL_JoystickID id : now) {
        if (std::any_of(g_pads.begin(), g_pads.end(), [&](const HostPadState& p) { return p.id == id; })) continue;
        SDL_Gamepad* pad = SDL_OpenGamepad(id);
        if (!pad) continue;
        HostPadState s;
        s.id = id;
        s.pad = pad;
        s.guid = GuidText(SDL_GetGamepadGUIDForID(id));
        const char* name = SDL_GetGamepadName(pad);
        s.name = (name && *name) ? name : "Game controller";
        if (SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL)) s.accel = SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_ACCEL, true);
        if (SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO)) s.gyro = SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true);
        std::printf("[INPUT] controller connected: %s%s%s\n", s.name.c_str(),
                    s.accel ? " [accel]" : "", s.gyro ? " [gyro]" : "");
        g_pads.push_back(std::move(s));
        opened = true;
    }
    if (opened) SDL_UpdateGamepads();
}

float BindValue(SDL_Gamepad* pad, const PadBind& b) {
    switch (b.kind) {
        case PadBind::Button:
            return b.index < SDL_GAMEPAD_BUTTON_COUNT && SDL_GetGamepadButton(pad, SDL_GamepadButton(b.index)) ? 1.0f : 0.0f;
        case PadBind::AxisPlus:
        case PadBind::AxisMinus: {
            if (b.index >= SDL_GAMEPAD_AXIS_COUNT) return 0.0f;
            const float v = float(SDL_GetGamepadAxis(pad, SDL_GamepadAxis(b.index))) / 32767.0f;
            return std::clamp(b.kind == PadBind::AxisPlus ? v : -v, 0.0f, 1.0f);
        }
        default: return 0.0f;
    }
}

void Rumble(HostPadState& p, bool on) {
    const Uint64 now = SDL_GetTicks();
    if (on == p.rumbling && (!on || now - p.rumbleSent < 100)) return;
    SDL_RumbleGamepad(p.pad, on ? 0x9000u : 0u, on ? 0xB000u : 0u, on ? 250u : 0u);
    p.rumbling = on;
    p.rumbleSent = now;
}

const char* ButtonName(int b) {
    switch (b) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return "B";
        case SDL_GAMEPAD_BUTTON_EAST: return "A";
        case SDL_GAMEPAD_BUTTON_WEST: return "Y";
        case SDL_GAMEPAD_BUTTON_NORTH: return "X";
        case SDL_GAMEPAD_BUTTON_BACK: return "Back";
        case SDL_GAMEPAD_BUTTON_GUIDE: return "Guide";
        case SDL_GAMEPAD_BUTTON_START: return "Start";
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "Left Stick Click";
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "Right Stick Click";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L";
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R";
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-Pad Up";
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-Pad Down";
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-Pad Left";
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-Pad Right";
        case SDL_GAMEPAD_BUTTON_MISC1: return "Capture";
        case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad";
        default: return "";
    }
}

std::string AxisName(int a, bool plus) {
    switch (a) {
        case SDL_GAMEPAD_AXIS_LEFTX: return plus ? "Left Stick Right" : "Left Stick Left";
        case SDL_GAMEPAD_AXIS_LEFTY: return plus ? "Left Stick Down" : "Left Stick Up";
        case SDL_GAMEPAD_AXIS_RIGHTX: return plus ? "Right Stick Right" : "Right Stick Left";
        case SDL_GAMEPAD_AXIS_RIGHTY: return plus ? "Right Stick Down" : "Right Stick Up";
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return plus ? "ZL" : "ZL (released)";
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return plus ? "ZR" : "ZR (released)";
        default: return "";
    }
}

} // namespace

std::vector<HostPad> ListHostPads() {
    RefreshPads();
    std::vector<HostPad> out;
    for (const HostPadState& p : g_pads) {
        if (std::none_of(out.begin(), out.end(), [&](const HostPad& h) { return h.id == p.guid; })) {
            out.push_back({ p.guid, p.name, p.accel || p.gyro });
        }
    }
    return out;
}

bool CaptureHostPad(PadBind& out, std::string& device) {
    RefreshPads();
    bool found = false;
    for (HostPadState& p : g_pads) {
        std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> held{};
        std::array<float, SDL_GAMEPAD_AXIS_COUNT> pushed{};
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) held[size_t(b)] = SDL_GetGamepadButton(p.pad, SDL_GamepadButton(b));
        for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++) pushed[size_t(a)] = float(SDL_GetGamepadAxis(p.pad, SDL_GamepadAxis(a))) / 32767.0f;
        if (p.baselined && !found) {
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && !found; b++) {
                if (held[size_t(b)] && !p.held[size_t(b)]) { out = { PadBind::Button, uint8_t(b) }; found = true; }
            }
            for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT && !found; a++) {
                const float v = pushed[size_t(a)], was = p.pushed[size_t(a)];
                if (v >= kCaptureAt && was < kCaptureAt) { out = { PadBind::AxisPlus, uint8_t(a) }; found = true; }
                else if (v <= -kCaptureAt && was > -kCaptureAt) { out = { PadBind::AxisMinus, uint8_t(a) }; found = true; }
            }
            if (found) device = p.guid;
        }
        p.held = held;
        p.pushed = pushed;
        p.baselined = true;
    }
    return found;
}

std::string PadBindName(const PadBind& b) {
    if (b.kind == PadBind::Button) return b.index < SDL_GAMEPAD_BUTTON_COUNT ? ButtonName(b.index) : "";
    if (b.kind == PadBind::AxisPlus || b.kind == PadBind::AxisMinus) return AxisName(b.index, b.kind == PadBind::AxisPlus);
    return {};
}

std::string PadBindName(const PadBind& b, const std::string& device) {
    const HostPadState* pad = nullptr;
    for (const HostPadState& p : g_pads) if (!device.empty() && p.guid == device) { pad = &p; break; }
    if (!pad) return PadBindName(b);
    const SDL_GamepadType type = SDL_GetGamepadType(pad->pad);
    const bool ps = type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
    const bool xbox = type == SDL_GAMEPAD_TYPE_XBOX360 || type == SDL_GAMEPAD_TYPE_XBOXONE || type == SDL_GAMEPAD_TYPE_STANDARD;
    if (b.kind == PadBind::Button) {
        switch (SDL_GetGamepadButtonLabel(pad->pad, SDL_GamepadButton(b.index))) {
            case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
            case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
            case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
            case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
            case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
            case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
            case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
            case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
            default: break;
        }
        if (b.index == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) return ps ? "L1" : xbox ? "LB" : "L";
        if (b.index == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) return ps ? "R1" : xbox ? "RB" : "R";
        if (b.index == SDL_GAMEPAD_BUTTON_LEFT_STICK && ps) return "L3";
        if (b.index == SDL_GAMEPAD_BUTTON_RIGHT_STICK && ps) return "R3";
        if (b.index == SDL_GAMEPAD_BUTTON_BACK) return ps ? "Share" : xbox ? "View" : "−";
        if (b.index == SDL_GAMEPAD_BUTTON_START) return ps ? "Options" : xbox ? "Menu" : "+";
        if (b.index == SDL_GAMEPAD_BUTTON_GUIDE) return ps ? "PS" : xbox ? "Xbox" : "Home";
    } else if (b.kind == PadBind::AxisPlus) {
        if (b.index == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) return ps ? "L2" : xbox ? "LT" : "ZL";
        if (b.index == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return ps ? "R2" : xbox ? "RT" : "ZR";
    }
    return PadBindName(b);
}

void Controls::AddMouseMotion(float dPitchRad, float dYawRad, float dtSec) {
    mouseMotionActive_ = true;
    pitch_ = std::clamp(pitch_ + dPitchRad, -1.4f, 1.4f);
    yaw_ = std::clamp(yaw_ + dYawRad, -1.4f, 1.4f);
    const float invDt = (dtSec > 0.002f) ? (1.0f / dtSec) : 60.0f;
    mouseRate_[0] = std::clamp(dPitchRad * invDt, -12.0f, 12.0f);
    mouseRate_[1] = std::clamp(dYawRad * invDt, -12.0f, 12.0f);
    mouseRate_[2] = 0.0f;
}

void Controls::EndMouseMotion() {
    mouseRate_[0] = mouseRate_[1] = mouseRate_[2] = 0.0f;
}

void Controls::ResetMotion() {
    pitch_ = yaw_ = 0.0f;
    mouseRate_[0] = mouseRate_[1] = mouseRate_[2] = 0.0f;
    mouseMotionActive_ = false;
    gamepad::MotionAtRest();
}

void Controls::Update(const bool* keys, bool touchDown, int tx, int ty, bool padPowerOverride) {
    RefreshPads();

    std::vector<HostPadState*> activePads;
    if (padsOn_) {
        for (HostPadState& p : g_pads) {
            if (cfg_.device.empty() || cfg_.device == p.guid) activePads.push_back(&p);
        }
    }

    auto keyDown = [&](int idx) -> bool {
        const int sc = cfg_.keys[size_t(idx)];
        return keys && sc > 0 && sc < SDL_SCANCODE_COUNT && keys[sc];
    };
    auto val = [&](int idx) -> float {
        float v = keyDown(idx) ? 1.0f : 0.0f;
        const PadBind& b = cfg_.pad[size_t(idx)];
        if (b.kind != PadBind::None) for (const HostPadState* p : activePads) v = std::max(v, BindValue(p->pad, b));
        return v;
    };
    auto pressed = [&](int idx) -> bool { return val(idx) >= kPressAt; };
    auto stick = [&](int up, int down, int left, int right, float& x, float& y) {
        float px = 0.0f, py = 0.0f, best = 0.0f;
        for (const HostPadState* p : activePads) {
            auto bv = [&](int i) { return cfg_.pad[size_t(i)].kind == PadBind::None ? 0.0f : BindValue(p->pad, cfg_.pad[size_t(i)]); };
            const float sx = bv(right) - bv(left), sy = bv(up) - bv(down);
            const float m = std::hypot(sx, sy);
            if (m > best) { best = m; px = sx; py = sy; }
        }
        if (best < kDeadZone) { px = py = 0.0f; }
        else {
            const float k = std::min(1.0f, (best - kDeadZone) / (1.0f - kDeadZone)) / best;
            px *= k; py *= k;
        }
        x = std::clamp(float(keyDown(right) - keyDown(left)) + px, -1.0f, 1.0f);
        y = std::clamp(float(keyDown(up) - keyDown(down)) + py, -1.0f, 1.0f);
    };

    gamepad::Input in{};
    static const struct { int idx; uint32_t bit; } kMap[] = {
        {pad_ctrl::A, GAMEPAD_BUTTON_A}, {pad_ctrl::B, GAMEPAD_BUTTON_B},
        {pad_ctrl::X, GAMEPAD_BUTTON_X}, {pad_ctrl::Y, GAMEPAD_BUTTON_Y},
        {pad_ctrl::L, GAMEPAD_BUTTON_L}, {pad_ctrl::R, GAMEPAD_BUTTON_R},
        {pad_ctrl::ZL, GAMEPAD_BUTTON_ZL}, {pad_ctrl::ZR, GAMEPAD_BUTTON_ZR},
        {pad_ctrl::Plus, GAMEPAD_BUTTON_PLUS}, {pad_ctrl::Minus, GAMEPAD_BUTTON_MINUS},
        {pad_ctrl::Home, GAMEPAD_BUTTON_HOME},
        {pad_ctrl::DpadUp, GAMEPAD_BUTTON_UP}, {pad_ctrl::DpadDown, GAMEPAD_BUTTON_DOWN},
        {pad_ctrl::DpadLeft, GAMEPAD_BUTTON_LEFT}, {pad_ctrl::DpadRight, GAMEPAD_BUTTON_RIGHT},
    };
    uint32_t b = 0;
    for (const auto& m : kMap) if (pressed(m.idx)) b |= m.bit;
    in.buttons = uint16_t(b);
    stick(pad_ctrl::LStickUp, pad_ctrl::LStickDown, pad_ctrl::LStickLeft, pad_ctrl::LStickRight, in.lx, in.ly);
    stick(pad_ctrl::RStickUp, pad_ctrl::RStickDown, pad_ctrl::RStickLeft, pad_ctrl::RStickRight, in.rx, in.ry);
    in.l3 = pressed(pad_ctrl::LStickClick);
    in.r3 = pressed(pad_ctrl::RStickClick);
    in.power = padPowerOverride || pressed(pad_ctrl::Power);
    in.touch = touchDown;
    in.tx = tx;
    in.ty = ty;
    pad_ = in;

    const bool tvNow = pressed(pad_ctrl::Tv);
    const bool syncNow = pressed(pad_ctrl::Sync);
    const bool vdNow = pressed(pad_ctrl::VolDown);
    const bool vuNow = pressed(pad_ctrl::VolUp);
    if (tvNow && !prevPadTv_) padTv_ = true;
    if (syncNow && !prevPadSync_) padSync_ = true;
    if (vdNow && !prevVolDown_) volumeSteps_--;
    if (vuNow && !prevVolUp_) volumeSteps_++;
    prevPadTv_ = tvNow; prevPadSync_ = syncNow; prevVolDown_ = vdNow; prevVolUp_ = vuNow;

    // Motion: prefer real SDL3 controller IMU (Switch Pro / DualSense / DS4), else mouse-drag fallback.
    float a[3] = {}, r[3] = {};
    bool gotHostAccel = false;
    for (const HostPadState* p : activePads) {
        if (p->accel && SDL_GetGamepadSensorData(p->pad, SDL_SENSOR_ACCEL, a, 3)) {
            if (p->gyro) SDL_GetGamepadSensorData(p->pad, SDL_SENSOR_GYRO, r, 3);
            gotHostAccel = true;
            break;
        }
    }
    if (gotHostAccel) {
        float accG[3] = { a[0] / kStandardGravity, a[1] / kStandardGravity, a[2] / kStandardGravity };
        gamepad::MotionSensed(accG, r);
        hostMotion_ = true;
    } else {
        if (hostMotion_) {
            hostMotion_ = false;
            if (!mouseMotionActive_) gamepad::MotionAtRest();
        }
        if (mouseMotionActive_) {
            // GamePad axes: [0]=right, [1]=out of screen (up when flat), [2]=towards user
            const float cp = std::cos(pitch_), sp = std::sin(pitch_);
            const float sy = std::sin(yaw_), cy = std::cos(yaw_);
            const float accG[3] = { sy * cp, cy * cp, sp };
            gamepad::MotionSensed(accG, mouseRate_);
            // Decay mouse gyro angular velocity between mouse move events
            mouseRate_[0] *= 0.65f;
            mouseRate_[1] *= 0.65f;
            mouseRate_[2] *= 0.65f;
        }
    }

    // Rumble feedback -> SDL3 controllers
    const bool rumb = gamepad::Rumbling();
    for (HostPadState& p : g_pads) {
        const bool isActive = std::find(activePads.begin(), activePads.end(), &p) != activePads.end();
        Rumble(p, isActive && rumb);
    }
}

} // namespace app
