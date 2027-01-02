use crate::sys;
use std::ffi::CStr;
use thiserror::Error;

pub type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum Error {
    #[error("invalid argument: {0}")]
    InvalidArg(String),
    #[error("io error: {0}")]
    Io(String),
    #[error("json error: {0}")]
    Json(String),
    #[error("out of memory: {0}")]
    OutOfMemory(String),
    #[error("model load failed: {0}")]
    ModelLoad(String),
    #[error("context overflow: {0}")]
    ContextOverflow(String),
    #[error("operation cancelled: {0}")]
    Cancelled(String),
    #[error("timeout: {0}")]
    Timeout(String),
    #[error("not found: {0}")]
    NotFound(String),
    #[error("network error: {0}")]
    Network(String),
    #[error("checksum mismatch: {0}")]
    ChecksumMismatch(String),
    #[error("unsupported feature: {0}")]
    Unsupported(String),
    #[error("upstream HTTP {status}: {message}")]
    UpstreamHttp { status: u16, message: String },
    #[error("runtime error: {0}")]
    Runtime(String),
}

pub(crate) fn check_abi() -> Result<()> {
    static ABI: std::sync::OnceLock<u32> = std::sync::OnceLock::new();
    let actual = *ABI.get_or_init(|| unsafe { sys::alf_abi_version() });
    if actual != sys::ALF_ABI_VERSION {
        return Err(Error::Runtime(format!(
            "AssistLexFlow ABI mismatch: got {actual:#08x}, expected {:#08x}",
            sys::ALF_ABI_VERSION
        )));
    }
    Ok(())
}

pub(crate) fn last_error_string() -> String {
    unsafe {
        let p = sys::alf_last_error();
        if p.is_null() {
            return "unknown error".to_string();
        }
        CStr::from_ptr(p).to_string_lossy().into_owned()
    }
}

pub(crate) fn check_status(rc: sys::alf_status_t) -> Result<()> {
    if rc == sys::ALF_OK {
        return Ok(());
    }
    let msg = last_error_string();
    Err(match rc {
        sys::ALF_ERR_INVALID_ARG => Error::InvalidArg(msg),
        sys::ALF_ERR_IO => Error::Io(msg),
        sys::ALF_ERR_JSON => Error::Json(msg),
        sys::ALF_ERR_OOM => Error::OutOfMemory(msg),
        sys::ALF_ERR_MODEL_LOAD => Error::ModelLoad(msg),
        sys::ALF_ERR_CONTEXT_OVERFLOW => Error::ContextOverflow(msg),
        sys::ALF_ERR_CANCELLED => Error::Cancelled(msg),
        sys::ALF_ERR_TIMEOUT => Error::Timeout(msg),
        sys::ALF_ERR_NOT_FOUND => Error::NotFound(msg),
        sys::ALF_ERR_NETWORK => Error::Network(msg),
        sys::ALF_ERR_CHECKSUM => Error::ChecksumMismatch(msg),
        sys::ALF_ERR_UNSUPPORTED => Error::Unsupported(msg),
        _ => Error::Runtime(msg),
    })
}
