from __future__ import annotations

from ctypes import byref, sizeof

from ._native import AlfHardwareProfile, check, lib
from .types import HardwareProfile

_DEVICE_MAP = {0: "cpu", 1: "igpu", 2: "gpu"}


def version() -> str:
    raw = lib().alf_version()
    return raw.decode("utf-8") if raw else ""


def abi_version() -> int:
    return int(lib().alf_abi_version())


def hardware_profile() -> HardwareProfile:
    p = AlfHardwareProfile()
    p.struct_size = sizeof(AlfHardwareProfile)
    check(lib().alf_get_hardware_profile(byref(p)))
    return HardwareProfile(
        best_device=_DEVICE_MAP.get(int(p.best_device), "cpu"),
        vram_total_mb=int(p.vram_total_mb),
        vram_free_mb=int(p.vram_free_mb),
        ram_total_mb=int(p.ram_total_mb),
        ram_available_mb=int(p.ram_available_mb),
        cpu_cores=int(p.cpu_cores),
        cuda_available=bool(p.cuda_available),
        vulkan_available=bool(p.vulkan_available),
        metal_available=bool(p.metal_available),
        best_backend=bytes(p.best_backend).split(b"\x00", 1)[0].decode("utf-8", errors="replace"),
        gpu_name=bytes(p.gpu_name).split(b"\x00", 1)[0].decode("utf-8", errors="replace"),
    )
