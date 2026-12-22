package gdpm

import (
	"context"
	"os"
	"strings"
	"testing"
)

func TestClientParity(t *testing.T) {
	if AbiVersion() != 1 {
		t.Fatalf("unexpected ABI version: %d", AbiVersion())
	}
	if CoreVersion() == "" {
		t.Fatalf("core version must not be empty")
	}
	client, err := NewClient("{}")
	if err != nil {
		t.Fatalf("NewClient failed: %v", err)
	}
	defer client.Close()

	if strings.Contains(CoreVersion(), "wazero-stub") {
		code, env := client.List(context.Background(), ".")
		if code != 4 || !strings.Contains(env, "ERR_UNSUPPORTED_OPERATION") {
			t.Fatalf("unexpected wazero stub response: code=%d env=%s", code, env)
		}
		return
	}

	project := os.Getenv("GDPM_TEST_PROJECT")
	if project == "" {
		return
	}
	code, env := client.List(context.Background(), project)
	if code != 0 {
		t.Fatalf("List failed: code=%d env=%s", code, env)
	}
	expectedHash := os.Getenv("GDPM_EXPECTED_MANIFEST_HASH")
	if expectedHash != "" && !strings.Contains(env, expectedHash) {
		t.Fatalf("expected hash %s not found in %s", expectedHash, env)
	}
}
