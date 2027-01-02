import type { OptimizationConfig } from './optimizer.mjs';
import type { LocalServer } from './server.mjs';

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
  attachServer(server: LocalServer | null): void;
  start(): Promise<void>;
  stop(): Promise<void>;
  stats(): RelayStats;
  close(): Promise<void>;
  [Symbol.asyncDispose](): Promise<void>;
}
