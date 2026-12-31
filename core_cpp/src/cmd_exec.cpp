#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "resolver.hpp"
#include "schema_validator.hpp"
#include "semver.hpp"
#include "zip_guard.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <sstream>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#else
extern char** environ;
#endif
#elif defined(_WIN32)
#include <cwchar>
#include <thread>
#include <windows.h>
#endif

namespace gdpm {

namespace {

bool has_tsv_forbidden_char(const std::string& s) {
    return s.find('\t') != std::string::npos || s.find('\n') != std::string::npos || s.find('\r') != std::string::npos;
}

bool is_path_within_dir(const fs::path& candidate, const fs::path& base_dir) {
    std::error_code ec;
    fs::path base_c = fs::weakly_canonical(base_dir, ec);
    if (ec) base_c = base_dir.lexically_normal();
    ec.clear();
    fs::path cand_c = fs::weakly_canonical(candidate, ec);
    if (ec) cand_c = candidate.lexically_normal();
    std::vector<std::string> bp, cp;
    for (const auto& p : base_c) {
        std::string s = p.string();
        if (!s.empty()) bp.push_back(s);
    }
    for (const auto& p : cand_c) {
        std::string s = p.string();
        if (!s.empty()) cp.push_back(s);
    }
    if (cp.size() < bp.size()) return false;
    for (size_t i = 0; i < bp.size(); ++i) {
        if (bp[i] != cp[i]) return false;
    }
    return true;
}

std::string sanitize_gdx_ver_file(const std::string& raw) {
    std::string out;
    for (unsigned char ch : raw) {
        if (std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-' || ch == '+') out.push_back(static_cast<char>(ch));
        else out.push_back('_');
    }
    size_t pos = 0;
    while ((pos = out.find("..", pos)) != std::string::npos) {
        out.replace(pos, 2, "__");
        pos += 2;
    }
    return out.empty() ? "0.0.0" : out;
}

bool prompt_interactive_confirm(const std::string& pkg_name, const std::string& ver) {
    std::cerr << "[gdpm] Download and execute remote tool '" << pkg_name << "@" << ver << "'? [y/N]: " << std::flush;
    std::string answer;
    if (!std::getline(std::cin, answer)) return false;
    std::string lower = to_lower_ascii(GdpmRcConfig::trim(answer));
    return lower == "y" || lower == "yes";
}

void update_fast_index_dedup(
    const fs::path& cache_root,
    const fs::path& fast_index_path,
    const std::string& tool_name,
    const std::string& pkg_name,
    const std::string& version,
    const std::string& tool_root,
    const std::string& entry_script,
    bool requires_editor,
    int64_t now_epoch
) {
    if (has_tsv_forbidden_char(tool_name) || has_tsv_forbidden_char(pkg_name) ||
        has_tsv_forbidden_char(version) || has_tsv_forbidden_char(tool_root) ||
        has_tsv_forbidden_char(entry_script)) {
        return;
    }
    ScopedFileLock lock;
    std::string lerr;
    if (!lock.lock(cache_root / ".lock", lerr)) return;
    std::string old_index;
    read_file_text(fast_index_path, old_index);
    std::vector<std::string> kept_lines;
    std::stringstream ss(old_index);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        std::vector<std::string> cols;
        std::stringstream ls(line);
        std::string cell;
        while (std::getline(ls, cell, '\t')) cols.push_back(cell);
        if (cols.size() >= 2 && cols[0] == tool_name && cols[1] == version &&
            (cols.size() < 7 || cols[6] == pkg_name)) {
            continue;
        }
        kept_lines.push_back(line);
    }
    std::string new_row = tool_name + "\t" + version + "\t" + tool_root + "\t" + entry_script + "\t" +
                          (requires_editor ? "1" : "0") + "\t" + std::to_string(now_epoch) + "\t" + pkg_name;
    std::string out;
    for (const auto& l : kept_lines) {
        out += l;
        out.push_back('\n');
    }
    out += new_row;
    out.push_back('\n');
    std::string rerr;
    write_file_atomic(fast_index_path, out, rerr);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
std::string resolve_executable_path(const std::string& bin) {
    if (bin.find('/') != std::string::npos) return bin;
    const char* path_env = std::getenv("PATH");
    if (!path_env || !*path_env) return "";
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) dir = ".";
        std::string candidate = dir + "/" + bin;
        if (::access(candidate.c_str(), X_OK) == 0) {
            struct stat st{};
            if (::stat(candidate.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                return candidate;
            }
        }
    }
    return "";
}

bool spawn_and_capture(
    const RequestContext& ctx,
    const std::vector<std::string>& argv_storage,
    const std::string& tool_root,
    int& out_exit_code,
    std::string& out_stdout,
    std::string& out_stderr,
    bool& out_cancelled,
    std::string& err_out
) {
    out_cancelled = false;
    std::string exec_path = resolve_executable_path(argv_storage[0]);
    if (exec_path.empty()) {
        err_out = "Executable not found in PATH: " + argv_storage[0];
        return false;
    }
    int devnull_fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (::pipe(out_pipe) != 0) {
        if (devnull_fd >= 0) ::close(devnull_fd);
        err_out = "Failed to create stdout pipe";
        return false;
    }
    if (::pipe(err_pipe) != 0) {
        if (devnull_fd >= 0) ::close(devnull_fd);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        err_out = "Failed to create stderr pipe";
        return false;
    }
    auto bump_above_std = [](int& fd) {
        if (fd >= 0 && fd <= STDERR_FILENO) {
            int moved = ::fcntl(fd, F_DUPFD, 3);
            if (moved >= 0) {
                ::close(fd);
                fd = moved;
            }
        }
    };
    bump_above_std(out_pipe[0]);
    bump_above_std(out_pipe[1]);
    bump_above_std(err_pipe[0]);
    bump_above_std(err_pipe[1]);

    std::vector<std::string> env_storage;
#if defined(__APPLE__)
    char** raw_env = *_NSGetEnviron();
#else
    char** raw_env = environ;
#endif
    if (raw_env) {
        for (char** ep = raw_env; *ep; ++ep) {
            std::string entry(*ep);
            if (!tool_root.empty() && entry.rfind("GDPM_TOOL_ROOT=", 0) == 0) continue;
            env_storage.push_back(std::move(entry));
        }
    }
    if (!tool_root.empty()) {
        env_storage.push_back("GDPM_TOOL_ROOT=" + tool_root);
    }
    std::vector<char*> env_ptrs;
    env_ptrs.reserve(env_storage.size() + 1);
    for (auto& s : env_storage) env_ptrs.push_back(s.data());
    env_ptrs.push_back(nullptr);

    std::vector<char*> argv_ptrs;
    argv_ptrs.reserve(argv_storage.size() + 1);
    for (const auto& s : argv_storage) argv_ptrs.push_back(const_cast<char*>(s.data()));
    argv_ptrs.push_back(nullptr);

    pid_t child_pid = ::fork();
    if (child_pid < 0) {
        if (devnull_fd >= 0) ::close(devnull_fd);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        err_out = "fork() failed";
        return false;
    }
    if (child_pid == 0) {
        if (devnull_fd >= 0) {
            ::dup2(devnull_fd, STDIN_FILENO);
            if (devnull_fd > STDERR_FILENO) ::close(devnull_fd);
        }
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::dup2(err_pipe[1], STDERR_FILENO);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        ::execve(exec_path.c_str(), argv_ptrs.data(), env_ptrs.data());
        ::_exit(127);
    }
    if (devnull_fd >= 0) ::close(devnull_fd);
    ::close(out_pipe[1]);
    ::close(err_pipe[1]);

    constexpr size_t kMaxOutputBytes = 16u * 1024u * 1024u;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
    struct pollfd pfds[2]{};
    bool open_out = true;
    bool open_err = true;
    bool killed = false;
    char buf[4096];

    while (open_out || open_err) {
        if (!killed && (ctx.is_cancelled() || std::chrono::steady_clock::now() >= deadline)) {
            out_cancelled = ctx.is_cancelled();
            ::kill(child_pid, SIGTERM);
            killed = true;
            if (!out_cancelled) err_out = "Tool execution timed out";
            break;
        }
        pfds[0].fd = open_out ? out_pipe[0] : -1;
        pfds[0].events = POLLIN;
        pfds[1].fd = open_err ? err_pipe[0] : -1;
        pfds[1].events = POLLIN;
        int prc = ::poll(pfds, 2, 100);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prc == 0) continue;
        if (open_out && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            if (pfds[0].revents & POLLNVAL) {
                ::close(out_pipe[0]);
                open_out = false;
            } else {
                ssize_t n = ::read(out_pipe[0], buf, sizeof(buf));
                if (n > 0) {
                    size_t remain = kMaxOutputBytes > out_stdout.size() ? kMaxOutputBytes - out_stdout.size() : 0;
                    if (remain > 0) out_stdout.append(buf, std::min(remain, static_cast<size_t>(n)));
                } else if (n == 0 || errno != EINTR) {
                    ::close(out_pipe[0]);
                    open_out = false;
                }
            }
        }
        if (open_err && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            if (pfds[1].revents & POLLNVAL) {
                ::close(err_pipe[0]);
                open_err = false;
            } else {
                ssize_t n = ::read(err_pipe[0], buf, sizeof(buf));
                if (n > 0) {
                    size_t remain = kMaxOutputBytes > out_stderr.size() ? kMaxOutputBytes - out_stderr.size() : 0;
                    if (remain > 0) out_stderr.append(buf, std::min(remain, static_cast<size_t>(n)));
                } else if (n == 0 || errno != EINTR) {
                    ::close(err_pipe[0]);
                    open_err = false;
                }
            }
        }
    }
    if (open_out) ::close(out_pipe[0]);
    if (open_err) ::close(err_pipe[0]);

