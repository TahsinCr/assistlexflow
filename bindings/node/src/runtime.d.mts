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

export function version(): string;
export function abiVersion(): number;
export function hardwareProfile(): HardwareProfile;
