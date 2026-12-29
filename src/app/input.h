#pragma once
// GamePad keyboard & SDL3 host controller bindings + named profiles.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace app {

namespace pad_ctrl {
enum : int {
    A, B, X, Y,
    L, R, ZL, ZR,
    Plus, Minus, Home,
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LStickUp, LStickDown, LStickLeft, LStickRight, LStickClick,
    RStickUp, RStickDown, RStickLeft, RStickRight, RStickClick,
    Power, Tv, Sync, VolDown, VolUp,
    Count
};
} // namespace pad_ctrl

struct PadBind {
    enum Kind : uint8_t { None = 0, Button = 1, AxisPlus = 2, AxisMinus = 3 };
    uint8_t kind = None;
    uint8_t index = 0;
    bool operator==(const PadBind& o) const { return kind == o.kind && index == o.index; }
};

struct GamePadInputConfig {
    std::array<int, pad_ctrl::Count> keys{};
    std::array<PadBind, pad_ctrl::Count> pad{};
    std::string device; // SDL GUID or empty for any controller

    static GamePadInputConfig Defaults();
    static GamePadInputConfig Load();
    void Save() const;
};

const char* ControlLabel(int index);
std::string KeyName(int scancode);

std::vector<std::string> ListInputProfiles();
bool SaveInputProfile(const std::string& name, const GamePadInputConfig& cfg);
bool LoadInputProfile(const std::string& name, GamePadInputConfig& out);
bool DeleteInputProfile(const std::string& name);

} // namespace app
