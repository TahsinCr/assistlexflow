use crate::error::{check_status, Error, Result};
use crate::hardware::{BackendMode, ResourceUsage, ServerState};
use crate::sys;
use std::ffi::{CStr, CString};
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ReasoningMode {
    #[default]
    Auto,
    On,
    Off,
}

#[derive(Debug, Clone)]
pub struct ServerConfig {
    pub model: PathBuf,
    pub server: Option<PathBuf>,
    pub alias: String,
    pub device: Option<String>,
    pub port: u16,
    pub context: u32,
    pub parallel: u32,
    pub threads: u32,
    pub reasoning: ReasoningMode,
    pub auto_scale: bool,
    pub n_gpu_layers: Option<String>,
    pub cache_type_k: Option<String>,
    pub cache_type_v: Option<String>,
    pub fit: Option<String>,
    pub flash_attn: Option<String>,
    pub spec_type: Option<String>,
    pub draft_model: Option<PathBuf>,
    pub draft_n_max: u32,
    pub batch_size: u32,
    pub ubatch_size: u32,
    pub kv_unified: bool,
    pub no_mmap: bool,
    pub mlock: bool,
    pub no_kv_offload: bool,
    pub oom_score_adj: i32,
    pub max_vram_mb: u32,
    pub max_threads: u32,
    pub device_index: i32,
    pub backend: BackendMode,
    pub idle_timeout_ms: u32,
    pub auto_provision_server: bool,
}

impl ServerConfig {
    pub fn new(model: impl Into<PathBuf>) -> Self {
        Self {
            model: model.into(),
            server: None,
            alias: "local".into(),
            device: None,
            port: 0,
            context: 65536,
            parallel: 1,
            threads: 0,
            reasoning: ReasoningMode::Auto,
            auto_scale: true,
            n_gpu_layers: None,
            cache_type_k: None,
            cache_type_v: None,
            fit: None,
            flash_attn: None,
            spec_type: None,
            draft_model: None,
            draft_n_max: 0,
            batch_size: 0,
            ubatch_size: 0,
            kv_unified: false,
            no_mmap: false,
            mlock: false,
            no_kv_offload: false,
            oom_score_adj: 900,
            max_vram_mb: 0,
            max_threads: 0,
            device_index: -1,
            backend: BackendMode::Auto,
            idle_timeout_ms: 0,
            auto_provision_server: false,
        }
    }

    pub fn max_vram_mb(mut self, mb: u32) -> Self {
        self.max_vram_mb = mb;
        self
    }

    pub fn max_threads(mut self, n: u32) -> Self {
        self.max_threads = n;
        self
    }

    pub fn device_index(mut self, idx: i32) -> Self {
        self.device_index = idx;
        self
    }

    pub fn backend(mut self, mode: BackendMode) -> Self {
        self.backend = mode;
        self
    }

    pub fn idle_timeout(mut self, dur: Duration) -> Self {
        self.idle_timeout_ms = dur.as_millis().min(u32::MAX as u128) as u32;
        self
    }

    pub fn context(mut self, ctx: u32) -> Self {
        self.context = ctx;
        self
    }

    pub fn reasoning(mut self, mode: ReasoningMode) -> Self {
        self.reasoning = mode;
        self
    }

    pub fn spec_type(mut self, s: impl Into<String>) -> Self {
        self.spec_type = Some(s.into());
        self
    }

    pub fn draft_model(mut self, p: impl Into<PathBuf>) -> Self {
        self.draft_model = Some(p.into());
        self
    }

    pub fn auto_scale(mut self, enabled: bool) -> Self {
        self.auto_scale = enabled;
        self
    }

    pub fn auto_provision_server(mut self, enabled: bool) -> Self {
        self.auto_provision_server = enabled;
        self
    }

