// Entrypoint 2: Godot (C++) GDExtension Bridge (godot-cpp)
// Exposes GdpmCore (RefCounted) backed by libgdpm_core C ABI.
// Build with -DGDPM_BUILD_GDEXTENSION=ON when godot-cpp headers are available.
#include "../../include/gdpm_c_api.h"
#include <string>

#ifdef GDPM_HAS_GODOT_CPP
#include <gdextension_interface.h>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

namespace godot {

class GdpmCore : public RefCounted {
    GDCLASS(GdpmCore, RefCounted)
    gdpm_ctx_t* ctx_ = nullptr;
protected:
    static void _bind_methods() {
        ClassDB::bind_method(D_METHOD("exec_command", "req_json"), &GdpmCore::exec_command);
        ClassDB::bind_method(D_METHOD("abi_version"), &GdpmCore::abi_version);
        ClassDB::bind_method(D_METHOD("core_version"), &GdpmCore::core_version);
        ClassDB::bind_method(D_METHOD("cancel"), &GdpmCore::cancel);
    }
public:
    GdpmCore() { ctx_ = gdpm_ctx_create("{}"); }
    ~GdpmCore() override { gdpm_ctx_destroy(ctx_); }
    int abi_version() const { return static_cast<int>(gdpm_abi_version()); }
    String core_version() const {
        const char* ver = gdpm_core_version();
        return String::utf8(ver ? ver : "");
    }
    void cancel() {
        if (ctx_) gdpm_cancel(ctx_);
    }
    String exec_command(const String& req_json) {
        CharString utf8 = req_json.utf8();
        gdpm_result_t r = gdpm_exec_command(ctx_, utf8.get_data(), nullptr, nullptr);
        String out = String::utf8(r.json_envelope ? r.json_envelope : "{}");
        gdpm_result_free(&r);
        return out;
    }
};

static void initialize_gdpm_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
    ClassDB::register_class<GdpmCore>();
}

static void uninitialize_gdpm_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
}

} // namespace godot

extern "C" {
GDExtensionBool GDE_EXPORT gdpm_library_init(
    GDExtensionInterfaceGetProcAddress p_get_proc_address,
    const GDExtensionClassLibraryPtr p_library,
    GDExtensionInitialization* r_initialization
) {
    godot::GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);
    init_obj.register_initializer(godot::initialize_gdpm_module);
    init_obj.register_terminator(godot::uninitialize_gdpm_module);
    init_obj.set_minimum_library_initialization_level(godot::MODULE_INITIALIZATION_LEVEL_SCENE);
    return init_obj.init();
}
}
#endif