    int status = 0;
    if (killed) {
        auto wait_end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        pid_t wr = 0;
        while ((wr = ::waitpid(child_pid, &status, WNOHANG)) == 0 && std::chrono::steady_clock::now() < wait_end) {
            struct pollfd dummy{};
            ::poll(&dummy, 0, 50);
        }
        if (wr == 0) {
            ::kill(child_pid, SIGKILL);
            while (::waitpid(child_pid, &status, 0) < 0 && errno == EINTR) {}
        }
        return false;
    }
    while (::waitpid(child_pid, &status, 0) < 0) {
        if (errno != EINTR) {
            err_out = "waitpid() failed";
            return false;
        }
    }
    out_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    return true;
}
#elif defined(_WIN32)
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring quote_win32_arg(const std::wstring& arg) {
    bool needs_quote = arg.empty();
    if (!needs_quote) {
        for (wchar_t ch : arg) {
            if (ch == L' ' || ch == L'\t' || ch == L'"' || ch == L'\n' || ch == L'\v') {
                needs_quote = true;
                break;
            }
        }
    }
    if (!needs_quote) return arg;
    std::wstring out;
    out.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
            continue;
        }
        if (backslashes > 0) {
            out.append(backslashes, L'\\');
            backslashes = 0;
        }
        out.push_back(ch);
    }
    if (backslashes > 0) out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

