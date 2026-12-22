import ctypes
import json
import os
import platform
from pathlib import Path
from typing import Any, Dict, Optional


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

    def exec(self, command: str, **kwargs: Any) -> Dict[str, Any]:
        payload = {"command": command, "project": self.project, **kwargs}
        raw_req = json.dumps(payload).encode("utf-8")
        res = self._lib.gdpm_exec_command(self._ctx, raw_req, None, None)
        try:
            raw_json = ctypes.string_at(res.json_envelope, res.json_len).decode("utf-8")
            return json.loads(raw_json)
        finally:
            self._lib.gdpm_result_free(ctypes.byref(res))

    def init(self, **kwargs: Any) -> Dict[str, Any]:
        return self.exec("init", **kwargs)

    def validate(self, file: Optional[str] = None, schema: str = "godot") -> Dict[str, Any]:
        kw: Dict[str, Any] = {"schema": schema}
        if file:
            kw["file"] = file
        return self.exec("validate", **kw)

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
