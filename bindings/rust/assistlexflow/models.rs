use crate::cancel::CancelToken;
use crate::error::{check_status, Error, Result};
use crate::sys;
use std::ffi::{CStr, CString};
use std::os::raw::{c_int, c_void};
use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct ModelCapabilities {
    pub thinking: bool,
    pub default_thinking: bool,
    pub mtp: bool,
    pub speculative_draft: bool,
    pub vision: bool,
    pub audio: bool,
    pub video: bool,
    pub tool_calling: bool,
    pub streaming: bool,
}

#[derive(Debug, Clone)]
pub struct ModelSpec {
    pub kind: String,
    pub name: String,
    pub family: String,
    pub quant: String,
    pub role: String,
    pub filename: String,
    pub url: String,
    pub sha256: Option<String>,
    pub min_vram_mb: u32,
    pub min_ram_mb: u32,
    pub estimated_vram_mb: u32,
    pub estimated_ram_mb: u32,
    pub max_context: u32,
    pub recommended_context: u32,
    pub recommended_profile: String,
    pub recommended_reasoning: String,
    pub recommended_spec_type: Option<String>,
    pub download_size_mb: Option<f64>,
    pub languages: Vec<String>,
    pub language_count: u32,
    pub multilingual: bool,
    pub capabilities: ModelCapabilities,
}

pub fn catalog_json() -> Result<String> {
    let mut ptr = std::ptr::null_mut();
    let mut len: usize = 0;
    crate::error::check_abi()?;
    check_status(unsafe { sys::alf_catalog_get_json(&mut ptr, &mut len) })?;
    if ptr.is_null() {
        return Err(Error::Runtime("null catalog buffer".into()));
    }
    let slice = unsafe { std::slice::from_raw_parts(ptr as *const u8, len) };
    let out = String::from_utf8_lossy(slice).into_owned();
    unsafe { sys::alf_string_free(ptr) };
    Ok(out)
}

pub fn default_cache_root() -> Result<PathBuf> {
    let mut buf = vec![0u8; 1024];
    crate::error::check_abi()?;
    check_status(unsafe {
        sys::alf_model_default_cache_root(buf.as_mut_ptr() as *mut _, buf.len())
    })?;
    let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
        .to_string_lossy()
        .into_owned();
    Ok(PathBuf::from(s))
}

pub fn default_cache_dir() -> Result<PathBuf> {
    let mut buf = vec![0u8; 1024];
    crate::error::check_abi()?;
    check_status(unsafe {
        sys::alf_model_default_cache_dir(buf.as_mut_ptr() as *mut _, buf.len())
    })?;
    let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
        .to_string_lossy()
        .into_owned();
    Ok(PathBuf::from(s))
}

pub fn default_runtime_dir(version: Option<&str>) -> Result<PathBuf> {
    let c_ver = match version {
        Some(v) => Some(CString::new(v).map_err(|_| Error::InvalidArg("NUL in version".into()))?),
        None => None,
    };
    let mut buf = vec![0u8; 1024];
    crate::error::check_abi()?;
    check_status(unsafe {
        sys::alf_runtime_default_dir(
            c_ver.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            buf.as_mut_ptr() as *mut _,
            buf.len(),
        )
    })?;
    let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
        .to_string_lossy()
        .into_owned();
    Ok(PathBuf::from(s))
}

// Native workers may report progress from any thread. Keep even non-Send
// closures on their caller thread and synchronously return their decision.
fn with_progress<F, T>(callback: Option<F>, run: T) -> Result<()>
where
    F: FnMut(u64, u64) -> bool,
    T: FnOnce(sys::alf_download_progress_cb_t, *mut c_void) -> Result<()> + Send,
{
    use std::sync::mpsc::{sync_channel, SyncSender};
    type Reports = SyncSender<(u64, u64, SyncSender<bool>)>;

    extern "C" fn report(done: u64, total: u64, data: *mut c_void) -> c_int {
        std::panic::catch_unwind(|| {
            // The sender lives until the synchronous native call returns.
            let tx = unsafe { &*data.cast::<Reports>() };
            let (reply, answer) = sync_channel(0);
            if tx.send((done, total, reply)).is_ok() && answer.recv() == Ok(true) {
                return 0;
            }
            1
        }).unwrap_or(1)
    }

    crate::error::check_abi()?;
    let Some(mut callback) = callback else {
        return run(None, std::ptr::null_mut());
    };
    std::thread::scope(|scope| {
        let (tx, rx): (Reports, _) = sync_channel(0);
        let worker = scope.spawn(move || run(Some(report), std::ptr::addr_of!(tx).cast_mut().cast()));
        for (done, total, reply) in rx {
            let _ = reply.send(callback(done, total));
        }
        worker.join().expect("native download worker failed")
    })
}