bool starts_with_ascii_ci(const wchar_t* s, const wchar_t* prefix) {
    for (size_t i = 0; prefix[i] != L'\0'; ++i) {
        wchar_t a = s[i];
        if (a == L'\0') return false;
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        wchar_t b = prefix[i];
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

std::wstring build_win32_env_block(const std::string& tool_root) {
    if (tool_root.empty()) return L"";
    LPWCH raw_env = GetEnvironmentStringsW();
    if (!raw_env) return L"";
    std::wstring block;
    const wchar_t* cur = raw_env;
    while (*cur != L'\0') {
        size_t len = wcslen(cur);
        if (!starts_with_ascii_ci(cur, L"GDPM_TOOL_ROOT=")) {
            block.append(cur, len);
            block.push_back(L'\0');
        }
        cur += len + 1;
    }
    FreeEnvironmentStringsW(raw_env);
    block.append(L"GDPM_TOOL_ROOT=");
    block.append(utf8_to_wide(tool_root));
    block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

bool spawn_and_capture(
    const RequestContext& ctx,
    const std::vector<std::string>& argv_storage,
    const std::string& tool_root,
    int& out_exit_code,
    std::string& out_stdout,
    std::string& out_stderr,
    bool& out_cancelled,
    std::string& err_out
) {
    out_cancelled = false;
    std::wstring cmdline;
    for (size_t i = 0; i < argv_storage.size(); ++i) {
        if (i > 0) cmdline.push_back(L' ');
        cmdline.append(quote_win32_arg(utf8_to_wide(argv_storage[i])));
    }
    std::vector<wchar_t> cmdline_buf(cmdline.begin(), cmdline.end());
    cmdline_buf.push_back(L'\0');

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = nullptr;
    sa.bInheritHandle = TRUE;

    HANDLE out_read = nullptr;
    HANDLE out_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0)) {
        err_out = "Failed to create stdout pipe";
        return false;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE err_read = nullptr;
    HANDLE err_write = nullptr;
    if (!CreatePipe(&err_read, &err_write, &sa, 0)) {
        CloseHandle(out_read);
        CloseHandle(out_write);
        err_out = "Failed to create stderr pipe";
        return false;
    }
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul_in = CreateFileW(
        L"NUL",
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        &sa,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (nul_in == INVALID_HANDLE_VALUE) nul_in = nullptr;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul_in;
    si.hStdOutput = out_write;
    si.hStdError = err_write;

    PROCESS_INFORMATION pi{};
    std::wstring env_block = build_win32_env_block(tool_root);
    BOOL ok = CreateProcessW(
        nullptr,
        cmdline_buf.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
        env_block.empty() ? nullptr : env_block.data(),
        nullptr,
        &si,
        &pi
    );
    DWORD create_err = ok ? 0 : GetLastError();
    CloseHandle(out_write);
    CloseHandle(err_write);
    if (nul_in) CloseHandle(nul_in);
    if (!ok) {
        CloseHandle(out_read);
        CloseHandle(err_read);
        err_out = "CreateProcessW failed (err=" + std::to_string(create_err) + ")";
        return false;
    }
    CloseHandle(pi.hThread);

    constexpr size_t kMaxOutputBytes = 16u * 1024u * 1024u;
    auto drain_pipe = [](HANDLE pipe_handle, std::string& target) {
        char buf[4096];
        DWORD read_bytes = 0;
        while (ReadFile(pipe_handle, buf, static_cast<DWORD>(sizeof(buf)), &read_bytes, nullptr) && read_bytes > 0) {
            size_t remain = kMaxOutputBytes > target.size() ? kMaxOutputBytes - target.size() : 0;
            if (remain > 0) target.append(buf, (std::min)(remain, static_cast<size_t>(read_bytes)));
        }
    };
    std::thread t_out(drain_pipe, out_read, std::ref(out_stdout));
    std::thread t_err(drain_pipe, err_read, std::ref(out_stderr));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
    bool killed = false;
    for (;;) {
        DWORD wrc = WaitForSingleObject(pi.hProcess, 100);
        if (wrc == WAIT_OBJECT_0) break;
        if (ctx.is_cancelled() || std::chrono::steady_clock::now() >= deadline) {
            out_cancelled = ctx.is_cancelled();
            killed = true;
            if (!out_cancelled) err_out = "Tool execution timed out";
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    t_out.join();
    t_err.join();
    CloseHandle(out_read);
    CloseHandle(err_read);

    if (killed) {
        CloseHandle(pi.hProcess);
        return false;
    }
    DWORD win_exit = 1;
    GetExitCodeProcess(pi.hProcess, &win_exit);
    CloseHandle(pi.hProcess);
    out_exit_code = static_cast<int>(win_exit);
    return true;
}
#endif

}

CommandResult cmd_exec_or_dlx(const RequestContext& ctx) {
    std::string tool_spec = ctx.req.get_string("tool", "");
    bool yes = ctx.req.get_bool("yes", false);
    bool is_tty = ctx.req.get_bool("is_tty", false);
    bool no_cache = ctx.req.get_bool("no_cache", false);
    bool should_execute = ctx.req.get_bool("execute", false);
    if (tool_spec.empty()) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Missing tool name");

    std::string tool_name = tool_spec;
    std::string tool_ver_req;
    auto at_pos = tool_spec.find('@');
    if (at_pos != std::string::npos) {
        tool_name = tool_spec.substr(0, at_pos);
        tool_ver_req = tool_spec.substr(at_pos + 1);
    }

    std::string tier = "remote";
    std::string entry_script;
    std::string tool_root;
    std::string resolved_version;
    std::string resource_pack;
    bool requires_editor = false;
    fs::path temp_ephemeral_dir;
    std::string pkg_spec = ctx.req.get_string("package", "");
    std::string explicit_pkg_name;
    std::string explicit_pkg_ver;
    if (!pkg_spec.empty()) {
        auto pkg_at = pkg_spec.find('@');
        if (pkg_at != std::string::npos) {
            explicit_pkg_name = pkg_spec.substr(0, pkg_at);
            explicit_pkg_ver = pkg_spec.substr(pkg_at + 1);
        } else {
            explicit_pkg_name = pkg_spec;
        }
        if (tool_ver_req.empty() && !explicit_pkg_ver.empty()) {
            tool_ver_req = explicit_pkg_ver;
        }
    }

    JsonValue manifest = JsonValue::object();
    bool has_manifest = false;
    std::string mraw;
    if (read_file_text(ctx.project_root / "godot.json", mraw)) {
        try { manifest = parse_json(mraw); has_manifest = true; } catch (...) {}
    }

    if (ctx.cmd == "exec") {
        fs::path install_root = ctx.project_root / "addons";
        if (has_manifest) {
            fs::path safe_root;
            std::string ir_err;
            if (resolve_install_root_safe(ctx.project_root, manifest, safe_root, ir_err)) {
                install_root = safe_root;
            }
        }
        std::error_code ec;
        if (fs::exists(install_root, ec) && fs::is_directory(install_root, ec)) {
            for (const auto& pkg_entry : fs::directory_iterator(install_root, ec)) {
                std::string praw;
                if (!read_file_text(pkg_entry.path() / "godot.json", praw)) continue;
                try {
                    JsonValue pm = parse_json(praw);
                    if (pm.contains("bin") && pm.at_or_null("bin").contains(tool_name)) {
                        std::string bin_rel = pm.at_or_null("bin").get_string(tool_name);
                        std::string berr;
                        if (!validate_safe_rel_path(bin_rel, berr)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Unsafe bin path for tool '" + tool_name + "': " + berr);
                        }
                        tier = "tier1_local";
                        tool_root = pkg_entry.path().string();
                        entry_script = (pkg_entry.path() / bin_rel).string();
                        resolved_version = pm.get_string("version");
                        requires_editor = pm.get_bool("requires_editor", false);
                        break;
                    }
                } catch (...) {}
            }
        }
    }

    fs::path cache_root = ctx.req.contains("cache_dir") && !ctx.req.get_string("cache_dir").empty()
        ? fs::path(ctx.req.get_string("cache_dir"))
        : (ctx.project_root / ".godot_pm" / "dlx_cache");
    fs::path fast_index_path = cache_root / "fast_index.tsv";
    constexpr int64_t kDlxTtlSeconds = 7 * 86400;

    if (tier == "remote" && !no_cache) {
        std::string index_raw;
        if (read_file_text(fast_index_path, index_raw)) {
            std::stringstream index_stream(index_raw);
            std::string index_line;
            auto now_epoch = static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
            auto req_rng = tool_ver_req.empty() ? std::optional<SemVerRange>() : SemVerRange::parse(tool_ver_req);
            SemVer best_cached_sv;
            bool have_cached = false;
            while (std::getline(index_stream, index_line)) {
                if (index_line.empty()) continue;
                std::vector<std::string> cols;
                std::stringstream line_stream(index_line);
                std::string cell;
                while (std::getline(line_stream, cell, '\t')) cols.push_back(cell);
                if (cols.size() < 6) continue;
                if (cols[0] != tool_name) continue;
                if (!explicit_pkg_name.empty() && cols.size() >= 7 && cols[6] != explicit_pkg_name) continue;
                auto cand_sv = SemVer::parse(cols[1]);
                if (!tool_ver_req.empty()) {
                    if (req_rng && cand_sv) {
                        if (!req_rng->matches(*cand_sv)) continue;
                    } else if (cols[1] != tool_ver_req) {
                        continue;
                    }
                }
                int64_t ts = 0;
                try { ts = std::stoll(cols[5]); } catch (...) { continue; }
                if (now_epoch - ts > kDlxTtlSeconds) continue;
                if (!is_path_within_dir(cols[2], cache_root) || !is_path_within_dir(cols[3], cache_root)) continue;
                std::error_code ec;
                if (fs::exists(cols[3], ec)) {
                    if (!have_cached || (cand_sv && *cand_sv > best_cached_sv)) {
                        have_cached = true;
                        if (cand_sv) best_cached_sv = *cand_sv;
                        tier = "tier2_cache";
                        resolved_version = cols[1];
                        tool_root = cols[2];
                        entry_script = cols[3];
                        requires_editor = (cols[4] == "1");
                    }
                }
            }
        }
    }

    if (tier == "remote" && has_manifest &&
        manifest.contains("registries") && manifest.at_or_null("registries").is_object() &&
        manifest.at_or_null("registries").contains("default")) {
        std::string reg_url = manifest.at_or_null("registries").get_string("default");
        if (ctx.offline && extract_scheme_lower(reg_url) != "file") {
            if (should_execute) {
                return CommandResult::fail(ctx.cmd, 4, "ERR_NETWORK_TIMEOUT",
                    "Offline mode enabled; cannot fetch remote tool from " + reg_url);
            }
        } else {
        GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
        std::string cache_dir_http = ctx.offline ? "" : (ctx.project_root / ".godot_pm" / "http_cache").string();
        std::map<std::string, std::string> hdrs = {{"Accept", "application/json"}};
        if (auto it = rc.registry_tokens.find("default"); it != rc.registry_tokens.end() && !it->second.empty()) {
            hdrs["Authorization"] = "Bearer " + it->second;
        }
        std::string reg_ca = rc.registry_ca_bundles.count("default") ? rc.registry_ca_bundles["default"] : "";
        auto idx_resp = http_get(reg_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, reg_ca, rc.max_retries, cache_dir_http);
        if (idx_resp.error.empty() && idx_resp.status_code == 200) {
            JsonValue idx_doc;
            bool idx_ok = false;
            try { idx_doc = parse_json(idx_resp.body); idx_ok = idx_doc.is_object(); } catch (...) {}
            if (idx_ok) {
                JsonValue matched_pkg_meta = JsonValue::object();
                std::string matched_pkg_name;
                if (idx_doc.get_string("layout") == "inline" &&
                    idx_doc.contains("package_details") && idx_doc.at_or_null("package_details").is_object()) {
                    for (const auto& [pname, pmeta] : idx_doc.at_or_null("package_details").as_object()) {
                        if (!is_valid_pkg_id(pname) || !pmeta.is_object()) continue;
                        bool matches = !explicit_pkg_name.empty() ? (pname == explicit_pkg_name) : (pname == tool_name);
                        if (!matches && explicit_pkg_name.empty() && pmeta.contains("versions") && pmeta.at_or_null("versions").is_object()) {
                            for (const auto& [_, vmeta] : pmeta.at_or_null("versions").as_object()) {
                                if (vmeta.is_object() && vmeta.contains("bin") && vmeta.at_or_null("bin").is_object() &&
                                    vmeta.at_or_null("bin").contains(tool_name)) {
                                    matches = true;
                                    break;
                                }
                            }
                        }
                        if (matches) {
                            matched_pkg_name = pname;
                            matched_pkg_meta = pmeta;
                            break;
                        }
                    }
                } else if (idx_doc.get_string("layout") == "sharded") {
                    std::string shard_pkg = !explicit_pkg_name.empty() ? explicit_pkg_name : tool_name;
                    std::string shard_url, shard_err;
                    std::string tmpl = idx_doc.get_string("packages_path_template", "packages/{name}.json");
                    if (resolve_registry_shard_url(reg_url, tmpl, shard_pkg, shard_url, shard_err)) {
                        auto shard_resp = http_get(shard_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, reg_ca, rc.max_retries, cache_dir_http);
                        if (shard_resp.error.empty() && shard_resp.status_code == 200) {
                            try {
                                JsonValue parsed_shard = parse_json(shard_resp.body);
                                if (parsed_shard.is_object()) {
                                    matched_pkg_meta = std::move(parsed_shard);
                                    matched_pkg_name = shard_pkg;
                                }
                            } catch (...) {}
                        }
                    }
                }
                if (!matched_pkg_name.empty() && is_valid_pkg_id(matched_pkg_name) &&
                    matched_pkg_meta.contains("versions") && matched_pkg_meta.at_or_null("versions").is_object()) {
                    auto rng = tool_ver_req.empty()
                        ? SemVerRange::parse("*")
                        : SemVerRange::parse(tool_ver_req);
                    std::string best_ver;
                    SemVer best_sv;
                    JsonValue best_vmeta;
                    bool found = false;
                    if (rng) {
                        for (const auto& [vstr, vmeta] : matched_pkg_meta.at_or_null("versions").as_object()) {
                            if (!vmeta.is_object() || vmeta.get_bool("yanked", false)) continue;
                            auto sv = SemVer::parse(vstr);
                            if (!sv || !rng->matches(*sv)) continue;
                            if (!found || *sv > best_sv) {
                                found = true; best_sv = *sv; best_ver = vstr; best_vmeta = vmeta;
                            }
                        }
                    }
                    if (found) {
                        if (!yes) {
                            if (!is_tty) {
                                return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                                    "Remote gdx execution requires interactive confirmation or --yes in non-TTY environment");
                            }
                            if (!prompt_interactive_confirm(matched_pkg_name, best_ver)) {
                                return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
                                    "User declined remote gdx execution for '" + matched_pkg_name + "@" + best_ver + "'");
                            }
                        }
                        std::string dl_url = best_vmeta.get_string("download_url");
                        if (is_remote_origin_url(reg_url, rc.mirrors) && is_file_url(dl_url)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Remote registry attempted local file:// gdx download for '" + matched_pkg_name + "'");
                        }
                        bool reg_m = false, dl_m = false;
                        std::string eff_reg = rewrite_mirror_url(reg_url, rc.mirrors, reg_m);
                        std::string eff_dl = rewrite_mirror_url(dl_url, rc.mirrors, dl_m);
                        if (extract_scheme_lower(eff_reg) == "https" && extract_scheme_lower(eff_dl) == "http") {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION",
                                "Refused HTTPS to HTTP downgrade for gdx archive '" + matched_pkg_name + "'");
                        }
                        std::map<std::string, std::string> dl_hdrs;
                        std::string dl_ca;
                        if (extract_scheme_lower(eff_dl) == extract_scheme_lower(eff_reg) &&
                            extract_host_port(eff_dl) == extract_host_port(eff_reg)) {
                            if (auto it = rc.registry_tokens.find("default"); it != rc.registry_tokens.end() && !it->second.empty()) {
                                dl_hdrs["Authorization"] = "Bearer " + it->second;
                            }
                            dl_ca = reg_ca;
                        }
                        std::string expected_sha = best_vmeta.get_string("archive_sha256");
                        std::error_code ec;
                        fs::path tmp_base = ctx.project_root / ".godot_pm" / "tmp";
                        fs::create_directories(tmp_base, ec);
                        fs::path zip_tmp = tmp_base / (matched_pkg_name + "-" + sanitize_gdx_ver_file(best_ver) + ".gdx.zip");
                        auto dl_resp = http_get(dl_url, dl_hdrs, zip_tmp.string(), rc.mirrors, rc.request_timeout_sec, dl_ca, rc.max_retries);
                        std::string http_ec, http_msg;
                        if (map_http_response_error(dl_resp, "gdx archive " + matched_pkg_name, http_ec, http_msg)) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 4, http_ec, http_msg);
                        }
                        if (!expected_sha.empty() && dl_resp.file_sha256 != expected_sha) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_HASH_MISMATCH", "gdx archive SHA-256 mismatch");
                        }
                        std::vector<ZipEntry> entries;
                        std::string zerr;
                        if (!read_and_audit_zip(zip_tmp.string(), entries, zerr)) {
                            fs::remove(zip_tmp, ec);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", zerr);
                        }
                        fs::remove(zip_tmp, ec);

                        std::string root_prefix;
                        if (best_vmeta.get_bool("strip_single_root", true) && !entries.empty()) {
                            std::vector<std::string> names;
                            names.reserve(entries.size());
                            for (const auto& entry : entries) names.push_back(entry.name);
                            root_prefix = detect_single_root_prefix(names);
                        }

                        fs::path store_root = resolve_store_dir(ctx.project_root, manifest, ctx.store_override);
                        std::string perm_err;
                        if (!is_store_permission_safe(store_root, perm_err)) {
                            return CommandResult::fail(ctx.cmd, 5, "ERR_STORE_PERMISSION_UNSAFE", perm_err);
                        }
                        ScopedFileLock store_lock;
                        std::string slerr;
                        if (!store_lock.lock(store_root / ".lock", slerr)) {
                            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", slerr);
                        }
                        std::string short_sha = dl_resp.file_sha256.size() >= 12 ? dl_resp.file_sha256.substr(0, 12) : "local";
                        fs::path target_dir;
                        if (no_cache) {
                            temp_ephemeral_dir = tmp_base / ("gdx_" + matched_pkg_name + "_" + std::to_string(next_tmp_seq()));
                            target_dir = temp_ephemeral_dir;
                        } else {
                            ensure_gdignore(cache_root);
                            target_dir = cache_root / (matched_pkg_name + "@" + sanitize_gdx_ver_file(best_ver) + "_" + short_sha);
                        }
                        std::string rerr;
                        safe_remove_path(target_dir, rerr);
                        fs::create_directories(target_dir, ec);
                        std::vector<std::string> exec_patterns;
                        if (best_vmeta.contains("executable_paths") && best_vmeta.at_or_null("executable_paths").is_array()) {
                            for (const auto& ep : best_vmeta.at_or_null("executable_paths").as_array()) {
                                if (ep.is_string()) exec_patterns.push_back(ep.as_string());
                            }
                        }
                        for (const auto& entry : entries) {
                            std::string rel = entry.name;
                            if (!root_prefix.empty() && rel.rfind(root_prefix, 0) == 0) {
                                rel = rel.substr(root_prefix.size());
                            }
                            if (rel.empty()) continue;
                            std::string blob_sha;
                            if (!cas_ingest_bytes(store_root, entry.data, blob_sha, rerr)) {
                                if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                            }
                            bool is_exec = false;
                            for (const auto& pat : exec_patterns) {
                                if (pat == rel || glob_match(pat, rel)) { is_exec = true; break; }
                            }
                            std::string used_method;
                            if (!materialize_blob(cas_blob_path(store_root, blob_sha), target_dir / rel, "auto", is_exec, used_method, rerr)) {
                                if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
                            }
                        }
                        std::string bin_rel;
                        if (best_vmeta.contains("bin") && best_vmeta.at_or_null("bin").is_object() &&
                            best_vmeta.at_or_null("bin").contains(tool_name)) {
                            bin_rel = best_vmeta.at_or_null("bin").get_string(tool_name);
                        } else {
                            std::string tool_manifest_raw;
                            if (read_file_text(target_dir / "godot.json", tool_manifest_raw)) {
                                try {
                                    JsonValue tm = parse_json(tool_manifest_raw);
                                    if (tm.contains("bin") && tm.at_or_null("bin").is_object() &&
                                        tm.at_or_null("bin").contains(tool_name)) {
                                        bin_rel = tm.at_or_null("bin").get_string(tool_name);
                                    }
                                    if (tm.contains("requires_editor")) requires_editor = tm.get_bool("requires_editor", false);
                                    if (tm.contains("resource_pack")) resource_pack = tm.get_string("resource_pack");
                                } catch (...) {}
                            }
                        }
                        if (best_vmeta.contains("requires_editor")) requires_editor = best_vmeta.get_bool("requires_editor", requires_editor);
                        if (best_vmeta.contains("resource_pack") && resource_pack.empty()) resource_pack = best_vmeta.get_string("resource_pack");
                        if (bin_rel.empty()) {
                            if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Package '" + matched_pkg_name + "' does not declare bin '" + tool_name + "'");
                        }
                        std::string berr;
                        if (!validate_safe_rel_path(bin_rel, berr, false)) {
                            if (!temp_ephemeral_dir.empty()) safe_remove_path(temp_ephemeral_dir, rerr);
                            return CommandResult::fail(ctx.cmd, 5, "ERR_ZIP_SECURITY_VIOLATION", "Unsafe bin path: " + berr);
                        }
                        tier = "tier3_remote";
                        resolved_version = best_ver;
                        tool_root = target_dir.string();
                        entry_script = (target_dir / bin_rel).string();
                        if (!no_cache) {
                            auto now_epoch = static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
                            update_fast_index_dedup(cache_root, fast_index_path, tool_name, matched_pkg_name, best_ver, tool_root, entry_script, requires_editor, now_epoch);
                        }
                    }
                }
            }
        }
        }
    }

    if (tier == "remote" && (ctx.cmd == "dlx" || should_execute) && !yes && !is_tty) {
        return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED",
            "Remote gdx execution requires interactive confirmation or --yes in non-TTY environment");
    }
    std::string godot_bin = ctx.req.get_string("godot_bin", "");
    if (godot_bin.empty()) {
        if (const char* gb = std::getenv("GDPM_GODOT_BIN"); gb && *gb) godot_bin = gb;
    }

    JsonValue d = JsonValue::object();
    d.as_object_mut()["tool"] = tool_spec;
    d.as_object_mut()["mode"] = ctx.cmd;
    d.as_object_mut()["tier"] = tier;
    d.as_object_mut()["tool_root"] = tool_root;
    d.as_object_mut()["entry_script"] = entry_script;
    d.as_object_mut()["version"] = resolved_version;
    d.as_object_mut()["requires_editor"] = requires_editor;
    if (!resource_pack.empty()) d.as_object_mut()["resource_pack"] = resource_pack;
    d.as_object_mut()["godot_bin"] = godot_bin;
    d.as_object_mut()["args"] = ctx.req.contains("args") ? ctx.req.at_or_null("args") : JsonValue::array();
    d.as_object_mut()["approved"] = true;

    if (should_execute) {
        if (entry_script.empty()) {
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS",
                "Tool '" + tool_spec + "' could not be resolved for execution");
        }
        if (godot_bin.empty()) {
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS",
                "Missing Godot executable; pass --godot-bin or set GDPM_GODOT_BIN");
        }
        if (requires_editor) {
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            return CommandResult::fail(ctx.cmd, 4, "ERR_UNSUPPORTED_OPERATION",
                "Tool requires the Godot editor; refusing forbidden --headless --editor --script invocation");
        }
