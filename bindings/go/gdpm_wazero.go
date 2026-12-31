//go:build !cgo

package gdpm

import (
	"context"
	"encoding/json"
	"sync"
)

type Client struct {
	mu     sync.Mutex
	closed bool
}

func AbiVersion() uint32 {
	return 1
}

func CoreVersion() string {
	return "0.1.0-wazero-stub"
}

func NewClient(_ string) (*Client, error) {
	return &Client{}, nil
}

func (c *Client) execStub(ctx context.Context, cmd string) (int32, string) {
	if cmd == "" {
		cmd = "unsupported"
	}
	if ctx != nil && ctx.Err() != nil {
		envelope := map[string]any{
			"schema_version": 1,
			"command":        cmd,
			"gdpm_version":   CoreVersion(),
			"ok":             false,
			"exit_code":      130,
			"duration_ms":    0,
			"data":           nil,
			"warnings":       []string{},
			"error": map[string]any{
				"code":        "ERR_CANCELLED",
				"message":     ctx.Err().Error(),
				"context":     map[string]any{},
				"remediation": []map[string]any{{"action": "retry_if_needed", "description": "Operation was cancelled before completion; re-run safely when ready.", "safe_auto": false}},
			},
		}
		raw, _ := json.Marshal(envelope)
		return 130, string(raw)
	}
	c.mu.Lock()
	closed := c.closed
	c.mu.Unlock()
	if closed {
		envelope := map[string]any{
			"schema_version": 1,
			"command":        cmd,
			"gdpm_version":   CoreVersion(),
			"ok":             false,
			"exit_code":      2,
			"duration_ms":    0,
			"data":           nil,
			"warnings":       []string{},
			"error": map[string]any{
				"code":        "ERR_INVALID_ARGS",
				"message":     "client is closed",
				"context":     map[string]any{},
				"remediation": []map[string]any{{"action": "fix_cli_args", "description": "Create a new Client before executing commands.", "safe_auto": false}},
			},
		}
		raw, _ := json.Marshal(envelope)
		return 2, string(raw)
	}
	envelope := map[string]any{
		"schema_version": 1,
		"command":        cmd,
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
			"remediation": []map[string]any{{"action": "use_supported_source", "description": "Rebuild with CGO_ENABLED=1 or embed gdpm.wasm.", "safe_auto": false}},
		},
	}
	raw, _ := json.Marshal(envelope)
	return 4, string(raw)
}

func (c *Client) ExecCommand(ctx context.Context, reqJSON string) (int32, string) {
	cmd := "unsupported"
	var parsed map[string]any
	if err := json.Unmarshal([]byte(reqJSON), &parsed); err == nil {
		if name, ok := parsed["command"].(string); ok && name != "" {
			cmd = name
		}
	}
	return c.execStub(ctx, cmd)
}

func (c *Client) Init(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "init")
}
func (c *Client) Add(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "add")
}
func (c *Client) Remove(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "remove")
}
func (c *Client) Update(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "update")
}
func (c *Client) Outdated(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "outdated")
}
func (c *Client) Search(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "search")
}
func (c *Client) Override(ctx context.Context, _ string, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "override")
}
func (c *Client) Eject(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "eject")
}
func (c *Client) ExportPrepare(ctx context.Context, _ string, _ bool) (int32, string) {
	return c.execStub(ctx, "export_prepare")
}
func (c *Client) List(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "list")
}
func (c *Client) Inspect(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "inspect")
}
func (c *Client) Plan(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "plan")
}
func (c *Client) Install(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "install")
}
func (c *Client) CiInstall(ctx context.Context, _ string) (int32, string) {
	return c.execStub(ctx, "ci-install")
}
func (c *Client) Validate(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "validate")
}
func (c *Client) ValidateMany(ctx context.Context, _ string, _ []string, _ string) (int32, string) {
	return c.execStub(ctx, "validate")
}
func (c *Client) StoreStatus(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "store_status")
}
func (c *Client) StoreVerify(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.execStub(ctx, "store_verify")
}
func (c *Client) StorePrune(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.execStub(ctx, "store_prune")
}
func (c *Client) Pack(ctx context.Context, _ string, _ bool) (int32, string) {
	return c.execStub(ctx, "pack")
}
func (c *Client) Schema(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "schema")
}
func (c *Client) Dlx(ctx context.Context, _ string, _ string, _ bool) (int32, string) {
	return c.execStub(ctx, "dlx")
}
func (c *Client) ExecTool(ctx context.Context, _ string, _ string) (int32, string) {
	return c.execStub(ctx, "exec")
}
func (c *Client) Close() {
	c.mu.Lock()
	c.closed = true
	c.mu.Unlock()
}
