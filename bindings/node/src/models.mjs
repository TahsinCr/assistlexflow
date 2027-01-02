import { readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { NativeHandle, native } from './_addon.mjs';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const catalogPath = path.resolve(__dirname, '../../../manifests/models.catalog.json');
const catalog = JSON.parse(readFileSync(catalogPath, 'utf8'));

const PREFERRED_QUANTS = [
  'q4_k_m',
  'q4_k_s',
  'ud-q4_k_xl',
  'q5_k_m',
  'q5_k_s',
  'ud-q5_k_xl',
  'q6_k',
  'ud-q3_k_xl',
  'q8_0',
  'ud-q2_k_xl',
];

function quantRank(quant) {
  const idx = PREFERRED_QUANTS.indexOf(String(quant || '').toLowerCase());
  return idx === -1 ? 0 : PREFERRED_QUANTS.length - idx;
}

const rawEntries = catalog.models ?? catalog.families ?? [];

export const DEFAULT_CATALOG = Object.freeze(
  rawEntries.map((entry) =>
    Object.freeze({
      kind: entry.kind ?? 'llm',
      name: entry.name ?? entry.family,
      family: entry.family ?? entry.name,
      quant: entry.quant ?? '',
      role: entry.role ?? 'general_local_agent',
      repo: entry.repo ?? '',
      recommendedContext: entry.recommended_context ?? catalog.default_context ?? 65536,
      recommendedProfile: entry.recommended_profile ?? 'balanced',
      recommendedReasoning: entry.recommended_reasoning ?? 'off',
      recommendedSpecType: entry.recommended_spec_type ?? null,
      minVramMb: entry.min_vram_mb ?? 4096,
      minRamMb: entry.min_ram_mb ?? 4096,
      filename: entry.filename ?? null,
      url: entry.url ?? '',
      sha256: entry.sha256 ?? null,
      downloadSizeMb: entry.download_size_mb ?? null,
      mtp: Boolean(entry.mtp),
      notes: entry.notes ?? '',
    }),
  ),
);

export class ModelRegistry {
  constructor(models = DEFAULT_CATALOG) {
    this._catalog = [...models];
  }

  register(spec) {
    this._catalog.push(Object.freeze({ kind: 'llm', name: spec.family, quant: '', repo: '', url: '', minRamMb: 4096, downloadSizeMb: null, mtp: false, ...spec }));
  }

  listModels(role = null, options = {}) {
    let items = this._catalog;
    if (options.kind) {
      const k = String(options.kind).trim().toLowerCase();
      items = items.filter((m) => m.kind.toLowerCase() === k);
    }
    if (role) {
      const key = String(role).trim().toLowerCase();
      items = items.filter((m) => m.role.toLowerCase() === key);
    }
    if (options.family) {
      const f = String(options.family).trim().toLowerCase();
      items = items.filter((m) => m.family.toLowerCase() === f || m.name.toLowerCase() === f);
    }
    if (options.quant) {
      const q = String(options.quant).trim().toLowerCase();
      items = items.filter((m) => m.quant.toLowerCase() === q);
    }
    return [...items];
  }

  get(family, quant = null, kind = 'llm') {
    const key = String(family).trim().toLowerCase();
    const k = String(kind).trim().toLowerCase();
    const matches = this._catalog.filter(
      (m) => m.kind.toLowerCase() === k && (m.family.toLowerCase() === key || m.name.toLowerCase() === key),
    );
    if (matches.length === 0) return null;
    if (quant) {
      const q = String(quant).trim().toLowerCase();
      return matches.find((m) => m.quant.toLowerCase() === q) ?? null;
    }
    return [...matches].sort(
      (a, b) => (quantRank(b.quant) - quantRank(a.quant)) || (a.minVramMb - b.minVramMb),
    )[0];
  }

  recommend(role = null, maxVramMb = null, options = {}) {
    const kind = options.kind ?? 'llm';
    const family = options.family ?? null;
    const quant = options.quant ?? null;
    if (family && quant) {
      const exact = this.get(family, quant, kind);
      if (!exact) throw new Error(`Unknown quant '${quant}' for ${kind} model '${family}'`);
      return exact;
    }

    const candidates = this.listModels(role, { kind, family });
    if (candidates.length === 0) {
      throw new Error(`No catalog models matched kind=${String(kind)} role=${String(role)} family=${String(family)}`);
    }
    const vram = maxVramMb ?? native.hardwareProfile().vramTotalMb;
    if (vram > 0) {
      const fitting = candidates.filter((m) => m.minVramMb <= vram);
      if (fitting.length > 0) {
        return [...fitting].sort(
          (a, b) =>
            (b.minVramMb - a.minVramMb) ||
            (quantRank(b.quant) - quantRank(a.quant)) ||
            (b.recommendedContext - a.recommendedContext),
        )[0];
      }
    }
    return [...candidates].sort(
      (a, b) =>
        (a.minVramMb - b.minVramMb) ||
        (quantRank(b.quant) - quantRank(a.quant)) ||
        (b.recommendedContext - a.recommendedContext),
    )[0];
  }
}

export const defaultRegistry = new ModelRegistry();

export class CancelToken extends NativeHandle {
  constructor() {
    super(native.cancelTokenCreate(), native.close);
  }

  cancel() {
    if (!this.closed) native.cancelTokenCancel(this._h);
  }

  get isCancelled() {
    return !this.closed && native.cancelTokenIsCancelled(this._h);
  }
}

export async function ensureLlamaServer({
  version = null,
  cacheDir = null,
  cancelToken = null,
  onProgress = null,
} = {}) {
  return native.runtimeEnsureServer(
    version,
    cacheDir,
    cancelToken ? cancelToken._h : null,
    onProgress,
  );
}

export class ModelManager {
  constructor(cacheDir = null) {
    this._cacheDir = cacheDir ?? null;
  }

  get cacheDir() {
    return this._cacheDir ?? native.modelDefaultCacheDir();
  }

  async resolveCached(kind, nameOrFamily, quant, { verify = false } = {}) {
    return native.modelResolveCached(kind, nameOrFamily, quant, this._cacheDir, Boolean(verify));
  }

  async download(kind, nameOrFamily, quant, { cancelToken = null, onProgress = null } = {}) {
    return native.modelDownload(
      kind,
      nameOrFamily,
      quant,
      this._cacheDir,
      cancelToken ? cancelToken._h : null,
      onProgress,
    );
  }

  async delete(kind, nameOrFamily, quant) {
    await native.modelDelete(kind, nameOrFamily, quant, this._cacheDir);
  }
}
