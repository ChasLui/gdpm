import ctypes
import json
import os
import platform
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

ProgressCallback = Callable[[str, int, int], None]
_CProgressFn = ctypes.CFUNCTYPE(None, ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_void_p)


class _GdpmResult(ctypes.Structure):
    _fields_ = [
        ("exit_code", ctypes.c_int32),
        ("json_envelope", ctypes.c_void_p),
        ("json_len", ctypes.c_size_t),
    ]


def _default_lib_path() -> Path:
    env_p = os.environ.get("GDPM_CORE_LIB")
    if env_p:
        return Path(env_p)
    repo_root = Path(__file__).resolve().parents[3]
    sys_name = platform.system()
    if sys_name == "Darwin":
        name = "libgdpm_core.dylib"
    elif sys_name == "Windows":
        name = "gdpm_core.dll"
    else:
        name = "libgdpm_core.so"
    return repo_root / "build" / name


class GdpmClient:
    """Thin Python ctypes/FFI binding over libgdpm_core (gdpm_c_api.h)."""

    def __init__(self, project: str = ".", lib_path: Optional[str] = None, config: Optional[Dict[str, Any]] = None):
        lp = Path(lib_path) if lib_path else _default_lib_path()
        self._lib = ctypes.CDLL(str(lp))
        self._lib.gdpm_abi_version.restype = ctypes.c_uint32
        self._lib.gdpm_core_version.restype = ctypes.c_char_p
        self._lib.gdpm_ctx_create.argtypes = [ctypes.c_char_p]
        self._lib.gdpm_ctx_create.restype = ctypes.c_void_p
        self._lib.gdpm_ctx_destroy.argtypes = [ctypes.c_void_p]
        self._lib.gdpm_cancel.argtypes = [ctypes.c_void_p]
        self._lib.gdpm_exec_command.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_void_p]
        self._lib.gdpm_exec_command.restype = _GdpmResult
        self._lib.gdpm_result_free.argtypes = [ctypes.POINTER(_GdpmResult)]

        if self._lib.gdpm_abi_version() != 1:
            raise RuntimeError(f"Unsupported gdpm ABI version: {self._lib.gdpm_abi_version()}")

        self.project = str(project)
        cfg_bytes = json.dumps(config or {}).encode("utf-8")
        self._ctx = self._lib.gdpm_ctx_create(cfg_bytes)

    def close(self) -> None:
        if getattr(self, "_ctx", None):
            self._lib.gdpm_ctx_destroy(self._ctx)
            self._ctx = None

    def __enter__(self) -> "GdpmClient":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()

    @property
    def abi_version(self) -> int:
        return int(self._lib.gdpm_abi_version())

    @property
    def core_version(self) -> str:
        return self._lib.gdpm_core_version().decode("utf-8")

    def cancel(self) -> None:
        if getattr(self, "_ctx", None):
            self._lib.gdpm_cancel(self._ctx)

    def exec(self, command: str, progress_cb: Optional[ProgressCallback] = None, **kwargs: Any) -> Dict[str, Any]:
        payload = {"command": command, "project": self.project, **kwargs}
        raw_req = json.dumps(payload).encode("utf-8")
        c_cb: Any = None
        if progress_cb is not None:
            def _trampoline(stage_ptr: bytes, current: int, total: int, _ud: Any) -> None:
                stage_text = stage_ptr.decode("utf-8", errors="replace") if stage_ptr else ""
                progress_cb(stage_text, int(current), int(total))
            c_cb = _CProgressFn(_trampoline)
        res = self._lib.gdpm_exec_command(self._ctx, raw_req, c_cb, None)
        try:
            raw_json = ctypes.string_at(res.json_envelope, res.json_len).decode("utf-8")
            return json.loads(raw_json)
        finally:
            self._lib.gdpm_result_free(ctypes.byref(res))

    def init(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("init", **kwargs)

    def validate(self, file: Optional[str] = None, schema: str = "") -> Dict[str, Any]:
        kw: Dict[str, Any] = {}
        if schema:
            kw["schema"] = schema
        if file:
            kw["file"] = file
        return self.exec("validate", **kw)

    def validate_many(self, files: List[str], schema: str = "") -> Dict[str, Any]:
        kw: Dict[str, Any] = {"files": list(files)}
        if schema:
            kw["schema"] = schema
        return self.exec("validate", **kw)

    def dlx(self, tool: str, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("dlx", tool=tool, **kwargs)

    def exec_tool(self, tool: str, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("exec", tool=tool, **kwargs)

    def plan(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("plan", **kwargs)

    def install(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("install", **kwargs)

    def ci_install(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("ci-install", **kwargs)

    def store_status(self, store_dir: Optional[str] = None) -> Dict[str, Any]:
        kw: Dict[str, Any] = {}
        if store_dir:
            kw["store_dir"] = store_dir
        return self.exec("store_status", **kw)

    def list(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("list", **kwargs)

    def inspect(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("inspect", **kwargs)

    def search(self, query: str = "", limit: int = 50, cursor: int = 0, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("search", query=query, limit=limit, cursor=cursor, **kwargs)

    def outdated(self, limit: int = 50, cursor: int = 0, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("outdated", limit=limit, cursor=cursor, **kwargs)

    def add(self, spec: str, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("add", spec=spec, **kwargs)

    def remove(self, pkg: str, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("remove", pkg=pkg, **kwargs)

    def update(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("update", **kwargs)

    def override(self, pkg: str, version: str = "", remove: bool = False, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("override", pkg=pkg, version=version, remove=remove, **kwargs)

    def eject(self, pkg: str, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("eject", pkg=pkg, **kwargs)

    def export_prepare(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("export_prepare", **kwargs)

    def store_verify(self, store_dir: Optional[str] = None, fast: bool = False) -> Dict[str, Any]:
        kw: Dict[str, Any] = {"fast": fast}
        if store_dir:
            kw["store_dir"] = store_dir
        return self.exec("store_verify", **kw)

    def store_prune(self, store_dir: Optional[str] = None, dry_run: bool = True, max_age_days: int = 14, force: bool = False) -> Dict[str, Any]:
        kw: Dict[str, Any] = {"dry_run": dry_run, "max_age_days": max_age_days, "force": force}
        if store_dir:
            kw["store_dir"] = store_dir
        return self.exec("store_prune", **kw)

    def pack(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("pack", **kwargs)

    def schema(self, target: str = "godot", fmt: str = "jsonschema", out: str = "") -> Dict[str, Any]:
        kw: Dict[str, Any] = {"target": target, "format": fmt}
        if out:
            kw["out"] = out
        return self.exec("schema", **kw)

    def plan_and_apply(
        self,
        allow_tool_scripts: bool = False,
        allow_editor_plugins: bool = False,
        allow_gdextensions: bool = False,
        allow_executables: bool = False,
        **kwargs: Any,
    ) -> Dict[str, Any]:
        plan_res = self.plan(**kwargs)
        if not plan_res.get("ok"):
            return plan_res
        plan_data = plan_res["data"]
        risk_summary = plan_data.get("risk_summary", {})
        blocked_risks: Dict[str, Any] = {}
        if not allow_tool_scripts and risk_summary.get("tool_scripts"):
            blocked_risks["tool_scripts"] = risk_summary["tool_scripts"]
        if not allow_editor_plugins and risk_summary.get("editor_plugins"):
            blocked_risks["editor_plugins"] = risk_summary["editor_plugins"]
        if not allow_gdextensions and risk_summary.get("gdextensions"):
            blocked_risks["gdextensions"] = risk_summary["gdextensions"]
        if not allow_executables and risk_summary.get("executable_paths"):
            blocked_risks["executable_paths"] = risk_summary["executable_paths"]
        if blocked_risks:
            return {
                "schema_version": 1,
                "command": "plan_and_apply",
                "gdpm_version": self.core_version,
                "ok": False,
                "exit_code": 5,
                "duration_ms": plan_res.get("duration_ms", 0),
                "data": None,
                "warnings": plan_res.get("warnings", []),
                "error": {
                    "code": "ERR_USER_REJECTED",
                    "message": "Plan contains unapproved risk files; review risk_summary before applying.",
                    "context": {
                        "plan_hash": plan_data.get("plan_hash"),
                        "blocked_risks": blocked_risks,
                    },
                    "remediation": [
                        {
                            "action": "review_risk_summary",
                            "description": "Inspect blocked_risks and explicitly allow the approved risk categories.",
                            "safe_auto": False,
                        }
                    ],
                },
            }
        install_res = self.install(**kwargs)
        if not install_res.get("ok"):
            return install_res
        return {
            "schema_version": 1,
            "command": "plan_and_apply",
            "gdpm_version": self.core_version,
            "ok": True,
            "exit_code": 0,
            "duration_ms": plan_res.get("duration_ms", 0) + install_res.get("duration_ms", 0),
            "data": {
                "plan_hash": plan_data.get("plan_hash"),
                "operations": plan_data.get("operations", []),
                "install": install_res.get("data"),
            },
            "warnings": list(plan_res.get("warnings", [])) + list(install_res.get("warnings", [])),
            "error": None,
        }
