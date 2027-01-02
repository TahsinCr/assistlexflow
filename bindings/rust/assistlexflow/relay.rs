use crate::error::{check_status, Error, Result};
use crate::optimizer::OptimizationConfig;
use crate::server::LocalServer;
use crate::sys;
use std::ffi::CString;
use std::sync::Arc;

#[derive(Debug, Clone)]
pub struct RelayConfig {
    pub upstream: String,
    pub port: u16,
    pub max_connections: u32,
    pub max_body_bytes: usize,
    pub timeout_ms: u32,
    pub emit_stats_headers: bool,
    pub enable_repetition_guard: bool,
    pub optimization: OptimizationConfig,
}

impl RelayConfig {
    pub fn new(upstream: impl Into<String>) -> Self {
        Self {
            upstream: upstream.into(),
            port: 0,
            max_connections: 8,
            max_body_bytes: 8 * 1024 * 1024,
            timeout_ms: 120_000,
            emit_stats_headers: true,
            enable_repetition_guard: true,
            optimization: OptimizationConfig::default(),
        }
    }
}

pub type RelayStats = sys::alf_relay_stats_t;

struct RelayInner {
    ptr: *mut sys::alf_relay_t,
}

unsafe impl Send for RelayInner {}
unsafe impl Sync for RelayInner {}

impl Drop for RelayInner {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe {
                sys::alf_relay_stop(self.ptr);
                sys::alf_relay_free(self.ptr);
            }
        }
    }
}

#[derive(Clone)]
pub struct RelayServer {
    inner: Arc<RelayInner>,
}

impl RelayServer {
    pub fn new(config: &RelayConfig) -> Result<Self> {
        let c_up = CString::new(config.upstream.as_str())
            .map_err(|_| Error::InvalidArg("NUL in upstream".into()))?;
        let mut ptr = std::ptr::null_mut();
        let rc = config.optimization.with_raw(|opt_raw| {
            let mut raw = unsafe { sys::alf_relay_config_default() };
            raw.upstream = c_up.as_ptr();
            raw.port = config.port;
            raw.max_connections = config.max_connections;
            raw.max_body_bytes = config.max_body_bytes;
            raw.timeout_ms = config.timeout_ms;
            raw.emit_stats_headers = config.emit_stats_headers as i32;
            raw.enable_repetition_guard = config.enable_repetition_guard as i32;
            raw.optimization = *opt_raw;
            unsafe { sys::alf_relay_create(&raw, &mut ptr) }
        })?;
        check_status(rc)?;
        Ok(Self { inner: Arc::new(RelayInner { ptr }) })
    }

    pub fn attach_server(&self, server: &LocalServer) {
        unsafe { sys::alf_relay_attach_server(self.inner.ptr, server.as_raw()) };
    }

    pub fn start(&self) -> Result<()> {
        check_status(unsafe { sys::alf_relay_start(self.inner.ptr) })
    }

    pub fn stop(&self) {
        unsafe { sys::alf_relay_stop(self.inner.ptr) };
    }

    #[cfg(feature = "async")]
    pub async fn start_async(&self) -> Result<()> {
        let relay = self.clone();
        tokio::task::spawn_blocking(move || relay.start())
            .await
            .map_err(|e| Error::Runtime(format!("relay start task join error: {e}")))?
    }

    #[cfg(feature = "async")]
    pub async fn stop_async(&self) -> Result<()> {
        let relay = self.clone();
        tokio::task::spawn_blocking(move || relay.stop())
            .await
            .map_err(|e| Error::Runtime(format!("relay stop task join error: {e}")))
    }

    pub fn port(&self) -> u16 {
        unsafe { sys::alf_relay_port(self.inner.ptr) }
    }

    pub fn base_url(&self) -> String {
        format!("http://127.0.0.1:{}/v1", self.port())
    }

    pub fn stats(&self) -> Result<RelayStats> {
        let mut s = RelayStats::default();
        check_status(unsafe { sys::alf_relay_get_stats(self.inner.ptr, &mut s) })?;
        Ok(s)
    }
}
