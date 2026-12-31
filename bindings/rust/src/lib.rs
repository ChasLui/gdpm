use std::ffi::{CStr, CString};
use std::fmt::Write;
use std::os::raw::{c_char, c_void};
use std::sync::{Arc, Condvar, Mutex};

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

struct ResultGuard(GdpmResultRaw);

impl Drop for ResultGuard {
    fn drop(&mut self) {
        unsafe { gdpm_result_free(&mut self.0) };
    }
}

extern "C" {
    fn gdpm_abi_version() -> u32;
    fn gdpm_core_version() -> *const c_char;
    fn gdpm_ctx_create(config_json: *const c_char) -> *mut GdpmCtx;
    fn gdpm_ctx_destroy(ctx: *mut GdpmCtx);
    fn gdpm_cancel(ctx: *mut GdpmCtx);
    fn gdpm_exec_command(
        ctx: *mut GdpmCtx,
        req_json: *const c_char,
        progress_cb: Option<extern "C" fn(*const c_char, u64, u64, *mut c_void)>,
        user_data: *mut c_void,
    ) -> GdpmResultRaw;
    fn gdpm_result_free(res: *mut GdpmResultRaw);
}

fn escape_json_string(raw: &str) -> String {
    let mut escaped = String::with_capacity(raw.len());
    for ch in raw.chars() {
        match ch {
            '"' => escaped.push_str("\\\""),
            '\\' => escaped.push_str("\\\\"),
            '\u{08}' => escaped.push_str("\\b"),
            '\u{0C}' => escaped.push_str("\\f"),
            '\n' => escaped.push_str("\\n"),
            '\r' => escaped.push_str("\\r"),
            '\t' => escaped.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                let _ = write!(&mut escaped, "\\u{:04x}", c as u32);
            }
            _ => escaped.push(ch),
        }
    }
    escaped
}

struct JsonBuilder {
    buf: String,
    first: bool,
}

impl JsonBuilder {
    fn new() -> Self {
        Self {
            buf: String::from("{"),
            first: true,
        }
    }

    fn key(&mut self, name: &str) {
        if !self.first {
            self.buf.push(',');
        }
        self.first = false;
        self.buf.push('"');
        self.buf.push_str(&escape_json_string(name));
        self.buf.push_str("\":");
    }

    fn str_field(mut self, name: &str, value: &str) -> Self {
        self.key(name);
        self.buf.push('"');
        self.buf.push_str(&escape_json_string(value));
        self.buf.push('"');
        self
    }

    fn bool_field(mut self, name: &str, value: bool) -> Self {
        self.key(name);
        self.buf.push_str(if value { "true" } else { "false" });
        self
    }

    fn str_array_field(mut self, name: &str, values: &[&str]) -> Self {
        self.key(name);
        self.buf.push('[');
        for (idx, value) in values.iter().enumerate() {
            if idx > 0 {
                self.buf.push(',');
            }
            self.buf.push('"');
            self.buf.push_str(&escape_json_string(value));
            self.buf.push('"');
        }
        self.buf.push(']');
        self
    }

    fn finish(mut self) -> String {
        self.buf.push('}');
        self.buf
    }
}

struct SharedCtxState {
    ctx: *mut GdpmCtx,
    in_flight: usize,
    closing: bool,
}

unsafe impl Send for SharedCtxState {}

struct SharedCtx {
    state: Mutex<SharedCtxState>,
    done: Condvar,
    exec_mu: Mutex<()>,
}

impl Drop for SharedCtx {
    fn drop(&mut self) {
        if let Ok(mut st) = self.state.lock() {
            st.closing = true;
            while st.in_flight > 0 {
                st = self.done.wait(st).unwrap_or_else(|e| e.into_inner());
            }
            if !st.ctx.is_null() {
                unsafe { gdpm_ctx_destroy(st.ctx) };
                st.ctx = std::ptr::null_mut();
            }
        }
    }
}

#[derive(Clone)]
pub struct CancelHandle {
    inner: Arc<SharedCtx>,
}

impl CancelHandle {
    pub fn cancel(&self) {
        if let Ok(st) = self.inner.state.lock() {
            if !st.closing && !st.ctx.is_null() {
                unsafe { gdpm_cancel(st.ctx) };
            }
        }
    }
}

pub struct Client {
    inner: Arc<SharedCtx>,
}

