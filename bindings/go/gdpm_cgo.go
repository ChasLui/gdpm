//go:build cgo

package gdpm

/*
#cgo CFLAGS: -I${SRCDIR}/../../core_cpp/include
#cgo LDFLAGS: -L${SRCDIR}/../../build -lgdpm_core
#cgo !windows LDFLAGS: -Wl,-rpath,${SRCDIR}/../../build
#include <stdlib.h>
#include "gdpm_c_api.h"
*/
import "C"
import (
	"context"
	"encoding/json"
	"fmt"
	"math"
	"strings"
	"sync"
	"sync/atomic"
	"unsafe"
)

type Client struct {
	mu     sync.Mutex
	ctx    *C.gdpm_ctx_t
	closed bool
}

func AbiVersion() uint32 {
	return uint32(C.gdpm_abi_version())
}

func CoreVersion() string {
	ptr := C.gdpm_core_version()
	if ptr == nil {
		return ""
	}
	return C.GoString(ptr)
}

func defaultRemediation(errCode string) []map[string]any {
	switch errCode {
	case "ERR_CANCELLED":
		return []map[string]any{{"action": "retry_if_needed", "description": "Operation was cancelled before completion; re-run safely when ready.", "safe_auto": false}}
	case "ERR_INVALID_ARGS":
		return []map[string]any{{"action": "fix_cli_args", "description": "Check command flags, positional arguments, and integer bounds.", "command": "gdpm --help", "safe_auto": false}}
	case "ERR_FS_IO_FAILED":
		return []map[string]any{{"action": "check_filesystem_state", "description": "Check disk space, file permissions, and lock ownership, then retry.", "command": "gdpm store status --json", "safe_auto": false}}
	default:
		return []map[string]any{}
	}
}

func extractCommandName(reqJSON string) string {
	var parsed map[string]any
	if err := json.Unmarshal([]byte(reqJSON), &parsed); err == nil {
		if cmd, ok := parsed["command"].(string); ok && cmd != "" {
			return cmd
		}
	}
	return "unknown"
}

func makeErrorEnvelope(command string, exitCode int32, errCode string, message string) (int32, string) {
	envelope := map[string]any{
		"schema_version": 1,
		"command":        command,
		"gdpm_version":   CoreVersion(),
		"ok":             false,
		"exit_code":      exitCode,
		"duration_ms":    0,
		"data":           nil,
		"warnings":       []string{},
		"error": map[string]any{
			"code":        errCode,
			"message":     message,
			"context":     map[string]any{},
			"remediation": defaultRemediation(errCode),
		},
	}
	raw, err := json.Marshal(envelope)
	if err != nil {
		return exitCode, `{"schema_version":1,"command":"unknown","gdpm_version":"0.1.0","ok":false,"exit_code":2,"duration_ms":0,"data":null,"warnings":[],"error":{"code":"ERR_INVALID_ARGS","message":"envelope marshal error","context":{},"remediation":[]}}`
	}
	return exitCode, string(raw)
}

func NewClient(configJSON string) (*Client, error) {
	if strings.ContainsRune(configJSON, 0) {
		return nil, fmt.Errorf("NUL byte forbidden in configJSON")
	}
	if AbiVersion() != 1 {
		return nil, fmt.Errorf("unsupported gdpm ABI version")
	}
	cCfg := C.CString(configJSON)
	defer C.free(unsafe.Pointer(cCfg))
	ctx := C.gdpm_ctx_create(cCfg)
	if ctx == nil {
		return nil, fmt.Errorf("gdpm_ctx_create returned nil")
	}
	return &Client{ctx: ctx}, nil
}

