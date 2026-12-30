//go:build !cgo

package gdpm

import (
	"context"
	"encoding/json"
)

type Client struct{}

func AbiVersion() uint32 {
	return 1
}

func CoreVersion() string {
	return "0.1.0-wazero-stub"
}

func NewClient(_ string) (*Client, error) {
	return &Client{}, nil
}

func (c *Client) ExecCommand(_ context.Context, _ string) (int32, string) {
	envelope := map[string]any{
		"schema_version": 1,
		"command":        "unsupported",
		"gdpm_version":   CoreVersion(),
		"ok":             false,
		"exit_code":      4,
		"duration_ms":    0,
		"data":           nil,
		"warnings":       []string{},
		"error": map[string]any{
			"code":        "ERR_UNSUPPORTED_OPERATION",
			"message":     "gdpm.wasm not embedded in this build",
			"context":     map[string]any{},
			"remediation": []any{},
		},
	}
	raw, _ := json.Marshal(envelope)
	return 4, string(raw)
}

func (c *Client) Init(ctx context.Context, _ string) (int32, string) { return c.ExecCommand(ctx, "") }
func (c *Client) Add(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Remove(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Update(ctx context.Context, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Outdated(ctx context.Context, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Search(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Override(ctx context.Context, _ string, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Eject(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) ExportPrepare(ctx context.Context, _ string, _ bool) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) List(ctx context.Context, _ string) (int32, string) { return c.ExecCommand(ctx, "") }
func (c *Client) Inspect(ctx context.Context, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Plan(ctx context.Context, _ string) (int32, string) { return c.ExecCommand(ctx, "") }
func (c *Client) Install(ctx context.Context, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) CiInstall(ctx context.Context, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Validate(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) ValidateMany(ctx context.Context, _ string, _ []string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) StoreStatus(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) StoreVerify(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) StorePrune(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Pack(ctx context.Context, _ string, _ bool) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Schema(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Dlx(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) ExecTool(ctx context.Context, _ string, _ string) (int32, string) {
	return c.ExecCommand(ctx, "")
}
func (c *Client) Close() {}
