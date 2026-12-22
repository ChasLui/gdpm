//go:build cgo

package gdpm

/*
#cgo CFLAGS: -I../../core_cpp/include
#cgo LDFLAGS: -L../../build -lgdpm_core
#include <stdlib.h>
#include "gdpm_c_api.h"
*/
import "C"
import (
	"context"
	"fmt"
	"unsafe"
)

type Client struct {
	ctx *C.gdpm_ctx_t
}

func NewClient(configJSON string) (*Client, error) {
	if C.gdpm_abi_version() != 1 {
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

func (c *Client) Close() {
	if c.ctx != nil {
		C.gdpm_ctx_destroy(c.ctx)
		c.ctx = nil
	}
}
