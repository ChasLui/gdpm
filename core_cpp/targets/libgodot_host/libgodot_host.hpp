#pragma once
#include <string>

namespace gdpm {

class LibGodotHost {
public:
    static bool is_available(std::string& out_path);
    static bool is_lifecycle_used();
    static bool try_acquire_single_lifecycle();
    static bool probe_library(const std::string& path, std::string& err_out);
};

}
