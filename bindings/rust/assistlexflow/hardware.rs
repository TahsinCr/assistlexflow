use crate::error::{check_status, Result};
use crate::sys;
use std::ffi::CStr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceType {
    Cpu,
    IGpu,
    Gpu,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum BackendMode {
    #[default]
    Auto,
    Cpu,
    Gpu,
    Vulkan,
    Metal,
    Cuda,
}

impl BackendMode {
    pub(crate) fn to_raw(self) -> sys::alf_backend_mode_t {
        match self {
            Self::Auto => sys::ALF_BACKEND_AUTO,
            Self::Cpu => sys::ALF_BACKEND_CPU,
            Self::Gpu => sys::ALF_BACKEND_GPU,
            Self::Vulkan => sys::ALF_BACKEND_VULKAN,
            Self::Metal => sys::ALF_BACKEND_METAL,
            Self::Cuda => sys::ALF_BACKEND_CUDA,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServerState {
    Stopped,
    Loading,
    Warm,
    IdleUnloaded,
    Failed,
}

impl ServerState {
    pub(crate) fn from_raw(raw: sys::alf_server_state_t) -> Self {
        match raw {
            sys::ALF_SERVER_LOADING => Self::Loading,
            sys::ALF_SERVER_WARM => Self::Warm,
            sys::ALF_SERVER_IDLE_UNLOADED => Self::IdleUnloaded,
            sys::ALF_SERVER_FAILED => Self::Failed,
            _ => Self::Stopped,
        }
    }
}

#[derive(Debug, Clone)]
pub struct HardwareProfile {
    pub best_device: DeviceType,
    pub vram_total_mb: u32,
    pub vram_free_mb: u32,
    pub ram_total_mb: u32,
    pub ram_available_mb: u32,
    pub cpu_cores: u32,
    pub cuda_available: bool,
    pub vulkan_available: bool,
    pub metal_available: bool,
    pub best_backend: String,
    pub gpu_name: String,
}

#[derive(Debug, Clone, Copy)]
pub struct ResourceUsage {
    pub state: ServerState,
    pub rss_mb: u32,
    pub estimated_vram_mb: u32,
    pub vram_budget_mb: u32,
    pub active_threads: u32,
    /// Always `true`: hard VRAM caps are not kernel-enforced by GGML backends.
    pub vram_budget_is_advisory: bool,
    pub idle_elapsed_ms: u64,
}

pub fn version() -> &'static str {
    unsafe { CStr::from_ptr(sys::alf_version()).to_str().unwrap_or("") }
}

pub fn abi_version() -> u32 {
    unsafe { sys::alf_abi_version() }
}

pub fn hardware_profile() -> Result<HardwareProfile> {
    crate::error::check_abi()?;
    let mut raw = sys::alf_hardware_profile_t {
        struct_size: std::mem::size_of::<sys::alf_hardware_profile_t>() as u32,
        best_device: sys::ALF_DEVICE_CPU,
        vram_total_mb: 0,
        vram_free_mb: 0,
        ram_total_mb: 0,
        ram_available_mb: 0,
        cpu_cores: 0,
        cuda_available: 0,
        vulkan_available: 0,
        metal_available: 0,
        best_backend: [0; 32],
        gpu_name: [0; 128],
    };
    check_status(unsafe { sys::alf_get_hardware_profile(&mut raw) })?;
    let best_device = match raw.best_device {
        sys::ALF_DEVICE_GPU => DeviceType::Gpu,
        sys::ALF_DEVICE_IGPU => DeviceType::IGpu,
        _ => DeviceType::Cpu,
    };
    let best_backend = unsafe { CStr::from_ptr(raw.best_backend.as_ptr()) }
        .to_string_lossy()
        .into_owned();
    let gpu_name = unsafe { CStr::from_ptr(raw.gpu_name.as_ptr()) }
        .to_string_lossy()
        .into_owned();
    Ok(HardwareProfile {
        best_device,
        vram_total_mb: raw.vram_total_mb,
        vram_free_mb: raw.vram_free_mb,
        ram_total_mb: raw.ram_total_mb,
        ram_available_mb: raw.ram_available_mb,
        cpu_cores: raw.cpu_cores,
        cuda_available: raw.cuda_available != 0,
        vulkan_available: raw.vulkan_available != 0,
        metal_available: raw.metal_available != 0,
        best_backend,
        gpu_name,
    })
}
