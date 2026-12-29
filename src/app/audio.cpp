#include "app/audio.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace app {

Audio::Audio() = default;
Audio::~Audio() { Shutdown(); }

bool Audio::Init(int sampleRate) {
    if (out_) return true;
#ifdef __linux__
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024");
#else
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
#endif
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "[AUDIO] SDL_InitSubSystem(AUDIO) failed: %s\n", SDL_GetError());
        return false;
    }
    const SDL_AudioSpec spec{ SDL_AUDIO_S16, 2, sampleRate };
    out_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
        [](void* self, SDL_AudioStream* stream, int additional, int) {
            auto* a = static_cast<Audio*>(self);
            const int frames = additional / 4;
            if (frames <= 0) return;
            a->mixBuf_.resize(size_t(frames) * 2);
            a->Mix(a->mixBuf_.data(), frames);
            SDL_PutAudioStreamData(stream, a->mixBuf_.data(), frames * 4);
        }, this);
    if (!out_) {
        std::fprintf(stderr, "[AUDIO] output open failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(out_);
    std::printf("[AUDIO] GamePad speaker output open: %d Hz stereo\n", sampleRate);
    return true;
}

void Audio::Shutdown() {
    if (mic_) { SDL_DestroyAudioStream(mic_); mic_ = nullptr; }
    if (out_) { SDL_DestroyAudioStream(out_); out_ = nullptr; }
}

std::vector<std::string> Audio::ListMicrophones() {
    std::vector<std::string> out;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return out;
    int count = 0;
    SDL_AudioDeviceID* devs = SDL_GetAudioRecordingDevices(&count);
    for (int i = 0; devs && i < count; i++) {
        if (const char* name = SDL_GetAudioDeviceName(devs[i]); name && *name) out.emplace_back(name);
    }
    SDL_free(devs);
    return out;
}

void Audio::UpdateMicrophone(bool wanted, MicPushFn push, const std::string& device) {
    static Uint64 s_retryAt = 0;
    if (!wanted) {
        if (mic_) {
            SDL_DestroyAudioStream(mic_);
            mic_ = nullptr;
            std::printf("[AUDIO] microphone closed\n");
        }
        micDevice_.clear();
        micFailed_ = false;
        s_retryAt = 0;
        return;
    }
    if (mic_ && device == micDevice_) return;
    if (mic_) {
        SDL_DestroyAudioStream(mic_);
        mic_ = nullptr;
        micFailed_ = false;
        s_retryAt = 0;
    }
    if (micFailed_ && device == micDevice_ && SDL_GetTicks() < s_retryAt) return;
    micDevice_ = device;
    micFailed_ = false;
    s_retryAt = SDL_GetTicks() + 2000;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) { micFailed_ = true; return; }

    SDL_AudioDeviceID devId = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    if (!device.empty()) {
        int count = 0;
        SDL_AudioDeviceID* devs = SDL_GetAudioRecordingDevices(&count);
        for (int i = 0; devs && i < count; i++) {
            const char* name = SDL_GetAudioDeviceName(devs[i]);
            if (name && device == name) { devId = devs[i]; break; }
        }
        SDL_free(devs);
    }
    micPush_ = push;
    const SDL_AudioSpec spec{ SDL_AUDIO_S16, 1, 48000 };
    mic_ = SDL_OpenAudioDeviceStream(devId, &spec,
        [](void* self, SDL_AudioStream* stream, int, int) {
            auto* a = static_cast<Audio*>(self);
            int16_t buf[1024];
            for (;;) {
                const int got = SDL_GetAudioStreamData(stream, buf, int(sizeof buf));
                if (got <= 0) break;
                if (a->micPush_) a->micPush_(buf, got / 2);
            }
        }, this);
    if (!mic_) {
        micFailed_ = true;
        std::fprintf(stderr, "[AUDIO] microphone open failed: %s\n", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(mic_);
    const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(mic_));
    std::printf("[AUDIO] microphone open: %s\n", name ? name : "default");
}

void Audio::Ring::Write(const int16_t* frames, int n) {
    uint32_t at = w.load(std::memory_order_relaxed);
    const int space = int(kRing) - 1 - Have();
    n = std::min(n, space);
    for (int i = 0; i < n; i++) {
        buf[size_t(at) * 2] = frames[i * 2];
        buf[size_t(at) * 2 + 1] = frames[i * 2 + 1];
        at = (at + 1) & (kRing - 1);
    }
    w.store(at, std::memory_order_release);
}

int Audio::Ring::FindStretchLag() const {
    constexpr int kMinLag = 720, kMaxLag = 1680;
    const uint32_t at = r.load(std::memory_order_relaxed);
    auto monoAt = [&](uint32_t idx) -> double {
        const int16_t* p = &buf[size_t(idx & (kRing - 1)) * 2];
        return 0.5 * (double(p[0]) + double(p[1]));
    };
    auto corr = [&](int lag) -> double {
        double dot = 0.0, e0 = 1.0, e1 = 1.0;
        const uint32_t base = (at + kRing - uint32_t(lag)) & (kRing - 1);
        for (int i = 0; i < kXfade; i += 4) {
            const double a = monoAt(at + uint32_t(i));
            const double b = monoAt(base + uint32_t(i));
            dot += a * b; e0 += a * a; e1 += b * b;
        }
        return dot / std::sqrt(e0 * e1);
    };
    int bestLag = 1200;
    double bestScore = -2.0;
    for (int lag = kMinLag; lag <= kMaxLag; lag += 8) {
        const double sc = corr(lag);
        if (sc > bestScore) { bestScore = sc; bestLag = lag; }
    }
    for (int lag = std::max(kMinLag, bestLag - 8); lag <= std::min(kMaxLag, bestLag + 8); lag++) {
        const double sc = corr(lag);
        if (sc > bestScore) { bestScore = sc; bestLag = lag; }
    }
    return bestLag;
}

void Audio::Ring::DropSmooth(int n) {
    if (n <= 0) return;
    constexpr int kDropFade = 128;
    if (xfadePos >= xfadeLen && Have() >= n + kDropFade + 2) {
        const uint32_t oldAt = r.load(std::memory_order_relaxed);
        const uint32_t newAt = (oldAt + uint32_t(n)) & (kRing - 1);
        const float f = float(frac);
        for (int i = 0; i < kDropFade; i++) {
            const float w = float(0.5 - 0.5 * std::cos(3.14159265358979323846 * double(i) / double(kDropFade)));
            const int16_t* a0 = &buf[size_t((oldAt + uint32_t(i)) & (kRing - 1)) * 2];
            const int16_t* a1 = &buf[size_t((oldAt + uint32_t(i) + 1u) & (kRing - 1)) * 2];
            const int16_t* b0 = &buf[size_t((newAt + uint32_t(i)) & (kRing - 1)) * 2];
            const int16_t* b1 = &buf[size_t((newAt + uint32_t(i) + 1u) & (kRing - 1)) * 2];
            for (int c = 0; c < 2; c++) {
                const float sa = float(a0[c]) + (float(a1[c]) - float(a0[c])) * f;
                const float sb = float(b0[c]) + (float(b1[c]) - float(b0[c])) * f;
                xfade[size_t(i) * 2 + size_t(c)] = sa * (1.0f - w) + sb * w;
            }
        }
        xfadePos = 0;
        xfadeLen = kDropFade;
        r.store((newAt + uint32_t(kDropFade)) & (kRing - 1), std::memory_order_release);
        played = 0;
        return;
    }
    Drop(n);
}

bool Audio::Ring::ApplyStretch(int lag) {
    const int have = Have();
    if (lag < kXfade || lag > 2048 || played < uint32_t(lag) || have < kXfade + 2 || have + lag >= int(kRing) - 2048) return false;
    const uint32_t at = r.load(std::memory_order_relaxed);
    const uint32_t rew = (at + kRing - uint32_t(lag)) & (kRing - 1);
    const float f = float(frac);
    for (int i = 0; i < kXfade; i++) {
        const float w = float(0.5 - 0.5 * std::cos(3.14159265358979323846 * double(i) / double(kXfade)));
        const int16_t* a0 = &buf[size_t((at + uint32_t(i)) & (kRing - 1)) * 2];
        const int16_t* a1 = &buf[size_t((at + uint32_t(i) + 1u) & (kRing - 1)) * 2];
        const int16_t* b0 = &buf[size_t((rew + uint32_t(i)) & (kRing - 1)) * 2];
        const int16_t* b1 = &buf[size_t((rew + uint32_t(i) + 1u) & (kRing - 1)) * 2];
        for (int c = 0; c < 2; c++) {
            const float sa = float(a0[c]) + (float(a1[c]) - float(a0[c])) * f;
            const float sb = float(b0[c]) + (float(b1[c]) - float(b0[c])) * f;
            xfade[size_t(i) * 2 + size_t(c)] = sa * (1.0f - w) + sb * w;
        }
    }
    xfadePos = 0;
    xfadeLen = kXfade;
    r.store((rew + uint32_t(kXfade)) & (kRing - 1), std::memory_order_release);
    const uint32_t rewound = uint32_t(lag - kXfade);
    played = played > rewound ? played - rewound : 0u;
    return true;
}

bool Audio::Ring::Read(double step, float out[2]) {
    if (xfadePos < xfadeLen) {
        out[0] = xfade[size_t(xfadePos) * 2];
        out[1] = xfade[size_t(xfadePos) * 2 + 1];
        xfadePos++;
        return true;
    }
    uint32_t at = r.load(std::memory_order_relaxed);
    int have = Have();
    if (have < 2) return false;
    const uint32_t next = (at + 1) & (kRing - 1);
    const int16_t* a = &buf[size_t(at) * 2];
    const int16_t* b = &buf[size_t(next) * 2];
    out[0] = float(a[0] + (b[0] - a[0]) * frac);
    out[1] = float(a[1] + (b[1] - a[1]) * frac);
    frac += step;
    while (frac >= 1.0 && have > 1) { frac -= 1.0; at = (at + 1) & (kRing - 1); have--; if (played < kRing) played++; }
    r.store(at, std::memory_order_release);
    return true;
}

void Audio::Mix(int16_t* out, int frames) {
    if (auto pull = padPull_.load(std::memory_order_relaxed)) {
        int16_t tmp[1024 * 2];
        for (;;) {
            const int n = pull(tmp, std::min(1024, int(kRing) - 1 - ring_.Have()));
            if (n <= 0) break;
            ring_.Write(tmp, n);
        }
    }

    int have = ring_.Have() + (ring_.xfadeLen - ring_.xfadePos);
    if (have > 4 * kTarget) {
        if (playing_) ring_.DropSmooth(ring_.Have() - kTarget);
        else ring_.Drop(ring_.Have() - kTarget);
        have = ring_.Have() + (ring_.xfadeLen - ring_.xfadePos);
        fill_ = have;
    }
    if (!playing_ && have >= kTarget * 3 / 4) {
        playing_ = true; fill_ = have; ring_.frac = 0.0; ring_.xfadePos = ring_.xfadeLen = 0; ring_.played = 0;
    }
    if (playing_ && have < kTarget / 3 && ring_.xfadePos >= ring_.xfadeLen) {
        if (ring_.ApplyStretch(ring_.FindStretchLag())) {
            have = ring_.Have() + (ring_.xfadeLen - ring_.xfadePos);
        }
    }

    const double alpha = std::clamp(0.01 * (double(frames) / 512.0), 0.005, 0.05);
    fill_ += alpha * (have - fill_);
    const double step = 1.0 + 0.002 * std::clamp((fill_ - kTarget) / (kTarget / 2.0), -1.0, 1.0);
    const bool active = enabled_.load(std::memory_order_relaxed);
    constexpr float kGainStep = 1.0f / 240.0f;

    for (int i = 0; i < frames; i++) {
        float p[2] = {};
        if (playing_) {
            if (ring_.Read(step, p)) { last_[0] = p[0]; last_[1] = p[1]; }
            else { playing_ = false; last_[0] *= 0.985f; last_[1] *= 0.985f; p[0] = last_[0]; p[1] = last_[1]; }
        } else {
            last_[0] *= 0.985f; last_[1] *= 0.985f; p[0] = last_[0]; p[1] = last_[1];
        }
        const float target = (active && playing_) ? 1.0f : 0.0f;
        if (gainCur_ < target) gainCur_ = std::min(gainCur_ + kGainStep, target);
        else if (gainCur_ > target) gainCur_ = std::max(gainCur_ - kGainStep, target);
        out[i * 2]     = int16_t(std::clamp(p[0] * gainCur_, -32768.0f, 32767.0f));
        out[i * 2 + 1] = int16_t(std::clamp(p[1] * gainCur_, -32768.0f, 32767.0f));
    }
}

} // namespace app