#if !defined(__EMSCRIPTEN__)
        std::vector<std::string> argv_storage;
        argv_storage.push_back(godot_bin);
        argv_storage.push_back("--headless");
        argv_storage.push_back("--path");
        argv_storage.push_back(ctx.project_root.string());
        argv_storage.push_back("--script");
        argv_storage.push_back(entry_script);
        argv_storage.push_back("--");
        if (ctx.req.contains("args") && ctx.req.at_or_null("args").is_array()) {
            for (const auto& arg_item : ctx.req.at_or_null("args").as_array()) {
                if (arg_item.is_string()) argv_storage.push_back(arg_item.as_string());
            }
        }
        int tool_exit_code = 0;
        std::string tool_stdout;
        std::string tool_stderr;
        bool was_cancelled = false;
        std::string spawn_err;
        if (!spawn_and_capture(ctx, argv_storage, tool_root, tool_exit_code, tool_stdout, tool_stderr, was_cancelled, spawn_err)) {
            if (!temp_ephemeral_dir.empty()) {
                std::string cleanup_err;
                safe_remove_path(temp_ephemeral_dir, cleanup_err);
            }
            if (was_cancelled) {
                return CommandResult::fail(ctx.cmd, 130, "ERR_CANCELLED", "Tool execution cancelled");
            }
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", spawn_err);
        }
        d.as_object_mut()["executed"] = true;
        d.as_object_mut()["tool_exit_code"] = int64_t(tool_exit_code);
        d.as_object_mut()["tool_stdout"] = tool_stdout;
        d.as_object_mut()["tool_stderr"] = tool_stderr;
#else
        if (!temp_ephemeral_dir.empty()) {
            std::string cleanup_err;
            safe_remove_path(temp_ephemeral_dir, cleanup_err);
        }
        return CommandResult::fail(
            ctx.cmd, 4, "ERR_UNSUPPORTED_OPERATION",
            "Spawning external Godot binary is unsupported on this platform"
        );
#endif
    }

    if (!temp_ephemeral_dir.empty()) {
        std::string cleanup_err;
        safe_remove_path(temp_ephemeral_dir, cleanup_err);
        d.as_object_mut()["ephemeral_cleaned"] = true;
    }
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
