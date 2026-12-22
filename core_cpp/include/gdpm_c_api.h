#ifndef GDPM_C_API_H
#define GDPM_C_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
  #ifdef GDPM_BUILDING_DLL
    #define GDPM_API __declspec(dllexport)
  #else
    #define GDPM_API
  #endif
#else
  #define GDPM_API __attribute__((visibility("default")))
#endif

typedef struct gdpm_ctx gdpm_ctx_t;

typedef struct gdpm_result {
    int32_t exit_code;
    char* json_envelope;
    size_t json_len;
} gdpm_result_t;

typedef void (*gdpm_progress_cb)(const char* stage, uint64_t current, uint64_t total, void* user_data);

GDPM_API uint32_t gdpm_abi_version(void);
GDPM_API const char* gdpm_core_version(void);
GDPM_API gdpm_ctx_t* gdpm_ctx_create(const char* config_json);
GDPM_API void gdpm_ctx_destroy(gdpm_ctx_t* ctx);
GDPM_API void gdpm_cancel(gdpm_ctx_t* ctx);
GDPM_API gdpm_result_t gdpm_exec_command(
    gdpm_ctx_t* ctx,
    const char* req_json,
    gdpm_progress_cb progress_cb,
    void* user_data
);
GDPM_API void gdpm_result_free(gdpm_result_t* res);

#ifdef __cplusplus
}
#endif

#endif /* GDPM_C_API_H */
