#pragma once
// SDL3 stereo speaker playback (48 kHz) and mono microphone capture (48 kHz) for the GamePad.
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct SDL_AudioStream;

namespace app {

class Audio {
public:
    using PadPullFn = int (*)(int16_t* out, int maxFrames);
    using MicPushFn = void (*)(const int16_t* samples, int count);

    Audio();
    ~Audio();

    bool Init(int sampleRate = 48000);
    void Shutdown();

    void SetSpeakerEnabled(bool on) { enabled_.store(on, std::memory_order_relaxed); }
    void SetPadPull(PadPullFn fn) { padPull_.store(fn, std::memory_order_relaxed); }

    static std::vector<std::string> ListMicrophones();
    void UpdateMicrophone(bool wanted, MicPushFn push, const std::string& device = {});

private:
    static constexpr uint32_t kRing = 16384;
    static constexpr int kTarget = 4800; // 100 ms target buffer at 48 kHz
    static constexpr int kXfade = 480;

    struct Ring {
        std::vector<int16_t> buf = std::vector<int16_t>(kRing * 2, 0);
        std::atomic<uint32_t> w{0}, r{0};
        double frac = 0.0;
        uint32_t played = 0;
        float xfade[kXfade * 2] = {};
        int xfadePos = 0, xfadeLen = 0;

        int Have() const { return int((w.load(std::memory_order_acquire) - r.load(std::memory_order_relaxed)) & (kRing - 1)); }
        void Write(const int16_t* frames, int n);
        void Drop(int n) { r.store((r.load(std::memory_order_relaxed) + uint32_t(n)) & (kRing - 1), std::memory_order_release); }
        int FindStretchLag() const;
        bool ApplyStretch(int lag);
        void DropSmooth(int n);
        bool Read(double step, float out[2]);
    };

    void Mix(int16_t* out, int frames);

    SDL_AudioStream* out_ = nullptr;
    SDL_AudioStream* mic_ = nullptr;
    std::string micDevice_;
    bool micFailed_ = false;
    MicPushFn micPush_ = nullptr;

    Ring ring_;
    bool playing_ = false;
    double fill_ = kTarget;
    float last_[2] = {};
    float gainCur_ = 0.0f;
    std::vector<int16_t> mixBuf_;
    std::atomic<bool> enabled_{true};
    std::atomic<PadPullFn> padPull_{nullptr};
};

} // namespace app
