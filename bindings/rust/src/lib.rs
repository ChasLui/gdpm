use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_void};

#[repr(C)]
pub struct GdpmCtx {
    _private: [u8; 0],
}

#[repr(C)]
pub struct GdpmResultRaw {
    pub exit_code: i32,
    pub json_envelope: *mut c_char,
    pub json_len: usize,
}

extern "C" {
    pub fn gdpm_abi_version() -> u32;
    pub fn gdpm_core_version() -> *const c_char;
    pub fn gdpm_ctx_create(config_json: *const c_char) -> *mut GdpmCtx;
    pub fn gdpm_ctx_destroy(ctx: *mut GdpmCtx);
    pub fn gdpm_cancel(ctx: *mut GdpmCtx);
    pub fn gdpm_exec_command(
        ctx: *mut GdpmCtx,
        req_json: *const c_char,
        progress_cb: *const c_void,
        user_data: *mut c_void,
    ) -> GdpmResultRaw;
    pub fn gdpm_result_free(res: *mut GdpmResultRaw);
}

fn escape_json_string(raw: &str) -> String {
    let mut escaped = String::with_capacity(raw.len());
    for ch in raw.chars() {
        match ch {
            '"' => escaped.push_str("\\\""),
            '\\' => escaped.push_str("\\\\"),
            '\n' => escaped.push_str("\\n"),
            '\r' => escaped.push_str("\\r"),
            '\t' => escaped.push_str("\\t"),
            _ => escaped.push(ch),
        }
    }
    escaped
}

pub struct Client {
    ctx: *mut GdpmCtx,
}

impl Client {
    pub fn abi_version() -> u32 {
        unsafe { gdpm_abi_version() }
    }

    pub fn core_version() -> String {
        unsafe {
            let ptr = gdpm_core_version();
            if ptr.is_null() {
                String::new()
            } else {
                CStr::from_ptr(ptr).to_string_lossy().into_owned()
            }
        }
    }

    pub fn new(config_json: &str) -> Result<Self, String> {
        let ver = Self::abi_version();
        if ver != 1 {
            return Err(format!("Unsupported gdpm ABI version: {}", ver));
        }
        let c_cfg = CString::new(config_json).map_err(|e| e.to_string())?;
        let ctx = unsafe { gdpm_ctx_create(c_cfg.as_ptr()) };
        if ctx.is_null() {
            return Err("gdpm_ctx_create returned null".to_string());
        }
        Ok(Self { ctx })
    }

    pub fn cancel(&self) {
        if !self.ctx.is_null() {
            unsafe { gdpm_cancel(self.ctx) };
        }
    }

    pub fn exec_command(&self, req_json: &str) -> Result<(i32, String), String> {
        let c_req = CString::new(req_json).map_err(|e| e.to_string())?;
        let mut raw = unsafe {
            gdpm_exec_command(self.ctx, c_req.as_ptr(), std::ptr::null(), std::ptr::null_mut())
        };
        let out = if raw.json_envelope.is_null() {
            "{}".to_string()
        } else {
            unsafe { CStr::from_ptr(raw.json_envelope).to_string_lossy().into_owned() }
        };
        let code = raw.exit_code;
        unsafe { gdpm_result_free(&mut raw) };
        Ok((code, out))
    }

