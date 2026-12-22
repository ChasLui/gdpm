---
paths:
  - "core_cpp/**"
---

# Core C++20 Engineering Rules

- Zero extra runtime dependencies; compile strictly with `-Wall -Wextra -Werror`.
- Guard every POSIX-only call with `#if !defined(_WIN32)`.
- Route failures through `CommandResult::fail()` for automatic secret redaction and default `remediation`.
- Preserve 7 C ABI exports in `core_cpp/include/gdpm_c_api.h` and 23 canonical `ERR_*` codes in `core_cpp/src/agent_support.hpp`.
- Keep `T20` budgets passing: `BM-01 <= 50 ms`, `BM-02 <= 80 ms`.
