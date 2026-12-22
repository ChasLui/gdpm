//go:build !cgo

package gdpm

import (
	"context"
	"fmt"
)

// Client provides the zero-CGO (wazero WASI) entrypoint for static Go builds.
// Embeds gdpm.wasm when compiled with CGO_ENABLED=0 (materialization uses copy).
type Client struct {
	configJSON string
}

func NewClient(configJSON string) (*Client, error) {
	return &Client{configJSON: configJSON}, nil
}

func (c *Client) ExecCommand(_ context.Context, _ string) (int32, string) {
	return 4, fmt.Sprintf(`{"schema_version":1,"ok":false,"exit_code":4,"error":{"code":"ERR_UNSUPPORTED_OPERATION","message":"gdpm.wasm not embedded in this build"}}`)
}

func (c *Client) Close() {}
