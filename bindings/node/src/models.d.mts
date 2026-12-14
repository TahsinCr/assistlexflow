export interface ModelSpec {
  kind: string;
  name: string;
  family: string;
  quant: string;
  role: string;
  repo: string;
  recommendedContext: number;
  recommendedProfile: string;
  recommendedReasoning: string;
  recommendedSpecType: string | null;
  minVramMb: number;
  minRamMb: number;
  filename: string | null;
  url: string;
  sha256: string | null;
  downloadSizeMb: number | null;
  mtp: boolean;
  notes: string;
}

export interface ListModelsOptions {
  kind?: string | null;
  family?: string | null;
  quant?: string | null;
}

export interface RecommendModelOptions {
  kind?: string;
  family?: string | null;
  quant?: string | null;
}

export const DEFAULT_CATALOG: readonly ModelSpec[];

export class ModelRegistry {
  constructor(models?: readonly ModelSpec[]);
  register(spec: ModelSpec): void;
  listModels(role?: string | null, options?: ListModelsOptions): ModelSpec[];
  get(family: string, quant?: string | null, kind?: string): ModelSpec | null;
  recommend(role?: string | null, maxVramMb?: number | null, options?: RecommendModelOptions): ModelSpec;
}

export const defaultRegistry: ModelRegistry;
