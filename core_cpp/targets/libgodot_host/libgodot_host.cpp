// Entrypoint 3: libgodot Embedded Engine Host Bridge
// Strictly enforces single create-run-destroy lifecycle per OS process.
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
    static bool try_acquire_single_lifecycle() {
        bool expected = false;
        return lifecycle_used_.compare_exchange_strong(expected, true);
    }
};

} // namespace gdpm
