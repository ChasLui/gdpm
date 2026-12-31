using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.Win32.SafeHandles;

namespace Gdpm.Bindings;

[StructLayout(LayoutKind.Sequential)]
internal struct GdpmNativeResult
{
    public int ExitCode;
    public IntPtr JsonEnvelope;
    public nuint JsonLen;
}

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate void GdpmNativeProgressCallback(IntPtr stage, ulong current, ulong total, IntPtr userData);

internal sealed class GdpmContextHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public GdpmContextHandle() : base(ownsHandle: true)
    {
    }

    protected override bool ReleaseHandle()
    {
        GdpmClient.DestroyNativeContext(handle);
        return true;
    }
}

public sealed class GdpmClient : IDisposable
{
    private readonly GdpmContextHandle _ctx;
    private readonly object _sync = new();
    private readonly object _execSync = new();
    private bool _disposed;

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern uint gdpm_abi_version();

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr gdpm_core_version();

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern GdpmContextHandle gdpm_ctx_create([MarshalAs(UnmanagedType.LPUTF8Str)] string configJson);

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern void gdpm_ctx_destroy(IntPtr ctx);

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern void gdpm_cancel(IntPtr ctx);

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern GdpmNativeResult gdpm_exec_command(
        IntPtr ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string reqJson,
        GdpmNativeProgressCallback? progressCb,
        IntPtr userData
    );

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern void gdpm_result_free(ref GdpmNativeResult res);

    internal static void DestroyNativeContext(IntPtr handle)
    {
        if (handle != IntPtr.Zero)
        {
            gdpm_ctx_destroy(handle);
        }
    }