pub fn ensure_llama_server<F>(
    version: Option<&str>,
    cache_dir: Option<&Path>,
    cancel: Option<&CancelToken>,
    on_progress: Option<F>,
) -> Result<PathBuf>
where
    F: FnMut(u64, u64) -> bool,
{
    let c_ver = match version {
        Some(v) => Some(CString::new(v).map_err(|_| Error::InvalidArg("NUL in version".into()))?),
        None => None,
    };
    let c_dir = match cache_dir {
        Some(p) => Some(
            CString::new(p.to_string_lossy().as_ref())
                .map_err(|_| Error::InvalidArg("NUL in cache_dir".into()))?,
        ),
        None => None,
    };
    let mut buf = vec![0u8; 2048];
    with_progress(on_progress, |cb_fn, cb_data| unsafe {
        check_status(sys::alf_runtime_ensure_server(
            c_ver.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            c_dir.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            cancel.map_or(std::ptr::null_mut(), CancelToken::as_raw),
            cb_fn,
            cb_data,
            buf.as_mut_ptr() as *mut _,
            buf.len(),
        ))
    })?;
    let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
        .to_string_lossy()
        .into_owned();
    Ok(PathBuf::from(s))
}

pub fn verify_sha256(file_path: impl AsRef<Path>, expected_hex: &str) -> Result<()> {
    let c_path = CString::new(file_path.as_ref().to_string_lossy().as_ref())
        .map_err(|_| Error::InvalidArg("file path contains NUL".into()))?;
    let c_hex = CString::new(expected_hex)
        .map_err(|_| Error::InvalidArg("sha256 contains NUL".into()))?;
    crate::error::check_abi()?;
    check_status(unsafe { sys::alf_model_verify_sha256(c_path.as_ptr(), c_hex.as_ptr()) })
}

#[derive(Debug, Clone)]
pub struct ModelManager {
    cache_dir: Option<PathBuf>,
}

impl Default for ModelManager {
    fn default() -> Self {
        Self::new(None)
    }
}

impl ModelManager {
    pub fn new(cache_dir: Option<PathBuf>) -> Self {
        Self { cache_dir }
    }

    pub fn cache_dir(&self) -> Result<PathBuf> {
        match &self.cache_dir {
            Some(p) => Ok(p.clone()),
            None => default_cache_dir(),
        }
    }

    pub fn resolve_cached(
        &self,
        kind: &str,
        name_or_family: &str,
        quant: &str,
    ) -> Result<PathBuf> {
        self.resolve_cached_with_verify(kind, name_or_family, quant, false)
    }

    pub fn resolve_cached_with_verify(
        &self,
        kind: &str,
        name_or_family: &str,
        quant: &str,
        verify: bool,
    ) -> Result<PathBuf> {
        let c_kind = CString::new(kind).map_err(|_| Error::InvalidArg("NUL in kind".into()))?;
        let c_name =
            CString::new(name_or_family).map_err(|_| Error::InvalidArg("NUL in name".into()))?;
        let c_quant = CString::new(quant).map_err(|_| Error::InvalidArg("NUL in quant".into()))?;
        let c_dir = match &self.cache_dir {
            Some(p) => Some(
                CString::new(p.to_string_lossy().as_ref())
                    .map_err(|_| Error::InvalidArg("NUL in cache_dir".into()))?,
            ),
            None => None,
        };
        let mut buf = vec![0u8; 2048];
        crate::error::check_abi()?;
        check_status(unsafe {
            sys::alf_model_resolve_cached(
                c_kind.as_ptr(),
                c_name.as_ptr(),
                c_quant.as_ptr(),
                c_dir.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
                if verify { 1 } else { 0 },
                buf.as_mut_ptr() as *mut _,
                buf.len(),
            )
        })?;
        let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
            .to_string_lossy()
            .into_owned();
        Ok(PathBuf::from(s))
    }

