// Android HTTP GET hook backed by Kotlin's HttpURLConnection (avoids cross-compiling libcurl).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace provision {

using AndroidHttpGetFn = std::function<bool(const std::string& url,
                                            std::vector<uint8_t>& out,
                                            std::string& error,
                                            const std::atomic<bool>* cancel)>;

void SetAndroidHttpGetHook(AndroidHttpGetFn fn);

} // namespace provision