    fn with_raw<R>(&self, f: impl FnOnce(&sys::alf_server_config_t) -> R) -> Result<R> {
        let opt_cstr = |s: &Option<String>| -> Result<Option<CString>> {
            match s {
                Some(v) => Ok(Some(
                    CString::new(v.as_str()).map_err(|_| Error::InvalidArg("NUL in config".into()))?,
                )),
                None => Ok(None),
            }
        };
        let opt_pstr = |p: &Option<PathBuf>| -> Result<Option<CString>> {
            match p {
                Some(v) => Ok(Some(
                    CString::new(v.to_string_lossy().as_ref())
                        .map_err(|_| Error::InvalidArg("NUL in path".into()))?,
                )),
                None => Ok(None),
            }
        };

        let c_model = CString::new(self.model.to_string_lossy().as_ref())
            .map_err(|_| Error::InvalidArg("NUL in model path".into()))?;
        let c_server = opt_pstr(&self.server)?;
        let c_alias = CString::new(self.alias.as_str())
            .map_err(|_| Error::InvalidArg("NUL in alias".into()))?;
        let c_device = opt_cstr(&self.device)?;
        let c_ngl = opt_cstr(&self.n_gpu_layers)?;
        let c_ck = opt_cstr(&self.cache_type_k)?;
        let c_cv = opt_cstr(&self.cache_type_v)?;
        let c_fit = opt_cstr(&self.fit)?;
        let c_fa = opt_cstr(&self.flash_attn)?;
        let c_spec = opt_cstr(&self.spec_type)?;
        let c_draft = opt_pstr(&self.draft_model)?;

        crate::error::check_abi()?;
        let mut raw = unsafe { sys::alf_server_config_default() };
        raw.model = c_model.as_ptr();
        raw.server = c_server.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.alias = c_alias.as_ptr();
        raw.device = c_device.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.port = self.port;
        raw.context = self.context;
        raw.parallel = self.parallel;
        raw.threads = self.threads;
        raw.reasoning = match self.reasoning {
            ReasoningMode::Auto => 0,
            ReasoningMode::On => 1,
            ReasoningMode::Off => 2,
        };
        raw.auto_scale = if self.auto_scale { 1 } else { 0 };
        raw.n_gpu_layers = c_ngl.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.cache_type_k = c_ck.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.cache_type_v = c_cv.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.fit = c_fit.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.flash_attn = c_fa.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.spec_type = c_spec.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.draft_model = c_draft.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        raw.draft_n_max = self.draft_n_max;
        raw.batch_size = self.batch_size;
        raw.ubatch_size = self.ubatch_size;
        raw.kv_unified = if self.kv_unified { 1 } else { 0 };
        raw.no_mmap = if self.no_mmap { 1 } else { 0 };
        raw.mlock = if self.mlock { 1 } else { 0 };
        raw.no_kv_offload = if self.no_kv_offload { 1 } else { 0 };
        raw.oom_score_adj = self.oom_score_adj;
        raw.max_vram_mb = self.max_vram_mb;
        raw.max_threads = self.max_threads;
        raw.device_index = self.device_index;
        raw.backend = self.backend.to_raw();
        raw.idle_timeout_ms = self.idle_timeout_ms;
        raw.auto_provision_server = if self.auto_provision_server { 1 } else { 0 };

        Ok(f(&raw))
    }
}

struct ServerInner {
    ptr: *mut sys::alf_server_t,
}

unsafe impl Send for ServerInner {}
unsafe impl Sync for ServerInner {}

impl Drop for ServerInner {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { sys::alf_server_free(self.ptr) };
        }
    }
}

#[derive(Clone)]
pub struct LocalServer {
    inner: Arc<ServerInner>,
}

impl LocalServer {
    pub(crate) fn as_raw(&self) -> *mut sys::alf_server_t {
        self.inner.ptr
    }

    pub fn new(config: &ServerConfig) -> Result<Self> {
        let mut ptr = std::ptr::null_mut();
        let rc = config.with_raw(|raw| unsafe { sys::alf_server_create(raw, &mut ptr) })?;
        check_status(rc)?;
        Ok(Self { inner: Arc::new(ServerInner { ptr }) })
    }

    pub fn start(&self, log_file: Option<&PathBuf>) -> Result<()> {
        let c_log = match log_file {
            Some(p) => Some(
                CString::new(p.to_string_lossy().as_ref())
                    .map_err(|_| Error::InvalidArg("NUL in log path".into()))?,
            ),
            None => None,
        };
        check_status(unsafe {
            sys::alf_server_start(
                self.inner.ptr,
                c_log.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            )
        })
    }

    pub fn wait_ready(&self, timeout: Duration) -> bool {
        let ms = timeout.as_millis().min(u32::MAX as u128) as u32;
        unsafe { sys::alf_server_wait_ready(self.inner.ptr, ms) != 0 }
    }

    pub fn stop(&self, graceful_timeout: Duration) {
        let ms = graceful_timeout.as_millis().min(u32::MAX as u128) as u32;
        unsafe { sys::alf_server_stop(self.inner.ptr, ms) };
    }

