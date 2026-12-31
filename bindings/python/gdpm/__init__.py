import ctypes
import ctypes.util
import json
import os
import platform
import threading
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
    sys_name = platform.system()
    if sys_name == "Darwin":
        name = "libgdpm_core.dylib"
    elif sys_name == "Windows":
        name = "gdpm_core.dll"
    else:
        name = "libgdpm_core.so"
    here = Path(__file__).resolve()
    pkg_local = here.parent / name
    if pkg_local.is_file():
        return pkg_local
    if len(here.parents) > 3:
        repo_build = here.parents[3] / "build" / name
        if repo_build.is_file():
            return repo_build
        found = ctypes.util.find_library("gdpm_core")
        if found:
            return Path(found)
        return repo_build
    found = ctypes.util.find_library("gdpm_core")
    if found:
        return Path(found)
    return pkg_local


class GdpmClient:
    def __init__(self, project: str = ".", lib_path: Optional[str] = None, config: Optional[Dict[str, Any]] = None):
        lp = Path(lib_path) if lib_path else _default_lib_path()
        if os.name == "nt" and hasattr(os, "add_dll_directory") and lp.parent.is_dir():
            with os.add_dll_directory(str(lp.parent)):
                self._lib = ctypes.CDLL(str(lp))
        else:
            self._lib = ctypes.CDLL(str(lp))
        self._lib.gdpm_abi_version.argtypes = []
        self._lib.gdpm_abi_version.restype = ctypes.c_uint32
        self._lib.gdpm_core_version.argtypes = []
        self._lib.gdpm_core_version.restype = ctypes.c_char_p
        self._lib.gdpm_ctx_create.argtypes = [ctypes.c_char_p]
        self._lib.gdpm_ctx_create.restype = ctypes.c_void_p
        self._lib.gdpm_ctx_destroy.argtypes = [ctypes.c_void_p]
        self._lib.gdpm_ctx_destroy.restype = None
        self._lib.gdpm_cancel.argtypes = [ctypes.c_void_p]
        self._lib.gdpm_cancel.restype = None
        self._lib.gdpm_exec_command.argtypes = [ctypes.c_void_p, ctypes.c_char_p, _CProgressFn, ctypes.c_void_p]
        self._lib.gdpm_exec_command.restype = _GdpmResult
        self._lib.gdpm_result_free.argtypes = [ctypes.POINTER(_GdpmResult)]
        self._lib.gdpm_result_free.restype = None

        abi_ver = int(self._lib.gdpm_abi_version())
        if abi_ver != 1:
            raise RuntimeError(f"Unsupported gdpm ABI version: {abi_ver}")

        self._state_lock = threading.Lock()
        self._exec_lock = threading.Lock()
        self._done_cond = threading.Condition(self._state_lock)
        self._in_flight = 0
        self._closing = False
        self.project = str(project)
        cfg_bytes = json.dumps(config or {}).encode("utf-8")
        if b"\x00" in cfg_bytes:
            raise ValueError("NUL byte forbidden in config JSON")
        ctx = self._lib.gdpm_ctx_create(cfg_bytes)
        if not ctx:
            raise RuntimeError("gdpm_ctx_create returned NULL")
        self._ctx: Optional[int] = int(ctx)

    def close(self) -> None:
        state_lock = getattr(self, "_state_lock", None)
        if state_lock is None:
            return
        with state_lock:
            self._closing = True
            ctx = getattr(self, "_ctx", None)
            if ctx and self._in_flight > 0:
                self._lib.gdpm_cancel(ctx)
            while self._in_flight > 0:
                self._done_cond.wait()
            ctx = getattr(self, "_ctx", None)
            if ctx:
                self._ctx = None
                self._lib.gdpm_ctx_destroy(ctx)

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
        raw = self._lib.gdpm_core_version()
        return raw.decode("utf-8") if raw else ""

    def cancel(self) -> None:
        with self._state_lock:
            if self._ctx and not self._closing:
                self._lib.gdpm_cancel(self._ctx)

    def exec(self, command: str, progress_cb: Optional[ProgressCallback] = None, **kwargs: Any) -> Dict[str, Any]:
        payload = dict(kwargs)
        payload["project"] = payload.get("project", self.project)
        payload["command"] = command
        raw_req = json.dumps(payload).encode("utf-8")
        if b"\x00" in raw_req:
            raise ValueError("NUL byte forbidden in request JSON")
        if progress_cb is not None:
            def _trampoline(stage_ptr: bytes, current: int, total: int, _ud: Any) -> None:
                try:
                    stage_text = stage_ptr.decode("utf-8", errors="replace") if stage_ptr else ""
                    progress_cb(stage_text, int(current), int(total))
                except Exception:
                    return
            c_cb = _CProgressFn(_trampoline)
        else:
            c_cb = _CProgressFn(0)
        with self._exec_lock:
            with self._state_lock:
                if self._closing or not self._ctx:
                    raise RuntimeError("GdpmClient is closed")
                ctx = self._ctx
                self._in_flight += 1
            try:
                res = self._lib.gdpm_exec_command(ctx, raw_req, c_cb, None)
                try:
                    if not res.json_envelope:
                        raise RuntimeError("gdpm_exec_command returned NULL json_envelope")
                    raw_json = ctypes.string_at(res.json_envelope, res.json_len).decode("utf-8")
                    return json.loads(raw_json)
                finally:
                    self._lib.gdpm_result_free(ctypes.byref(res))
            finally:
                with self._state_lock:
                    self._in_flight -= 1
                    if self._in_flight == 0:
                        self._done_cond.notify_all()

    def init(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("init", **kwargs)

    def validate(self, file: Optional[str] = None, schema: str = "", **kwargs: Any) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
        if schema:
            kw["schema"] = schema
        if file:
            kw["file"] = file
        return self.exec("validate", **kw)

    def validate_many(self, files: List[str], schema: str = "", **kwargs: Any) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
        kw["files"] = list(files)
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

    def store_status(self, store_dir: Optional[str] = None, **kwargs: Any) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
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

    def store_verify(
        self,
        store_dir: Optional[str] = None,
        fast: bool = False,
        quarantine: bool = False,
        repair: bool = False,
        progress_cb: Optional[ProgressCallback] = None,
        **kwargs: Any,
    ) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
        kw.update({"fast": fast, "quarantine": quarantine, "repair": repair})
        if store_dir:
            kw["store_dir"] = store_dir
        return self.exec("store_verify", progress_cb=progress_cb, **kw)

    def store_prune(
        self,
        store_dir: Optional[str] = None,
        dry_run: bool = True,
        max_age_days: int = 14,
        force: bool = False,
        **kwargs: Any,
    ) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
        kw.update({"dry_run": dry_run, "max_age_days": max_age_days, "force": force})
        if store_dir:
            kw["store_dir"] = store_dir
        return self.exec("store_prune", **kw)

    def pack(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("pack", **kwargs)

    def schema(self, target: str = "godot", fmt: str = "jsonschema", out: str = "", **kwargs: Any) -> Dict[str, Any]:
        kw: Dict[str, Any] = dict(kwargs)
        kw.update({"target": target, "format": fmt})
        if out:
            kw["out"] = out
        return self.exec("schema", **kw)

    def plan_and_apply(
        self,
        allow_tool_scripts: bool = False,
        allow_editor_plugins: bool = False,
        allow_gdextensions: bool = False,
        allow_executables: bool = False,
        allow_requires_editor: bool = False,
        **kwargs: Any,
    ) -> Dict[str, Any]:
        plan_kwargs = {k: v for k, v in kwargs.items() if k != "fields"}
        plan_res = self.plan(**plan_kwargs)
        if not plan_res.get("ok"):
            return plan_res
        plan_data = plan_res.get("data") or {}
        plan_hash = plan_data.get("plan_hash")
        if not isinstance(plan_hash, str) or not plan_hash:
            return {
                "schema_version": 1,
                "command": "plan_and_apply",
                "gdpm_version": self.core_version,
                "ok": False,
                "exit_code": 7,
                "duration_ms": plan_res.get("duration_ms", 0),
                "data": None,
                "warnings": plan_res.get("warnings", []),
                "error": {
                    "code": "ERR_LOCKFILE_DRIFT",
                    "message": "Plan response missing plan_hash.",
                    "context": {},
                    "remediation": [],
                },
            }
        risk_summary = plan_data.get("risk_summary") or {}
        blocked_risks: Dict[str, Any] = {}
        if not allow_tool_scripts and risk_summary.get("tool_scripts"):
            blocked_risks["tool_scripts"] = risk_summary["tool_scripts"]
        if not allow_editor_plugins and risk_summary.get("editor_plugins"):
            blocked_risks["editor_plugins"] = risk_summary["editor_plugins"]
        if not allow_gdextensions and risk_summary.get("gdextensions"):
            blocked_risks["gdextensions"] = risk_summary["gdextensions"]
        if not allow_executables and risk_summary.get("executable_paths"):
            blocked_risks["executable_paths"] = risk_summary["executable_paths"]
        if not allow_requires_editor and risk_summary.get("requires_editor"):
            blocked_risks["requires_editor"] = True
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
        mode = str(kwargs.get("mode", "install"))
        apply_kwargs = {k: v for k, v in kwargs.items() if k not in ("mode", "dry_run", "fields")}
        if mode == "install":
            apply_kwargs["expected_plan_hash"] = plan_hash
            apply_res = self.install(**apply_kwargs)
        elif mode == "update":
            apply_kwargs["expected_plan_hash"] = plan_hash
            apply_res = self.update(**apply_kwargs)
        elif mode == "remove":
            recheck_res = self.plan(**plan_kwargs)
            if not recheck_res.get("ok"):
                return recheck_res
            recheck_hash = (recheck_res.get("data") or {}).get("plan_hash")
            if recheck_hash != plan_hash:
                return {
                    "schema_version": 1,
                    "command": "plan_and_apply",
                    "gdpm_version": self.core_version,
                    "ok": False,
                    "exit_code": 7,
                    "duration_ms": plan_res.get("duration_ms", 0) + recheck_res.get("duration_ms", 0),
                    "data": None,
                    "warnings": list(plan_res.get("warnings", [])) + list(recheck_res.get("warnings", [])),
                    "error": {
                        "code": "ERR_LOCKFILE_DRIFT",
                        "message": "State drifted between plan and remove; re-run plan_and_apply.",
                        "context": {"expected_plan_hash": plan_hash, "actual_plan_hash": recheck_hash},
                        "remediation": [],
                    },
                }
            apply_res = self.remove(**apply_kwargs)
        else:
            raise ValueError(f"Unsupported plan_and_apply mode: {mode}")
        if not apply_res.get("ok"):
            return apply_res
        return {
            "schema_version": 1,
            "command": "plan_and_apply",
            "gdpm_version": self.core_version,
            "ok": True,
            "exit_code": 0,
            "duration_ms": plan_res.get("duration_ms", 0) + apply_res.get("duration_ms", 0),
            "data": {
                "plan_hash": plan_data.get("plan_hash"),
                "operations": plan_data.get("operations", []),
                "install": apply_res.get("data"),
            },
            "warnings": list(plan_res.get("warnings", [])) + list(apply_res.get("warnings", [])),
            "error": None,
        }
