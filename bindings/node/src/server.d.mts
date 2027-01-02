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
  readonly port: number;
  readonly baseUrl: string;
  readonly activeBackend: string;
  start(logFile?: string | null): void;
  waitReady(timeoutMs?: number): boolean;
  stop(gracefulTimeoutMs?: number): void;
  isRunning(): boolean;
  close(): void;
  [Symbol.dispose](): void;
}