unsafe impl Send for Client {}
unsafe impl Sync for Client {}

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
        Ok(Self {
            inner: Arc::new(SharedCtx {
                state: Mutex::new(SharedCtxState {
                    ctx,
                    in_flight: 0,
                    closing: false,
                }),
                done: Condvar::new(),
                exec_mu: Mutex::new(()),
            }),
        })
    }

    pub fn cancel_handle(&self) -> CancelHandle {
        CancelHandle {
            inner: Arc::clone(&self.inner),
        }
    }

    pub fn cancel(&self) {
        self.cancel_handle().cancel();
    }

    pub fn exec_command(&self, req_json: &str) -> Result<(i32, String), String> {
        let c_req = CString::new(req_json).map_err(|e| e.to_string())?;
        let _exec_guard = self.inner.exec_mu.lock().map_err(|_| "exec lock poisoned".to_string())?;
        let ctx_ptr = {
            let mut st = self.inner.state.lock().map_err(|_| "state lock poisoned".to_string())?;
            if st.closing || st.ctx.is_null() {
                return Err("Client is closed".to_string());
            }
            st.in_flight += 1;
            st.ctx
        };
        let guard = ResultGuard(unsafe {
            gdpm_exec_command(ctx_ptr, c_req.as_ptr(), None, std::ptr::null_mut())
        });
        {
            let mut st = self.inner.state.lock().unwrap_or_else(|e| e.into_inner());
            st.in_flight -= 1;
            if st.in_flight == 0 {
                self.inner.done.notify_all();
            }
        }
        if guard.0.json_envelope.is_null() {
            return Err("gdpm_exec_command returned null json_envelope".to_string());
        }
        let bytes = unsafe {
            std::slice::from_raw_parts(guard.0.json_envelope.cast::<u8>(), guard.0.json_len)
        };
        let out = String::from_utf8_lossy(bytes).into_owned();
        Ok((guard.0.exit_code, out))
    }

    fn exec_project_command(&self, command: &str, project: &str) -> Result<(i32, String), String> {
        let payload = JsonBuilder::new()
            .str_field("command", command)
            .str_field("project", project)
            .finish();
        self.exec_command(&payload)
    }

    pub fn init(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("init", project)
    }

    pub fn add(&self, project: &str, spec: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "add")
                .str_field("project", project)
                .str_field("spec", spec)
                .finish(),
        )
    }

    pub fn remove(&self, project: &str, pkg: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "remove")
                .str_field("project", project)
                .str_field("pkg", pkg)
                .finish(),
        )
    }

    pub fn update(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("update", project)
    }

    pub fn outdated(&self, project: &str) -> Result<(i32, String), String> {
        self.exec_project_command("outdated", project)
    }

    pub fn search(&self, project: &str, query: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "search")
                .str_field("project", project)
                .str_field("query", query)
                .finish(),
        )
    }

    pub fn override_pkg(&self, project: &str, pkg: &str, version: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "override")
                .str_field("project", project)
                .str_field("pkg", pkg)
                .str_field("version", version)
                .finish(),
        )
    }

    pub fn eject(&self, project: &str, pkg: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "eject")
                .str_field("project", project)
                .str_field("pkg", pkg)
                .finish(),
        )
    }

    pub fn export_prepare(&self, project: &str, dereference: bool) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "export_prepare")
                .str_field("project", project)
                .bool_field("dereference", dereference)
                .finish(),
        )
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
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "validate")
                .str_field("project", project)
                .str_field("file", file)
                .finish(),
        )
    }

    pub fn validate_many(&self, project: &str, files: &[&str], schema: &str) -> Result<(i32, String), String> {
        let mut builder = JsonBuilder::new()
            .str_field("command", "validate")
            .str_field("project", project)
            .str_array_field("files", files);
        if !schema.is_empty() {
            builder = builder.str_field("schema", schema);
        }
        self.exec_command(&builder.finish())
    }

    pub fn store_status(&self, project: &str, store_dir: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "store_status")
                .str_field("project", project)
                .str_field("store_dir", store_dir)
                .finish(),
        )
    }

    pub fn store_verify(&self, project: &str, store_dir: &str, fast: bool) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "store_verify")
                .str_field("project", project)
                .str_field("store_dir", store_dir)
                .bool_field("fast", fast)
                .finish(),
        )
    }

    pub fn store_prune(&self, project: &str, store_dir: &str, dry_run: bool) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "store_prune")
                .str_field("project", project)
                .str_field("store_dir", store_dir)
                .bool_field("dry_run", dry_run)
                .finish(),
        )
    }

    pub fn pack(&self, project: &str, dry_run: bool) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "pack")
                .str_field("project", project)
                .bool_field("dry_run", dry_run)
                .finish(),
        )
    }

    pub fn schema(&self, target: &str, format: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "schema")
                .str_field("target", target)
                .str_field("format", format)
                .finish(),
        )
    }

    pub fn dlx(&self, project: &str, tool: &str, yes: bool) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "dlx")
                .str_field("project", project)
                .str_field("tool", tool)
                .bool_field("yes", yes)
                .finish(),
        )
    }

    pub fn exec_tool(&self, project: &str, tool: &str) -> Result<(i32, String), String> {
        self.exec_command(
            &JsonBuilder::new()
                .str_field("command", "exec")
                .str_field("project", project)
                .str_field("tool", tool)
                .finish(),
        )
    }
}

impl Drop for Client {
    fn drop(&mut self) {
        if let Ok(mut st) = self.inner.state.lock() {
            st.closing = true;
            if st.in_flight > 0 && !st.ctx.is_null() {
                unsafe { gdpm_cancel(st.ctx) };
            }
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

    #[test]
    fn escapes_rfc8259_control_chars() {
        let escaped = escape_json_string("a\u{08}b\u{0C}c\u{01}d\ne");
        assert_eq!(escaped, r#"a\bb\fc\u0001d\ne"#);
    }
}