    /// Downloads, verifies SHA-256, and caches the requested catalog model.
    /// Return `false` from `on_progress` to cancel.
    pub fn download<F>(
        &self,
        kind: &str,
        name_or_family: &str,
        quant: &str,
        cancel: Option<&CancelToken>,
        on_progress: Option<F>,
    ) -> Result<PathBuf>
    where
        F: FnMut(u64, u64) -> bool,
    {
        let c_kind = CString::new(kind).map_err(|_| Error::InvalidArg("NUL in kind".into()))?;
        let c_name =
            CString::new(name_or_family).map_err(|_| Error::InvalidArg("NUL in name".into()))?;
        let c_quant = CString::new(quant).map_err(|_| Error::InvalidArg("NUL in quant".into()))?;
        let c_dir = match &self.cache_dir {
            Some(p) => Some(
                CString::new(p.to_string_lossy().as_ref())
                    .map_err(|_| Error::InvalidArg("NUL in cache_dir".into()))?,
            ),
            None => None,
        };
        let mut buf = vec![0u8; 2048];
        with_progress(on_progress, |cb_fn, cb_data| unsafe {
            check_status(sys::alf_model_download(
                c_kind.as_ptr(),
                c_name.as_ptr(),
                c_quant.as_ptr(),
                c_dir.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
                cancel.map_or(std::ptr::null_mut(), CancelToken::as_raw),
                cb_fn,
                cb_data,
                buf.as_mut_ptr() as *mut _,
                buf.len(),
            ))
        })?;
        let s = unsafe { CStr::from_ptr(buf.as_ptr() as *const _) }
            .to_string_lossy()
            .into_owned();
        Ok(PathBuf::from(s))
    }

    pub fn delete(&self, kind: &str, name_or_family: &str, quant: &str) -> Result<()> {
        let c_kind = CString::new(kind).map_err(|_| Error::InvalidArg("NUL in kind".into()))?;
        let c_name =
            CString::new(name_or_family).map_err(|_| Error::InvalidArg("NUL in name".into()))?;
        let c_quant = CString::new(quant).map_err(|_| Error::InvalidArg("NUL in quant".into()))?;
        let c_dir = match &self.cache_dir {
            Some(p) => Some(
                CString::new(p.to_string_lossy().as_ref())
                    .map_err(|_| Error::InvalidArg("NUL in cache_dir".into()))?,
            ),
            None => None,
        };
        crate::error::check_abi()?;
        check_status(unsafe {
            sys::alf_model_delete(
                c_kind.as_ptr(),
                c_name.as_ptr(),
                c_quant.as_ptr(),
                c_dir.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            )
        })
    }

    #[cfg(feature = "async")]
    pub async fn download_async(
        &self,
        kind: String,
        name_or_family: String,
        quant: String,
        cancel: Option<CancelToken>,
    ) -> Result<PathBuf> {
        let mgr = self.clone();
        tokio::task::spawn_blocking(move || {
            mgr.download::<fn(u64, u64) -> bool>(&kind, &name_or_family, &quant, cancel.as_ref(), None)
        })
        .await
        .map_err(|e| Error::Runtime(format!("download task join error: {e}")))?
    }
}

