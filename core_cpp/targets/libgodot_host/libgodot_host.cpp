#include "libgodot_host.hpp"
#include <atomic>
#include <cstdlib>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#endif

namespace gdpm {

namespace {
std::atomic<bool> g_lifecycle_used{false};
}

bool LibGodotHost::is_available(std::string& out_path) {
    const char* env_path = std::getenv("GDPM_LIBGODOT_PATH");
    if (!env_path || !*env_path) return false;
    out_path = env_path;
    return true;
}

bool LibGodotHost::is_lifecycle_used() {
    return g_lifecycle_used.load();
}

bool LibGodotHost::try_acquire_single_lifecycle() {
    bool expected = false;
    return g_lifecycle_used.compare_exchange_strong(expected, true);
}

bool LibGodotHost::probe_library(const std::string& path, std::string& err_out) {
    if (path.empty()) {
        err_out = "Empty libgodot library path";
        return false;
    }
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    void* handle = ::dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        const char* dl_err = ::dlerror();
        err_out = dl_err ? std::string(dl_err) : "dlopen failed";
        return false;
    }
    void* create_sym = ::dlsym(handle, "libgodot_create_godot_instance");
    void* destroy_sym = ::dlsym(handle, "libgodot_destroy_godot_instance");
    ::dlclose(handle);
    if (!create_sym || !destroy_sym) {
        err_out = "Missing required libgodot_create_godot_instance or libgodot_destroy_godot_instance symbol";
        return false;
    }
    return true;
#else
    err_out = "libgodot symbol probing is unsupported on this platform";
    return false;
#endif
}

}