func (c *Client) ExecCommand(ctx context.Context, reqJSON string) (int32, string) {
	cmdName := extractCommandName(reqJSON)
	if strings.ContainsRune(reqJSON, 0) {
		return makeErrorEnvelope(cmdName, 2, "ERR_INVALID_ARGS", "NUL byte forbidden in reqJSON")
	}
	if ctx != nil && ctx.Err() != nil {
		return makeErrorEnvelope(cmdName, 130, "ERR_CANCELLED", ctx.Err().Error())
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed || c.ctx == nil {
		return makeErrorEnvelope(cmdName, 2, "ERR_INVALID_ARGS", "client is closed")
	}
	if ctx != nil && ctx.Err() != nil {
		return makeErrorEnvelope(cmdName, 130, "ERR_CANCELLED", ctx.Err().Error())
	}
	done := make(chan struct{})
	var finished atomic.Bool
	var cancelMu sync.Mutex
	var wg sync.WaitGroup
	if ctx != nil && ctx.Done() != nil {
		wg.Add(1)
		go func(nativeCtx *C.gdpm_ctx_t) {
			defer wg.Done()
			select {
			case <-ctx.Done():
				cancelMu.Lock()
				if !finished.Load() {
					C.gdpm_cancel(nativeCtx)
				}
				cancelMu.Unlock()
			case <-done:
			}
		}(c.ctx)
	}
	cReq := C.CString(reqJSON)
	res := C.gdpm_exec_command(c.ctx, cReq, nil, nil)
	C.free(unsafe.Pointer(cReq))
	cancelMu.Lock()
	finished.Store(true)
	cancelMu.Unlock()
	close(done)
	wg.Wait()
	defer C.gdpm_result_free(&res)
	if res.json_envelope == nil {
		code := int32(res.exit_code)
		if code == 0 {
			code = 1
		}
		return makeErrorEnvelope(cmdName, code, "ERR_FS_IO_FAILED", "native core returned nil json_envelope")
	}
	if uint64(res.json_len) > math.MaxInt32 {
		return makeErrorEnvelope(cmdName, 1, "ERR_FS_IO_FAILED", "native response exceeds Go C.int limit")
	}
	return int32(res.exit_code), C.GoStringN(res.json_envelope, C.int(res.json_len))
}

func containsNul(val any) bool {
	switch typed := val.(type) {
	case string:
		return strings.ContainsRune(typed, 0)
	case []string:
		for _, item := range typed {
			if strings.ContainsRune(item, 0) {
				return true
			}
		}
	case map[string]any:
		for k, v := range typed {
			if strings.ContainsRune(k, 0) || containsNul(v) {
				return true
			}
		}
	case []any:
		for _, item := range typed {
			if containsNul(item) {
				return true
			}
		}
	}
	return false
}

func (c *Client) execPayload(ctx context.Context, payload map[string]any) (int32, string) {
	cmd, _ := payload["command"].(string)
	if cmd == "" {
		cmd = "unknown"
	}
	if containsNul(payload) {
		return makeErrorEnvelope(cmd, 2, "ERR_INVALID_ARGS", "NUL byte forbidden in command argument")
	}
	raw, err := json.Marshal(payload)
	if err != nil {
		return makeErrorEnvelope(cmd, 2, "ERR_INVALID_ARGS", err.Error())
	}
	return c.ExecCommand(ctx, string(raw))
}

func (c *Client) Init(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "init", "project": project})
}

func (c *Client) Add(ctx context.Context, project string, spec string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "add", "project": project, "spec": spec})
}

func (c *Client) Remove(ctx context.Context, project string, pkg string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "remove", "project": project, "pkg": pkg})
}

func (c *Client) Update(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "update", "project": project})
}

func (c *Client) Outdated(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "outdated", "project": project})
}

func (c *Client) Search(ctx context.Context, project string, query string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "search", "project": project, "query": query})
}

func (c *Client) Override(ctx context.Context, project string, pkg string, version string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "override", "project": project, "pkg": pkg, "version": version})
}

func (c *Client) Eject(ctx context.Context, project string, pkg string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "eject", "project": project, "pkg": pkg})
}

func (c *Client) ExportPrepare(ctx context.Context, project string, dereference bool) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "export_prepare", "project": project, "dereference": dereference})
}

func (c *Client) List(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "list", "project": project})
}

func (c *Client) Inspect(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "inspect", "project": project})
}

func (c *Client) Plan(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "plan", "project": project})
}

func (c *Client) Install(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "install", "project": project})
}

func (c *Client) CiInstall(ctx context.Context, project string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "ci-install", "project": project})
}

func (c *Client) Validate(ctx context.Context, project string, file string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "validate", "project": project, "file": file})
}

func (c *Client) ValidateMany(ctx context.Context, project string, files []string, schema string) (int32, string) {
	payload := map[string]any{"command": "validate", "project": project, "files": files}
	if schema != "" {
		payload["schema"] = schema
	}
	return c.execPayload(ctx, payload)
}

func (c *Client) StoreStatus(ctx context.Context, project string, storeDir string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "store_status", "project": project, "store_dir": storeDir})
}

func (c *Client) StoreVerify(ctx context.Context, project string, storeDir string, fast bool) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "store_verify", "project": project, "store_dir": storeDir, "fast": fast})
}

func (c *Client) StorePrune(ctx context.Context, project string, storeDir string, dryRun bool) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "store_prune", "project": project, "store_dir": storeDir, "dry_run": dryRun})
}

func (c *Client) Pack(ctx context.Context, project string, dryRun bool) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "pack", "project": project, "dry_run": dryRun})
}

func (c *Client) Schema(ctx context.Context, target string, format string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "schema", "target": target, "format": format})
}

func (c *Client) Dlx(ctx context.Context, project string, tool string, yes bool) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "dlx", "project": project, "tool": tool, "yes": yes})
}

func (c *Client) ExecTool(ctx context.Context, project string, tool string) (int32, string) {
	return c.execPayload(ctx, map[string]any{"command": "exec", "project": project, "tool": tool})
}

func (c *Client) Close() {
	c.mu.Lock()
	defer c.mu.Unlock()
	if !c.closed && c.ctx != nil {
		C.gdpm_ctx_destroy(c.ctx)
		c.ctx = nil
		c.closed = true
	}
}
