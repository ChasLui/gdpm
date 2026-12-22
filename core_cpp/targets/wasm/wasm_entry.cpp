// Entrypoint 9: WebAssembly (Emscripten / WASI Preview 2) Bridge
// Exports gdpm_wasm_exec over the shared C ABI (import_method automatically degrades to copy).
#include "../../include/gdpm_c_api.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define GDPM_WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define GDPM_WASM_EXPORT
#endif

extern "C" {

GDPM_WASM_EXPORT const char* gdpm_wasm_exec(const char* req_json) {
    static thread_local gdpm_result_t last_res{0, nullptr, 0};
    gdpm_result_free(&last_res);
    gdpm_ctx_t* ctx = gdpm_ctx_create("{\"host_engine_flavor\":\"standard\"}");
    last_res = gdpm_exec_command(ctx, req_json, nullptr, nullptr);
    gdpm_ctx_destroy(ctx);
    return last_res.json_envelope ? last_res.json_envelope : "{}";
}

} // extern "C"
