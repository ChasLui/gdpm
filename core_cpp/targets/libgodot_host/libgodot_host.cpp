#include <atomic>
#include <cstdlib>
#include <string>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

namespace gdpm {

class LibGodotHost {
    static inline std::atomic<bool> lifecycle_used_{false};

public:
    static bool is_available(std::string& out_path) {
        const char* p = std::getenv("GDPM_LIBGODOT_PATH");
        if (!p || !*p) return false;
        out_path = p;
        return true;
    }

    static bool is_lifecycle_used() {
        return lifecycle_used_.load();
    }

    static bool try_acquire_single_lifecycle() {
        bool expected = false;
        return lifecycle_used_.compare_exchange_strong(expected, true);
    }

    static bool probe_library(const std::string& path, std::string& err_out) {
        if (path.empty()) {
            err_out = "Empty libgodot library path";
            return false;
        }
#if !defined(_WIN32)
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
};

}