    static GdpmClient()
    {
        try
        {
            NativeLibrary.SetDllImportResolver(typeof(GdpmClient).Assembly, (name, assembly, searchPath) =>
            {
                if (name != "gdpm_core")
                {
                    return IntPtr.Zero;
                }
                var envPath = Environment.GetEnvironmentVariable("GDPM_CORE_LIB");
                if (!string.IsNullOrEmpty(envPath) && NativeLibrary.TryLoad(envPath, out var envHandle))
                {
                    return envHandle;
                }
                string libName = RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                    ? "gdpm_core.dll"
                    : RuntimeInformation.IsOSPlatform(OSPlatform.OSX)
                        ? "libgdpm_core.dylib"
                        : "libgdpm_core.so";
                string candidate = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, libName));
                if (File.Exists(candidate) && NativeLibrary.TryLoad(candidate, out var localHandle))
                {
                    return localHandle;
                }
                return IntPtr.Zero;
            });
        }
        catch (InvalidOperationException)
        {
        }
    }

    public uint AbiVersion => gdpm_abi_version();

    public string CoreVersion => Marshal.PtrToStringUTF8(gdpm_core_version()) ?? string.Empty;

    public GdpmClient(string configJson = "{}")
    {
        if (configJson.Contains('\0'))
            throw new ArgumentException("NUL character forbidden in configJson", nameof(configJson));
        if (gdpm_abi_version() != 1)
            throw new InvalidOperationException("Unsupported gdpm ABI version");
        _ctx = gdpm_ctx_create(configJson);
        if (_ctx.IsInvalid)
            throw new InvalidOperationException("gdpm_ctx_create returned null");
    }

    public void Cancel()
    {
        bool added = false;
        lock (_sync)
        {
            if (_disposed)
                return;
            _ctx.DangerousAddRef(ref added);
        }
        try
        {
            gdpm_cancel(_ctx.DangerousGetHandle());
        }
        finally
        {
            if (added) _ctx.DangerousRelease();
        }
    }

    public (int ExitCode, string JsonEnvelope) ExecCommand(string reqJson, Action<string, ulong, ulong>? progressCallback = null)
    {
        if (reqJson.Contains('\0'))
            throw new ArgumentException("NUL character forbidden in reqJson", nameof(reqJson));
        lock (_execSync)
        {
            bool added = false;
            lock (_sync)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                _ctx.DangerousAddRef(ref added);
            }
            GdpmNativeProgressCallback? nativeCallback = null;
            if (progressCallback != null)
            {
                nativeCallback = (stagePtr, current, total, _) =>
                {
                    try
                    {
                        string stage = stagePtr != IntPtr.Zero ? Marshal.PtrToStringUTF8(stagePtr) ?? string.Empty : string.Empty;
                        progressCallback(stage, current, total);
                    }
                    catch
                    {
                    }
                };
            }
            try
            {
                var res = gdpm_exec_command(_ctx.DangerousGetHandle(), reqJson, nativeCallback, IntPtr.Zero);
                GC.KeepAlive(nativeCallback);
                try
                {
                    if (res.JsonEnvelope == IntPtr.Zero)
                    {
                        int exitCode = res.ExitCode != 0 ? res.ExitCode : 1;
                        var errEnv = JsonSerializer.Serialize(new Dictionary<string, object?>
                        {
                            ["schema_version"] = 1,
                            ["command"] = "unknown",
                            ["gdpm_version"] = CoreVersion,
                            ["ok"] = false,
                            ["exit_code"] = exitCode,
                            ["duration_ms"] = 0,
                            ["data"] = null,
                            ["warnings"] = Array.Empty<string>(),
                            ["error"] = new Dictionary<string, object?>
                            {
                                ["code"] = "ERR_FS_IO_FAILED",
                                ["message"] = "gdpm_exec_command returned null json_envelope",
                                ["context"] = new Dictionary<string, object?>(),
                                ["remediation"] = Array.Empty<object>(),
                            },
                        });
                        return (exitCode, errEnv);
                    }
                    string json = Marshal.PtrToStringUTF8(res.JsonEnvelope, checked((int)res.JsonLen)) ?? "{}";
                    return (res.ExitCode, json);
                }
                finally
                {
                    gdpm_result_free(ref res);
                }
            }
            finally
            {
                if (added) _ctx.DangerousRelease();
            }
        }
    }

    private (int ExitCode, string JsonEnvelope) ExecProjectCommand(
        string command,
        string project,
        Dictionary<string, object?>? extras = null,
        Action<string, ulong, ulong>? progressCallback = null
    )
    {
        var payload = new Dictionary<string, object?>
        {
            ["command"] = command,
            ["project"] = project,
        };
        if (extras != null)
        {
            foreach (var pair in extras)
                payload[pair.Key] = pair.Value;
        }
        return ExecCommand(JsonSerializer.Serialize(payload), progressCallback);
    }

    public (int ExitCode, string JsonEnvelope) Init(string project, string template = "game") =>
        ExecProjectCommand("init", project, new Dictionary<string, object?> { ["template"] = template });

    public (int ExitCode, string JsonEnvelope) Add(string project, string spec, bool dev = false) =>
        ExecProjectCommand("add", project, new Dictionary<string, object?> { ["spec"] = spec, ["dev"] = dev });

    public (int ExitCode, string JsonEnvelope) Remove(string project, string pkg, bool dryRun = false) =>
        ExecProjectCommand("remove", project, new Dictionary<string, object?> { ["pkg"] = pkg, ["dry_run"] = dryRun });

    public (int ExitCode, string JsonEnvelope) Update(string project, string[]? packages = null) =>
        ExecProjectCommand("update", project, packages == null ? null : new Dictionary<string, object?> { ["packages"] = packages });

    public (int ExitCode, string JsonEnvelope) Outdated(string project, int limit = 50, int cursor = 0) =>
        ExecProjectCommand("outdated", project, new Dictionary<string, object?> { ["limit"] = limit, ["cursor"] = cursor });

    public (int ExitCode, string JsonEnvelope) Search(string project, string query = "", int limit = 50, int cursor = 0) =>
        ExecProjectCommand("search", project, new Dictionary<string, object?> { ["query"] = query, ["limit"] = limit, ["cursor"] = cursor });

    public (int ExitCode, string JsonEnvelope) Override(string project, string pkg, string version = "", bool remove = false)
    {
        var extras = new Dictionary<string, object?> { ["pkg"] = pkg, ["remove"] = remove };
        if (!remove || !string.IsNullOrEmpty(version)) extras["version"] = version;
        return ExecProjectCommand("override", project, extras);
    }

    public (int ExitCode, string JsonEnvelope) Eject(string project, string pkg, bool dryRun = false) =>
        ExecProjectCommand("eject", project, new Dictionary<string, object?> { ["pkg"] = pkg, ["dry_run"] = dryRun });

    public (int ExitCode, string JsonEnvelope) ExportPrepare(string project, bool dereference = false, bool checkOnly = false, string platform = "") =>
        ExecProjectCommand("export_prepare", project, new Dictionary<string, object?> { ["dereference"] = dereference, ["check_only"] = checkOnly, ["platform"] = platform });

    public (int ExitCode, string JsonEnvelope) List(string project) => ExecProjectCommand("list", project);

    public (int ExitCode, string JsonEnvelope) Inspect(string project) => ExecProjectCommand("inspect", project);

    public (int ExitCode, string JsonEnvelope) Plan(string project) => ExecProjectCommand("plan", project);

    public (int ExitCode, string JsonEnvelope) Install(string project, Action<string, ulong, ulong>? progressCallback = null) =>
        ExecProjectCommand("install", project, null, progressCallback);

    public (int ExitCode, string JsonEnvelope) CiInstall(string project, Action<string, ulong, ulong>? progressCallback = null) =>
        ExecProjectCommand("ci-install", project, null, progressCallback);

    public (int ExitCode, string JsonEnvelope) Validate(string project, string file) =>
        ExecProjectCommand("validate", project, new Dictionary<string, object?> { ["file"] = file });

    public (int ExitCode, string JsonEnvelope) ValidateMany(string project, string[] files, string schema = "")
    {
        var extras = new Dictionary<string, object?> { ["files"] = files };
        if (!string.IsNullOrEmpty(schema)) extras["schema"] = schema;
        return ExecProjectCommand("validate", project, extras);
    }

    public (int ExitCode, string JsonEnvelope) StoreStatus(string project, string? storeDir = null) =>
        ExecProjectCommand("store_status", project, string.IsNullOrEmpty(storeDir) ? null : new Dictionary<string, object?> { ["store_dir"] = storeDir });

    public (int ExitCode, string JsonEnvelope) StoreVerify(string project, string? storeDir = null, bool fast = false, bool quarantine = false, bool repair = false, Action<string, ulong, ulong>? progressCallback = null)
    {
        var extras = new Dictionary<string, object?> { ["fast"] = fast, ["quarantine"] = quarantine, ["repair"] = repair };
        if (!string.IsNullOrEmpty(storeDir)) extras["store_dir"] = storeDir;
        return ExecProjectCommand("store_verify", project, extras, progressCallback);
    }

    public (int ExitCode, string JsonEnvelope) StorePrune(string project, string? storeDir = null, bool dryRun = true, int maxAgeDays = 14, bool force = false)
    {
        var extras = new Dictionary<string, object?> { ["dry_run"] = dryRun, ["max_age_days"] = maxAgeDays, ["force"] = force };
        if (!string.IsNullOrEmpty(storeDir)) extras["store_dir"] = storeDir;
        return ExecProjectCommand("store_prune", project, extras);
    }

    public (int ExitCode, string JsonEnvelope) Pack(string project, string outDir = "", bool strict = false, bool dryRun = false)
    {
        var extras = new Dictionary<string, object?> { ["strict"] = strict, ["dry_run"] = dryRun };
        if (!string.IsNullOrEmpty(outDir)) extras["out"] = outDir;
        return ExecProjectCommand("pack", project, extras);
    }

    public (int ExitCode, string JsonEnvelope) Schema(string target = "godot", string format = "jsonschema", string outPath = "")
    {
        var extras = new Dictionary<string, object?> { ["target"] = target, ["format"] = format };
        if (!string.IsNullOrEmpty(outPath)) extras["out"] = outPath;
        return ExecProjectCommand("schema", ".", extras);
    }

    public (int ExitCode, string JsonEnvelope) Dlx(string project, string tool, bool yes = false) =>
        ExecProjectCommand("dlx", project, new Dictionary<string, object?> { ["tool"] = tool, ["yes"] = yes });

    public (int ExitCode, string JsonEnvelope) ExecTool(string project, string tool) =>
        ExecProjectCommand("exec", project, new Dictionary<string, object?> { ["tool"] = tool });

    public void Dispose()
    {
        lock (_sync)
        {
            if (!_disposed)
            {
                _disposed = true;
                _ctx.Dispose();
            }
        }
    }
}
