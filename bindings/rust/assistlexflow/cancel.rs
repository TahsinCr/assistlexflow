use crate::sys;
use std::sync::Arc;

#[derive(Clone)]
pub struct CancelToken {
    inner: Arc<RawCancelToken>,
}

impl std::fmt::Debug for CancelToken {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("CancelToken")
            .field("cancelled", &self.is_cancelled())
            .finish()
    }
}

struct RawCancelToken {
    ptr: *mut sys::alf_cancel_token_t,
}

unsafe impl Send for RawCancelToken {}
unsafe impl Sync for RawCancelToken {}

impl Drop for RawCancelToken {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { sys::alf_cancel_token_free(self.ptr) };
        }
    }
}

impl Default for CancelToken {
    fn default() -> Self {
        Self::new()
    }
}

impl CancelToken {
    pub fn new() -> Self {
        crate::error::check_abi().expect("incompatible AssistLexFlow library");
        let ptr = unsafe { sys::alf_cancel_token_create() };
        assert!(!ptr.is_null(), "failed to allocate alf_cancel_token_t");
        Self {
            inner: Arc::new(RawCancelToken { ptr }),
        }
    }

    pub fn cancel(&self) {
        unsafe { sys::alf_cancel_token_cancel(self.inner.ptr) };
    }

    pub fn is_cancelled(&self) -> bool {
        unsafe { sys::alf_cancel_token_is_cancelled(self.inner.ptr) != 0 }
    }

    pub(crate) fn as_raw(&self) -> *mut sys::alf_cancel_token_t {
        self.inner.ptr
    }
}
