import { readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { native } from './_addon.mjs';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const catalogPath = path.resolve(__dirname, '../../../manifests/models.catalog.json');
const catalog = JSON.parse(readFileSync(catalogPath, 'utf8'));

export const DEFAULT_CATALOG = Object.freeze(
  (catalog.families ?? []).map((entry) =>
    Object.freeze({
      family: entry.family,
      role: entry.role,
      recommendedContext: entry.recommended_context ?? catalog.default_context ?? 65536,
      recommendedProfile: entry.recommended_profile ?? 'balanced',
      recommendedReasoning: entry.recommended_reasoning ?? 'off',
      recommendedSpecType: entry.recommended_spec_type ?? null,
      minVramMb: entry.min_vram_mb ?? 4096,
      filename: entry.filename ?? null,
      sha256: entry.sha256 ?? null,
      notes: entry.notes ?? '',
    }),
  ),
);

export class ModelRegistry {
  constructor(models = DEFAULT_CATALOG) {
    this._catalog = [...models];
  }

  register(spec) {
    this._catalog.push(Object.freeze({ ...spec }));
  }

  listModels(role = null) {
    if (!role) return [...this._catalog];
    const key = String(role).trim().toLowerCase();
    return this._catalog.filter((m) => m.role.toLowerCase() === key);
  }

  get(family) {
    const key = String(family).trim().toLowerCase();
    return this._catalog.find((m) => m.family.toLowerCase() === key) ?? null;
  }

  recommend(role = null, maxVramMb = null) {
    const candidates = this.listModels(role);
    if (candidates.length === 0) {
      throw new Error(`No catalog models matched role=${String(role)}`);
    }
    const vram = maxVramMb ?? native.hardwareProfile().vramTotalMb;
    if (vram > 0) {
      const fitting = candidates.filter((m) => m.minVramMb <= vram);
      if (fitting.length > 0) {
        return [...fitting].sort(
          (a, b) => (b.minVramMb - a.minVramMb) || (b.recommendedContext - a.recommendedContext),
        )[0];
      }
    }
    return [...candidates].sort(
      (a, b) => (a.minVramMb - b.minVramMb) || (b.recommendedContext - a.recommendedContext),
    )[0];
  }
}

export const defaultRegistry = new ModelRegistry();
