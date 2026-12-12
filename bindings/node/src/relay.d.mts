import type { OptimizationConfig } from './optimizer.d.mts';

export interface RelayConfig {
  upstream?: string;
  port?: number;
  maxConnections?: number;
  maxBodyBytes?: number;
  timeoutMs?: number;
  emitStatsHeaders?: boolean;
  enableRepetitionGuard?: boolean;
  optimization?: OptimizationConfig;
}

export interface RelayStats {
  requestsTotal: number;
  requestsActive: number;
  requestsRejectedCapacity: number;
  requestsRejectedSize: number;
  upstreamErrors: number;
  bytesInTotal: number;
  bytesOutTotal: number;
  bytesSavedTotal: number;
  toolOutputsCompactedTotal: number;
  toolOutputsDeduplicatedTotal: number;
  optimizationUsTotal: number;
  streamsAbortedRepetition: number;
}

export class RelayServer {
  constructor(config?: RelayConfig);
  readonly closed: boolean;
  readonly port: number;
  readonly baseUrl: string;
  start(): void;
  stop(): void;
  stats(): RelayStats;
  close(): void;
  [Symbol.dispose](): void;
}
