# Core C++20 Rules

- Keep `core_cpp/` zero-dependency and compile cleanly with `-Wall -Wextra -Werror`.
- Guard every POSIX-only syscall or header with `#if !defined(_WIN32)`.
- Route all command failures through `CommandResult::fail()` so secret redaction and default `remediation` apply automatically.
- Maintain exactly **7 C ABI exports** in `core_cpp/include/gdpm_c_api.h`.
- Maintain all **23 canonical `ERR_*` codes** aligned across `core_cpp/src/agent_support.hpp`, C++ core emissions, `addons/gdpm/core/gdpm_result.gd`, and `skills/gdpm/references/error-remediation.md`.
- Preserve `T20` budgets: `BM-01 <= 50 ms`, `BM-02 <= 80 ms`.