    fn exec_project_command(&self, command: &str, project: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"{}\",\"project\":\"{}\"}}",
            escape_json_string(command),
            escape_json_string(project)
        );
        self.exec_command(&payload)
    }

    pub fn init(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("init", project)
    }

    pub fn add(&self, project: &str, spec: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"add\",\"project\":\"{}\",\"spec\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(spec)
        );
        self.exec_command(&payload)
    }

    pub fn remove(&self, project: &str, pkg: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"remove\",\"project\":\"{}\",\"pkg\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(pkg)
        );
        self.exec_command(&payload)
    }

    pub fn update(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("update", project)
    }

    pub fn outdated(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("outdated", project)
    }

    pub fn search(&self, project: &str, query: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"search\",\"project\":\"{}\",\"query\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(query)
        );
        self.exec_command(&payload)
    }

    pub fn override_pkg(&self, project: &str, pkg: &str, version: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"override\",\"project\":\"{}\",\"pkg\":\"{}\",\"version\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(pkg),
            escape_json_string(version)
        );
        self.exec_command(&payload)
    }

    pub fn eject(&self, project: &str, pkg: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"eject\",\"project\":\"{}\",\"pkg\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(pkg)
        );
        self.exec_command(&payload)
    }

    pub fn export_prepare(&self, project: &str, dereference: bool) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"export_prepare\",\"project\":\"{}\",\"dereference\":{}}}",
            escape_json_string(project),
            if dereference { "true" } else { "false" }
        );
        self.exec_command(&payload)
    }

    pub fn list(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("list", project)
    }

    pub fn inspect(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("inspect", project)
    }

    pub fn plan(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("plan", project)
    }

    pub fn install(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("install", project)
    }

    pub fn ci_install(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("ci-install", project)
    }

    pub fn validate(&self, project: &str, file: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"validate\",\"project\":\"{}\",\"file\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(file)
        );
        self.exec_command(&payload)
    }

    pub fn store_status(&self, project: &str, store_dir: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"store_status\",\"project\":\"{}\",\"store_dir\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(store_dir)
        );
        self.exec_command(&payload)
    }

    pub fn store_verify(&self, project: &str, store_dir: &str, fast: bool) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"store_verify\",\"project\":\"{}\",\"store_dir\":\"{}\",\"fast\":{}}}",
            escape_json_string(project),
            escape_json_string(store_dir),
            if fast { "true" } else { "false" }
        );
        self.exec_command(&payload)
    }

    pub fn store_prune(&self, project: &str, store_dir: &str, dry_run: bool) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"store_prune\",\"project\":\"{}\",\"store_dir\":\"{}\",\"dry_run\":{}}}",
            escape_json_string(project),
            escape_json_string(store_dir),
            if dry_run { "true" } else { "false" }
        );
        self.exec_command(&payload)
    }

    pub fn pack(&self, project: &str, dry_run: bool) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"pack\",\"project\":\"{}\",\"dry_run\":{}}}",
            escape_json_string(project),
            if dry_run { "true" } else { "false" }
        );
        self.exec_command(&payload)
    }

    pub fn schema(&self, target: &str, format: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"schema\",\"target\":\"{}\",\"format\":\"{}\"}}",
            escape_json_string(target),
            escape_json_string(format)
        );
        self.exec_command(&payload)
    }

    pub fn dlx(&self, project: &str, tool: &str, yes: bool) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"dlx\",\"project\":\"{}\",\"tool\":\"{}\",\"yes\":{}}}",
            escape_json_string(project),
            escape_json_string(tool),
            if yes { "true" } else { "false" }
        );
        self.exec_command(&payload)
    }

    pub fn exec_tool(&self, project: &str, tool: &str) -> Result<(i32, String), String> {
        let payload = format!(
            "{{\"command\":\"exec\",\"project\":\"{}\",\"tool\":\"{}\"}}",
            escape_json_string(project),
            escape_json_string(tool)
        );
        self.exec_command(&payload)
    }
}

impl Drop for Client {
    fn drop(&mut self) {
        if !self.ctx.is_null() {
            unsafe { gdpm_ctx_destroy(self.ctx) };
            self.ctx = std::ptr::null_mut();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::env;

    #[test]
    fn ffi_abi_and_manifest_hash_parity() {
        assert_eq!(Client::abi_version(), 1);
        assert!(!Client::core_version().is_empty());
        let client = Client::new("{}").expect("create client");
        let (schema_code, schema_env) = client.schema("godot", "jsonschema").expect("schema command");
        assert_eq!(schema_code, 0);
        assert!(schema_env.contains("urn:gdpm:schema:v1:godot"));
        if let Ok(project) = env::var("GDPM_TEST_PROJECT") {
            let (code, envelope) = client.list(&project).expect("list command");
            assert_eq!(code, 0, "unexpected envelope: {}", envelope);
            let manifest_path = format!("{}/godot.json", project);
            let (val_code, val_env) = client.validate(&project, &manifest_path).expect("validate command");
            assert_eq!(val_code, 0, "unexpected validate envelope: {}", val_env);
            if let Ok(expected_hash) = env::var("GDPM_EXPECTED_MANIFEST_HASH") {
                assert!(
                    envelope.contains(&expected_hash),
                    "expected hash {} not found in {}",
                    expected_hash,
                    envelope
                );
            }
        }
        client.cancel();
    }
}
