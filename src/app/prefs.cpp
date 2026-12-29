#include "app/prefs.h"
#include "host/storage/atomic_file.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace app::prefs {

namespace {

std::mutex g_mu;
bool g_loaded = false;
std::map<std::string, std::string> g_values;

std::string EnvOr(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string();
}

std::string FilePath() {
    const std::string dir = SettingsFolder();
    return dir.empty() ? std::string() : (std::filesystem::path(dir) / "settings.ini").string();
}

void EnsureLoadedLocked() {
    if (g_loaded) return;
    g_loaded = true;
    const std::string path = FilePath();
    if (path.empty()) return;
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        g_values[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

void SaveLocked() {
    const std::string path = FilePath();
    if (path.empty()) return;
    std::ostringstream ss;
    for (const auto& [k, v] : g_values) ss << k << '=' << v << '\n';
    const std::string text = ss.str();
    host::WriteAtomic(path, [&](std::ofstream& f) {
        if (!text.empty()) f.write(text.data(), std::streamsize(text.size()));
    });
}

} // namespace

std::string SettingsFolder() {
    std::filesystem::path p;
#if defined(_WIN32)
    if (auto appdata = EnvOr("APPDATA"); !appdata.empty()) p = std::filesystem::path(appdata) / "Virtual Wii U GamePad";
#elif defined(__APPLE__)
    if (auto home = EnvOr("HOME"); !home.empty()) p = std::filesystem::path(home) / "Library/Application Support/Virtual Wii U GamePad";
#else
    if (auto xdg = EnvOr("XDG_CONFIG_HOME"); !xdg.empty()) p = std::filesystem::path(xdg) / "virtual-wii-u-gamepad";
    else if (auto home = EnvOr("HOME"); !home.empty()) p = std::filesystem::path(home) / ".config/virtual-wii-u-gamepad";
#endif
    if (!p.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
    }
    return p.string();
}

std::string DataFolder() {
    std::filesystem::path p;
#if defined(_WIN32)
    if (auto local = EnvOr("LOCALAPPDATA"); !local.empty()) p = std::filesystem::path(local) / "Virtual Wii U GamePad";
#elif defined(__APPLE__)
    if (auto home = EnvOr("HOME"); !home.empty()) p = std::filesystem::path(home) / "Library/Application Support/Virtual Wii U GamePad";
#else
    if (auto xdg = EnvOr("XDG_DATA_HOME"); !xdg.empty()) p = std::filesystem::path(xdg) / "virtual-wii-u-gamepad";
    else if (auto home = EnvOr("HOME"); !home.empty()) p = std::filesystem::path(home) / ".local/share/virtual-wii-u-gamepad";
#endif
    if (!p.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
    }
    return p.string();
}

std::optional<std::string> Get(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    EnsureLoadedLocked();
    auto it = g_values.find(key);
    if (it == g_values.end()) return std::nullopt;
    return it->second;
}

void Set(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lk(g_mu);
    EnsureLoadedLocked();
    auto it = g_values.find(key);
    if (it != g_values.end() && it->second == value) return;
    g_values[key] = value;
    SaveLocked();
}

void Remove(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    EnsureLoadedLocked();
    if (g_values.erase(key) > 0) SaveLocked();
}

std::map<std::string, std::string> WithPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lk(g_mu);
    EnsureLoadedLocked();
    std::map<std::string, std::string> out;
    for (const auto& [k, v] : g_values) {
        if (k.size() >= prefix.size() && k.compare(0, prefix.size(), prefix) == 0) out[k] = v;
    }
    return out;
}

int GetInt(const std::string& key, int fallback) {
    auto v = Get(key);
    if (!v || v->empty()) return fallback;
    char* end = nullptr;
    const long n = std::strtol(v->c_str(), &end, 10);
    return (end && end != v->c_str()) ? int(n) : fallback;
}

float GetFloat(const std::string& key, float fallback) {
    auto v = Get(key);
    if (!v || v->empty()) return fallback;
    char* end = nullptr;
    const float n = std::strtof(v->c_str(), &end);
    return (end && end != v->c_str()) ? n : fallback;
}

bool GetBool(const std::string& key, bool fallback) {
    auto v = Get(key);
    if (!v || v->empty()) return fallback;
    return (*v == "1" || *v == "true" || *v == "yes");
}

} // namespace app::prefs
