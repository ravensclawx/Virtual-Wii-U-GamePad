#pragma once
// Host keyboard + SDL3 game controllers + 6-axis IMU motion + mouse-drag motion fallback + rumble.
#include "app/input.h"
#include "gamepad/gamepad.h"
#include <string>
#include <vector>

namespace app {

struct HostPad {
    std::string id;   // SDL GUID
    std::string name;
    bool hasMotion = false;
};

std::vector<HostPad> ListHostPads();
bool CaptureHostPad(PadBind& out, std::string& device);
std::string PadBindName(const PadBind& b);
std::string PadBindName(const PadBind& b, const std::string& device);

class Controls {
public:
    void SetConfig(const GamePadInputConfig& cfg) { cfg_ = cfg; }
    const GamePadInputConfig& Config() const { return cfg_; }
    void SetHostPadsEnabled(bool on) { padsOn_ = on; }

    // Mouse-drag fallback motion (pitch/yaw delta in radians while right mouse button is dragged).
    void AddMouseMotion(float dPitchRad, float dYawRad, float dtSec);
    void EndMouseMotion();
    void ResetMotion();
    bool UsingHostMotion() const { return hostMotion_; }

    // Poll keyboard (`keys` indexed by SDL_Scancode) + SDL3 controllers and push motion & rumble.
    void Update(const bool* keys, bool touchDown, int tx, int ty, bool padPowerOverride);

    gamepad::Input PadInput() const { return pad_; }
    bool TakePadSync() { const bool v = padSync_; padSync_ = false; return v; }
    bool TakePadTv() { const bool v = padTv_; padTv_ = false; return v; }
    int TakeVolumeSteps() { const int v = volumeSteps_; volumeSteps_ = 0; return v; }

private:
    GamePadInputConfig cfg_ = GamePadInputConfig::Defaults();
    bool padsOn_ = true;
    gamepad::Input pad_{};
    bool prevPadSync_ = false, prevPadTv_ = false, prevVolDown_ = false, prevVolUp_ = false;
    bool padSync_ = false, padTv_ = false;
    int volumeSteps_ = 0;

    bool hostMotion_ = false;
    bool mouseMotionActive_ = false;
    float pitch_ = 0.0f, yaw_ = 0.0f;
    float mouseRate_[3] = { 0.0f, 0.0f, 0.0f };
};

} // namespace app
