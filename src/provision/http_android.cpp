#include "provision/http.h"
#include "provision/http_android.h"
#include <mutex>

namespace provision {

namespace {
std::mutex gMu;
AndroidHttpGetFn gHook;
} // namespace

void SetAndroidHttpGetHook(AndroidHttpGetFn fn) {
    std::lock_guard<std::mutex> lk(gMu);
    gHook = std::move(fn);
}

bool HttpGet(const std::string& url, std::vector<uint8_t>& out, std::string& error, const std::atomic<bool>* cancel) {
    AndroidHttpGetFn fn;
    {
        std::lock_guard<std::mutex> lk(gMu);
        fn = gHook;
    }
    if (!fn) {
        error = "Android HTTP client not initialized";
        return false;
    }
    for (int attempt = 0; attempt < 3; attempt++) {
        if (cancel && cancel->load()) { error = "Cancelled"; return false; }
        if (fn(url, out, error, cancel)) return true;
        if (error == "Cancelled" || error.rfind("HTTP 404", 0) == 0) return false;
    }
    return false;
}

} // namespace provision
