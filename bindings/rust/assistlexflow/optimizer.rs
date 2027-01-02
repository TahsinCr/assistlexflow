use crate::error::{check_status, Error, Result};
use crate::sys;
use std::ffi::CString;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SamplingProfile {
    ToolStrict,
    Balanced,
    VoiceFast,
}

impl SamplingProfile {
    pub(crate) fn to_raw(self) -> i32 {
        match self {
            Self::ToolStrict => 1,
            Self::Balanced => 2,
            Self::VoiceFast => 3,
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct OptimizationConfig {
    pub compact_tools: Vec<String>,
    pub compact_all_tool_json: bool,
    pub compact_tool_arguments: bool,
    pub compact_tool_schemas: bool,
    pub sort_tools_canonically: bool,
    pub deduplicate_tool_outputs: bool,
    pub dedup_min_bytes: usize,
    pub ensure_cache_prompt: bool,
    pub default_slot_id: Option<i32>,
    pub prune_redundant_schema_fields: bool,
    pub prune_old_tool_outputs: bool,
    pub keep_recent_tool_turns: usize,
    pub prune_min_bytes: usize,
    pub prune_preview_bytes: usize,
    pub normalize_text_whitespace: bool,
    pub default_reasoning: Option<bool>,
    pub sampling_profile: Option<SamplingProfile>,
}

impl OptimizationConfig {
    pub(crate) fn with_raw<R>(&self, f: impl FnOnce(&sys::alf_optimization_config_t) -> R) -> Result<R> {
        let c_tools: Vec<CString> = self
            .compact_tools
            .iter()
            .map(|s| CString::new(s.as_str()).map_err(|_| Error::InvalidArg("NUL in tool name".into())))
            .collect::<Result<_>>()?;
        let ptrs: Vec<*const std::os::raw::c_char> = c_tools.iter().map(|s| s.as_ptr()).collect();

        crate::error::check_abi()?;
        let mut raw = unsafe { sys::alf_optimization_config_default() };
        if !ptrs.is_empty() {
            raw.compact_tools = ptrs.as_ptr();
            raw.compact_tools_count = ptrs.len();
        }
        raw.compact_all_tool_json = self.compact_all_tool_json as i32;
        raw.compact_tool_arguments = self.compact_tool_arguments as i32;
        raw.compact_tool_schemas = self.compact_tool_schemas as i32;
        raw.sort_tools_canonically = self.sort_tools_canonically as i32;
        raw.deduplicate_tool_outputs = self.deduplicate_tool_outputs as i32;
        if self.dedup_min_bytes > 0 {
            raw.dedup_min_bytes = self.dedup_min_bytes;
        }
        raw.ensure_cache_prompt = self.ensure_cache_prompt as i32;
        raw.default_slot_id = self.default_slot_id.unwrap_or(-1);
        raw.prune_redundant_schema_fields = self.prune_redundant_schema_fields as i32;
        raw.prune_old_tool_outputs = self.prune_old_tool_outputs as i32;
        if self.keep_recent_tool_turns > 0 {
            raw.keep_recent_tool_turns = self.keep_recent_tool_turns;
        }
        if self.prune_min_bytes > 0 {
            raw.prune_min_bytes = self.prune_min_bytes;
        }
        if self.prune_preview_bytes > 0 {
            raw.prune_preview_bytes = self.prune_preview_bytes;
        }
        raw.normalize_text_whitespace = self.normalize_text_whitespace as i32;
        raw.default_reasoning = match self.default_reasoning {
            None => -1,
            Some(false) => 0,
            Some(true) => 1,
        };
        raw.sampling_profile = self.sampling_profile.map_or(0, SamplingProfile::to_raw);
        Ok(f(&raw))
    }
}

pub type OptimizationStats = sys::alf_optimization_stats_t;

pub struct RequestOptimizer {
    ptr: *mut sys::alf_optimizer_t,
}

unsafe impl Send for RequestOptimizer {}
unsafe impl Sync for RequestOptimizer {}

impl Drop for RequestOptimizer {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { sys::alf_optimizer_free(self.ptr) };
        }
    }
}

impl RequestOptimizer {
    pub fn new(config: &OptimizationConfig) -> Result<Self> {
        let mut ptr = std::ptr::null_mut();
        let rc = config.with_raw(|raw| unsafe { sys::alf_optimizer_create(raw, &mut ptr) })?;
        check_status(rc)?;
        Ok(Self { ptr })
    }

    pub fn optimize_request(
        &self,
        input_json: &str,
        slot_override: Option<i32>,
        reasoning_override: Option<bool>,
        profile_override: Option<SamplingProfile>,
    ) -> Result<(String, OptimizationStats)> {
        let mut out_ptr = std::ptr::null_mut();
        let mut out_len: usize = 0;
        let mut stats = OptimizationStats::default();
        check_status(unsafe {
            sys::alf_optimizer_optimize_request_ex(
                self.ptr,
                input_json.as_ptr() as *const _,
                input_json.len(),
                slot_override.unwrap_or(-1),
                match reasoning_override {
                    None => -1,
                    Some(false) => 0,
                    Some(true) => 1,
                },
                profile_override.map_or(0, SamplingProfile::to_raw),
                &mut out_ptr,
                &mut out_len,
                &mut stats,
            )
        })?;
        if out_ptr.is_null() {
            return Err(Error::Runtime("null optimizer buffer".into()));
        }
        let slice = unsafe { std::slice::from_raw_parts(out_ptr as *const u8, out_len) };
        let body = String::from_utf8_lossy(slice).into_owned();
        unsafe { sys::alf_string_free(out_ptr) };
        Ok((body, stats))
    }
}
