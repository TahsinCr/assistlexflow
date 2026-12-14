export interface ModelSpec {
  family: string;
  role: string;
  recommendedContext: number;
  recommendedProfile: string;
  recommendedReasoning: string;
  recommendedSpecType: string | null;
  minVramMb: number;
  filename: string | null;
  sha256: string | null;
  notes: string;
}

export const DEFAULT_CATALOG: readonly ModelSpec[];

export class ModelRegistry {
  constructor(models?: readonly ModelSpec[]);
  register(spec: ModelSpec): void;
  listModels(role?: string | null): ModelSpec[];
  get(family: string): ModelSpec | null;
  recommend(role?: string | null, maxVramMb?: number | null): ModelSpec;
}

export const defaultRegistry: ModelRegistry;
