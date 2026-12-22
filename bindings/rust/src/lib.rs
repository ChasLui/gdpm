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

pub struct Client {
    ctx: *mut GdpmCtx,
}

impl Client {
    pub fn new(config_json: &str) -> Result<Self, String> {
        let ver = unsafe { gdpm_abi_version() };
        if ver != 1 {
            return Err(format!("Unsupported gdpm ABI version: {}", ver));
        }
        let c_cfg = CString::new(config_json).map_err(|e| e.to_string())?;
        let ctx = unsafe { gdpm_ctx_create(c_cfg.as_ptr()) };
        Ok(Self { ctx })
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
}

impl Drop for Client {
    fn drop(&mut self) {
        if !self.ctx.is_null() {
            unsafe { gdpm_ctx_destroy(self.ctx) };
            self.ctx = std::ptr::null_mut();
        }
    }
}
