#include "gdpm_c_api.h"
#include <cstddef>
#include <cstdlib>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define GDPM_WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define GDPM_WASM_EXPORT
#endif

namespace {
struct WasmResultGuard {
    gdpm_result_t value{0, nullptr, 0};
    ~WasmResultGuard() { gdpm_result_free(&value); }
};
}

extern "C" {

GDPM_WASM_EXPORT uint32_t gdpm_wasm_abi_version(void) {
    return gdpm_abi_version();
}

GDPM_WASM_EXPORT const char* gdpm_wasm_core_version(void) {
    return gdpm_core_version();
}

GDPM_WASM_EXPORT void* gdpm_wasm_alloc(size_t size) {
    return std::malloc(size == 0 ? 1 : size);
}

GDPM_WASM_EXPORT void gdpm_wasm_free(void* ptr) {
    std::free(ptr);
}

GDPM_WASM_EXPORT const char* gdpm_wasm_exec_with_config(const char* config_json, const char* req_json) {
    static thread_local WasmResultGuard last_res;
    gdpm_result_free(&last_res.value);
    gdpm_ctx_t* ctx = gdpm_ctx_create(config_json ? config_json : "{}");
    last_res.value = gdpm_exec_command(ctx, req_json, nullptr, nullptr);
    gdpm_ctx_destroy(ctx);
    return last_res.value.json_envelope ? last_res.value.json_envelope : "{}";
}

GDPM_WASM_EXPORT const char* gdpm_wasm_exec(const char* req_json) {
    return gdpm_wasm_exec_with_config("{\"host_engine_flavor\":\"standard\"}", req_json);
}

}
