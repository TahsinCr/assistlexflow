import { NativeHandle, native, profileToC, reasoningToC } from './_addon.mjs';

export function encodeOptConfig(cfg = {}) {
  return {
    compactTools: cfg.compactTools ?? [],
    compactAllToolJson: Boolean(cfg.compactAllToolJson),
    compactToolArguments: Boolean(cfg.compactToolArguments),
    compactToolSchemas: Boolean(cfg.compactToolSchemas),
    sortToolsCanonically: Boolean(cfg.sortToolsCanonically),
    deduplicateToolOutputs: Boolean(cfg.deduplicateToolOutputs),
    dedupMinBytes: cfg.dedupMinBytes ?? 256,
    ensureCachePrompt: Boolean(cfg.ensureCachePrompt),
    defaultSlotId: cfg.defaultSlotId ?? -1,
    pruneRedundantSchemaFields: Boolean(cfg.pruneRedundantSchemaFields),
    pruneOldToolOutputs: Boolean(cfg.pruneOldToolOutputs),
    keepRecentToolTurns: cfg.keepRecentToolTurns ?? 2,
    pruneMinBytes: cfg.pruneMinBytes ?? 2048,
    prunePreviewBytes: cfg.prunePreviewBytes ?? 256,
    normalizeTextWhitespace: Boolean(cfg.normalizeTextWhitespace),
    defaultReasoning: reasoningToC(cfg.defaultReasoning),
    samplingProfile: profileToC(cfg.samplingProfile),
  };
}

export class RequestOptimizer extends NativeHandle {
  constructor(config = {}) {
    super(native.optimizerCreate(encodeOptConfig(config)), native.close);
  }

  optimize(payload, options = {}) {
    const raw = typeof payload === 'string' ? payload : JSON.stringify(payload);
    const slot = options.slotOverride ?? -1;
    const reasoning = reasoningToC(options.reasoningOverride);
    const profile = profileToC(options.profileOverride);
    return native.optimizerOptimize(this._h, raw, slot, reasoning, profile);
  }
}
