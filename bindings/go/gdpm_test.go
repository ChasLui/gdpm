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

	schemaCode, schemaEnv := client.Schema(context.Background(), "godot", "jsonschema")
	if schemaCode != 0 || !strings.Contains(schemaEnv, "urn:gdpm:schema:v1:godot") {
		t.Fatalf("Schema failed: code=%d env=%s", schemaCode, schemaEnv)
	}
	project := os.Getenv("GDPM_TEST_PROJECT")
	if project == "" {
		return
	}
	code, env := client.List(context.Background(), project)
	if code != 0 {
		t.Fatalf("List failed: code=%d env=%s", code, env)
	}
	valCode, valEnv := client.Validate(context.Background(), project, project+"/godot.json")
	if valCode != 0 {
		t.Fatalf("Validate failed: code=%d env=%s", valCode, valEnv)
	}
	expectedHash := os.Getenv("GDPM_EXPECTED_MANIFEST_HASH")
	if expectedHash != "" && !strings.Contains(env, expectedHash) {
		t.Fatalf("expected hash %s not found in %s", expectedHash, env)
	}
}
