using System.Runtime.InteropServices;
using System.Text.Json;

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

public sealed class GdpmClient : IDisposable
{
    private IntPtr _ctx;
    private bool _disposed;

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern uint gdpm_abi_version();

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr gdpm_core_version();

    [DllImport("gdpm_core", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr gdpm_ctx_create([MarshalAs(UnmanagedType.LPUTF8Str)] string configJson);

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

    static GdpmClient()
    {
        NativeLibrary.SetDllImportResolver(typeof(GdpmClient).Assembly, (name, assembly, searchPath) =>
        {
            if (name == "gdpm_core")
            {
                var envPath = Environment.GetEnvironmentVariable("GDPM_CORE_LIB");
                if (!string.IsNullOrEmpty(envPath) && NativeLibrary.TryLoad(envPath, out var h))
                    return h;
            }
            return IntPtr.Zero;
        });
    }

    public uint AbiVersion => gdpm_abi_version();

    public string CoreVersion => Marshal.PtrToStringUTF8(gdpm_core_version()) ?? string.Empty;

    public GdpmClient(string configJson = "{}")
    {
        if (gdpm_abi_version() != 1)
            throw new InvalidOperationException("Unsupported gdpm ABI version");
        _ctx = gdpm_ctx_create(configJson);
    }

    public void Cancel()
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        if (_ctx != IntPtr.Zero)
            gdpm_cancel(_ctx);
    }

    public (int ExitCode, string JsonEnvelope) ExecCommand(string reqJson, Action<string, ulong, ulong>? progressCallback = null)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        GdpmNativeProgressCallback? nativeCallback = null;
        if (progressCallback != null)
        {
            nativeCallback = (stagePtr, current, total, _) =>
            {
                string stage = stagePtr != IntPtr.Zero ? Marshal.PtrToStringUTF8(stagePtr) ?? string.Empty : string.Empty;
                progressCallback(stage, current, total);
            };
        }
        var res = gdpm_exec_command(_ctx, reqJson, nativeCallback, IntPtr.Zero);
        GC.KeepAlive(nativeCallback);
        try
        {
            string json = res.JsonEnvelope != IntPtr.Zero
                ? Marshal.PtrToStringUTF8(res.JsonEnvelope, (int)res.JsonLen) ?? "{}"
                : "{}";
            return (res.ExitCode, json);
        }
        finally
        {
            gdpm_result_free(ref res);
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

    public (int ExitCode, string JsonEnvelope) Override(string project, string pkg, string version = "", bool remove = false) =>
        ExecProjectCommand("override", project, new Dictionary<string, object?> { ["pkg"] = pkg, ["version"] = version, ["remove"] = remove });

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

    public (int ExitCode, string JsonEnvelope) StoreStatus(string project, string storeDir) =>
        ExecProjectCommand("store_status", project, new Dictionary<string, object?> { ["store_dir"] = storeDir });

    public (int ExitCode, string JsonEnvelope) StoreVerify(string project, string storeDir, bool fast = false, bool quarantine = false, bool repair = false) =>
        ExecProjectCommand("store_verify", project, new Dictionary<string, object?> { ["store_dir"] = storeDir, ["fast"] = fast, ["quarantine"] = quarantine, ["repair"] = repair });

    public (int ExitCode, string JsonEnvelope) StorePrune(string project, string storeDir, bool dryRun = true, int maxAgeDays = 14, bool force = false) =>
        ExecProjectCommand("store_prune", project, new Dictionary<string, object?> { ["store_dir"] = storeDir, ["dry_run"] = dryRun, ["max_age_days"] = maxAgeDays, ["force"] = force });

    public (int ExitCode, string JsonEnvelope) Pack(string project, string outDir = "", bool strict = false, bool dryRun = false) =>
        ExecProjectCommand("pack", project, new Dictionary<string, object?> { ["out"] = outDir, ["strict"] = strict, ["dry_run"] = dryRun });

    public (int ExitCode, string JsonEnvelope) Schema(string target = "godot", string format = "jsonschema", string outPath = "") =>
        ExecProjectCommand("schema", ".", new Dictionary<string, object?> { ["target"] = target, ["format"] = format, ["out"] = outPath });

    public (int ExitCode, string JsonEnvelope) Dlx(string project, string tool, bool yes = false) =>
        ExecProjectCommand("dlx", project, new Dictionary<string, object?> { ["tool"] = tool, ["yes"] = yes });

    public (int ExitCode, string JsonEnvelope) ExecTool(string project, string tool) =>
        ExecProjectCommand("exec", project, new Dictionary<string, object?> { ["tool"] = tool });

    public void Dispose()
    {
        if (!_disposed)
        {
            if (_ctx != IntPtr.Zero)
            {
                gdpm_ctx_destroy(_ctx);
                _ctx = IntPtr.Zero;
            }
            _disposed = true;
        }
        GC.SuppressFinalize(this);
    }
}
