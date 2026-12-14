import type { ModelSpec, RecommendModelOptions } from './models.mjs';

export interface HardwareProfile {
  bestDevice: 'cpu' | 'igpu' | 'gpu';
  vramTotalMb: number;
  vramFreeMb: number;
  ramTotalMb: number;
  ramAvailableMb: number;
  cpuCores: number;
  cudaAvailable: boolean;
  vulkanAvailable: boolean;
  metalAvailable: boolean;
  bestBackend: string;
  gpuName: string;
}

export interface Capabilities {
  version: string;
  abiVersion: string;
  abiVersionCode: number;
  bestBackend: string;
  cudaAvailable: boolean;
  vulkanAvailable: boolean;
  metalAvailable: boolean;
  bundledServerAvailable: boolean;
  cudaPluginAvailable: boolean;
}

export function version(): string;
export function abiVersion(): number;
export function hardwareProfile(): HardwareProfile;
export function capabilities(): Capabilities;
export function recommendModel(
  role?: string | null,
  maxVramMb?: number | null,
  options?: RecommendModelOptions,
): ModelSpec;
