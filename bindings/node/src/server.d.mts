export type ServerState = 'stopped' | 'loading' | 'warm' | 'idle_unloaded' | 'failed';

export interface ResourceUsage {
  state: ServerState;
  rssMb: number;
  estimatedVramMb: number;
  vramBudgetMb: number;
  activeThreads: number;
  vramBudgetIsAdvisory: boolean;
  idleElapsedMs: number;
}

export interface ServerConfig {
  model: string;
  server?: string;
  alias?: string;
  device?: string;
  port?: number;
  context?: number;
  parallel?: number;
  threads?: number;
  reasoning?: 'auto' | 'on' | 'off';
  autoScale?: boolean;
  nGpuLayers?: string;
  cacheTypeK?: string;
  cacheTypeV?: string;
  fit?: string;
  flashAttn?: string;
  specType?: string;
  draftModel?: string;
  draftNMax?: number;
  batchSize?: number;
  ubatchSize?: number;
  kvUnified?: boolean;
  noMmap?: boolean;
  mlock?: boolean;
  noKvOffload?: boolean;
  oomScoreAdj?: number | null;
  autoProvisionServer?: boolean;
}

export class LocalServer {
  constructor(config: ServerConfig);
  readonly closed: boolean;
  readonly state: ServerState;
  readonly port: number;
  readonly baseUrl: string;
  readonly activeBackend: string;
  start(logFile?: string | null): Promise<void>;
  waitReady(timeoutMs?: number): Promise<boolean>;
  stop(gracefulTimeoutMs?: number): Promise<void>;
  unload(gracefulTimeoutMs?: number): Promise<void>;
  ensureLoaded(timeoutMs?: number): Promise<void>;
  switchModel(newConfig: ServerConfig, timeoutMs?: number): Promise<void>;
  touchActivity(): void;
  isRunning(): boolean;
  resourceUsage(): ResourceUsage;
  close(): Promise<void>;
  [Symbol.asyncDispose](): Promise<void>;
}
