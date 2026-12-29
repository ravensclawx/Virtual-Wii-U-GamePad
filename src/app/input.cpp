#include "app/input.h"
#include "app/prefs.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gamepad.h>
#include <cstdlib>
#include <set>
#include <sstream>

namespace app {

namespace {

const char* const kPadLabels[pad_ctrl::Count] = {
    "A", "B", "X", "Y",
    "L", "R", "ZL", "ZR",
    "+", "−", "Home",
    "Up", "Down", "Left", "Right",
    "Up", "Down", "Left", "Right", "Click",
    "Up", "Down", "Left", "Right", "Click",
    "Power", "TV", "Sync", "Volume −", "Volume +"
};

constexpr PadBind Btn(SDL_GamepadButton b) { return { PadBind::Button, uint8_t(b) }; }
constexpr PadBind AxPlus(SDL_GamepadAxis a) { return { PadBind::AxisPlus, uint8_t(a) }; }
constexpr PadBind AxMinus(SDL_GamepadAxis a) { return { PadBind::AxisMinus, uint8_t(a) }; }

std::string PadText(const PadBind& b) {
    switch (b.kind) {
        case PadBind::Button: return "b" + std::to_string(b.index);
        case PadBind::AxisPlus: return "a+" + std::to_string(b.index);
        case PadBind::AxisMinus: return "a-" + std::to_string(b.index);
        default: return {};
    }
}

PadBind PadFromText(const std::string& t) {
    PadBind b;
    int n = -1;
    if (t.size() >= 2 && t[0] == 'b') {
        n = std::atoi(t.c_str() + 1);
        if (n >= 0 && n < SDL_GAMEPAD_BUTTON_COUNT) b = { PadBind::Button, uint8_t(n) };
    } else if (t.size() >= 3 && t[0] == 'a' && (t[1] == '+' || t[1] == '-')) {
        n = std::atoi(t.c_str() + 2);
        if (n >= 0 && n < SDL_GAMEPAD_AXIS_COUNT) {
            b = { uint8_t(t[1] == '+' ? PadBind::AxisPlus : PadBind::AxisMinus), uint8_t(n) };
        }
    }
    return b;
}

void Store(const std::string& prefix, const GamePadInputConfig& cfg) {
    std::string slots, pad;
    for (int i = 0; i < pad_ctrl::Count; i++) {
        if (i) { slots += ','; pad += ','; }
        slots += std::to_string(cfg.keys[size_t(i)]);
        pad += PadText(cfg.pad[size_t(i)]);
    }
    prefs::Set(prefix + "slots", slots);
    prefs::Set(prefix + "pad", pad);
    prefs::Set(prefix + "device", cfg.device);
}

GamePadInputConfig Fetch(const std::string& prefix) {
    GamePadInputConfig cfg = GamePadInputConfig::Defaults();
    if (const auto slots = prefs::Get(prefix + "slots")) {
        std::stringstream ss(*slots);
        std::string item;
        for (int i = 0; i < pad_ctrl::Count && std::getline(ss, item, ','); i++) {
            const int code = std::atoi(item.c_str());
            cfg.keys[size_t(i)] = (code >= 0 && code < SDL_SCANCODE_COUNT) ? code : 0;
        }
    }
    if (const auto pad = prefs::Get(prefix + "pad")) {
        size_t at = 0;
        for (int i = 0; i < pad_ctrl::Count && at <= pad->size(); i++) {
            size_t comma = pad->find(',', at);
            if (comma == std::string::npos) comma = pad->size();
            cfg.pad[size_t(i)] = PadFromText(pad->substr(at, comma - at));
            at = comma + 1;
        }
    }
    cfg.device = prefs::Get(prefix + "device").value_or("");
    return cfg;
}

} // namespace

const char* ControlLabel(int index) {
    return (index >= 0 && index < pad_ctrl::Count) ? kPadLabels[index] : "";
}

GamePadInputConfig GamePadInputConfig::Defaults() {
    GamePadInputConfig c;
    auto& p = c.pad;
    p[pad_ctrl::A] = Btn(SDL_GAMEPAD_BUTTON_EAST);
    p[pad_ctrl::B] = Btn(SDL_GAMEPAD_BUTTON_SOUTH);
    p[pad_ctrl::X] = Btn(SDL_GAMEPAD_BUTTON_NORTH);
    p[pad_ctrl::Y] = Btn(SDL_GAMEPAD_BUTTON_WEST);
    p[pad_ctrl::L] = Btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    p[pad_ctrl::R] = Btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    p[pad_ctrl::ZL] = AxPlus(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    p[pad_ctrl::ZR] = AxPlus(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    p[pad_ctrl::Plus] = Btn(SDL_GAMEPAD_BUTTON_START);
    p[pad_ctrl::Minus] = Btn(SDL_GAMEPAD_BUTTON_BACK);
    p[pad_ctrl::Home] = Btn(SDL_GAMEPAD_BUTTON_GUIDE);
    p[pad_ctrl::DpadUp] = Btn(SDL_GAMEPAD_BUTTON_DPAD_UP);
    p[pad_ctrl::DpadDown] = Btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    p[pad_ctrl::DpadLeft] = Btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    p[pad_ctrl::DpadRight] = Btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    p[pad_ctrl::LStickUp] = AxMinus(SDL_GAMEPAD_AXIS_LEFTY);
    p[pad_ctrl::LStickDown] = AxPlus(SDL_GAMEPAD_AXIS_LEFTY);
    p[pad_ctrl::LStickLeft] = AxMinus(SDL_GAMEPAD_AXIS_LEFTX);
    p[pad_ctrl::LStickRight] = AxPlus(SDL_GAMEPAD_AXIS_LEFTX);
    p[pad_ctrl::LStickClick] = Btn(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    p[pad_ctrl::RStickUp] = AxMinus(SDL_GAMEPAD_AXIS_RIGHTY);
    p[pad_ctrl::RStickDown] = AxPlus(SDL_GAMEPAD_AXIS_RIGHTY);
    p[pad_ctrl::RStickLeft] = AxMinus(SDL_GAMEPAD_AXIS_RIGHTX);
    p[pad_ctrl::RStickRight] = AxPlus(SDL_GAMEPAD_AXIS_RIGHTX);
    p[pad_ctrl::RStickClick] = Btn(SDL_GAMEPAD_BUTTON_RIGHT_STICK);

    c.keys[pad_ctrl::A] = SDL_SCANCODE_L;
    c.keys[pad_ctrl::B] = SDL_SCANCODE_K;
    c.keys[pad_ctrl::X] = SDL_SCANCODE_I;
    c.keys[pad_ctrl::Y] = SDL_SCANCODE_J;
    c.keys[pad_ctrl::L] = SDL_SCANCODE_Q;
    c.keys[pad_ctrl::R] = SDL_SCANCODE_E;
    c.keys[pad_ctrl::ZL] = SDL_SCANCODE_Z;
    c.keys[pad_ctrl::ZR] = SDL_SCANCODE_X;
    c.keys[pad_ctrl::Plus] = SDL_SCANCODE_RETURN;
    c.keys[pad_ctrl::Minus] = SDL_SCANCODE_BACKSPACE;
    c.keys[pad_ctrl::Home] = SDL_SCANCODE_H;
    c.keys[pad_ctrl::DpadUp] = SDL_SCANCODE_UP;
    c.keys[pad_ctrl::DpadDown] = SDL_SCANCODE_DOWN;
    c.keys[pad_ctrl::DpadLeft] = SDL_SCANCODE_LEFT;
    c.keys[pad_ctrl::DpadRight] = SDL_SCANCODE_RIGHT;
    c.keys[pad_ctrl::LStickUp] = SDL_SCANCODE_W;
    c.keys[pad_ctrl::LStickDown] = SDL_SCANCODE_S;
    c.keys[pad_ctrl::LStickLeft] = SDL_SCANCODE_A;
    c.keys[pad_ctrl::LStickRight] = SDL_SCANCODE_D;
    c.keys[pad_ctrl::LStickClick] = SDL_SCANCODE_F;
    c.keys[pad_ctrl::RStickUp] = SDL_SCANCODE_U;
    c.keys[pad_ctrl::RStickDown] = SDL_SCANCODE_N;
    c.keys[pad_ctrl::RStickLeft] = SDL_SCANCODE_B;
    c.keys[pad_ctrl::RStickRight] = SDL_SCANCODE_M;
    c.keys[pad_ctrl::RStickClick] = SDL_SCANCODE_G;
    c.keys[pad_ctrl::Power] = SDL_SCANCODE_P;
    c.keys[pad_ctrl::Tv] = SDL_SCANCODE_T;
    c.keys[pad_ctrl::Sync] = SDL_SCANCODE_Y;
    c.keys[pad_ctrl::VolDown] = SDL_SCANCODE_LEFTBRACKET;
    c.keys[pad_ctrl::VolUp] = SDL_SCANCODE_RIGHTBRACKET;
    return c;
}

GamePadInputConfig GamePadInputConfig::Load() { return Fetch("Input.GamePad."); }
void GamePadInputConfig::Save() const { Store("Input.GamePad.", *this); }

std::string KeyName(int code) {
    if (!code) return "—";
    switch (code) {
        case SDL_SCANCODE_RETURN: return "↩";
        case SDL_SCANCODE_BACKSPACE: return "⌫";
        case SDL_SCANCODE_UP: return "↑";
        case SDL_SCANCODE_DOWN: return "↓";
        case SDL_SCANCODE_LEFT: return "←";
        case SDL_SCANCODE_RIGHT: return "→";
    }
    const char* name = SDL_GetScancodeName(SDL_Scancode(code));
    if (name && name[0]) return name;
    return "Key " + std::to_string(code);
}

std::vector<std::string> ListInputProfiles() {
    const std::string prefix = "Profile.GamePad.";
    std::set<std::string> names;
    for (const auto& [k, v] : prefs::WithPrefix(prefix)) {
        const std::string rest = k.substr(prefix.size());
        const size_t dot = rest.rfind('.');
        if (dot != std::string::npos && rest.substr(dot) == ".slots") names.insert(rest.substr(0, dot));
    }
    return { names.begin(), names.end() };
}

bool SaveInputProfile(const std::string& name, const GamePadInputConfig& cfg) {
    if (name.empty()) return false;
    Store("Profile.GamePad." + name + ".", cfg);
    return true;
}

bool LoadInputProfile(const std::string& name, GamePadInputConfig& out) {
    if (name.empty() || !prefs::Get("Profile.GamePad." + name + ".slots")) return false;
    out = Fetch("Profile.GamePad." + name + ".");
    return true;
}

bool DeleteInputProfile(const std::string& name) {
    if (name.empty()) return false;
    const std::string prefix = "Profile.GamePad." + name + ".";
    if (!prefs::Get(prefix + "slots")) return false;
    for (const char* k : { "slots", "pad", "device" }) prefs::Remove(prefix + k);
    return true;
}

} // namespace app