#[cfg(feature = "serde")]
pub fn parse_catalog() -> Result<Vec<ModelSpec>> {
    let raw = catalog_json()?;
    let val: serde_json::Value =
        serde_json::from_str(&raw).map_err(|e| Error::Json(e.to_string()))?;
    let models = val
        .get("models")
        .and_then(|v| v.as_array())
        .ok_or_else(|| Error::Json("catalog missing models array".into()))?;
    let default_ctx = val
        .get("default_context")
        .and_then(|v| v.as_u64())
        .unwrap_or(65536) as u32;

    let mut out = Vec::with_capacity(models.len());
    for m in models {
        let caps = m.get("capabilities");
        out.push(ModelSpec {
            kind: m.get("kind").and_then(|v| v.as_str()).unwrap_or("llm").into(),
            name: m.get("name").and_then(|v| v.as_str()).unwrap_or("").into(),
            family: m.get("family").and_then(|v| v.as_str()).unwrap_or("").into(),
            quant: m.get("quant").and_then(|v| v.as_str()).unwrap_or("").into(),
            role: m.get("role").and_then(|v| v.as_str()).unwrap_or("").into(),
            filename: m.get("filename").and_then(|v| v.as_str()).unwrap_or("").into(),
            url: m.get("url").and_then(|v| v.as_str()).unwrap_or("").into(),
            sha256: m.get("sha256").and_then(|v| v.as_str()).map(String::from),
            min_vram_mb: m.get("min_vram_mb").and_then(|v| v.as_u64()).unwrap_or(0) as u32,
            min_ram_mb: m.get("min_ram_mb").and_then(|v| v.as_u64()).unwrap_or(0) as u32,
            estimated_vram_mb: m
                .get("estimated_vram_mb")
                .and_then(|v| v.as_u64())
                .unwrap_or(0) as u32,
            estimated_ram_mb: m
                .get("estimated_ram_mb")
                .and_then(|v| v.as_u64())
                .unwrap_or(0) as u32,
            max_context: m
                .get("max_context")
                .and_then(|v| v.as_u64())
                .unwrap_or(default_ctx as u64) as u32,
            recommended_context: m
                .get("recommended_context")
                .and_then(|v| v.as_u64())
                .unwrap_or(default_ctx as u64) as u32,
            recommended_profile: m
                .get("recommended_profile")
                .and_then(|v| v.as_str())
                .unwrap_or("balanced")
                .into(),
            recommended_reasoning: m
                .get("recommended_reasoning")
                .and_then(|v| v.as_str())
                .unwrap_or("off")
                .into(),
            recommended_spec_type: m
                .get("recommended_spec_type")
                .and_then(|v| v.as_str())
                .map(String::from),
            download_size_mb: m.get("download_size_mb").and_then(|v| v.as_f64()),
            languages: m
                .get("languages")
                .and_then(|v| v.as_array())
                .map(|arr| {
                    arr.iter()
                        .filter_map(|x| x.as_str().map(String::from))
                        .collect()
                })
                .unwrap_or_default(),
            language_count: m.get("language_count").and_then(|v| v.as_u64()).unwrap_or(0) as u32,
            multilingual: m.get("multilingual").and_then(|v| v.as_bool()).unwrap_or(false),
            capabilities: ModelCapabilities {
                thinking: caps.and_then(|c| c.get("thinking")).and_then(|v| v.as_bool()).unwrap_or(false),
                default_thinking: caps.and_then(|c| c.get("default_thinking")).and_then(|v| v.as_bool()).unwrap_or(false),
                mtp: caps.and_then(|c| c.get("mtp")).and_then(|v| v.as_bool()).unwrap_or(m.get("mtp").and_then(|v| v.as_bool()).unwrap_or(false)),
                speculative_draft: caps.and_then(|c| c.get("speculative_draft")).and_then(|v| v.as_bool()).unwrap_or(false),
                vision: caps.and_then(|c| c.get("vision")).and_then(|v| v.as_bool()).unwrap_or(false),
                audio: caps.and_then(|c| c.get("audio")).and_then(|v| v.as_bool()).unwrap_or(false),
                video: caps.and_then(|c| c.get("video")).and_then(|v| v.as_bool()).unwrap_or(false),
                tool_calling: caps.and_then(|c| c.get("tool_calling")).and_then(|v| v.as_bool()).unwrap_or(false),
                streaming: caps.and_then(|c| c.get("streaming")).and_then(|v| v.as_bool()).unwrap_or(false),
            },
        });
    }
    Ok(out)
}

#[test]
fn progress_stays_on_caller_and_can_cancel() {
    let caller = std::thread::current().id();
    let seen = std::rc::Rc::new(std::cell::Cell::new(0));
    with_progress(
        Some(|done, total| {
            assert_eq!(caller, std::thread::current().id());
            seen.set(done + total);
            false
        }),
        |cb, data| {
            assert_eq!(cb.unwrap()(3, 5, data), 1);
            Ok(())
        },
    ).unwrap();
    assert_eq!(seen.get(), 8);
}
