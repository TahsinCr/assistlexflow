import { findBundledServer, isCudaPluginAvailable, native } from './_addon.mjs';
import { defaultRegistry } from './models.mjs';

export function version() {
  return native.version();
}

export function abiVersion() {
  return native.abiVersion();
}

export function hardwareProfile() {
  return native.hardwareProfile();
}

export function capabilities() {
  const code = abiVersion();
  const abiStr = `${(code >>> 16) & 0xff}.${(code >>> 8) & 0xff}.${code & 0xff}`;
  const hw = hardwareProfile();
  return {
    version: version(),
    abiVersion: abiStr,
    abiVersionCode: code,
    bestBackend: hw.bestBackend,
    cudaAvailable: hw.cudaAvailable,
    vulkanAvailable: hw.vulkanAvailable,
    metalAvailable: hw.metalAvailable,
    bundledServerAvailable: findBundledServer() !== null,
    cudaPluginAvailable: isCudaPluginAvailable(),
  };
}

export function recommendModel(role = null, maxVramMb = null, options = {}) {
  return defaultRegistry.recommend(role, maxVramMb, options);
}
