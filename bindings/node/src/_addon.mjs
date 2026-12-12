import { existsSync } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const __dirname = path.dirname(fileURLToPath(import.meta.url));
export const version = require('../../../package.json').version;

function loadNativeAddon() {
  const explicit = process.env.ASSISTLEXFLOW_NODE_ADDON;
  if (explicit && !existsSync(explicit)) {
    throw new Error(`ASSISTLEXFLOW_NODE_ADDON does not exist: ${explicit}`);
  }
  const candidates = explicit ? [explicit] : [
    path.resolve(__dirname, '../assistlexflow_node.node'),
    path.resolve(__dirname, '../../../build/sdk/bindings/node/assistlexflow_node.node'),
    path.resolve(__dirname, '../../../build/bindings/node/assistlexflow_node.node'),
    path.resolve(__dirname, '../../../build/cuda/bindings/node/assistlexflow_node.node'),
    path.resolve(__dirname, '../../../build/cpu/bindings/node/assistlexflow_node.node'),
    path.resolve(__dirname, '../../../build/Release/assistlexflow_node.node'),
  ].filter(Boolean);

  for (const p of candidates) {
    if (!existsSync(p)) continue;
    const addon = require(path.resolve(p));
    const expected = version.split('-', 1)[0].split('.').reduce((abi, part) => (abi << 8) | Number(part), 0);
    if (typeof addon.abiVersion !== 'function' || addon.abiVersion() !== expected) {
      throw new Error(`Native AssistLexFlow addon ABI does not match Node.js SDK ${version}`);
    }
    return addon;
  }
  throw new Error(
    'Could not locate assistlexflow_node.node. Build with -DALF_ENABLE_NODE_BINDING=ON or set ASSISTLEXFLOW_NODE_ADDON.',
  );
}

let loaded;
export const native = new Proxy({}, {
  get(_target, key) {
    loaded ??= loadNativeAddon();
    return loaded[key];
  },
});

const DISPOSE_SYM = Symbol.dispose ?? Symbol.for('Symbol.dispose');

export class NativeHandle {
  #handle;
  #onClose;

  constructor(handle, onClose = null) {
    this.#handle = handle;
    this.#onClose = onClose;
  }

  get _h() {
    if (this.closed) throw new Error(`${this.constructor.name} is closed`);
    return this.#handle;
  }

  get closed() {
    return this.#handle === null;
  }

  close() {
    if (!this.closed) {
      const h = this.#handle;
      this.#handle = null;
      if (this.#onClose) this.#onClose(h);
    }
  }

  [DISPOSE_SYM]() {
    this.close();
  }
}

export function reasoningToC(val) {
  if (val === undefined || val === null || val === 'unset') return -1;
  if (val === 'off' || val === false || val === 0) return 0;
  if (val === 'on' || val === true || val === 1) return 1;
  throw new Error(`Unsupported reasoning control: ${val}`);
}

export function profileToC(val) {
  if (val === undefined || val === null || val === 'unset') return 0;
  if (val === 'tool' || val === 'tool_strict' || val === 1) return 1;
  if (val === 'balanced' || val === 2) return 2;
  if (val === 'voice' || val === 'voice_fast' || val === 3) return 3;
  throw new Error(`Unsupported sampling profile: ${val}`);
}