    pub fn unload(&self, graceful_timeout: Duration) -> Result<()> {
        let ms = graceful_timeout.as_millis().min(u32::MAX as u128) as u32;
        check_status(unsafe { sys::alf_server_unload(self.inner.ptr, ms) })
    }

    pub fn ensure_loaded(&self, timeout: Duration) -> Result<()> {
        let ms = timeout.as_millis().min(u32::MAX as u128) as u32;
        check_status(unsafe { sys::alf_server_ensure_loaded(self.inner.ptr, ms) })
    }

    pub fn switch_model(&self, new_config: &ServerConfig, timeout: Duration) -> Result<()> {
        let ms = timeout.as_millis().min(u32::MAX as u128) as u32;
        let rc = new_config
            .with_raw(|raw| unsafe { sys::alf_server_switch_model(self.inner.ptr, raw, ms) })?;
        check_status(rc)
    }

    pub fn touch_activity(&self) {
        unsafe { sys::alf_server_touch_activity(self.inner.ptr) };
    }

    pub fn is_running(&self) -> bool {
        unsafe { sys::alf_server_is_running(self.inner.ptr) != 0 }
    }

    pub fn state(&self) -> ServerState {
        ServerState::from_raw(unsafe { sys::alf_server_state(self.inner.ptr) })
    }

    pub fn port(&self) -> u16 {
        unsafe { sys::alf_server_port(self.inner.ptr) }
    }

    pub fn base_url(&self) -> Result<String> {
        let mut buf = [0u8; 256];
        check_status(unsafe {
            sys::alf_server_base_url(self.inner.ptr, buf.as_mut_ptr() as *mut _, buf.len())
        })?;
        Ok(unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
            .to_string_lossy()
            .into_owned())
    }

    pub fn active_backend(&self) -> Result<String> {
        let mut buf = [0u8; 64];
        check_status(unsafe {
            sys::alf_server_active_backend(self.inner.ptr, buf.as_mut_ptr() as *mut _, buf.len())
        })?;
        Ok(unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
            .to_string_lossy()
            .into_owned())
    }

    pub fn resource_usage(&self) -> Result<ResourceUsage> {
        let mut raw = sys::alf_resource_usage_t {
            struct_size: std::mem::size_of::<sys::alf_resource_usage_t>() as u32,
            ..Default::default()
        };
        check_status(unsafe { sys::alf_server_get_resource_usage(self.inner.ptr, &mut raw) })?;
        Ok(ResourceUsage {
            state: ServerState::from_raw(raw.state),
            rss_mb: raw.rss_mb,
            estimated_vram_mb: raw.estimated_vram_mb,
            vram_budget_mb: raw.vram_budget_mb,
            active_threads: raw.active_threads,
            vram_budget_is_advisory: raw.vram_budget_is_advisory != 0,
            idle_elapsed_ms: raw.idle_elapsed_ms,
        })
    }

    #[cfg(feature = "async")]
    pub async fn start_async(&self, log_file: Option<PathBuf>) -> Result<()> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.start(log_file.as_ref()))
            .await
            .map_err(|e| Error::Runtime(format!("server start task join error: {e}")))?
    }

    #[cfg(feature = "async")]
    pub async fn wait_ready_async(&self, timeout: Duration) -> Result<bool> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.wait_ready(timeout))
            .await
            .map_err(|e| Error::Runtime(format!("server wait_ready task join error: {e}")))
    }

    #[cfg(feature = "async")]
    pub async fn stop_async(&self, graceful_timeout: Duration) -> Result<()> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.stop(graceful_timeout))
            .await
            .map_err(|e| Error::Runtime(format!("server stop task join error: {e}")))
    }

    #[cfg(feature = "async")]
    pub async fn unload_async(&self, graceful_timeout: Duration) -> Result<()> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.unload(graceful_timeout))
            .await
            .map_err(|e| Error::Runtime(format!("server unload task join error: {e}")))?
    }

    #[cfg(feature = "async")]
    pub async fn ensure_loaded_async(&self, timeout: Duration) -> Result<()> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.ensure_loaded(timeout))
            .await
            .map_err(|e| Error::Runtime(format!("server ensure_loaded task join error: {e}")))?
    }

    #[cfg(feature = "async")]
    pub async fn switch_model_async(&self, new_config: ServerConfig, timeout: Duration) -> Result<()> {
        let srv = self.clone();
        tokio::task::spawn_blocking(move || srv.switch_model(&new_config, timeout))
            .await
            .map_err(|e| Error::Runtime(format!("server switch_model task join error: {e}")))?
    }
}
