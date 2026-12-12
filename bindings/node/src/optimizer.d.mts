export type ReasoningControl = 'unset' | 'off' | 'on' | boolean;
export type SamplingProfile = 'unset' | 'tool' | 'tool_strict' | 'balanced' | 'voice' | 'voice_fast';

export interface OptimizationConfig {
  compactTools?: string[];
  compactAllToolJson?: boolean;
  compactToolArguments?: boolean;
  compactToolSchemas?: boolean;
  sortToolsCanonically?: boolean;
  deduplicateToolOutputs?: boolean;
  dedupMinBytes?: number;
  ensureCachePrompt?: boolean;
  defaultSlotId?: number;
  pruneRedundantSchemaFields?: boolean;
  pruneOldToolOutputs?: boolean;
  keepRecentToolTurns?: number;
  pruneMinBytes?: number;
  prunePreviewBytes?: number;
  normalizeTextWhitespace?: boolean;
  defaultReasoning?: ReasoningControl;
  samplingProfile?: SamplingProfile;
}

export interface OptimizationStats {
  bytesIn: number;
  bytesOut: number;
  toolOutputsCompacted: number;
  toolArgumentsCompacted: number;
  toolOutputsDeduplicated: number;
  schemasCompacted: number;
  toolsSorted: number;
  durationUs: number;
  schemaFieldsPruned: number;
  toolOutputsPruned: number;
  whitespaceNormalized: number;
}

export interface OptimizeResult {
  body: string;
  stats: OptimizationStats;
}

export interface OptimizeOptions {
  slotOverride?: number;
  reasoningOverride?: ReasoningControl;
  profileOverride?: SamplingProfile;
}

export class RequestOptimizer {
  constructor(config?: OptimizationConfig);
  readonly closed: boolean;
  optimize(payload: string | Record<string, unknown>, options?: OptimizeOptions): OptimizeResult;
  close(): void;
  [Symbol.dispose](): void;
}
