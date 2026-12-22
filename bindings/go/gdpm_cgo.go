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

func (c *Client) Close() {
	if c.ctx != nil {
		C.gdpm_ctx_destroy(c.ctx)
		c.ctx = nil
	}
}
