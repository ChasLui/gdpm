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
        IntPtr progressCb,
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

    public (int ExitCode, string JsonEnvelope) ExecCommand(string reqJson)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        var res = gdpm_exec_command(_ctx, reqJson, IntPtr.Zero, IntPtr.Zero);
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

    private (int ExitCode, string JsonEnvelope) ExecProjectCommand(string command, string project, Dictionary<string, object?>? extras = null)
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
        return ExecCommand(JsonSerializer.Serialize(payload));
    }

    public (int ExitCode, string JsonEnvelope) List(string project) => ExecProjectCommand("list", project);

    public (int ExitCode, string JsonEnvelope) Inspect(string project) => ExecProjectCommand("inspect", project);

    public (int ExitCode, string JsonEnvelope) Plan(string project) => ExecProjectCommand("plan", project);

    public (int ExitCode, string JsonEnvelope) Install(string project) => ExecProjectCommand("install", project);

    public (int ExitCode, string JsonEnvelope) CiInstall(string project) => ExecProjectCommand("ci-install", project);

    public (int ExitCode, string JsonEnvelope) Validate(string project, string file) =>
        ExecProjectCommand("validate", project, new Dictionary<string, object?> { ["file"] = file });

    public (int ExitCode, string JsonEnvelope) StoreStatus(string project, string storeDir) =>
        ExecProjectCommand("store_status", project, new Dictionary<string, object?> { ["store_dir"] = storeDir });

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
