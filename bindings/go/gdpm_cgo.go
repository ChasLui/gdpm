//go:build cgo

package gdpm

/*
#cgo CFLAGS: -I../../core_cpp/include
#cgo LDFLAGS: -L../../build -lgdpm_core -Wl,-rpath,${SRCDIR}/../../build
#include <stdlib.h>
#include "gdpm_c_api.h"
*/
import "C"
import (
	"context"
	"encoding/json"
	"fmt"
	"unsafe"
)

type Client struct {
	ctx *C.gdpm_ctx_t
}

func AbiVersion() uint32 {
	return uint32(C.gdpm_abi_version())
}

func CoreVersion() string {
	return C.GoString(C.gdpm_core_version())
}

func NewClient(configJSON string) (*Client, error) {
	if AbiVersion() != 1 {
		return nil, fmt.Errorf("unsupported gdpm ABI version")
	}
	cCfg := C.CString(configJSON)
	defer C.free(unsafe.Pointer(cCfg))
	return &Client{ctx: C.gdpm_ctx_create(cCfg)}, nil
}

func (c *Client) ExecCommand(ctx context.Context, reqJSON string) (int32, string) {
	done := make(chan struct{})
	go func() {
		select {
		case <-ctx.Done():
			C.gdpm_cancel(c.ctx)
		case <-done:
		}
	}()
	cReq := C.CString(reqJSON)
	defer C.free(unsafe.Pointer(cReq))
	res := C.gdpm_exec_command(c.ctx, cReq, nil, nil)
	close(done)
	defer C.gdpm_result_free(&res)
	return int32(res.exit_code), C.GoStringN(res.json_envelope, C.int(res.json_len))
}

func (c *Client) execPayload(ctx context.Context, payload map[string]any) (int32, string) {
	raw, err := json.Marshal(payload)
	if err != nil {
		return 2, fmt.Sprintf(`{"schema_version":1,"ok":false,"exit_code":2,"error":{"code":"ERR_INVALID_ARGS","message":%q}}`, err.Error())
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
	if c.ctx != nil {
		C.gdpm_ctx_destroy(c.ctx)
		c.ctx = nil
	}
}
