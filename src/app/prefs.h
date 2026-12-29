#pragma once
// Persistent key=value settings stored in settings.ini.
#include <map>
#include <optional>
#include <string>

namespace app::prefs {

std::string SettingsFolder();
std::string DataFolder();

std::optional<std::string> Get(const std::string& key);
void Set(const std::string& key, const std::string& value);
void Remove(const std::string& key);
std::map<std::string, std::string> WithPrefix(const std::string& prefix);

int GetInt(const std::string& key, int fallback);
float GetFloat(const std::string& key, float fallback);
bool GetBool(const std::string& key, bool fallback);

} // namespace app::prefs
